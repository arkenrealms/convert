#include "engine.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <new>

// ---- The operating-system layer ----
// The amalgamation is compiled with SQLITE_OS_OTHER=1: it contains no file, clock, randomness or
// dynamic-loading code of its own and calls sqlite3_os_init() for a VFS. This one refuses everything.
namespace {
// The engine is compiled single-threaded; Session holds this lock for its whole life.
std::mutex engineLock;
bool clockRead = false; // guarded by engineLock

int RefuseOpen(sqlite3_vfs*, sqlite3_filename, sqlite3_file* file, int, int*) {
    if (file) file->pMethods = nullptr;
    return SQLITE_CANTOPEN;
}
int RefuseDelete(sqlite3_vfs*, const char*, int) { return SQLITE_IOERR_DELETE; }
int RefuseAccess(sqlite3_vfs*, const char*, int, int* out) { *out = 0; return SQLITE_IOERR_ACCESS; }
int RefusePath(sqlite3_vfs*, const char*, int size, char* out) { if (size > 0) out[0] = 0; return SQLITE_CANTOPEN; }
int NoRandomness(sqlite3_vfs*, int size, char* out) {
    if (size > 0) std::memset(out, 0, static_cast<std::size_t>(size));
    return size;
}
int NoSleep(sqlite3_vfs*, int) { return 0; }
int NoClock(sqlite3_vfs*, double* out) { clockRead = true; *out = 0; return SQLITE_ERROR; }
int NoClock64(sqlite3_vfs*, sqlite3_int64* out) { clockRead = true; *out = 0; return SQLITE_ERROR; }
int NoError(sqlite3_vfs*, int, char*) { return 0; }

sqlite3_vfs MakeVfs() {
    sqlite3_vfs vfs{};
    vfs.iVersion = 2;
    vfs.szOsFile = static_cast<int>(sizeof(sqlite3_file));
    vfs.mxPathname = 512;
    vfs.zName = "arken-none";
    vfs.xOpen = RefuseOpen; vfs.xDelete = RefuseDelete; vfs.xAccess = RefuseAccess; vfs.xFullPathname = RefusePath;
    vfs.xRandomness = NoRandomness; vfs.xSleep = NoSleep; vfs.xCurrentTime = NoClock; vfs.xGetLastError = NoError;
    vfs.xCurrentTimeInt64 = NoClock64;
    return vfs;
}
sqlite3_vfs emptyVfs = MakeVfs();
}
extern "C" int sqlite3_os_init(void) { return sqlite3_vfs_register(&emptyVfs, 1); }
extern "C" int sqlite3_os_end(void) { return SQLITE_OK; }

namespace arken::fmt::sqlite::engine {
namespace {
constexpr int progressInterval = 1000;
// While an expression stored in the file runs, one instruction can visit every page (a count, a long
// overflow chain), so the work is looked at more often.
constexpr int restrictedInterval = 20;
// Longest value a view or a generated column may compute, unless the table is small.
constexpr std::uint64_t expressionBytes = 65'536;

std::string Quote(const std::string& name) {
    std::string quoted = "\"";
    for (const char c : name) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    return quoted + '"';
}
int Clamp(std::uint64_t value) {
    return static_cast<int>(std::min<std::uint64_t>(value, 1'000'000'000));
}
bool StartsWith(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }
// quick_check reports constraint violations next to structural damage. The first kind leaves every
// row readable (SQLite itself writes such rows after ALTER TABLE or with checks disabled).
bool IsConstraintMessage(std::string_view text) {
    return StartsWith(text, "NULL value in ") || StartsWith(text, "NUMERIC value in ") || StartsWith(text, "TEXT value in ")
        || StartsWith(text, "CHECK constraint failed in ") || (StartsWith(text, "non-") && !StartsWith(text, "non-unique entry"));
}

enum class Admission { free, metered, quadratic, refused };
// Every built-in scalar function is classified. Free: constant work per call. Metered: the call is
// charged for the bytes it reads and writes, then forwarded to the built-in on a private connection.
// Refused: not deterministic, or its result depends on value subtypes that forwarding would lose.
Admission Classify(std::string_view name) {
    constexpr std::array<std::string_view, 48> free{"abs", "acos", "acosh", "asin", "asinh", "atan", "atan2", "atanh", "ceil",
        "ceiling", "coalesce", "cos", "cosh", "degrees", "exp", "floor", "if", "ifnull", "iif", "likelihood", "likely", "ln",
        "log", "log10", "log2", "max", "min", "mod", "nullif", "octet_length", "pi", "pow", "power", "radians", "round", "sign",
        "sin", "sinh", "sqrt", "tan", "tanh", "trunc", "typeof", "unlikely", "changes", "total_changes", "last_insert_rowid", "subtype"};
    constexpr std::array<std::string_view, 7> quadratic{"like", "glob", "instr", "replace", "trim", "ltrim", "rtrim"};
    constexpr std::array<std::string_view, 40> metered{"->", "->>", "char", "concat", "concat_ws", "date", "datetime", "format",
        "hex", "json", "json_array_length", "json_error_position", "json_extract", "json_patch", "json_pretty", "json_remove",
        "json_type", "json_valid", "jsonb", "jsonb_extract", "jsonb_patch", "jsonb_remove", "julianday", "length", "lower",
        "printf", "quote", "strftime", "substr", "substring", "time", "timediff", "unhex", "unicode", "unistr", "unistr_quote",
        "unixepoch", "upper", "zeroblob", "soundex"};
    const auto in = [name](const auto& list) { return std::find(list.begin(), list.end(), name) != list.end(); };
    if (in(free)) return Admission::free;
    if (in(quadratic)) return Admission::quadratic;
    if (in(metered)) return Admission::metered;
    return Admission::refused;
}
std::uint32_t Be(std::span<const std::byte> bytes, std::size_t at, std::size_t width) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < width; ++i) value = (value << 8) | std::to_integer<std::uint8_t>(bytes[at + i]);
    return value;
}
std::string ColumnText(sqlite3_stmt* statement, int column) {
    const auto* text = sqlite3_column_text(statement, column);
    if (!text) return {};
    return {reinterpret_cast<const char*>(text), static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
}
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool StartsWithNoCase(std::string_view text, std::string_view lowered) {
    if (text.size() < lowered.size()) return false;
    for (std::size_t i = 0; i < lowered.size(); ++i)
        if (Lower(text[i]) != lowered[i]) return false;
    return true;
}
}

Session::~Session() {
    calls_.clear();
    helper_.reset();
    db_.reset();
}

int Session::Progress(void* context) noexcept {
    auto& self = *static_cast<Session*>(context);
    std::uint64_t work = progressInterval;
    if (self.restricted_) {
        // Pages visited count as instructions, pages copied into the cache as more.
        int hits = 0, misses = 0, ignored = 0;
        (void)sqlite3_db_status(self.db_.get(), SQLITE_DBSTATUS_CACHE_HIT, &hits, &ignored, 1);
        (void)sqlite3_db_status(self.db_.get(), SQLITE_DBSTATUS_CACHE_MISS, &misses, &ignored, 1);
        work = restrictedInterval + static_cast<std::uint64_t>(std::max(hits, 0))
            + static_cast<std::uint64_t>(std::max(misses, 0)) * (1 + self.pageSize_ / 512);
        self.viewSteps_ += work;
    }
    self.steps_ += work;
    if (self.steps_ > self.limits_.maximumSteps || (self.restricted_ && self.viewSteps_ > self.viewAllowance_)) self.stepsExceeded_ = true;
    return self.stepsExceeded_ ? 1 : 0;
}

// Runs while one of our own SELECT statements is compiled. What a view adds to it may only read the
// tables and views of this database; table-valued functions and pragmas are not among them.
int Session::Authorize(void* context, int action, const char* first, const char* second, const char*, const char*) noexcept {
    auto& self = *static_cast<Session*>(context);
    switch (action) {
    case SQLITE_SELECT: case SQLITE_RECURSIVE: return SQLITE_OK;
    case SQLITE_READ:
        try {
            if (first && self.readable_.count(first)) return SQLITE_OK;
            // An unused column list is reported under the name the view gives, which may be a common table
            // expression. The table-valued functions of this build are json_*, jsonb_* and pragma_*.
            if (first && second && !*second && !StartsWithNoCase(first, "json") && !StartsWithNoCase(first, "pragma_") && !StartsWithNoCase(first, "sqlite_"))
                return SQLITE_OK;
        } catch (...) { return SQLITE_DENY; }
        self.refusedRead_ = true;
        return SQLITE_DENY;
    case SQLITE_FUNCTION:
        // Aggregates that consume the JSON subtype (see Classify); scalars are gated by installFunctions.
        if (second && (std::strncmp(second, "json_group_", 11) == 0 || std::strncmp(second, "jsonb_group_", 12) == 0)) {
            self.refusedFunction_ = true;
            return SQLITE_DENY;
        }
        return SQLITE_OK;
    default: self.refusedRead_ = true; return SQLITE_DENY;
    }
}

// Collations that other programs define (Android's LOCALIZED, ICU, ...) are declared so that tables
// using them can be read in stored order. A statement that has to compare with one of them fails.
void Session::NeedCollation(void* context, sqlite3* db, int, const char* name) noexcept {
    (void)sqlite3_create_collation_v2(db, name, SQLITE_UTF8, context, UnknownOrder, nullptr);
}
int Session::UnknownOrder(void* context, int, const void*, int, const void*) noexcept {
    static_cast<Session*>(context)->unknownOrder_ = true;
    return 0;
}

void Session::Metered(sqlite3_context* context, int count, sqlite3_value** values) noexcept {
    const auto& gate = *static_cast<const Gate*>(sqlite3_user_data(context));
    auto& self = *gate.session;
    if (gate.refused) {
        self.refusedFunction_ = true;
        sqlite3_result_error(context, "function refused", -1);
        return;
    }
    std::uint64_t cost = 64, product = 1;
    for (int i = 0; i < count; ++i) {
        const auto size = static_cast<std::uint64_t>(sqlite3_value_bytes(values[i]));
        cost += size;
        if (gate.quadratic && i < 2) product *= size + 1;
    }
    if (gate.quadratic) cost += product; // each factor is at most 10^9 + 1
    const auto charge = [&self, context](std::uint64_t amount) {
        if (amount > self.limits_.maximumFunctionWork - self.work_) {
            self.stepsExceeded_ = true;
            sqlite3_result_error(context, "work limit", -1);
            return false;
        }
        self.work_ += amount;
        return true;
    };
    if (!charge(cost)) return;
    try {
        auto& call = self.calls_[{gate.name, count}];
        if (!call) {
            std::string sql = "SELECT " + Quote(gate.name) + "(";
            for (int i = 0; i < count; ++i) sql += (i ? ",?" : "?") + std::to_string(i + 1);
            sql += ")";
            sqlite3_stmt* prepared = nullptr;
            const int code = sqlite3_prepare_v2(self.helper_.get(), sql.c_str(), -1, &prepared, nullptr);
            call.reset(prepared);
            if (code != SQLITE_OK) { sqlite3_result_error_code(context, code); return; }
        }
        int code = SQLITE_OK;
        for (int i = 0; i < count && code == SQLITE_OK; ++i) code = sqlite3_bind_value(call.get(), i + 1, values[i]);
        if (code == SQLITE_OK) code = sqlite3_step(call.get());
        if (code == SQLITE_ROW) {
            auto* value = sqlite3_column_value(call.get(), 0);
            if (charge(static_cast<std::uint64_t>(sqlite3_column_bytes(call.get(), 0)))) sqlite3_result_value(context, value);
        } else {
            sqlite3_result_error_code(context, code == SQLITE_DONE || code == SQLITE_OK ? SQLITE_ERROR : code);
        }
        sqlite3_reset(call.get());
        sqlite3_clear_bindings(call.get());
    } catch (const std::bad_alloc&) { sqlite3_result_error_nomem(context); }
}

Error Session::classify(int code) const noexcept {
    if (stepsExceeded_) return Error::step_limit;
    if (unknownOrder_) return Error::unsupported_schema;
    if (refusedFunction_) return Error::function_refused;
    if (refusedRead_) return Error::view_refused;
    if (clockRead) return Error::clock_refused;
    switch (code & 0xff) {
    case SQLITE_OK: case SQLITE_ROW: case SQLITE_DONE: return Error::none;
    case SQLITE_CORRUPT: case SQLITE_NOTADB: return Error::corrupt_database;
    case SQLITE_NOMEM: return Error::engine_memory_limit;
    case SQLITE_TOOBIG: return Error::cell_size_limit;
    case SQLITE_INTERRUPT: return Error::step_limit;
    case SQLITE_ERROR: return Error::unsupported_schema;
    default: return Error::engine_failure;
    }
}

Error Session::prepare(const std::string& sql, Statement& statement) {
    sqlite3_stmt* prepared = nullptr;
    const int code = sqlite3_prepare_v2(db_.get(), sql.c_str(), static_cast<int>(sql.size() + 1), &prepared, nullptr);
    statement.reset(prepared);
    return classify(code);
}

Error Session::step(sqlite3_stmt* statement, bool& done) {
    const int code = sqlite3_step(statement);
    done = code == SQLITE_DONE;
    return classify(code);
}

Error Session::installFunctions() {
    Statement list;
    if (const auto error = prepare("SELECT DISTINCT name FROM pragma_function_list WHERE type='s' ORDER BY name", list); error != Error::none) return error;
    std::vector<std::string> names;
    for (bool done = false;;) {
        if (const auto error = step(list.get(), done); error != Error::none) return error;
        if (done) break;
        names.push_back(ColumnText(list.get(), 0));
    }
    list.reset();
    if (names.empty()) return Error::engine_failure;
    for (auto& name : names) {
        const auto admission = Classify(name);
        if (admission == Admission::free) continue;
        gates_.push_back(std::make_unique<Gate>(Gate{this, std::move(name), admission == Admission::refused, admission == Admission::quadratic}));
        // An application function of any arity shadows every built-in of that name.
        const int code = sqlite3_create_function_v2(db_.get(), gates_.back()->name.c_str(), -1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_INNOCUOUS, gates_.back().get(), Metered, nullptr, nullptr, nullptr);
        if (code != SQLITE_OK) return classify(code);
    }
    return Error::none;
}

void Session::restrict(bool restricted, std::uint64_t bytes) {
    restricted_ = restricted;
    viewSteps_ = 0;
    const auto length = restricted ? std::min(limits_.maximumCellBytes, bytes) : limits_.maximumCellBytes;
    // Steps times bytes per step stays the same whichever length is chosen.
    viewAllowance_ = limits_.maximumViewSteps / std::max<std::uint64_t>(bytes / expressionBytes, 1);
    int ignored = 0;
    for (const int counter : {SQLITE_DBSTATUS_CACHE_HIT, SQLITE_DBSTATUS_CACHE_MISS}) (void)sqlite3_db_status(db_.get(), counter, &ignored, &ignored, 1);
    for (auto* connection : {db_.get(), helper_.get()}) {
        sqlite3_limit(connection, SQLITE_LIMIT_LENGTH, Clamp(length));
        sqlite3_progress_handler(connection, restricted ? restrictedInterval : progressInterval, Progress, this);
    }
}

Error Session::check(Summary& summary) {
    // NOT NULL generated columns are evaluated by the check.
    const bool computed = std::any_of(names_.begin(), names_.end(), [](const Name& name) { return name.computed; });
    restrict(computed, expressionBytes);
    Statement statement;
    // When the check does not compile (a NOT NULL generated column calls an unknown function) no page was
    // verified. Counting the rows of a tree with cycles would not end, so nothing of the file is read.
    auto error = prepare("PRAGMA main.quick_check(1000000)", statement);
    if (error != Error::none) return error;
    for (bool done = false; error == Error::none;) {
        error = step(statement.get(), done);
        if (error != Error::none || done) break;
        const auto message = ColumnText(statement.get(), 0);
        if (message == "ok") continue;
        if (!IsConstraintMessage(message)) return Error::corrupt_database;
        ++summary.constraintViolations;
    }
    summary.integrityChecked = error == Error::none;
    // A schema entry the engine cannot evaluate (unknown collation or function, refused function, too
    // costly expression) stops the check, not the read. The structure of every table and index was
    // verified before the first row, and what is read is verified again by the engine.
    const bool expression = error == Error::step_limit && computed && steps_ <= limits_.maximumSteps && work_ < limits_.maximumFunctionWork;
    if (expression || error == Error::unsupported_schema || error == Error::function_refused || error == Error::clock_refused || error == Error::cell_size_limit) {
        refusedFunction_ = stepsExceeded_ = unknownOrder_ = clockRead = false;
        error = Error::none;
    }
    return error;
}

Error Session::readSchema(std::uint32_t pageSize) {
    Statement statement;
    if (const auto error = prepare("SELECT name, type, sql, rootpage FROM main.sqlite_schema WHERE type IN ('table','view') ORDER BY rowid", statement);
        error != Error::none) return error;
    for (bool done = false;;) {
        if (const auto error = step(statement.get(), done); error != Error::none) return error;
        if (done) break;
        if (names_.size() >= limits_.maximumTables) return Error::table_limit;
        Name name;
        name.raw = ColumnText(statement.get(), 0);
        if (name.raw.empty() && sqlite3_column_type(statement.get(), 0) != SQLITE_TEXT) return Error::corrupt_database;
        // A name with a NUL cannot be written in SQL, so no engine created it.
        if (name.raw.find('\0') != std::string::npos) return Error::corrupt_database;
        if (ColumnText(statement.get(), 1) == "view") name.kind = Name::Kind::view;
        else if (StartsWithNoCase(ColumnText(statement.get(), 2), "create virtual")) name.kind = Name::Kind::virtualTable;
        else if (StartsWithNoCase(name.raw, "sqlite_")) name.kind = Name::Kind::internal;
        if (name.kind == Name::Kind::table || name.kind == Name::Kind::internal) {
            // The root page of a WITHOUT ROWID table is an index page (type 2 or 10).
            const auto root = sqlite3_column_int64(statement.get(), 3);
            if (root < 1 || static_cast<std::uint64_t>(root) > image_.size() / pageSize) return Error::corrupt_database;
            const auto type = image_[static_cast<std::size_t>(root - 1) * pageSize + (root == 1 ? 100 : 0)];
            name.clustered = type == 2 || type == 10;
        }
        readable_.insert(name.raw);
        names_.push_back(std::move(name));
    }
    if (sqlite3_errcode(db_.get()) == SQLITE_NOMEM) return Error::engine_memory_limit;
    if (const auto error = prepare("SELECT count(*), coalesce(max(hidden=2),0), (SELECT name FROM pragma_index_list(?1) WHERE origin='pk') FROM pragma_table_xinfo(?1)", statement); error != Error::none) return error;
    for (auto& name : names_) {
        if (name.kind != Name::Kind::table && name.kind != Name::Kind::internal) continue;
        bool done = false;
        if (sqlite3_bind_text(statement.get(), 1, name.raw.data(), static_cast<int>(name.raw.size()), SQLITE_STATIC) != SQLITE_OK) return Error::engine_failure;
        if (const auto error = step(statement.get(), done); error != Error::none) return error;
        name.columns = static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 0));
        name.computed = sqlite3_column_int(statement.get(), 1) != 0;
        if (name.columns == 0) return Error::corrupt_database;
        // NOT INDEXED does not stop SQLite 3.50 from scanning a covering index in place of a WITHOUT ROWID
        // table, so such a table is read through its primary key by name: rows come in primary-key order.
        if (name.clustered) {
            const auto key = ColumnText(statement.get(), 2);
            if (key.empty()) return Error::corrupt_database;
            name.scan = " INDEXED BY " + Quote(key);
        } else {
            name.scan = " NOT INDEXED";
        }
        sqlite3_reset(statement.get());
    }
    readable_.insert("sqlite_master");
    readable_.insert("sqlite_schema");
    std::set<std::string> prefixes;
    for (const auto& name : names_)
        if (name.kind == Name::Kind::virtualTable) prefixes.insert(name.raw + "_");
    if (!prefixes.empty())
        for (auto& name : names_) {
            if (name.kind != Name::Kind::table) continue;
            for (std::size_t at = name.raw.find('_'); at != std::string::npos && !name.shadow; at = name.raw.find('_', at + 1))
                name.shadow = prefixes.count(name.raw.substr(0, at + 1)) != 0;
        }
    return Error::none;
}

Error Session::open(std::span<const std::byte> source, Summary& summary) {
    if (source.size() > limits_.maximumSourceBytes) return Error::source_limit;
    constexpr std::string_view magic{"SQLite format 3\0", 16}, old{"** This file contains an SQLite 2"};
    const auto matches = [source](std::string_view text) {
        return source.size() >= text.size() && std::memcmp(source.data(), text.data(), text.size()) == 0;
    };
    if (matches(old)) return Error::unsupported_version;
    if (!matches(magic)) {
        const bool prefix = source.size() < magic.size() && std::memcmp(source.data(), magic.data(), source.size()) == 0;
        return prefix ? Error::truncated : Error::not_sqlite;
    }
    if (source.size() < 100) return Error::truncated;
    std::uint32_t pageSize = Be(source, 16, 2);
    if (pageSize == 1) pageSize = 65536;
    const auto writeVersion = Be(source, 18, 1), readVersion = Be(source, 19, 1), reserved = Be(source, 20, 1);
    if (pageSize < 512 || (pageSize & (pageSize - 1))) return Error::invalid_header;
    if (readVersion == 0 || writeVersion == 0) return Error::invalid_header;
    if (readVersion > 2) return Error::unsupported_version;
    if (pageSize - reserved < 480 || Be(source, 21, 1) != 64 || Be(source, 22, 1) != 32 || Be(source, 23, 1) != 32) return Error::invalid_header;
    const auto encoding = Be(source, 56, 4);
    // Zero in both fields: a database whose schema was never written.
    if (Be(source, 44, 4) > 4 || encoding > 3) return Error::unsupported_version;
    // The page count is meaningful only when the writer that last changed the file also recorded it.
    const std::uint64_t recorded = std::uint64_t{Be(source, 28, 4)} * pageSize;
    if (source.size() < pageSize) return Error::truncated;
    if (recorded && Be(source, 24, 4) == Be(source, 92, 4)) {
        if (source.size() < recorded) return Error::truncated;
        summary.trailingBytes = source.size() - recorded;
    } else if (source.size() % pageSize) {
        return Error::truncated;
    }
    summary.pageSize = pageSize_ = pageSize;
    summary.encoding = encoding == 2 ? "UTF-16le" : encoding == 3 ? "UTF-16be" : "UTF-8";
    summary.walMode = readVersion == 2;

    image_.resize(source.size());
    std::memcpy(image_.data(), source.data(), source.size());
    // A write-ahead-log database cannot be opened without shared memory. Marking the private copy as a
    // rollback-journal database is the documented way to read a checkpointed image.
    if (writeVersion == 2) image_[18] = 1;
    if (readVersion == 2) image_[19] = 1;

    lock_ = std::unique_lock(engineLock);
    clockRead = false;
    if (sqlite3_initialize() != SQLITE_OK) return Error::engine_failure;
    sqlite3_test_control(SQLITE_TESTCTRL_LOCALTIME_FAULT, 1); // the local time zone is never consulted
    sqlite3_hard_heap_limit64(static_cast<sqlite3_int64>(std::min<std::uint64_t>(limits_.maximumEngineBytes, std::numeric_limits<std::int64_t>::max())));

    for (auto* connection : {&db_, &helper_}) {
        sqlite3* opened = nullptr;
        const int code = sqlite3_open_v2(":memory:", &opened, SQLITE_OPEN_READWRITE | SQLITE_OPEN_MEMORY | SQLITE_OPEN_PRIVATECACHE, nullptr);
        connection->reset(opened);
        if (code != SQLITE_OK) return code == SQLITE_NOMEM ? Error::engine_memory_limit : Error::engine_failure;
        constexpr std::array<std::pair<int, int>, 7> switches{{{SQLITE_DBCONFIG_DEFENSIVE, 1}, {SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0},
            {SQLITE_DBCONFIG_ENABLE_TRIGGER, 0}, {SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0}, {SQLITE_DBCONFIG_WRITABLE_SCHEMA, 0},
            {SQLITE_DBCONFIG_ENABLE_ATTACH_CREATE, 0}, {SQLITE_DBCONFIG_ENABLE_ATTACH_WRITE, 0}}};
        for (const auto& [option, value] : switches) {
            int now = -1;
            if (sqlite3_db_config(opened, option, value, &now) != SQLITE_OK || now != value) return Error::engine_failure;
        }
        const std::array<std::pair<int, int>, 11> bounds{{{SQLITE_LIMIT_LENGTH, Clamp(limits_.maximumCellBytes)}, {SQLITE_LIMIT_SQL_LENGTH, 1'000'000},
            {SQLITE_LIMIT_COLUMN, 2000}, {SQLITE_LIMIT_EXPR_DEPTH, 500}, {SQLITE_LIMIT_COMPOUND_SELECT, 100}, {SQLITE_LIMIT_VDBE_OP, 5'000'000},
            {SQLITE_LIMIT_FUNCTION_ARG, 100}, {SQLITE_LIMIT_ATTACHED, 0}, {SQLITE_LIMIT_LIKE_PATTERN_LENGTH, 1000},
            {SQLITE_LIMIT_VARIABLE_NUMBER, 100}, {SQLITE_LIMIT_WORKER_THREADS, 0}}};
        for (const auto& [which, bound] : bounds) sqlite3_limit(opened, which, bound);
        sqlite3_progress_handler(opened, progressInterval, Progress, this);
    }
    // The functions are listed before any byte of the file is parsed.
    if (const auto error = installFunctions(); error != Error::none) return error;
    if (sqlite3_collation_needed(db_.get(), this, NeedCollation) != SQLITE_OK) return Error::engine_failure;
    if (sqlite3_deserialize(db_.get(), "main", image_.data(), static_cast<sqlite3_int64>(image_.size()),
            static_cast<sqlite3_int64>(image_.size()), SQLITE_DESERIALIZE_READONLY) != SQLITE_OK)
        return classify(sqlite3_errcode(db_.get())) == Error::engine_memory_limit ? Error::engine_memory_limit : Error::engine_failure;
    for (const auto* sql : {"PRAGMA query_only=1", "PRAGMA cell_size_check=1", "PRAGMA ignore_check_constraints=1"}) {
        Statement statement;
        bool done = false;
        if (const auto error = prepare(sql, statement); error != Error::none) return error;
        if (const auto error = step(statement.get(), done); error != Error::none) return error;
    }
    if (const auto error = readSchema(pageSize); error != Error::none) return error == Error::unsupported_schema ? Error::corrupt_database : error;
    if (const auto error = check(summary); error != Error::none) return error;
    sqlite3_set_authorizer(db_.get(), Authorize, this);
    return Error::none;
}

Error Session::count(const Name& name, std::uint64_t& rows) {
    Statement statement;
    bool done = false;
    if (const auto error = prepare("SELECT count(*) FROM main." + Quote(name.raw) + name.scan, statement); error != Error::none) return error;
    if (const auto error = step(statement.get(), done); error != Error::none) return error;
    if (done) return Error::engine_failure;
    rows = static_cast<std::uint64_t>(std::max<sqlite3_int64>(sqlite3_column_int64(statement.get(), 0), 0));
    return Error::none;
}

Error Session::select(const Name& name, std::uint64_t rows, Statement& statement) {
    const bool view = name.kind == Name::Kind::view;
    // A small table with generated columns may hold longer values: the step allowance shrinks to match.
    const bool small = longValues_ || (!view && rows * (name.columns + 4) <= limits_.maximumViewSteps / 256);
    restrict(view || name.computed, small ? 32 * expressionBytes : expressionBytes);
    return prepare("SELECT * FROM main." + Quote(name.raw) + name.scan, statement);
}
}
