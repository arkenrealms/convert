#include "values.hpp"
#include <algorithm>
#include <new>
#include <unordered_map>

namespace arken::fmt::sql {
namespace detail {
namespace {
constexpr std::size_t none = static_cast<std::size_t>(-1);
constexpr std::size_t maximumListed = 256; // tables and columns named one by one in the report

struct Name {
    std::string display; // as written, quotes removed, parts joined by dots
    std::string last;    // comparison key of the last part
    std::string full;    // comparison key of all parts
    bool qualified = false;
};
struct Column {
    std::string name;
    TypeClass type = TypeClass::unknown;
    std::string key; // what names are compared by, see Script::key
};
struct TableEntry {
    std::string display;
    std::string full;
    std::string last;
    bool qualified = false;
    bool created = false;
    std::vector<Column> columns;
    std::uint64_t rows = 0;
};

class Script {
public:
    Script(std::string_view text, const Rules& rules, const ReadOptions& options, const Limits& limits)
        : c_{Lexer(text, rules), {}}, options_(options), limits_(limits), values_(c_, limits_, options.rejectExpressions),
          wanted_(Folded(options.table)) {}
    void run();
    ReadResult finish();

private:
    [[nodiscard]] Dialect dialect() const { return c_.lexer.rules().dialect; }
    [[nodiscard]] bool dialect(Dialect d) const { return dialect() == d; }
    // T-SQL needs no semicolon, and hand-written scripts of unknown dialect may rely on that.
    [[nodiscard]] bool loose() const { return dialect(Dialect::mssql) || dialect(Dialect::ansi); }
    void statement();
    void skipLine();
    void skipStatement(bool routine);
    void endOfStatement();
    [[nodiscard]] bool insertStart() const;
    [[nodiscard]] std::string identifier();
    [[nodiscard]] bool isName() const;
    [[nodiscard]] Name name();
    [[nodiscard]] std::string key(const Token&, const std::string& decoded) const;
    std::size_t table(const Name&);
    void createTable();
    void insert();
    void insertRows(std::size_t entry, const std::vector<Column>& columns, bool listed);
    void insertAll();
    void insertSet(std::size_t entry);
    void insertClauses();
    [[nodiscard]] std::vector<Column> columnList();
    bool copy();
    void copyRows(std::size_t entry, const std::vector<Column>& columns, bool listed, char separator, const std::string& nullText, bool header, bool csv);
    void setStatement();
    void dropStatement();

    bool selecting(std::size_t entry);
    void adoptColumns(std::size_t entry);
    std::size_t columnIndex(const std::string& name, const std::string& key);
    void beginRow();
    void place(std::size_t column, TableCell cell);
    TableCell cell(Value, TypeClass);
    TableCell copyCell(std::string text, TypeClass);
    void chargeText(std::size_t bytes);

    Cursor c_;
    const ReadOptions& options_;
    const Limits& limits_;
    ValueReader values_;
    std::string wanted_;

    std::vector<TableEntry> tables_;
    std::unordered_map<std::string, std::size_t> byFull_, byLast_;
    std::size_t selected_ = none;
    std::vector<Column> columns_; // of the selected table, grown as rows need it
    std::unordered_map<std::string, std::size_t> columnByName_;
    std::vector<std::vector<TableCell>> rows_;
    std::uint64_t textBytes_ = 0, schemaColumns_ = 0;

    bool terminated_ = false;   // some statement ended with a delimiter
    bool unterminated_ = false; // some statement ended without one
    bool harmless_ = false;     // the current statement carries no rows whatever follows it
    bool finalOpen_ = false;    // the last statement ran into the end of the script
    std::uint64_t statements_ = 0, inserts_ = 0, insertSelects_ = 0, copies_ = 0, skipped_ = 0, changes_ = 0, routineInserts_ = 0,
        clauses_ = 0, clientCommands_ = 0, copyHeaders_ = 0, missing_ = 0, unnamed_ = 0, dates_ = 0;
};

void Script::chargeText(std::size_t bytes) {
    if (bytes > limits_.maximumCellBytes) Fail("cell_size_limit", "A value is larger than this conversion admits.");
    textBytes_ += bytes;
    if (textBytes_ > limits_.maximumTextBytes) Fail("text_limit", "The table text is larger than this conversion admits.");
}

// ---- Names ----
bool Script::isName() const {
    return c_.token.kind == Kind::word || c_.token.kind == Kind::quoted;
}
std::string Script::identifier() {
    const auto token = c_.token;
    if (!isName()) c_.syntax("an identifier");
    if (token.end - token.begin > 4096) Fail("limit_exceeded", "An identifier is longer than 4096 bytes.");
    auto text = token.kind == Kind::word ? std::string(c_.lexer.slice(token)) : c_.lexer.decode(token);
    if (!ValidUtf8(text)) Fail("invalid_encoding", "Line " + std::to_string(c_.lexer.line(token.begin)) + ": an identifier is not UTF-8. Give the source encoding when it is another one.");
    c_.advance();
    return text;
}
// PostgreSQL folds unquoted names and compares exactly; the others are compared ignoring ASCII case.
std::string Script::key(const Token& token, const std::string& decoded) const {
    return dialect(Dialect::postgres) && token.kind == Kind::quoted ? decoded : Folded(decoded);
}
Name Script::name() {
    Name result;
    for (int part = 0;; ++part) {
        if (part == 4) c_.syntax("a table name of at most four parts");
        const auto token = c_.token;
        const auto text = identifier();
        const auto folded = key(token, text);
        if (part) {
            result.display += '.';
            result.full += '\x01';
            result.qualified = true;
        }
        result.display += text;
        result.full += folded;
        result.last = folded;
        if (!c_.acceptPunct('.')) return result;
        if (dialect(Dialect::mssql) && c_.punct('.')) c_.advance(); // db..table
    }
}
// `actor` and `public.actor` are the same table when only one of them names a schema.
std::size_t Script::table(const Name& n) {
    if (const auto it = byFull_.find(n.full); it != byFull_.end()) return it->second;
    if (const auto it = byLast_.find(n.last); it != byLast_.end() && (!n.qualified || !tables_[it->second].qualified)) return it->second;
    if (tables_.size() >= limits_.maximumTables) Fail("limit_exceeded", "The script names more tables than this conversion admits.");
    chargeText(n.display.size());
    TableEntry entry;
    entry.display = n.display;
    entry.full = n.full;
    entry.last = n.last;
    entry.qualified = n.qualified;
    tables_.push_back(std::move(entry));
    byFull_.emplace(n.full, tables_.size() - 1);
    byLast_.emplace(n.last, tables_.size() - 1);
    return tables_.size() - 1;
}

// ---- Selected table ----
// True when rows of `entry` are kept. Without a requested name, the first table with a row wins.
bool Script::selecting(std::size_t entry) {
    if (selected_ != none) return selected_ == entry;
    const auto& t = tables_[entry];
    if (wanted_.empty()) {
        if (t.last.rfind("sqlite_", 0) == 0) return false; // SQLite's own bookkeeping
    } else {
        // Compared like names in the script: PostgreSQL's quoted names exactly, all others folded.
        auto key = t.full;
        std::replace(key.begin(), key.end(), '\x01', '.');
        const auto matches = [&](std::string_view wanted) {
            return key == wanted || (key.size() > wanted.size() && key.ends_with(wanted) && key[key.size() - wanted.size() - 1] == '.');
        };
        if (!matches(wanted_) && !(dialect(Dialect::postgres) && matches(options_.table))) return false;
    }
    selected_ = entry;
    adoptColumns(entry);
    return true;
}
void Script::adoptColumns(std::size_t entry) {
    std::unordered_map<std::string_view, std::string_view> own;
    for (const auto& column : tables_[entry].columns) {
        // Rows without a column list go by position, so two names must not become one column.
        const auto [first, fresh] = own.emplace(column.key, column.name);
        if (!fresh && first->second != column.name)
            Fail("syntax_error", "The CREATE TABLE of the selected table has two columns whose names differ only in case. Give source_dialect postgres when that is meant.");
        const auto found = columnByName_.find(column.key);
        if (found == columnByName_.end()) {
            columnByName_.emplace(column.key, columns_.size());
            columns_.push_back(column);
        } else if (columns_[found->second].type == TypeClass::unknown) {
            columns_[found->second].type = column.type;
        }
    }
}
std::size_t Script::columnIndex(const std::string& text, const std::string& nameKey) {
    const auto [it, added] = columnByName_.emplace(nameKey, columns_.size());
    if (added) {
        if (columns_.size() >= limits_.maximumColumns) Fail("column_limit", "The table has more columns than this conversion admits.");
        chargeText(text.size());
        columns_.push_back({text, TypeClass::unknown, nameKey});
    }
    return it->second;
}
void Script::beginRow() {
    const std::uint64_t rows = rows_.size() + 1 + (options_.includeHeader ? 1 : 0);
    if (rows > limits_.maximumRows) Fail("row_limit", "The table has more rows than this conversion admits.");
    if (rows * std::max<std::size_t>(columns_.size(), 1) > limits_.maximumCells) Fail("cell_limit", "The table has more cells than this conversion admits.");
    rows_.emplace_back();
}
void Script::place(std::size_t column, TableCell value) {
    while (column >= columns_.size()) { // more values than known names
        std::string text;
        for (std::size_t n = columns_.size() + 1;; ++n) {
            text = "column_" + std::to_string(n);
            if (!columnByName_.contains(text)) break;
        }
        ++unnamed_;
        (void)columnIndex(text, text);
    }
    if ((rows_.size() + (options_.includeHeader ? 1u : 0u)) * std::uint64_t{columns_.size()} > limits_.maximumCells)
        Fail("cell_limit", "The table has more cells than this conversion admits.");
    chargeText(value.value.size());
    auto& row = rows_.back();
    if (row.size() <= column) row.resize(column + 1);
    row[column] = std::move(value);
}
TableCell Typed(CellKind kind, std::string text) {
    TableCell cell;
    cell.kind = kind;
    cell.value = std::move(text);
    return cell;
}
TableCell Script::cell(Value value, TypeClass type) {
    using T = Value::Type;
    switch (value.type) {
    case T::null: case T::defaulted: return {};
    case T::binary: return Typed(CellKind::text, "0x" + value.text);
    case T::bits: return Typed(CellKind::text, "0b" + value.text);
    case T::expression: return Typed(CellKind::text, std::move(value.text));
    case T::boolean: return type == TypeClass::text ? Typed(CellKind::text, std::move(value.text)) : Typed(CellKind::boolean, std::move(value.text));
    case T::moment: {
        if (ParseMoment(value.text) == Moment::timestamp) value.text[10] = 'T';
        return Typed(CellKind::date, std::move(value.text));
    }
    case T::number:
        if (type == TypeClass::text) return Typed(CellKind::text, std::move(value.text));
        if ((type == TypeClass::boolean || type == TypeClass::bit) && (value.text == "0" || value.text == "1"))
            return Typed(CellKind::boolean, value.text == "1" ? "true" : "false");
        return Typed(CellKind::number, std::move(value.text));
    case T::text: break;
    }
    auto& text = value.text;
    if (type == TypeClass::number) {
        std::string number;
        if (NormalNumber(text, number)) return Typed(CellKind::number, std::move(number));
    } else if (type == TypeClass::moment) {
        const bool strict = ParseMoment(text) != Moment::none;
        if (strict || NormalMoment(text)) {
            if (ParseMoment(text) == Moment::timestamp) text[10] = 'T';
            if (!strict) ++dates_;
            return Typed(CellKind::date, std::move(text));
        }
    } else if (type == TypeClass::boolean || type == TypeClass::bit) {
        if (Same(text, "t") || Same(text, "true") || text == "1") return Typed(CellKind::boolean, "true");
        if (Same(text, "f") || Same(text, "false") || text == "0") return Typed(CellKind::boolean, "false");
    }
    return Typed(CellKind::text, std::move(text));
}
// COPY data carries no literal syntax: without a CREATE TABLE only plain numbers are typed.
TableCell Script::copyCell(std::string text, TypeClass type) {
    if (type == TypeClass::unknown && JsonNumber(text)) return Typed(CellKind::number, std::move(text));
    return cell({Value::Type::text, std::move(text)}, type);
}

// ---- Statements ----
void Script::run() {
    c_.advance();
    while (c_.token.kind != Kind::end) {
        if (c_.token.kind == Kind::delimiter) { c_.advance(); continue; }
        statement();
    }
    if (finalOpen_ && terminated_ && !unterminated_)
        Fail("truncated", "The last statement has no terminator although earlier statements do.");
}
void Script::skipLine() {
    ++clientCommands_;
    c_.lexer.seek(c_.lexer.lineEnd(c_.token.begin));
    c_.advance();
}
void Script::statement() {
    const auto first = c_.token;
    harmless_ = c_.word("select") || c_.word("commit") || c_.word("end") || c_.word("show") || c_.word("analyze") || c_.word("vacuum");
    // Lines addressed to the client program: psql \commands, sqlite3 .commands, sqlcmd :commands.
    if (first.kind == Kind::punct && first.lineStart && (first.form == '\\' || first.form == '.' || first.form == '?')) return skipLine();
    if (first.kind == Kind::word) {
        if (c_.word("delimiter") && dialect(Dialect::mysql)) {
            const auto end = c_.lexer.lineEnd(first.end);
            auto text = c_.lexer.source().substr(first.end, end - first.end);
            while (!text.empty() && Blank(text.front())) text.remove_prefix(1);
            while (!text.empty() && Blank(text.back())) text.remove_suffix(1);
            if (text.empty() || text.size() > 16) Fail("syntax_error", "Line " + std::to_string(c_.lexer.line(first.begin)) + ": DELIMITER needs 1 to 16 characters.");
            c_.lexer.setDelimiter(std::string(text));
            return skipLine();
        }
        if (dialect(Dialect::ansi) && first.lineStart && (c_.word("prompt") || c_.word("rem") || c_.word("spool"))) return skipLine();
    }
    ++statements_;
    if (insertStart() || c_.word("replace")) return insert();
    if (c_.word("create") || c_.word("alter")) {
        const bool create = c_.word("create");
        if (!create) ++changes_;
        for (int i = 0; i < 24 && !c_.finished(); ++i) {
            c_.advance();
            if (create && c_.word("table")) return createTable();
            if (c_.word("trigger") || c_.word("procedure") || c_.word("proc") || c_.word("function") || c_.word("event") || c_.word("package")
                || c_.word("rule"))
                return skipStatement(true);
            if (c_.word("table") || c_.word("view") || c_.word("index") || c_.word("type") || c_.word("domain") || c_.word("sequence") || c_.word("as")) break;
        }
        return skipStatement(false);
    }
    if (c_.word("drop")) return dropStatement();
    if (c_.word("copy") && copy()) return;
    if (c_.word("set")) return setStatement();
    if (c_.word("use")) { // clients accept USE without a semicolon
        ++skipped_;
        do c_.advance(); while (!c_.finished() && !c_.token.lineStart);
        if (c_.token.kind == Kind::delimiter) c_.advance();
        return;
    }
    if (c_.word("begin")) {
        const auto next = c_.peek();
        const auto word = next.kind == Kind::word ? Folded(c_.lexer.slice(next)) : std::string();
        const bool transaction = next.kind == Kind::end || next.kind == Kind::delimiter || word == "tran" || word == "transaction" || word == "work"
            || word == "deferred" || word == "immediate" || word == "exclusive" || word == "isolation" || word == "read";
        if (!transaction && dialect(Dialect::mssql)) { // a T-SQL block at batch level: read what is inside
            ++skipped_;
            c_.advance();
            return;
        }
        return skipStatement(!transaction);
    }
    if (c_.word("update") || c_.word("delete") || c_.word("merge") || c_.word("truncate") || c_.word("load")) ++changes_;
    skipStatement(false);
}
// DROP TABLE of a table whose rows were already read: a database would no longer hold them.
void Script::dropStatement() {
    c_.advance();
    if (c_.accept("table")) {
        if (c_.accept("if")) (void)c_.accept("exists");
        while (isName()) {
            const auto dropped = name();
            auto it = byFull_.find(dropped.full);
            if (it == byFull_.end()) {
                it = byLast_.find(dropped.last);
                if (it != byLast_.end() && dropped.qualified && tables_[it->second].qualified) it = byLast_.end();
                if (it == byLast_.end()) it = byFull_.end();
            }
            if (it != byFull_.end() && tables_[it->second].rows) ++changes_;
            if (!c_.acceptPunct(',')) break;
        }
    }
    skipStatement(false);
}
void Script::setStatement() {
    // Two settings change how later string literals read.
    const auto next = c_.peek();
    if (dialect(Dialect::postgres) && next.kind == Kind::word && Same(c_.lexer.slice(next), "standard_conforming_strings")) {
        c_.advance();
        c_.advance();
        c_.advance(); // '=' or TO
        c_.lexer.backslash = c_.word("off") || c_.word("false") || (c_.token.kind == Kind::string && Same(c_.lexer.body(c_.token), "off"));
    } else if (dialect(Dialect::mysql)) {
        bool mode = false;
        ++skipped_;
        while (!c_.finished()) {
            if (c_.word("sql_mode") || c_.word("@@sql_mode") || c_.word("@@session")) mode = true;
            if (mode && c_.token.kind == Kind::string) c_.lexer.backslash = !Contains(c_.lexer.body(c_.token), "no_backslash_escapes");
            c_.advance();
        }
        return endOfStatement();
    }
    skipStatement(false);
}
// INSERT that begins a statement, as opposed to a privilege or trigger event of that name.
bool Script::insertStart() const {
    if (!c_.word("insert")) return false;
    const auto next = c_.peek();
    if (next.kind == Kind::quoted) return true;
    if (next.kind != Kind::word) return false;
    const auto word = c_.lexer.slice(next);
    return !Same(word, "on") && !Same(word, "or") ? true : Same(word, "or") && dialect() != Dialect::postgres;
}
void Script::endOfStatement() {
    if (c_.token.kind == Kind::end) finalOpen_ = !harmless_;
    else if (c_.token.kind == Kind::delimiter) {
        (c_.token.form == ';' ? terminated_ : unterminated_) = true;
        c_.advance();
    } else {
        unterminated_ = true;
    }
}
void Script::skipStatement(bool routine) {
    ++skipped_;
    const bool toBatch = routine && dialect(Dialect::mssql) && c_.lexer.rules().batches;
    std::uint64_t parentheses = 0, blocks = 0;
    for (bool first = true;; first = false) {
        const auto kind = c_.token.kind;
        if (kind == Kind::end) {
            if (blocks && !toBatch) Fail("truncated", "The script ends inside a routine body.");
            return endOfStatement();
        }
        if (kind == Kind::delimiter && (c_.token.form == 'G' || c_.lexer.customDelimiter() || (!blocks && !toBatch))) return endOfStatement();
        if (kind == Kind::punct) {
            if (c_.token.form == '(') ++parentheses;
            else if (c_.token.form == ')' && parentheses) --parentheses;
        } else if (kind == Kind::word) {
            if (routine) {
                if (c_.word("begin") || c_.word("case")) ++blocks;
                else if (c_.word("end")) {
                    const auto next = c_.peek();
                    const auto word = next.kind == Kind::word ? c_.lexer.slice(next) : std::string_view();
                    const bool other = Same(word, "if") || Same(word, "loop") || Same(word, "while") || Same(word, "repeat") || Same(word, "for");
                    if (blocks && !other) --blocks;
                    if (Same(word, "case")) c_.advance();
                } else if (c_.word("insert") && insertStart()) ++routineInserts_;
            } else if (!first && loose() && !parentheses) {
                // The next statement may start without a semicolon before it.
                const auto starts = [&] {
                    if (c_.word("insert")) {
                        const auto next = c_.peek();
                        const bool into = next.kind == Kind::word && Same(c_.lexer.slice(next), "into");
                        return (c_.token.lineStart && insertStart()) || (into && dialect(Dialect::mssql));
                    }
                    if (!c_.token.lineStart || !c_.word("create")) return false;
                    const auto next = c_.peek();
                    return next.kind == Kind::word && Same(c_.lexer.slice(next), "table");
                };
                if (starts()) return endOfStatement();
            }
        }
        c_.advance();
    }
}

// ---- CREATE TABLE ----
void Script::createTable() {
    c_.advance();
    if (c_.accept("if")) {
        if (!c_.accept("not") || !c_.accept("exists")) c_.syntax("IF NOT EXISTS");
    }
    const auto entry = table(name());
    if (!c_.punct('(') || tables_[entry].created) return skipStatement(false); // PARTITION OF, AS SELECT, LIKE, repeated
    const auto after = c_.peek();
    if (after.kind == Kind::word && (Same(c_.lexer.slice(after), "select") || Same(c_.lexer.slice(after), "with") || Same(c_.lexer.slice(after), "like")))
        return skipStatement(false);
    c_.advance();
    auto& created = tables_[entry];
    created.created = true;
    created.columns.clear();
    for (;;) {
        // One element: a column or a table constraint.
        const bool plain = c_.token.kind == Kind::word;
        bool column = isName();
        if (plain) {
            const auto next = c_.peek();
            const auto word = next.kind == Kind::word ? c_.lexer.slice(next) : std::string_view();
            const bool open = next.kind == Kind::punct && next.form == '(';
            const bool mysql = dialect(Dialect::mysql);
            if ((c_.word("constraint") && (next.kind == Kind::quoted || !word.empty())) || ((c_.word("primary") || c_.word("foreign")) && Same(word, "key"))
                || (c_.word("check") && open) || (c_.word("unique") && (open || mysql || Same(word, "key") || Same(word, "index") || Same(word, "clustered") || Same(word, "nonclustered")))
                || (mysql && (c_.word("key") || c_.word("index") || c_.word("fulltext") || c_.word("spatial")))
                || (c_.word("exclude") && (open || Same(word, "using"))) || (c_.word("like") && next.kind != Kind::punct) || (c_.word("period") && Same(word, "for"))
                || (c_.word("index") && dialect(Dialect::mssql)))
                column = false;
        }
        if (column) {
            Column c;
            const auto token = c_.token;
            c.name = identifier();
            c.key = key(token, c.name);
            chargeText(c.name.size());
            if (created.columns.size() >= limits_.maximumColumns) Fail("column_limit", "The table has more columns than this conversion admits.");
            if (++schemaColumns_ > limits_.maximumCells) Fail("limit_exceeded", "The script declares more columns than this conversion admits.");
            if (isName()) {
                std::string type = identifier();
                while (c_.acceptPunct('.')) type = identifier();
                c.type = Classify(type);
                // bit(8) holds a bit string, "char"[] and timestamp with time zone are not scalars of the class.
                if (c.type == TypeClass::bit && c_.punct('(')) {
                    c_.advance();
                    if (!(c_.token.kind == Kind::number && c_.lexer.slice(c_.token) == "1")) c.type = TypeClass::binary;
                    if (!c_.punct(')')) c_.advance();
                    (void)c_.acceptPunct(')');
                }
            }
            created.columns.push_back(std::move(c));
        }
        std::uint64_t depth = 0;
        for (;; c_.advance()) {
            if (c_.finished()) c_.syntax("the end of a CREATE TABLE column list");
            if (c_.punct('(')) ++depth;
            else if (c_.punct(')')) {
                if (!depth) break;
                --depth;
            } else if (!depth && c_.punct(',')) break;
        }
        const bool more = c_.punct(',');
        c_.advance();
        if (!more) break;
        if (c_.punct(')')) { // trailing comma, accepted by T-SQL
            c_.advance();
            break;
        }
    }
    if (selected_ == entry) adoptColumns(entry);
    if (c_.finished()) return endOfStatement();
    if (loose() && c_.token.lineStart && (insertStart() || c_.word("create"))) return endOfStatement();
    skipStatement(false);
    --skipped_;
}

// ---- INSERT ----
std::vector<Column> Script::columnList() {
    std::vector<Column> names;
    std::unordered_map<std::string, bool> seen;
    while (true) {
        if (names.size() >= limits_.maximumColumns) Fail("column_limit", "The table has more columns than this conversion admits.");
        auto token = c_.token;
        auto text = identifier();
        while (c_.acceptPunct('.')) { // table.column
            token = c_.token;
            text = identifier();
        }
        if (c_.token.kind == Kind::quoted && c_.token.form == '[' ) c_.advance(); // array subscript
        auto nameKey = key(token, text);
        if (!seen.emplace(nameKey, true).second) Fail("syntax_error", "Line " + std::to_string(c_.lexer.line(token.begin)) + ": a column list names a column twice.");
        names.push_back({std::move(text), TypeClass::unknown, std::move(nameKey)});
        if (c_.acceptPunct(',')) continue;
        if (!c_.acceptPunct(')')) c_.syntax("a comma or the end of a column list");
        return names;
    }
}
void Script::insert() {
    ++inserts_;
    c_.advance();
    for (;;) {
        if (c_.accept("low_priority") || c_.accept("delayed") || c_.accept("high_priority") || c_.accept("ignore") || c_.accept("overwrite")) continue;
        if (c_.word("or")) { // SQLite INSERT OR REPLACE
            c_.advance();
            c_.advance();
            continue;
        }
        break;
    }
    if (c_.word("all") || c_.word("first")) return insertAll();
    (void)c_.accept("into");
    if (!isName()) { // for example a REPLACE() call: not an INSERT
        --inserts_;
        return skipStatement(false);
    }
    const auto entry = table(name());
    if (c_.word("partition")) {
        c_.advance();
        if (c_.punct('(')) {
            while (!c_.finished() && !c_.punct(')')) c_.advance();
            c_.advance();
        }
    }
    if (c_.accept("as")) (void)identifier();
    if (c_.word("set") && !dialect(Dialect::postgres)) return insertSet(entry);
    std::vector<Column> columns;
    bool listed = false;
    if (c_.punct('(')) {
        const auto next = c_.peek();
        const auto word = next.kind == Kind::word ? c_.lexer.slice(next) : std::string_view();
        c_.advance();
        if (Same(word, "select") || Same(word, "with")) {
            ++insertSelects_;
            return skipStatement(false);
        }
        if (!c_.acceptPunct(')')) {
            columns = columnList();
            listed = true;
        }
    }
    if (c_.accept("overriding")) { // SYSTEM VALUE, USER VALUE
        c_.advance();
        c_.advance();
    }
    if (c_.word("output")) { // T-SQL OUTPUT inserted.id
        ++clauses_;
        while (!c_.finished() && !c_.word("values") && !c_.word("select")) c_.advance();
    }
    if (!c_.word("values") && !c_.word("value")) {
        // INSERT ... SELECT, EXEC, DEFAULT VALUES, TABLE: the rows are not in the script.
        ++insertSelects_;
        return skipStatement(false);
    }
    c_.advance();
    insertRows(entry, columns, listed);
    insertClauses();
}
void Script::insertClauses() {
    if (c_.finished()) return endOfStatement();
    // ON CONFLICT, ON DUPLICATE KEY UPDATE, RETURNING, AS new, WHERE: they do not add rows.
    if (c_.word("on") || c_.word("returning") || c_.word("as") || c_.word("option")) {
        ++clauses_;
        skipStatement(false);
        --skipped_;
        return;
    }
    if (loose() && (c_.token.kind == Kind::word || c_.punct('\\') || c_.punct('.'))) {
        unterminated_ = true;
        return;
    }
    c_.syntax("a comma or the end of the INSERT statement");
}
void Script::insertRows(std::size_t entry, const std::vector<Column>& names, bool listed) {
    std::vector<std::size_t> target;
    std::vector<TypeClass> types;
    bool ready = false, keep = false;
    const auto mismatch = [&](const Token& at) {
        Fail("column_count_mismatch", "Line " + std::to_string(c_.lexer.line(at.begin)) + ": a row has another number of values than the column list or the first row.");
    };
    std::size_t expected = none; // without a list, every row of one statement is as wide as the first
    do {
        (void)c_.accept("row"); // MySQL VALUES ROW(...)
        const auto open = c_.token;
        if (!c_.acceptPunct('(')) c_.syntax("a parenthesised row of values");
        if (!ready) {
            keep = selecting(entry);
            if (keep)
                for (const auto& column : names) target.push_back(columnIndex(column.name, column.key));
            ready = true;
        }
        ++tables_[entry].rows;
        if (keep) beginRow();
        std::size_t width = 0;
        if (c_.punct(')') && !listed) {
            // MySQL VALUES (): every column takes its default.
        } else {
            for (;; ++width) {
                if (width >= limits_.maximumColumns) Fail("column_limit", "A row has more values than this conversion admits.");
                if (listed && width >= names.size()) mismatch(open);
                if (keep) {
                    const auto column = listed ? target[width] : width;
                    auto value = values_.read();
                    const auto type = column < columns_.size() ? columns_[column].type : TypeClass::unknown;
                    place(column, cell(std::move(value), type));
                } else {
                    values_.skip();
                }
                if (c_.punct(')')) { ++width; break; }
                c_.advance();
            }
        }
        if (listed && width != names.size()) mismatch(open);
        if (expected == none) expected = width;
        if (width != expected) mismatch(open);
        if (keep && width < columns_.size()) missing_ += columns_.size() - width;
        c_.advance();
    } while (c_.acceptPunct(','));
}
// Oracle: INSERT ALL INTO t (c) VALUES (...) INTO t (c) VALUES (...) SELECT * FROM dual
void Script::insertAll() {
    c_.advance();
    if (!c_.word("into")) {
        ++insertSelects_; // WHEN ... THEN INTO
        return skipStatement(false);
    }
    while (c_.accept("into")) {
        const auto entry = table(name());
        std::vector<Column> columns;
        const bool listed = c_.acceptPunct('(');
        if (listed) columns = columnList();
        if (!c_.accept("values")) c_.syntax("VALUES");
        insertRows(entry, columns, listed);
    }
    skipStatement(false);
    --skipped_;
}
// MySQL: INSERT INTO t SET a = 1, b = 2
void Script::insertSet(std::size_t entry) {
    // The assignment list has no closing parenthesis, so it is cut into name/value slices first.
    const bool keep = selecting(entry);
    ++tables_[entry].rows;
    if (keep) beginRow();
    std::vector<bool> assigned;
    do {
        c_.advance(); // SET or ','
        auto token = c_.token;
        auto text = identifier();
        while (c_.acceptPunct('.')) {
            token = c_.token;
            text = identifier();
        }
        if (!c_.acceptPunct('=')) c_.syntax("an assignment");
        const auto start = c_.token.begin;
        std::uint64_t depth = 0;
        for (;; c_.advance()) {
            if (c_.finished() || (!depth && (c_.punct(',') || c_.word("on") || c_.word("as")))) break;
            if (c_.punct('(')) ++depth;
            else if (c_.punct(')') && depth) --depth;
        }
        if (!keep) continue;
        // Read the slice as the only value of a row.
        const std::string slice = std::string(c_.lexer.source().substr(start, c_.token.begin - start)) + "\n)";
        Cursor inner{Lexer(slice, c_.lexer.rules()), {}};
        inner.lexer.backslash = c_.lexer.backslash;
        inner.advance();
        ValueReader reader(inner, limits_, options_.rejectExpressions);
        auto value = reader.read();
        if (!inner.punct(')')) c_.syntax("a value");
        values_.counts.folded += reader.counts.folded;
        values_.counts.expressions += reader.counts.expressions;
        values_.counts.defaults += reader.counts.defaults;
        values_.counts.doubleQuoted += reader.counts.doubleQuoted;
        const auto column = columnIndex(text, key(token, text));
        if (assigned.size() <= column) assigned.resize(column + 1);
        if (assigned[column]) c_.syntax("each column once");
        assigned[column] = true;
        place(column, cell(std::move(value), columns_[column].type));
    } while (c_.punct(','));
    if (keep) missing_ += columns_.size() - static_cast<std::size_t>(std::count(assigned.begin(), assigned.end(), true));
    insertClauses();
}

// ---- COPY ... FROM stdin ----
bool Script::copy() {
    const auto start = c_;
    c_.advance();
    (void)c_.accept("binary");
    if (!isName()) { c_ = start; return false; }
    const auto parsed = name();
    std::vector<Column> columns;
    const bool listed = c_.acceptPunct('(');
    if (listed && !isName()) { c_ = start; return false; }
    if (listed) columns = columnList();
    if (!c_.accept("from") || !c_.accept("stdin")) { // COPY TO, FROM 'file', FROM PROGRAM
        c_ = start;
        if (!dialect(Dialect::mysql)) ++changes_;
        return false;
    }
    bool csv = false, binary = false, header = false;
    std::string separator = "\t", nullText = "\\N";
    while (!c_.finished()) {
        std::string* slot = nullptr;
        const auto format = c_.token.kind == Kind::string ? c_.lexer.body(c_.token) : std::string_view(); // FORMAT 'csv'
        if (c_.word("csv") || Same(format, "csv")) csv = true;
        else if (c_.word("binary") || Same(format, "binary")) binary = true;
        else if (c_.word("header")) {
            const auto next = c_.peek();
            const auto value = next.kind == Kind::string ? c_.lexer.body(next) : c_.lexer.slice(next);
            header = !Same(value, "false") && !Same(value, "off") && value != "0";
        }
        else if (c_.word("delimiter") || c_.word("delimiters")) slot = &separator;
        else if (c_.word("null")) slot = &nullText;
        c_.advance();
        if (slot) {
            (void)c_.accept("as");
            if (c_.token.kind != Kind::string) c_.syntax("a COPY option value");
            *slot = c_.lexer.decode(c_.token);
            c_.advance();
        }
    }
    if (c_.token.kind == Kind::end) c_.syntax("the data of a COPY statement");
    terminated_ = true;
    ++copies_;
    const auto entry = table(parsed);
    if (listed && tables_[entry].columns.empty()) { // an empty block still names the columns
        schemaColumns_ += columns.size();
        if (schemaColumns_ > limits_.maximumCells) Fail("limit_exceeded", "The script declares more columns than this conversion admits.");
        for (const auto& column : columns) {
            chargeText(column.name.size());
            tables_[entry].columns.push_back(column);
        }
    }
    const auto dataStart = c_.lexer.lineEnd(c_.token.end);
    c_.lexer.seek(std::min(dataStart + 1, c_.lexer.source().size()));
    if ((csv || binary || separator.size() != 1 || separator[0] == '\\' || separator[0] == '\n' || separator[0] == '\r') && selecting(entry))
        Fail("unsupported_variant", "The selected table is loaded by COPY in CSV or binary form; only the text form is read.");
    copyRows(entry, columns, listed, separator.empty() ? '\t' : separator[0], nullText, header, csv);
    c_.advance();
    return true;
}
void Script::copyRows(std::size_t entry, const std::vector<Column>& names, bool listed, char separator, const std::string& nullText, bool header, bool csv) {
    const auto source = c_.lexer.source();
    std::size_t at = c_.lexer.position();
    std::vector<std::size_t> target;
    bool ready = false, keep = false;
    std::size_t expected = none;
    for (;;) {
        if (at >= source.size()) Fail("truncated", "The script ends inside COPY data.");
        auto end = c_.lexer.lineEnd(at);
        // A backslash directly before a line break makes the break part of the value.
        for (auto from = at; !csv && end < source.size();) {
            std::size_t slashes = 0;
            while (end - slashes > from && source[end - slashes - 1] == '\\') ++slashes;
            if (slashes % 2 == 0) break;
            from = end + 1;
            end = c_.lexer.lineEnd(from);
        }
        auto line = source.substr(at, end - at);
        const auto lineAt = at;
        at = std::min(end + 1, source.size());
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line == "\\.") break;
        if (end == source.size()) Fail("truncated", "The script ends inside COPY data.");
        if (header) { // HEADER: the first line repeats the column names
            header = false;
            ++copyHeaders_;
            continue;
        }
        if (!ready) {
            keep = selecting(entry);
            if (keep)
                for (const auto& column : names) target.push_back(columnIndex(column.name, column.key));
            ready = true;
        }
        ++tables_[entry].rows;
        if (!keep) continue;
        beginRow();
        const auto where = [&] { return "Line " + std::to_string(c_.lexer.line(lineAt)) + ": "; };
        std::size_t width = 0, p = 0;
        for (bool more = true; more; ++width) {
            const auto from = p;
            std::string text;
            bool escaped = false;
            while (p < line.size() && line[p] != separator) {
                if (line[p] != '\\' || p + 1 >= line.size()) { text.push_back(line[p++]); continue; }
                escaped = true;
                const char e = line[p + 1];
                p += 2;
                if (e >= '0' && e <= '7') {
                    int value = e - '0';
                    for (int n = 0; n < 2 && p < line.size() && line[p] >= '0' && line[p] <= '7'; ++n) value = value * 8 + (line[p++] - '0');
                    text.push_back(static_cast<char>(value & 0xff));
                } else if (e == 'x' && p < line.size() && Hex(line[p]) >= 0) {
                    int value = Hex(line[p++]);
                    if (p < line.size() && Hex(line[p]) >= 0) value = value * 16 + Hex(line[p++]);
                    text.push_back(static_cast<char>(value));
                } else {
                    text.push_back(e == 'b' ? '\b' : e == 'f' ? '\f' : e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : e == 'v' ? '\v' : e);
                }
            }
            const bool null = line.substr(from, p - from) == nullText && (escaped || nullText != "\\N");
            more = p < line.size();
            ++p;
            // PostgreSQL writes no separator for a table without columns: an empty line, no fields.
            if (!width && !more && line.empty() && listed && names.empty()) break;
            if ((listed && width >= names.size()) || width >= limits_.maximumColumns)
                Fail("column_count_mismatch", where() + "a COPY row has another number of fields than the column list.");
            if (!ValidUtf8(text)) Fail("invalid_encoding", where() + "the text is not UTF-8. Give the source encoding when it is another one.");
            const auto column = listed ? target[width] : width;
            const auto type = column < columns_.size() ? columns_[column].type : TypeClass::unknown;
            place(column, null ? TableCell{} : copyCell(std::move(text), type));
        }
        if (listed && width != names.size()) Fail("column_count_mismatch", where() + "a COPY row has another number of fields than the column list.");
        if (expected == none) expected = width;
        if (width != expected) Fail("column_count_mismatch", where() + "a COPY row has another number of fields than the first row.");
        if (width < columns_.size()) missing_ += columns_.size() - width;
    }
    c_.lexer.seek(at);
}

// ---- Result ----
// pg_dump and mysqldump state a legacy client encoding in the script itself.
bool DeclaresLatin1(std::string_view text) {
    for (std::size_t at = 0, lines = 0; at < text.size() && lines < 200; ++lines) {
        const auto end = std::min(text.find('\n', at), text.size());
        const auto line = text.substr(at, std::min<std::size_t>(end - at, 200));
        at = end + 1;
        if ((Begins(line, "set client_encoding") || Begins(line, "set names") || Begins(line, "/*!40101 set names"))
            && (Contains(line, "latin1") || Contains(line, "win1252") || Contains(line, "iso_8859_1") || Contains(line, "iso-8859-1")))
            return true;
    }
    return false;
}
std::uint64_t Expressions(const Report& report) {
    for (const auto& [name, value] : report)
        if (name == "expressions_as_text") return std::stoull(value);
    return 0;
}
std::string Clip(const std::string& text) {
    if (text.size() <= 200) return text;
    std::size_t end = 200;
    while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
    return text.substr(0, end) + "...";
}
std::string_view TypeText(TypeClass type) {
    switch (type) {
    case TypeClass::unknown: return "unknown";
    case TypeClass::text: return "text";
    case TypeClass::number: return "number";
    case TypeClass::boolean: return "boolean";
    case TypeClass::bit: return "bit";
    case TypeClass::moment: return "date/time";
    case TypeClass::binary: return "binary";
    }
    return "unknown";
}
ReadResult Script::finish() {
    if (tables_.empty()) {
        if (inserts_ || insertSelects_) Fail("no_rows", "The script holds no INSERT with literal rows and no COPY data.");
        Fail("no_tables", "The text holds no CREATE TABLE, INSERT or COPY statement.");
    }
    if (selected_ == none) {
        // No rows: a requested table, or the only one the script creates, still has a header.
        std::size_t created = 0, last = none;
        for (std::size_t i = 0; i < tables_.size(); ++i)
            if (!tables_[i].columns.empty()) { ++created; last = i; }
        if (!wanted_.empty()) {
            for (std::size_t i = 0; i < tables_.size() && selected_ == none; ++i) (void)selecting(i);
            if (selected_ == none) Fail("table_not_found", "The script has no table of the requested name.");
        } else if (created == 1 && !insertSelects_) {
            selected_ = last;
            adoptColumns(last);
        }
        if (selected_ == none || columns_.empty() || !options_.includeHeader) Fail("no_rows", "The script holds no INSERT with literal rows and no COPY data for a table.");
    }
    if (columns_.empty()) Fail("no_rows", "The rows of the selected table hold no values.");
    ReadResult result;
    const std::uint64_t total = rows_.size() + (options_.includeHeader ? 1u : 0u);
    if (total * columns_.size() > limits_.maximumCells) Fail("cell_limit", "The table has more cells than this conversion admits.");
    auto& out = result.table;
    out.columns = columns_.size();
    out.rows.reserve(total);
    if (options_.includeHeader) {
        std::vector<TableCell> header;
        for (const auto& column : columns_) header.push_back(Typed(CellKind::text, column.name));
        out.rows.push_back(std::move(header));
    }
    for (auto& row : rows_) {
        row.resize(columns_.size());
        out.rows.push_back(std::move(row));
    }
    const auto number = [](std::uint64_t v) { return std::to_string(v); };
    auto& r = result.report;
    r = {{"source_dialect", std::string(DialectName(dialect()))}, {"dialect_detected", c_.lexer.rules().inferred ? "true" : "false"},
        {"selected_table", Clip(tables_[selected_].display)}, {"rows", number(rows_.size())}, {"columns", number(columns_.size())}, {"tables", number(tables_.size())}};
    for (std::size_t i = 0; i < tables_.size() && i < maximumListed; ++i)
        r.push_back({"table_rows", Clip(tables_[i].display) + ": " + number(tables_[i].rows)});
    for (std::size_t i = 0; i < columns_.size() && i < maximumListed; ++i)
        r.push_back({"source_column_type", Clip(columns_[i].name) + ": " + std::string(TypeText(columns_[i].type))});
    std::uint64_t other = 0;
    for (std::size_t i = 0; i < tables_.size(); ++i)
        if (i != selected_) other += tables_[i].rows;
    r.push_back({"rows_of_other_tables_not_read", number(other)});
    r.push_back({"statements", number(statements_)});
    r.push_back({"insert_statements", number(inserts_)});
    r.push_back({"copy_blocks", number(copies_)});
    r.push_back({"statements_skipped", number(skipped_)});
    const auto some = [&](const char* name, std::uint64_t count) { if (count) r.push_back({name, number(count)}); };
    some("data_changes_not_applied", changes_); // UPDATE, DELETE, ALTER, TRUNCATE, MERGE, LOAD, DROP after rows
    some("inserts_without_literal_rows", insertSelects_);
    some("inserts_inside_routines", routineInserts_);
    some("insert_clauses_ignored", clauses_);
    some("client_commands_skipped", clientCommands_);
    some("copy_header_lines_skipped", copyHeaders_);
    some("version_comments_read", c_.lexer.versionComments);
    some("literal_expressions_resolved", values_.counts.folded);
    some("expressions_as_text", values_.counts.expressions);
    some("default_values_as_empty", values_.counts.defaults);
    some("double_quoted_strings", values_.counts.doubleQuoted);
    some("missing_values_as_empty", missing_);
    some("unnamed_columns", unnamed_);
    some("dates_rewritten_as_iso", dates_);
    if (finalOpen_) r.push_back({"final_statement_unterminated", "true"});
    return result;
}
}
}

ReadResult Read(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    ReadResult failed;
    try {
        try {
            if (source.size() > limits.maximumSourceBytes) detail::Fail("source_limit", "The source file is larger than this conversion admits.");
            std::string encoding;
            auto text = detail::ToUtf8(source, options.encoding, encoding);
            if (options.encoding == Encoding::automatic && encoding == "utf-8" && detail::DeclaresLatin1(text) && !detail::ValidUtf8(text))
                text = detail::ToUtf8(source, Encoding::windows1252, encoding);
            auto rules = detail::DetectDialect(text);
            if (options.dialect != Dialect::automatic) {
                rules.dialect = options.dialect;
                rules.inferred = false;
            }
            const auto run = [&](const detail::Rules& with) {
                detail::Script script(text, with, options, limits);
                script.run();
                auto result = script.finish();
                result.report.insert(result.report.begin(), {"source_encoding", encoding});
                return result;
            };
            // Without any marker, \' tells MySQL-style escapes apart: try the standard reading first.
            // ('it\'s', 'b\'c') also reads as one standard expression, so expressions are a sign too.
            if (rules.inferred && rules.dialect == Dialect::ansi && text.find("\\'") != std::string::npos) {
                std::optional<detail::Fault> first;
                std::optional<ReadResult> standard;
                try {
                    standard = run(rules);
                    if (!detail::Expressions(standard->report)) return std::move(*standard);
                } catch (const detail::Fault& fault) {
                    if (fault.code != "syntax_error" && fault.code != "truncated" && fault.code != "column_count_mismatch" && fault.code != "unsupported_expression") throw;
                    first = fault;
                }
                auto escaped = rules;
                escaped.dialect = Dialect::mysql;
                try {
                    auto result = run(escaped);
                    if (first || detail::Expressions(result.report) < detail::Expressions(standard->report)) return result;
                } catch (const detail::Fault&) {
                    if (first) throw *first;
                }
                return std::move(*standard);
            }
            return run(rules);
        } catch (const detail::Fault& fault) {
            failed.failure = Failure{fault.code, fault.message};
        } catch (const std::bad_alloc&) {
            failed.failure = Failure{"allocation_failed", "The conversion ran out of memory."};
        }
    } catch (...) {
        failed.failure = Failure{};
    }
    return failed;
}

bool Sniff(std::span<const std::byte> source) noexcept {
    try {
        std::string text;
        std::size_t start = 0, step = 1;
        const auto at = [&](std::size_t i) { return i < source.size() ? std::to_integer<unsigned>(source[i]) : 0u; };
        if (at(0) == 0xef && at(1) == 0xbb && at(2) == 0xbf) start = 3;
        else if (at(0) == 0xff && at(1) == 0xfe) { start = 2; step = 2; }
        else if (at(0) == 0xfe && at(1) == 0xff) { start = 3; step = 2; }
        for (std::size_t i = start; i < source.size() && text.size() < 8192; i += step) {
            const auto c = at(i);
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r' && step == 1) return false;
            text.push_back(static_cast<char>(c));
        }
        std::string_view s = text;
        for (;;) {
            while (!s.empty() && detail::Blank(s.front())) s.remove_prefix(1);
            if (s.substr(0, 2) == "--") {
                const auto line = s.substr(0, s.find('\n'));
                if (detail::Contains(line, "mysql dump") || detail::Contains(line, "mariadb dump") || detail::Contains(line, "postgresql database dump")
                    || detail::Contains(line, "phpmyadmin sql dump"))
                    return true;
                s.remove_prefix(line.size());
            } else if (s.substr(0, 2) == "/*") {
                if (s.size() > 3 && s[2] == '!' && detail::Digit(s[3])) return true;
                const auto end = s.find("*/", 2);
                if (end == std::string_view::npos) return false;
                s.remove_prefix(end + 2);
                while (!s.empty() && s.front() == ';') s.remove_prefix(1);
            } else {
                break;
            }
        }
        std::string words;
        const auto statement = s.substr(0, std::min<std::size_t>(s.size(), 400));
        for (const char c : statement) {
            const char l = detail::Lower(c);
            if (detail::Blank(l)) { if (!words.empty() && words.back() != ' ') words.push_back(' '); }
            else words.push_back(l);
        }
        const auto starts = [&](std::initializer_list<std::string_view> heads) {
            return std::any_of(heads.begin(), heads.end(), [&](std::string_view h) { return words.rfind(h, 0) == 0; });
        };
        const bool ends = s.find(';') != std::string_view::npos || detail::Contains(s, "\ngo");
        if (starts({"insert into ", "insert ignore into ", "insert or ", "replace into ", "insert ["}))
            return words.find("values") != std::string::npos || words.find("select") != std::string::npos || words.find('(') != std::string::npos;
        if (starts({"create table ", "create temporary table ", "create temp table ", "create unlogged table "})) return words.find('(') != std::string::npos;
        return ends && starts({"pragma ", "begin transaction", "begin;", "start transaction", "drop table ", "drop database ", "drop schema ", "create database ",
            "create schema ", "create extension ", "create type ", "create sequence ", "create index ", "create unique index ", "create or replace ",
            "alter table ", "delete from ", "lock tables ", "set names ", "set foreign_key_checks", "set identity_insert", "set sql_mode", "set client_encoding",
            "set statement_timeout", "set standard_conforming_strings", "set ansi_nulls", "use [", "use `", "copy public."});
    } catch (...) {
        return false;
    }
}
}
