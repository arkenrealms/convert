#include "text.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <new>
#include <unordered_map>
#include <unordered_set>

namespace arken::fmt::sql {
namespace detail {
namespace {
enum class ColumnType : std::uint8_t { text, integer, bigint, real, boolean, date, timestamp, time };

struct Target {
    Dialect dialect;
    std::uint64_t limit;
    std::string out;
    void put(std::string_view text) {
        if (text.size() > limit - out.size()) Fail("output_limit", "The SQL script is larger than this conversion admits.");
        out += text;
    }
    void put(char c) { put(std::string_view(&c, 1)); }
};

std::size_t IdentifierBytes(Dialect dialect) noexcept {
    return dialect == Dialect::postgres ? 63 : dialect == Dialect::mysql ? 64 : 128;
}
std::uint64_t ColumnMaximum(Dialect dialect) noexcept {
    switch (dialect) {
    case Dialect::sqlite: return 2000;
    case Dialect::postgres: return 1600;
    case Dialect::mysql: return 4096;
    case Dialect::mssql: return 1024;
    default: return 16'384;
    }
}
std::string Quoted(std::string_view name, Dialect dialect) {
    const char open = dialect == Dialect::mysql ? '`' : dialect == Dialect::mssql ? '[' : '"';
    const char close = dialect == Dialect::mssql ? ']' : open;
    std::string out(1, open);
    for (const char c : name) {
        out.push_back(c);
        if (c == close) out.push_back(c);
    }
    out.push_back(close);
    return out;
}
bool Control(char c) noexcept { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }
void Shorten(std::string& text, std::size_t bytes) {
    if (text.size() <= bytes) return;
    std::size_t end = bytes;
    while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
    text.resize(end);
}
std::string TableName(std::string_view name, Dialect dialect) {
    const auto reject = [](const char* why) { Fail("invalid_options", std::string("table_name ") + why); };
    if (!ValidUtf8(name)) reject("must be UTF-8.");
    std::string out;
    std::size_t parts = 0;
    for (std::size_t at = 0;;) {
        const auto dot = name.find('.', at);
        const auto part = name.substr(at, dot == std::string_view::npos ? dot : dot - at);
        if (part.empty() || part.size() > IdentifierBytes(dialect)) reject("parts must hold 1 to 63 (postgres), 64 (mysql) or 128 bytes.");
        if (std::any_of(part.begin(), part.end(), Control) || Blank(part.front()) || Blank(part.back()))
            reject("must not hold control characters or begin or end with a space.");
        if (++parts > 3) reject("may name at most database, schema and table.");
        if (parts > 1) out += '.';
        out += Quoted(part, dialect);
        if (dot == std::string_view::npos) {
            if (dialect == Dialect::sqlite && Begins(part, "sqlite_")) reject("must not begin with sqlite_, which SQLite reserves.");
            return out;
        }
        at = dot + 1;
    }
}

// Names every dialect accepts in quotes: trimmed, no control characters, never empty, short
// enough, and unique without regard to ASCII case.
std::vector<std::string> ColumnNames(const Table& table, bool header, Dialect dialect, std::uint64_t& renamed) {
    const auto columns = static_cast<std::size_t>(table.columns);
    std::vector<std::string> names(columns);
    std::unordered_set<std::string> used, original;
    const auto bytes = IdentifierBytes(dialect);
    for (std::size_t i = 0; i < columns; ++i) {
        if (!header) {
            names[i] = "column_" + std::to_string(i + 1);
            continue;
        }
        const auto& source = table.rows[0][i].value;
        if (!ValidUtf8(source)) Fail("invalid_table", "A column name is not UTF-8.");
        std::string_view view = source;
        while (!view.empty() && Blank(view.front())) view.remove_prefix(1);
        while (!view.empty() && Blank(view.back())) view.remove_suffix(1);
        std::string text(view.substr(0, 1024));
        for (auto& c : text)
            if (Control(c)) c = '_';
        if (view.size() > 1024) Shorten(text, 1020);
        if (dialect == Dialect::mysql) { // identifiers are limited to the basic plane
            std::string plane;
            for (std::size_t k = 0; k < text.size(); ++k) {
                if ((static_cast<unsigned char>(text[k]) & 0xf8) == 0xf0) { plane += '_'; k += 3; }
                else plane += text[k];
            }
            text = std::move(plane);
        }
        Shorten(text, bytes);
        while (!text.empty() && Blank(text.back())) text.pop_back();
        names[i] = text.empty() ? "column_" + std::to_string(i + 1) : std::move(text);
        original.insert(Folded(names[i]));
    }
    std::unordered_map<std::string, std::uint64_t> next; // suffix to try per base name
    for (std::size_t i = 0; i < columns; ++i) {
        auto folded = Folded(names[i]);
        if (!used.insert(folded).second) {
            auto& n = next.try_emplace(folded, 2).first->second;
            for (;; ++n) {
                const auto suffix = "_" + std::to_string(n);
                auto candidate = names[i];
                Shorten(candidate, bytes - suffix.size());
                candidate += suffix;
                auto key = Folded(candidate);
                if (original.contains(key) || !used.insert(std::move(key)).second) continue;
                names[i] = std::move(candidate);
                ++n;
                break;
            }
        }
        if (header && names[i] != table.rows[0][i].value) ++renamed;
    }
    return names;
}

// ---- Column types ----
struct ColumnFacts {
    std::uint64_t kinds[6]{}; // by CellKind
    bool wide = false;        // integer beyond 32 bits
    bool decimal = false;
    bool inexact = false;     // a number that neither int64 nor binary64 holds exactly
    bool invalidNumber = false, invalidDate = false, invalidBoolean = false;
    std::size_t moments[4]{};
    std::size_t fraction = 0;
    std::size_t longest = 0;
};
void Number(std::string_view text, ColumnFacts& facts) {
    std::string normal;
    if (!NormalNumber(text, normal)) { facts.invalidNumber = true; return; }
    const auto* first = normal.data();
    const auto* last = first + normal.size();
    if (normal.find_first_of(".eE") == std::string::npos) {
        std::int64_t value = 0;
        const auto parsed = std::from_chars(first, last, value);
        if (parsed.ec != std::errc{}) facts.inexact = true;
        else if (value > 2147483647 || value < -2147483648LL) facts.wide = true;
        return;
    }
    facts.decimal = true;
    double value = 0;
    const auto parsed = arken::number_text::FromChars(first, last, value);
    if (parsed.ec != std::errc{}) { facts.inexact = true; return; }
    // Binary64 keeps 15 significant decimal digits, and 17 when they are its own shortest form.
    std::size_t digits = 0, zeros = 0;
    for (const char c : normal) {
        if (Lower(c) == 'e') break;
        if (!Digit(c)) continue;
        if (c == '0') { if (digits) ++zeros; }
        else { digits += zeros + 1; zeros = 0; }
    }
    if (digits <= 15) return;
    char buffer[40];
    const auto shortest = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value);
    std::string a(buffer, shortest.ptr), b = normal;
    if (a != b) facts.inexact = true;
}
void Inspect(const TableCell& cell, ColumnFacts& facts) {
    ++facts.kinds[static_cast<std::size_t>(cell.kind)];
    facts.longest = std::max(facts.longest, cell.value.size());
    if (cell.kind == CellKind::number) Number(cell.value, facts);
    else if (cell.kind == CellKind::boolean) facts.invalidBoolean |= !Same(cell.value, "true") && !Same(cell.value, "false");
    else if (cell.kind == CellKind::date) {
        std::size_t fraction = 0;
        const auto moment = ParseMoment(cell.value, &fraction);
        ++facts.moments[static_cast<std::size_t>(moment)];
        facts.invalidDate |= moment == Moment::none;
        facts.fraction = std::max(facts.fraction, fraction);
    }
}
ColumnType Choose(const ColumnFacts& f, Dialect dialect) {
    const auto count = [&](CellKind kind) { return f.kinds[static_cast<std::size_t>(kind)]; };
    const auto numbers = count(CellKind::number), booleans = count(CellKind::boolean), dates = count(CellKind::date);
    if (count(CellKind::text) || count(CellKind::error) || (numbers != 0) + (booleans != 0) + (dates != 0) != 1) return ColumnType::text;
    if (numbers) {
        if (f.invalidNumber || f.inexact) return ColumnType::text;
        // A 64-bit integer next to a decimal would lose digits in a floating-point column.
        if (f.decimal) return f.wide ? ColumnType::text : ColumnType::real;
        return f.wide ? ColumnType::bigint : ColumnType::integer;
    }
    if (booleans) return f.invalidBoolean ? ColumnType::text : ColumnType::boolean;
    const std::size_t precision = dialect == Dialect::mssql ? 7 : dialect == Dialect::sqlite || dialect == Dialect::ansi ? 9 : 6;
    if (f.invalidDate || f.fraction > precision) return ColumnType::text;
    const auto times = f.moments[static_cast<std::size_t>(Moment::time)], stamps = f.moments[static_cast<std::size_t>(Moment::timestamp)];
    if (times) return times == dates ? ColumnType::time : ColumnType::text;
    return stamps ? ColumnType::timestamp : ColumnType::date;
}
std::string TypeName(ColumnType type, const ColumnFacts& facts, Dialect d) {
    const bool my = d == Dialect::mysql, ms = d == Dialect::mssql, lite = d == Dialect::sqlite;
    const std::string fraction = facts.fraction ? "(" + std::to_string(d == Dialect::ansi ? facts.fraction : 6) + ")" : "";
    switch (type) {
    case ColumnType::text: return ms ? "NVARCHAR(MAX)" : my && facts.longest > 65535 ? "LONGTEXT" : "TEXT";
    case ColumnType::integer: return ms ? "INT" : "INTEGER";
    case ColumnType::bigint: return lite ? "INTEGER" : "BIGINT";
    case ColumnType::real: return lite ? "REAL" : my ? "DOUBLE" : ms ? "FLOAT(53)" : "DOUBLE PRECISION";
    case ColumnType::boolean: return ms ? "BIT" : "BOOLEAN";
    case ColumnType::date: return "DATE";
    case ColumnType::timestamp: return ms ? "DATETIME2" : my ? "DATETIME" + fraction : d == Dialect::ansi ? "TIMESTAMP" + fraction : "TIMESTAMP";
    case ColumnType::time: return my || d == Dialect::ansi ? "TIME" + fraction : "TIME";
    }
    return "TEXT";
}

// ---- Literals ----
void Doubled(std::string& out, std::string_view text) {
    for (const char c : text) {
        out.push_back(c);
        if (c == '\'') out.push_back(c);
    }
}
void AppendHex(std::string& out, std::string_view text) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        out.push_back(digits[u >> 4]);
        out.push_back(digits[u & 15]);
    }
}
std::string Literal(std::string_view text, Dialect dialect) {
    std::string out;
    out.reserve(text.size() + 2);
    const bool controls = std::any_of(text.begin(), text.end(), Control);
    const auto zero = text.find('\0') != std::string_view::npos;
    switch (dialect) {
    case Dialect::mysql:
        out = "'";
        for (const char c : text) {
            switch (c) {
            case '\'': out += "''"; break;
            case '\\': out += "\\\\"; break;
            case '\0': out += "\\0"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\x1a': out += "\\Z"; break;
            default: out.push_back(c);
            }
        }
        break;
    case Dialect::postgres:
        if (zero) Fail("unsupported_character", "A cell holds a NUL character, which PostgreSQL text cannot store.");
        // E'' reads the same whatever standard_conforming_strings says.
        if (!controls && text.find('\\') == std::string_view::npos) {
            out = "'";
            Doubled(out, text);
            break;
        }
        out = "E'";
        for (const char c : text) {
            if (c == '\'') out += "''";
            else if (c == '\\') out += "\\\\";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else if (Control(c)) { out += "\\x"; AppendHex(out, std::string_view(&c, 1)); }
            else out.push_back(c);
        }
        break;
    case Dialect::sqlite:
        if (zero) { // a literal ends at NUL
            out = "CAST(X'";
            AppendHex(out, text);
            return out + "' AS TEXT)";
        }
        out = "'";
        Doubled(out, text);
        break;
    case Dialect::mssql: {
        // Split where T-SQL or sqlcmd would read something else: NUL, backslash + line break, $(.
        out = "N'";
        bool split = false;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i], next = i + 1 < text.size() ? text[i + 1] : ' ';
            if (c == '\0') { out += "' + NCHAR(0) + N'"; split = true; continue; }
            out.push_back(c);
            if (c == '\'') out.push_back(c);
            if ((c == '\\' && (next == '\n' || next == '\r')) || (c == '$' && next == '(')) { out += "' + N'"; split = true; }
        }
        // A concatenation of short literals is cut at 4000 characters unless its first operand is MAX.
        if (split && text.size() > 4000) out.insert(0, "CAST(N'' AS NVARCHAR(MAX)) + ");
        break;
    }
    default: {
        const bool escape = std::any_of(text.begin(), text.end(), [](char c) { return Control(c) && c != '\t' && c != '\n' && c != '\r'; });
        if (!escape) {
            out = "'";
            Doubled(out, text);
            break;
        }
        out = "U&'";
        for (const char c : text) {
            if (c == '\'') out += "''";
            else if (c == '\\') out += "\\\\";
            else if (Control(c)) { out += "\\00"; AppendHex(out, std::string_view(&c, 1)); }
            else out.push_back(c);
        }
        break;
    }
    }
    out.push_back('\'');
    return out;
}
std::string CellLiteral(const TableCell& cell, ColumnType type, Dialect dialect) {
    if (cell.kind == CellKind::empty) return "NULL";
    switch (type) {
    case ColumnType::text: break;
    case ColumnType::integer: case ColumnType::bigint: case ColumnType::real: {
        std::string number;
        (void)NormalNumber(cell.value, number);
        return number;
    }
    case ColumnType::boolean: {
        const bool on = Same(cell.value, "true");
        if (dialect == Dialect::sqlite || dialect == Dialect::mssql) return on ? "1" : "0";
        return on ? "TRUE" : "FALSE";
    }
    case ColumnType::date: case ColumnType::timestamp: case ColumnType::time: {
        std::string text = cell.value;
        const bool stamp = text.size() > 10 && text[4] == '-';
        if (stamp) text[10] = dialect == Dialect::mssql ? 'T' : ' ';
        if (dialect != Dialect::ansi) return "'" + text + "'";
        if (type == ColumnType::timestamp && !stamp) text += " 00:00:00";
        return std::string(type == ColumnType::date ? "DATE '" : type == ColumnType::time ? "TIME '" : "TIMESTAMP '") + text + "'";
    }
    }
    if (!ValidUtf8(cell.value)) Fail("invalid_table", "A cell is not UTF-8.");
    return Literal(cell.value, dialect);
}
std::string Clip(std::string text) {
    if (text.size() > 200) { Shorten(text, 200); text += "..."; }
    return text;
}

WriteResult Script(const Table& table, const WriteOptions& options, const Limits& limits) {
    const auto dialect = options.dialect == Dialect::automatic ? Dialect::ansi : options.dialect;
    if (!options.batchSize) Fail("invalid_options", "batch_size must be at least 1.");
    if (!table.columns || table.rows.empty()) Fail("empty_table", "The table has no columns, so there is nothing to write.");
    if (table.columns > limits.maximumColumns || table.columns > ColumnMaximum(dialect))
        Fail("column_limit", "The table has more columns than the SQL dialect admits (sqlite 2000, postgres 1600, mysql 4096, mssql 1024).");
    if (table.rows.size() > limits.maximumRows) Fail("row_limit", "The table has more rows than this conversion admits.");
    if (table.rows.size() > limits.maximumCells / table.columns) Fail("cell_limit", "The table has more cells than this conversion admits.");
    for (const auto& row : table.rows)
        if (row.size() != table.columns) Fail("invalid_table", "The table is not rectangular.");
    const auto columns = static_cast<std::size_t>(table.columns);
    const std::size_t firstRow = options.headerRow ? 1 : 0, rows = table.rows.size() - firstRow;
    const auto name = TableName(options.table, dialect);
    std::uint64_t renamed = 0;
    const auto names = ColumnNames(table, options.headerRow, dialect, renamed);

    std::vector<ColumnFacts> facts(columns);
    std::uint64_t formatted = 0, nulls = 0, errors = 0;
    bool wideText = false;
    for (std::size_t r = 0; r < table.rows.size(); ++r)
        for (std::size_t c = 0; c < columns; ++c) {
            const auto& cell = table.rows[r][c];
            if (!cell.formatted.empty()) ++formatted;
            if (r < firstRow) continue;
            Inspect(cell, facts[c]);
            nulls += cell.kind == CellKind::empty;
            errors += cell.kind == CellKind::error;
        }
    std::vector<ColumnType> types(columns);
    std::uint64_t mixed = 0, inexact = 0;
    WriteResult result;
    auto& report = result.report;
    const auto number = [](std::uint64_t v) { return std::to_string(v); };
    const auto batch = dialect == Dialect::mssql ? std::min<std::uint32_t>(options.batchSize, 1000) : options.batchSize;
    report = {{"dialect", std::string(DialectName(dialect))}, {"table_name", Clip(options.table)}, {"data_rows", number(rows)}, {"batch_rows", number(batch)}};
    for (std::size_t c = 0; c < columns; ++c) {
        types[c] = Choose(facts[c], dialect);
        const auto& k = facts[c].kinds;
        mixed += (k[1] != 0) + (k[2] != 0) + (k[3] != 0) + (k[4] != 0) + (k[5] != 0) > 1;
        inexact += types[c] == ColumnType::text && k[2] && !k[1] && !k[3] && !k[4] && !k[5];
        if (c < 256) report.push_back({"column_type", Clip(names[c]) + ": " + TypeName(types[c], facts[c], dialect)});
    }
    report.push_back({"null_cells", number(nulls)});
    const auto some = [&](const char* key, std::uint64_t count) { if (count) report.push_back({key, number(count)}); };
    some("columns_renamed", renamed);
    some("mixed_columns_as_text", mixed);
    some("inexact_number_columns_as_text", inexact);
    some("error_cells_as_text", errors);
    some("display_texts_not_written", formatted);

    Target target{dialect, limits.maximumOutputBytes, {}};
    const auto ascii = [](std::string_view s) { return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }); };
    if (dialect == Dialect::mysql) {
        wideText = !ascii(options.table) || std::any_of(names.begin(), names.end(), [&](const auto& n) { return !ascii(n); });
        for (std::size_t r = firstRow; r < table.rows.size() && !wideText; ++r)
            for (const auto& cell : table.rows[r]) wideText = wideText || !ascii(cell.value);
        if (wideText) target.put("SET NAMES utf8mb4;\n");
    }
    if (options.createTable) {
        target.put("CREATE TABLE ");
        target.put(name);
        target.put(" (\n");
        for (std::size_t c = 0; c < columns; ++c) {
            target.put("  ");
            target.put(Quoted(names[c], dialect));
            target.put(' ');
            target.put(TypeName(types[c], facts[c], dialect));
            // Without NULL, T-SQL settings may make the column NOT NULL.
            if (dialect == Dialect::mssql) target.put(" NULL");
            target.put(c + 1 < columns ? ",\n" : "\n");
        }
        target.put(dialect == Dialect::mysql ? ") DEFAULT CHARSET=utf8mb4;\n" : ");\n");
    }
    std::string head = "INSERT INTO " + name + " (";
    for (std::size_t c = 0; c < columns; ++c) (head += c ? ", " : "") += Quoted(names[c], dialect);
    head += ") VALUES\n";
    for (std::size_t r = 0; r < rows; ++r) {
        if (r % batch == 0) target.put(head);
        target.put("  (");
        for (std::size_t c = 0; c < columns; ++c) {
            if (c) target.put(", ");
            target.put(CellLiteral(table.rows[r + firstRow][c], types[c], dialect));
        }
        target.put(r + 1 == rows || (r + 1) % batch == 0 ? ");\n" : "),\n");
    }
    if (target.out.empty()) target.put("-- The table has no data rows.\n");
    result.text = std::move(target.out);
    return result;
}
}
}

WriteResult Write(const Table& table, const WriteOptions& options, const Limits& limits) noexcept {
    WriteResult failed;
    try {
        try {
            return detail::Script(table, options, limits);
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
}
