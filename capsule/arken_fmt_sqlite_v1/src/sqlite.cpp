#include "arken_fmt_sqlite_v1/sqlite.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include "engine.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <new>
#include <set>

namespace arken::fmt::sqlite {
namespace {
namespace tabular = arken::document::v1::tabular;
using arken::file_conversion::v1::models::Member;
using arken::file_conversion::v1::models::Value;
using arken::file_conversion::v1::models::ValueKind;
using engine::Name;
using engine::Session;
using engine::Statement;

// Length of the well-formed UTF-8 sequence at `at`, or 0 with `bad` set to the length of the
// maximal ill-formed subpart (Unicode 15, table 3-7).
std::size_t Sequence(std::string_view text, std::size_t at, std::size_t& bad) {
    const auto byte = [text](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned lead = byte(at);
    bad = 1;
    if (lead < 0x80) return 1;
    std::size_t length = 0;
    unsigned low = 0x80, high = 0xbf;
    if (lead >= 0xc2 && lead <= 0xdf) length = 2;
    else if (lead >= 0xe0 && lead <= 0xef) { length = 3; if (lead == 0xe0) low = 0xa0; if (lead == 0xed) high = 0x9f; }
    else if (lead >= 0xf0 && lead <= 0xf4) { length = 4; if (lead == 0xf0) low = 0x90; if (lead == 0xf4) high = 0x8f; }
    else return 0;
    for (std::size_t i = 1; i < length; ++i) {
        if (at + i >= text.size() || byte(at + i) < low || byte(at + i) > high) return 0;
        ++bad;
        low = 0x80;
        high = 0xbf;
    }
    return length;
}
// Returns false when the text needed no repair.
bool Repair(std::string& text) {
    std::size_t bad = 0, at = 0;
    while (at < text.size()) {
        const auto length = Sequence(text, at, bad);
        if (!length) break;
        at += length;
    }
    if (at == text.size()) return false;
    std::string repaired(text, 0, at);
    while (at < text.size()) {
        const auto length = Sequence(text, at, bad);
        if (length) repaired.append(text, at, length);
        else repaired += "\xef\xbf\xbd";
        at += length ? length : bad;
    }
    text = std::move(repaired);
    return true;
}
std::string Text(std::string raw, Summary& summary) {
    if (Repair(raw)) ++summary.invalidTexts;
    return raw;
}
// The engine already keeps names distinct; only the UTF-8 repair can make two of them equal.
std::string Unique(std::string name, std::set<std::string>& used, Summary& summary) {
    if (used.insert(name).second) return name;
    ++summary.renamedNames;
    for (std::uint64_t i = 2;; ++i) {
        auto candidate = name + "_" + std::to_string(i);
        if (used.insert(candidate).second) return candidate;
    }
}
std::string Hex(const unsigned char* data, std::size_t size) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}
// Shortest decimal that reads back to the same double, always recognisable as a real.
std::string Real(double value) {
    char buffer[40];
    const auto result = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value);
    std::string text(buffer, result.ptr);
    if (text.find_first_of(".e") == std::string::npos) text += ".0";
    return text;
}
bool SameNoCase(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

struct Selection {
    std::vector<const Name*> names; // in schema order
    std::vector<std::uint64_t> rows; // complete counts, tables only
};

// Opens the database, fills the summary's catalogue and resolves the table option.
Error Open(Session& session, std::span<const std::byte> source, const ReadOptions& options, bool every, Summary& summary, Selection& selection) {
    if (const auto error = session.open(source, summary); error != Error::none) return error;
    const Name* chosen = nullptr;
    if (options.table) {
        for (const auto& name : session.names())
            if (name.raw == *options.table) chosen = &name;
        for (const auto& name : session.names())
            if (!chosen && SameNoCase(name.raw, *options.table)) chosen = &name;
        if (!chosen) return Error::table_not_found;
        if (chosen->kind == Name::Kind::virtualTable) return Error::virtual_table;
    }
    const Name* first = nullptr;
    std::uint64_t chosenRows = 0;
    for (const auto& name : session.names()) {
        switch (name.kind) {
        case Name::Kind::view: summary.views.push_back(Text(name.raw, summary)); break;
        case Name::Kind::virtualTable: summary.virtualTables.push_back(Text(name.raw, summary)); break;
        case Name::Kind::internal:
            ++summary.internalTables;
            if (&name == chosen)
                if (const auto error = session.count(name, chosenRows); error != Error::none) return error;
            break;
        case Name::Kind::table: {
            std::uint64_t rows = 0;
            if (const auto error = session.count(name, rows); error != Error::none) return error;
            summary.tables.push_back({Text(name.raw, summary), rows});
            if (!first || (first->shadow && !name.shadow)) {
                first = &name;
                if (!chosen) chosenRows = rows;
            }
            if (&name == chosen) chosenRows = rows;
            if (every && !chosen) {
                selection.names.push_back(&name);
                selection.rows.push_back(rows);
            }
            break;
        }
        }
    }
    if (!chosen && !first) return Error::no_tables;
    if (chosen || !every) {
        const auto* one = chosen ? chosen : first;
        selection.names.assign(1, one); // not = {one}: GCC 13 misreads it under the sanitizers
        selection.rows.assign(1, chosenRows);
        summary.selected = one->raw;
        (void)Repair(summary.selected);
        summary.selectedIsView = one->kind == Name::Kind::view;
    }
    return Error::none;
}

// Charges model memory before it is allocated.
struct Budget {
    std::uint64_t left;
    [[nodiscard]] bool take(std::uint64_t amount) {
        if (amount > left) return false;
        left -= amount;
        return true;
    }
};

std::vector<std::string> ColumnNames(sqlite3_stmt* statement, Summary& summary) {
    std::vector<std::string> names;
    std::set<std::string> used;
    const int count = sqlite3_column_count(statement);
    names.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const auto* name = sqlite3_column_name(statement, i);
        if (!name) throw std::bad_alloc();
        names.push_back(Unique(Text(name, summary), used, summary));
    }
    return names;
}

// Reads the rows of one selected object. begin(columns) and cell(...) return an Error.
template <class Begin, class Row, class Cell>
Error Rows(Session& session, const Name& name, std::uint64_t total, const ReadOptions& options, Summary& summary, Begin begin, Row row, Cell cell) {
    Statement statement;
    if (const auto error = session.select(name, total, statement); error != Error::none) return error;
    const auto names = ColumnNames(statement.get(), summary);
    if (const auto error = begin(names); error != Error::none) return error;
    std::uint64_t read = 0;
    for (bool done = false;;) {
        if (options.rowLimit && read == options.rowLimit) {
            if (name.kind != Name::Kind::view) {
                summary.rowsOmitted += total - std::min(total, read);
            } else {
                if (const auto error = session.step(statement.get(), done); error != Error::none) return error;
                summary.rowsOmittedUnknown = !done;
            }
            break;
        }
        if (const auto error = session.step(statement.get(), done); error != Error::none) return error;
        if (done) {
            if (name.kind != Name::Kind::view && read != total) return Error::corrupt_database;
            break;
        }
        if (const auto error = row(); error != Error::none) return error;
        for (std::size_t i = 0; i < names.size(); ++i)
            if (const auto error = cell(statement.get(), static_cast<int>(i), names[i]); error != Error::none) return error;
        ++read;
        ++summary.rows;
    }
    return Error::none;
}

// The stored bytes of a text or blob column; false when the engine ran out of memory converting it.
bool Raw(Session& session, sqlite3_stmt* statement, int column, bool text, const unsigned char*& data, std::size_t& size) {
    data = text ? sqlite3_column_text(statement, column) : static_cast<const unsigned char*>(sqlite3_column_blob(statement, column));
    size = static_cast<std::size_t>(sqlite3_column_bytes(statement, column));
    if (data) return true;
    size = 0;
    return !text && sqlite3_errcode(session.handle()) != SQLITE_NOMEM;
}

Error FillTable(Session& session, const Selection& selection, const ReadOptions& options, const Limits& limits, TableResult& result) {
    auto& summary = result.summary;
    auto& table = result.table;
    const auto& name = *selection.names.front();
    const bool view = name.kind == Name::Kind::view;
    const auto planned = view ? options.rowLimit : options.rowLimit ? std::min(options.rowLimit, selection.rows.front()) : selection.rows.front();
    if (!view && planned > limits.maximumRows) return Error::row_limit;
    Budget memory{limits.maximumModelBytes};
    std::uint64_t width = 0;
    const auto add = [&](std::string text, tabular::CellKind kind) {
        if (text.size() > limits.maximumCellBytes) return Error::cell_size_limit;
        if (!memory.take(sizeof(tabular::TableCell) + text.size())) return Error::model_limit;
        table.rows.back().push_back({kind, std::move(text), {}});
        return Error::none;
    };
    const auto begin = [&](const std::vector<std::string>& names) {
        width = names.size();
        if (width > tabular::TableLimits{}.maximumColumns) return Error::column_limit;
        if (width > limits.maximumCells || (!view && (planned + 1) * width > limits.maximumCells)) return Error::cell_limit;
        table.columns = summary.columns = width;
        table.rows.emplace_back().reserve(width);
        for (const auto& text : names)
            if (const auto error = add(text, tabular::CellKind::text); error != Error::none) return error;
        return Error::none;
    };
    const auto row = [&] {
        if (table.rows.size() > limits.maximumRows) return Error::row_limit;
        if ((table.rows.size() + 1) * width > limits.maximumCells) return Error::cell_limit;
        if (!memory.take(sizeof(std::vector<tabular::TableCell>))) return Error::model_limit;
        table.rows.emplace_back().reserve(width);
        return Error::none;
    };
    const auto cell = [&](sqlite3_stmt* statement, int column, const std::string&) {
        const unsigned char* data = nullptr;
        std::size_t size = 0;
        switch (sqlite3_column_type(statement, column)) {
        case SQLITE_INTEGER: ++summary.integers; return add(std::to_string(sqlite3_column_int64(statement, column)), tabular::CellKind::number);
        case SQLITE_FLOAT: {
            const double value = sqlite3_column_double(statement, column);
            ++summary.reals;
            if (std::isfinite(value)) return add(Real(value), tabular::CellKind::number);
            ++summary.nonFiniteReals;
            return add(value < 0 ? "-Infinity" : "Infinity", tabular::CellKind::text);
        }
        case SQLITE_TEXT:
            ++summary.texts;
            if (!Raw(session, statement, column, true, data, size)) return Error::engine_memory_limit;
            if (size > limits.maximumCellBytes) return Error::cell_size_limit;
            if (size > memory.left) return Error::model_limit;
            return add(Text(std::string(reinterpret_cast<const char*>(data), size), summary), tabular::CellKind::text);
        case SQLITE_BLOB:
            ++summary.blobs;
            if (!Raw(session, statement, column, false, data, size)) return Error::engine_memory_limit;
            summary.blobBytes += size;
            if (size > limits.maximumCellBytes / 2) return Error::cell_size_limit;
            if (size * 2 > memory.left) return Error::model_limit;
            return add(Hex(data, size), tabular::CellKind::text);
        default: ++summary.nulls; return add({}, tabular::CellKind::empty);
        }
    };
    return Rows(session, name, selection.rows.front(), options, summary, begin, row, cell);
}

Error FillData(Session& session, const Selection& selection, const ReadOptions& options, const Limits& limits, DataResult& result) {
    auto& summary = result.summary;
    Budget memory{limits.maximumModelBytes}, nodes{limits.maximumNodes};
    if (!nodes.take(1 + selection.names.size())) return Error::cell_limit;
    if (!memory.take(2 * selection.names.size() * sizeof(Member))) return Error::model_limit;
    // Reject an oversized database before reading any row of it.
    std::uint64_t planned = 0;
    for (std::size_t i = 0; i < selection.names.size(); ++i) {
        const auto rows = options.rowLimit ? std::min(options.rowLimit, selection.rows[i]) : selection.rows[i];
        if (rows > nodes.left) return Error::cell_limit;
        planned += rows * (selection.names[i]->columns + 1); // at most 2000 columns, 4096 tables
        if (planned > nodes.left) return Error::cell_limit;
    }
    result.value = Value::Object();
    std::set<std::string> used;
    for (std::size_t i = 0; i < selection.names.size(); ++i) {
        std::string title = selection.names[i]->raw;
        (void)Repair(title);
        result.value.object.push_back({Unique(std::move(title), used, summary), Value::Array()});
        auto& rows = result.value.object.back().value.array;
        const auto begin = [&](const std::vector<std::string>& names) {
            if (options.table) summary.columns = names.size();
            return Error::none;
        };
        std::size_t width = 0;
        const auto row = [&] {
            if (!nodes.take(1)) return Error::cell_limit;
            if (!memory.take(2 * sizeof(Value))) return Error::model_limit; // the array grows geometrically
            if (!rows.empty()) width = rows.back().object.size();
            rows.push_back(Value::Object());
            rows.back().object.reserve(width);
            return Error::none;
        };
        const auto cell = [&](sqlite3_stmt* statement, int column, const std::string& key) {
            if (!nodes.take(1)) return Error::cell_limit;
            if (!memory.take(sizeof(Member) + key.size())) return Error::model_limit;
            const unsigned char* data = nullptr;
            std::size_t size = 0;
            Value value;
            switch (sqlite3_column_type(statement, column)) {
            case SQLITE_INTEGER: ++summary.integers; value = Value::Integer(sqlite3_column_int64(statement, column)); break;
            case SQLITE_FLOAT:
                ++summary.reals;
                value = Value::Real(sqlite3_column_double(statement, column));
                if (!std::isfinite(value.real)) ++summary.nonFiniteReals;
                break;
            case SQLITE_TEXT:
                ++summary.texts;
                if (!Raw(session, statement, column, true, data, size)) return Error::engine_memory_limit;
                if (size > limits.maximumCellBytes) return Error::cell_size_limit;
                if (size > memory.left) return Error::model_limit;
                value = Value::Text(Text(std::string(reinterpret_cast<const char*>(data), size), summary));
                if (!memory.take(value.text.size())) return Error::model_limit;
                break;
            case SQLITE_BLOB: {
                ++summary.blobs;
                if (!Raw(session, statement, column, false, data, size)) return Error::engine_memory_limit;
                if (size > limits.maximumCellBytes) return Error::cell_size_limit;
                if (!memory.take(size)) return Error::model_limit;
                summary.blobBytes += size;
                const auto* bytes = reinterpret_cast<const std::byte*>(data);
                value = Value::Bytes(std::vector<std::byte>(bytes, bytes + size));
                break;
            }
            default: ++summary.nulls; break;
            }
            rows.back().object.push_back({key, std::move(value)});
            return Error::none;
        };
        if (const auto error = Rows(session, *selection.names[i], selection.rows[i], options, summary, begin, row, cell); error != Error::none) return error;
    }
    return Error::none;
}

template <class Result, class Fill>
Result Read(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits, bool every, Fill fill) noexcept {
    const auto failed = [](Error error) {
        Result result;
        result.error = error;
        return result;
    };
    try {
        Result result;
        Session session(limits);
        Selection selection;
        auto error = Open(session, source, options, every, result.summary, selection);
        if (error == Error::none) {
            const auto catalogue = result.summary;
            error = fill(session, selection, options, limits, result);
            // Tiles in MBTiles files, or one long value in a table that also has a generated column.
            const bool bounded = std::any_of(selection.names.begin(), selection.names.end(), [](const Name* name) { return name->kind == Name::Kind::view || name->computed; });
            if (error == Error::cell_size_limit && bounded) {
                session.allowLongValues();
                result = Result{};
                result.summary = catalogue;
                error = fill(session, selection, options, limits, result);
            }
        }
        if (error != Error::none) return failed(error);
        return result;
    } catch (const std::bad_alloc&) {
        return failed(Error::allocation_failed);
    } catch (...) {
        return failed(Error::engine_failure);
    }
}
}

TableResult ReadTable(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    return Read<TableResult>(source, options, limits, false, FillTable);
}
DataResult ReadData(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    return Read<DataResult>(source, options, limits, true, FillData);
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::not_sqlite: return "not_sqlite";
    case Error::unsupported_version: return "unsupported_version";
    case Error::invalid_header: return "invalid_header";
    case Error::corrupt_database: return "corrupt_database";
    case Error::unsupported_schema: return "unsupported_schema";
    case Error::no_tables: return "no_tables";
    case Error::table_not_found: return "table_not_found";
    case Error::virtual_table: return "virtual_table";
    case Error::table_limit: return "table_limit";
    case Error::row_limit: return "row_limit";
    case Error::column_limit: return "column_limit";
    case Error::cell_limit: return "cell_limit";
    case Error::cell_size_limit: return "cell_size_limit";
    case Error::model_limit: return "model_limit";
    case Error::step_limit: return "step_limit";
    case Error::engine_memory_limit: return "engine_memory_limit";
    case Error::function_refused: return "function_refused";
    case Error::clock_refused: return "clock_refused";
    case Error::view_refused: return "view_refused";
    case Error::engine_failure: return "engine_failure";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "engine_failure";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::source_limit: return "The database is larger than this conversion admits.";
    case Error::truncated: return "The database file is shorter than its header says.";
    case Error::not_sqlite: return "The file does not start with the SQLite 3 header: it is another format or an encrypted database.";
    case Error::unsupported_version: return "The database uses a SQLite file version, schema format or text encoding that is not supported (SQLite 2 included).";
    case Error::invalid_header: return "The SQLite database header is not valid.";
    case Error::corrupt_database: return "The database is corrupt: its schema or page structure failed verification.";
    case Error::unsupported_schema: return "The table or view needs a function, collation, module or syntax that is not available here.";
    case Error::no_tables: return "The database holds no user table (a database in WAL mode may keep its content in a separate -wal file).";
    case Error::table_not_found: return "The database has no table or view with the requested name.";
    case Error::virtual_table: return "The requested table is a virtual table (full-text, R-Tree or an extension); select one of its shadow tables instead.";
    case Error::table_limit: return "The database defines more than 4096 tables and views.";
    case Error::row_limit: return "The table has more rows than this conversion admits; use the row_limit option to read the first rows.";
    case Error::column_limit: return "The table has more columns than this conversion admits.";
    case Error::cell_limit: return "The selection has more cells than this conversion admits; use the table or row_limit option.";
    case Error::cell_size_limit: return "A value is longer than this conversion admits.";
    case Error::model_limit: return "The selected rows need more memory than this conversion admits; use the table or row_limit option.";
    case Error::step_limit: return "Reading the database needs more work than this conversion admits.";
    case Error::engine_memory_limit: return "The database engine needs more memory than this conversion admits.";
    case Error::function_refused: return "A view or generated column calls a function that is not admitted here.";
    case Error::clock_refused: return "The view depends on the current date or time, so its rows are not part of the file.";
    case Error::view_refused: return "The view reads something other than the tables of this database.";
    case Error::engine_failure: return "The database engine failed.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The database engine failed.";
}
}
