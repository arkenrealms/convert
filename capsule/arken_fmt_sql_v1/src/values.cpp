#include "values.hpp"
#include <algorithm>
#include <charconv>

namespace arken::fmt::sql::detail {
using Type = Value::Type;
void Cursor::syntax(const char* what) const {
    if (token.kind == Kind::end) Fail("truncated", std::string("The script ends before ") + what + ".");
    Fail("syntax_error", "Line " + std::to_string(lexer.line(token.begin)) + ": expected " + what + ".");
}

TypeClass Classify(std::string_view word) noexcept {
    const auto any = [&](std::initializer_list<std::string_view> names) {
        return std::any_of(names.begin(), names.end(), [&](std::string_view n) { return Same(word, n); });
    };
    if (any({"bool", "boolean"})) return TypeClass::boolean;
    if (any({"bit"})) return TypeClass::bit;
    if (any({"int", "integer", "tinyint", "smallint", "mediumint", "bigint", "int2", "int4", "int8", "serial", "bigserial", "smallserial",
             "serial4", "serial8", "numeric", "decimal", "dec", "fixed", "number", "real", "float", "float4", "float8", "double", "money",
             "smallmoney", "year", "unsigned", "signed", "binary_float", "binary_double", "oid"}))
        return TypeClass::number;
    if (any({"date", "datetime", "datetime2", "smalldatetime", "timestamp", "timestamptz", "timestamp_ntz", "time"})) return TypeClass::moment;
    if (any({"blob", "tinyblob", "mediumblob", "longblob", "bytea", "binary", "varbinary", "image", "raw", "rowversion"})) return TypeClass::binary;
    if (any({"char", "character", "varchar", "varchar2", "nvarchar", "nvarchar2", "nchar", "national", "bpchar", "text", "tinytext", "mediumtext",
             "longtext", "ntext", "clob", "nclob", "citext", "string", "enum", "set", "json", "jsonb", "xml", "uuid", "uniqueidentifier", "name",
             "inet", "cidr", "macaddr", "tsvector", "datetimeoffset", "timetz", "interval", "sysname"}))
        return TypeClass::text;
    return TypeClass::unknown;
}

void ValueReader::charge(std::size_t bytes) {
    if (bytes > limits_.maximumCellBytes) Fail("cell_size_limit", "A value is larger than this conversion admits.");
    work_ += bytes;
    if (work_ > limits_.maximumFoldBytes) Fail("limit_exceeded", "The literal expressions of the script expand beyond the admitted size.");
}

void ValueReader::skip() {
    std::uint64_t depth = 0;
    if (c_.punct(',') || c_.punct(')')) c_.syntax("a value");
    for (;; c_.advance()) {
        if (c_.finished()) c_.syntax("the end of a VALUES row");
        if (c_.token.kind != Kind::punct) continue;
        const char p = c_.token.form;
        if (p == '(' || p == '{' || p == '[') ++depth;
        else if (depth && (p == ')' || p == '}' || p == ']')) --depth;
        else if (!depth && (p == ')' || p == ',')) return;
    }
}

Value ValueReader::read() {
    const auto start = c_;
    Value value;
    wrapped_ = false;
    if (expression(value, 0) && (c_.punct(',') || c_.punct(')'))) {
        if (wrapped_) ++counts.folded;
        if (value.type == Type::defaulted) ++counts.defaults;
        return value;
    }
    c_ = start;
    skip();
    std::string_view source = c_.lexer.source().substr(start.token.begin, c_.token.begin - start.token.begin);
    while (!source.empty() && Blank(source.back())) source.remove_suffix(1);
    if (reject_) Fail("unsupported_expression", "Line " + std::to_string(start.lexer.line(start.token.begin)) + ": a value is an expression, not a literal.");
    if (!ValidUtf8(source)) Fail("invalid_encoding", "Line " + std::to_string(start.lexer.line(start.token.begin)) + ": the text is not UTF-8.");
    charge(source.size());
    ++counts.expressions;
    value.type = Type::expression;
    value.text = std::string(source);
    return value;
}

// 'a' [ 'b' ... ]: adjacent literals are one literal.
bool ValueReader::stringToken(Value& out) {
    const auto first = c_.token;
    if (first.kind == Kind::string && (first.form == 'x' || first.form == 'b')) {
        out.type = first.form == 'x' ? Type::binary : Type::bits;
        out.text = c_.lexer.decode(first);
        charge(out.text.size());
        c_.advance();
        return true;
    }
    out.type = Type::text;
    out.text.clear();
    do {
        const auto token = c_.token;
        if (token.form == 'x' || token.form == 'b') return false;
        charge(token.bodyEnd - token.bodyBegin);
        char escape = '\\';
        if (token.form == 'u') {
            const auto word = c_.peek();
            if (word.kind == Kind::word && Same(c_.lexer.slice(word), "uescape")) {
                c_.advance();
                c_.advance();
                const auto body = c_.token.kind == Kind::string ? c_.lexer.body(c_.token) : std::string_view();
                if (body.size() != 1 || Hex(body[0]) >= 0 || body[0] == '+' || body[0] == '\'' || Blank(body[0])) c_.syntax("a one-character UESCAPE literal");
                escape = body[0];
            }
        }
        out.text += c_.lexer.decode(token, escape);
        if (out.text.size() > limits_.maximumCellBytes) charge(out.text.size());
        c_.advance();
    } while (c_.token.kind == Kind::string);
    return true;
}

// The type after CAST(x AS, or after "::". Consumes modifiers such as (10,2), varying, [].
bool ValueReader::typeName(std::string& word, TypeClass& type) {
    if (c_.token.kind != Kind::word && c_.token.kind != Kind::quoted) return false;
    for (;;) {
        word = c_.token.kind == Kind::word ? std::string(c_.lexer.slice(c_.token)) : c_.lexer.decode(c_.token);
        c_.advance();
        if (!c_.acceptPunct('.')) break;
        if (c_.token.kind != Kind::word && c_.token.kind != Kind::quoted) return false;
    }
    type = Classify(word);
    for (int i = 0; i < 8; ++i) {
        if (c_.word("varying") || c_.word("precision") || c_.word("large") || c_.word("object") || c_.word("without") || c_.word("time")
            || c_.word("zone") || c_.word("unsigned") || c_.word("signed") || c_.word("integer") || c_.word("character")) {
            c_.advance();
        } else if (c_.word("with")) { // WITH TIME ZONE
            type = TypeClass::unknown;
            c_.advance();
        } else if (c_.acceptPunct('(')) {
            while (!c_.punct(')')) {
                if (c_.token.kind != Kind::number && c_.token.kind != Kind::word && !c_.punct(',')) return false;
                c_.advance();
            }
            c_.advance();
        } else if (c_.punct('[') || (c_.token.kind == Kind::quoted && c_.token.form == '[' && c_.lexer.body(c_.token).empty())) {
            const bool open = c_.punct('[');
            c_.advance();
            if (open && !c_.acceptPunct(']')) return false;
            type = TypeClass::unknown;
        } else {
            break;
        }
    }
    return true;
}

bool ValueReader::castTo(Value& value, TypeClass type, std::string_view word) {
    wrapped_ = true;
    if (value.type == Type::null) return true;
    if (value.type == Type::binary) {
        if (type == TypeClass::binary) return true;
        std::string bytes;
        const auto& hex = value.text;
        if (hex.size() % 2) return false;
        for (std::size_t i = 0; i < hex.size(); i += 2) bytes.push_back(static_cast<char>(Hex(hex[i]) * 16 + Hex(hex[i + 1])));
        if (type == TypeClass::text) {
            if (!ValidUtf8(bytes) || dialect(Dialect::mssql)) return false;
            value = {Type::text, std::move(bytes)};
            return true;
        }
        if (type == TypeClass::moment && (Same(word, "datetime") || Same(word, "smalldatetime")) && bytes.size() <= 8) {
            // SQL Server Management Studio: days since 1900-01-01, then 1/300 s ticks (or minutes).
            const bool small = Same(word, "smalldatetime");
            const std::size_t width = small ? 4 : 8;
            if (bytes.size() != width) return false;
            const auto field = [&](std::size_t from, std::size_t count) {
                std::uint32_t v = 0;
                for (std::size_t i = from; i < from + count; ++i) v = (v << 8) | static_cast<unsigned char>(bytes[i]);
                return v;
            };
            const std::int64_t days = small ? field(0, 2) : static_cast<std::int32_t>(field(0, 4));
            const std::uint64_t ticks = small ? std::uint64_t{field(2, 2)} * 18000 : field(4, 4);
            if (days < -53690 || days > 2958463 || ticks >= 86400ull * 300) return false;
            // Civil date from a day number (proleptic Gregorian, era arithmetic).
            const std::int64_t z = days + 693901; // days since 0000-03-01
            const std::int64_t era = z / 146097, doe = z - era * 146097;
            const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
            const std::int64_t day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9;
            const std::int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
            const std::uint64_t seconds = ticks / 300, milli = ((ticks % 300) * 1000 + 150) / 300;
            const auto pad = [](std::uint64_t v, std::size_t n) { auto s = std::to_string(v); return std::string(n > s.size() ? n - s.size() : 0, '0') + s; };
            std::string text = pad(static_cast<std::uint64_t>(year), 4) + "-" + pad(static_cast<std::uint64_t>(month), 2) + "-"
                + pad(static_cast<std::uint64_t>(day), 2) + "T" + pad(seconds / 3600, 2) + ":" + pad(seconds / 60 % 60, 2) + ":" + pad(seconds % 60, 2);
            if (milli) text += "." + pad(milli, 3);
            value = {Type::moment, std::move(text)};
            return true;
        }
        return false;
    }
    if (value.type == Type::text) {
        if (type == TypeClass::moment && NormalMoment(value.text)) value.type = Type::moment;
        else if (type == TypeClass::number) {
            std::string number;
            if (NormalNumber(value.text, number)) value = {Type::number, std::move(number)};
        } else if (type == TypeClass::boolean || type == TypeClass::bit) {
            if (Same(value.text, "true") || Same(value.text, "t")) value = {Type::boolean, "true"};
            else if (Same(value.text, "false") || Same(value.text, "f")) value = {Type::boolean, "false"};
        }
        return true;
    }
    if (value.type == Type::number) {
        if (type == TypeClass::text) value.type = Type::text;
        else if ((type == TypeClass::boolean || type == TypeClass::bit) && (value.text == "0" || value.text == "1"))
            value = {Type::boolean, value.text == "1" ? "true" : "false"};
        else if (type == TypeClass::moment || type == TypeClass::binary) return false;
        return true;
    }
    return value.type == Type::boolean || value.type == Type::moment || value.type == Type::bits;
}

bool ValueReader::expression(Value& out, std::uint32_t depth) {
    if (depth >= limits_.maximumExpressionDepth) return false;
    if (!term(out, depth)) return false;
    for (;;) {
        const bool plus = c_.punct('+') && (dialect(Dialect::mssql) || dialect(Dialect::ansi));
        const bool bars = c_.punct('|') && !dialect(Dialect::mysql);
        if (!plus && !bars) return true;
        c_.advance();
        Value right;
        if (!term(right, depth) || right.type != Type::text || out.type != Type::text) return false;
        if (out.text.size() + right.text.size() > limits_.maximumCellBytes) charge(out.text.size() + right.text.size());
        out.text += right.text;
        wrapped_ = true;
    }
}

bool ValueReader::term(Value& out, std::uint32_t depth) {
    const auto token = c_.token;
    if (token.kind == Kind::string) {
        if (!stringToken(out)) return false;
    } else if (token.kind == Kind::number) {
        out.type = Type::number;
        charge(token.end - token.begin);
        if (!NormalNumber(c_.lexer.slice(token), out.text)) return false;
        c_.advance();
    } else if (token.kind == Kind::quoted) {
        // A quoted identifier cannot be a value: MySQL, SQLite and T-SQL read it as a string.
        if (token.form != '"' || dialect(Dialect::postgres)) return false;
        charge(token.end - token.begin);
        out = {Type::text, c_.lexer.decode(token)};
        ++counts.doubleQuoted;
        c_.advance();
        if (c_.punct('.')) return false;
    } else if (token.kind == Kind::punct) {
        if (token.form == '(') {
            c_.advance();
            if (!expression(out, depth + 1) || !c_.acceptPunct(')')) return false;
        } else if (token.form == '-' || token.form == '+') {
            c_.advance();
            if (c_.token.kind != Kind::number) return false;
            std::string number;
            if (!NormalNumber(c_.lexer.slice(c_.token), number)) return false;
            charge(number.size());
            out = {Type::number, token.form == '-' ? "-" + number : number};
            c_.advance();
        } else if (token.form == '$' && dialect(Dialect::mssql)) { // money literal
            c_.advance();
            if (c_.token.kind != Kind::number || !NormalNumber(c_.lexer.slice(c_.token), out.text)) return false;
            out.type = Type::number;
            wrapped_ = true;
            c_.advance();
        } else if (token.form == '{') { // ODBC escape: {d '...'}, {t '...'}, {ts '...'}
            c_.advance();
            if (!c_.word("d") && !c_.word("t") && !c_.word("ts")) return false;
            c_.advance();
            if (c_.token.kind != Kind::string || !stringToken(out) || !c_.acceptPunct('}')) return false;
            if (!castTo(out, TypeClass::moment, "timestamp")) return false;
        } else if (token.form == '\\' && dialect(Dialect::mysql)) { // \N
            c_.advance();
            if (c_.token.begin != token.end || !(c_.lexer.slice(c_.token) == "N")) return false;
            out = {Type::null, {}};
            c_.advance();
        } else {
            return false;
        }
    } else if (token.kind == Kind::word) {
        const auto word = c_.lexer.slice(token);
        const auto next = c_.peek();
        if (next.kind == Kind::punct && next.form == '(') {
            if (!function(out, depth)) return false;
        } else if (Same(word, "null")) {
            out = {Type::null, {}};
            c_.advance();
        } else if (Same(word, "default")) {
            out = {Type::defaulted, {}};
            c_.advance();
            return true;
        } else if (Same(word, "true") || Same(word, "false")) {
            out = {Type::boolean, Same(word, "true") ? "true" : "false"};
            c_.advance();
        } else if (word.front() == '_' && next.kind == Kind::string && dialect(Dialect::mysql)) { // _utf8mb4'...', _binary '...'
            const bool binary = Same(word, "_binary");
            c_.advance();
            if (!stringToken(out)) return false;
            if (binary && out.type == Type::text) {
                const bool control = std::any_of(out.text.begin(), out.text.end(), [](char c) {
                    const auto u = static_cast<unsigned char>(c);
                    return (u < 0x20 && u != '\t' && u != '\n' && u != '\r') || u == 0x7f;
                });
                if (control || !ValidUtf8(out.text)) {
                    constexpr std::string_view digits = "0123456789ABCDEF";
                    std::string hex;
                    charge(out.text.size() * 2);
                    for (const char c : out.text) {
                        const auto u = static_cast<unsigned char>(c);
                        hex.push_back(digits[u >> 4]);
                        hex.push_back(digits[u & 15]);
                    }
                    out = {Type::binary, std::move(hex)};
                }
            }
        } else if (Same(word, "date") || Same(word, "time") || Same(word, "timestamp") || Same(word, "timestamptz") || Same(word, "datetime")) {
            c_.advance();
            bool zone = false;
            if (c_.accept("with")) zone = true;
            else if (c_.accept("without")) zone = true;
            if (zone && !(c_.accept("time") && c_.accept("zone"))) return false;
            if (c_.token.kind != Kind::string || !stringToken(out) || !castTo(out, TypeClass::moment, "timestamp")) return false;
        } else {
            return false;
        }
    } else {
        return false;
    }
    // Postfix casts and collations.
    for (int i = 0; i < 16; ++i) {
        if (c_.acceptPunct(':')) {
            std::string word;
            TypeClass type = TypeClass::unknown;
            if (!typeName(word, type) || !castTo(out, type, word)) return false;
        } else if (c_.accept("collate")) {
            if (c_.token.kind != Kind::word && c_.token.kind != Kind::quoted) return false;
            c_.advance();
            while (c_.acceptPunct('.')) c_.advance();
            wrapped_ = true;
        } else {
            break;
        }
    }
    if (out.type == Type::text && !ValidUtf8(out.text))
        Fail("invalid_encoding", "Line " + std::to_string(c_.lexer.line(token.begin)) + ": the text is not UTF-8. Give the source encoding (windows-1252, utf-16le, utf-16be) when it is another one.");
    return true;
}

bool ValueReader::function(Value& out, std::uint32_t depth) {
    const auto name = Folded(c_.lexer.slice(c_.token));
    const auto is = [&](std::initializer_list<std::string_view> names) { return std::find(names.begin(), names.end(), name) != names.end(); };
    c_.advance();
    c_.advance(); // '('
    const auto inner = depth + 1;
    if (name == "cast" || name == "try_cast") {
        std::string word;
        TypeClass type = TypeClass::unknown;
        return expression(out, inner) && c_.accept("as") && typeName(word, type) && castTo(out, type, word) && c_.acceptPunct(')');
    }
    if (name == "convert") { // T-SQL CONVERT(type, value [, style])
        std::string word;
        TypeClass type = TypeClass::unknown;
        if (c_.token.kind == Kind::string || !typeName(word, type) || !c_.acceptPunct(',') || !expression(out, inner) || !castTo(out, type, word)) return false;
        if (c_.acceptPunct(',')) {
            if (c_.token.kind != Kind::number) return false;
            c_.advance();
        }
        return c_.acceptPunct(')');
    }
    if (is({"char", "chr", "nchar", "unichar"})) {
        std::string text;
        do {
            Value code;
            std::uint32_t value = 0;
            if (!expression(code, inner) || code.type != Type::number) return false;
            const auto* last = code.text.data() + code.text.size();
            const auto parsed = std::from_chars(code.text.data(), last, value);
            // Above ASCII, T-SQL and MySQL CHAR depend on a code page.
            if (parsed.ec != std::errc{} || parsed.ptr != last) return false;
            if (value > 127 && name == "char" && !dialect(Dialect::sqlite)) return false;
            if (!AppendUtf8(text, value)) return false;
        } while (c_.acceptPunct(','));
        charge(text.size());
        out = {Type::text, std::move(text)};
        wrapped_ = true;
        return c_.acceptPunct(')');
    }
    if (name == "replace") {
        Value from, to;
        if (!expression(out, inner) || !c_.acceptPunct(',') || !expression(from, inner) || !c_.acceptPunct(',') || !expression(to, inner) || !c_.acceptPunct(')'))
            return false;
        if (out.type != Type::text || from.type != Type::text || to.type != Type::text || from.text.empty()) return false;
        std::string text;
        std::size_t at = 0;
        charge(out.text.size());
        for (;;) {
            const auto hit = out.text.find(from.text, at);
            text.append(out.text, at, hit == std::string::npos ? std::string::npos : hit - at);
            if (hit == std::string::npos) break;
            if (text.size() + to.text.size() > limits_.maximumCellBytes) charge(text.size() + to.text.size());
            text += to.text;
            at = hit + from.text.size();
        }
        charge(text.size());
        out.text = std::move(text);
        wrapped_ = true;
        return true;
    }
    if (name == "unistr") { // SQLite 3.50 .dump and Oracle: \XXXX, SQLite also \uXXXX, \UXXXXXXXX, \+XXXXXX
        if (!expression(out, inner) || out.type != Type::text || !c_.acceptPunct(')')) return false;
        std::string text;
        std::uint32_t high = 0;
        for (std::size_t i = 0; i < out.text.size();) {
            const char c = out.text[i];
            if (c != '\\') {
                if (high) return false;
                text.push_back(c);
                ++i;
                continue;
            }
            const char e = i + 1 < out.text.size() ? out.text[i + 1] : '\0';
            if (e == '\\') { text.push_back(c); i += 2; continue; }
            const std::size_t skip = e == 'u' || e == 'U' || e == '+' ? 2 : 1, count = e == 'U' ? 8 : e == '+' ? 6 : 4;
            if (i + skip + count > out.text.size()) return false;
            std::uint32_t value = 0;
            for (std::size_t k = 0; k < count; ++k) {
                const int digit = Hex(out.text[i + skip + k]);
                if (digit < 0) return false;
                value = value * 16 + static_cast<std::uint32_t>(digit);
            }
            i += skip + count;
            if (high) {
                if (value < 0xdc00 || value > 0xdfff) return false;
                value = 0x10000 + ((high - 0xd800) << 10) + (value - 0xdc00);
                high = 0;
            } else if (value >= 0xd800 && value <= 0xdbff) {
                high = value;
                continue;
            }
            if (!AppendUtf8(text, value)) return false;
        }
        if (high) return false;
        charge(text.size());
        out.text = std::move(text);
        wrapped_ = true;
        return true;
    }
    if (name == "concat") {
        out = {Type::text, {}};
        do {
            Value part;
            if (!expression(part, inner) || part.type != Type::text) return false;
            if (out.text.size() + part.text.size() > limits_.maximumCellBytes) charge(out.text.size() + part.text.size());
            out.text += part.text;
        } while (c_.acceptPunct(','));
        wrapped_ = true;
        return c_.acceptPunct(')');
    }
    if (is({"to_date", "to_timestamp", "str_to_date", "date", "datetime", "timestamp"})) {
        if (!expression(out, inner) || (out.type != Type::text && out.type != Type::moment) || !NormalMoment(out.text)) return false;
        if (c_.acceptPunct(',')) { // the format must be the ISO order, or the literal means something else
            if (!is({"to_date", "to_timestamp", "str_to_date"})) return false;
            Value format;
            if (!expression(format, inner) || format.type != Type::text || !(Begins(format.text, "yyyy-mm-dd") || format.text.rfind("%Y-%m-%d", 0) == 0)) return false;
        }
        if (name == "date") out.text.resize(std::min<std::size_t>(out.text.size(), 10)); // DATE(...) drops the time of day
        out.type = Type::moment;
        wrapped_ = true;
        return c_.acceptPunct(')');
    }
    return false;
}
}
