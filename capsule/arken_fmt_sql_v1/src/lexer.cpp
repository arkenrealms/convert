#include "lexer.hpp"
#include <algorithm>

namespace arken::fmt::sql::detail {
namespace {
constexpr bool WordStart(char c) noexcept {
    const char l = Lower(c);
    return (l >= 'a' && l <= 'z') || c == '_' || c == '@' || c == '#' || static_cast<unsigned char>(c) >= 0x80;
}
constexpr bool WordPart(char c) noexcept { return WordStart(c) || Digit(c) || c == '$'; }
std::string_view Trimmed(std::string_view s) {
    while (!s.empty() && Blank(s.front())) s.remove_prefix(1);
    while (!s.empty() && Blank(s.back())) s.remove_suffix(1);
    return s;
}
// `word` with no letter, digit or '_' directly before or after it.
bool HasWord(std::string_view line, std::string_view word) {
    for (std::size_t i = 0; i + word.size() <= line.size(); ++i)
        if (Begins(line.substr(i), word) && (!i || !WordPart(line[i - 1])) && (i + word.size() == line.size() || !WordPart(line[i + word.size()]))) return true;
    return false;
}
[[noreturn]] void Unterminated(const char* what) {
    Fail("truncated", std::string("The script ends inside ") + what + ".");
}
}

Rules DetectDialect(std::string_view source) {
    Rules rules;
    rules.inferred = true;
    Dialect strong = Dialect::automatic, weak = Dialect::automatic;
    const auto note = [](Dialect& slot, Dialect value) { if (slot == Dialect::automatic) slot = value; };
    // Coarse scan that knows strings and comments, so that text inside them is no marker.
    enum class In : std::uint8_t { code, string, name, comment } in = In::code;
    char closing = 0; // of a quoted name, or of a MySQL "string"
    const auto advance = [&](std::string_view line) {
        const bool escapes = strong == Dialect::mysql || (strong == Dialect::automatic && weak == Dialect::mysql);
        for (std::size_t p = 0; p < line.size(); ++p) {
            const char c = line[p], next = p + 1 < line.size() ? line[p + 1] : '\0';
            if (in == In::string) {
                if (c == '\\' && escapes) ++p;
                else if (c == '\'') in = In::code;
            } else if (in == In::name) {
                if (c == '\\' && escapes && closing == '"') ++p;
                else if (c == closing) in = In::code;
            } else if (in == In::comment) {
                if (c == '*' && next == '/') { in = In::code; ++p; }
            } else if (c == '\'') in = In::string;
            else if (c == '"' || c == '`') { in = In::name; closing = c; }
            else if (c == '-' && next == '-') return;
            else if (c == '/' && next == '*') { in = In::comment; ++p; }
        }
    };
    std::size_t at = 0;
    while (at < source.size()) {
        if (strong != Dialect::automatic && strong != Dialect::mssql) break; // batches matter to T-SQL only
        auto end = source.find('\n', at);
        if (end == std::string_view::npos) end = source.size();
        const auto full = source.substr(at, end - at);
        const bool code = in == In::code;
        // Markers sit at the start of a line; the length bound keeps data lines cheap.
        const auto line = Trimmed(source.substr(at, std::min<std::size_t>(end - at, 200)));
        const bool hash = code && !line.empty() && line.front() == '#'; // MySQL comment; an apostrophe in it opens nothing
        const bool whole = end - at <= 200;
        at = end + 1;
        struct Tail { // whatever the line holds, the scan state moves past it
            const decltype(advance)& run;
            std::string_view text;
            ~Tail() { run(text); }
        } tail{advance, hash ? std::string_view() : full};
        if (line.empty() || !code) continue;
        if (Begins(line, "# phpmyadmin") || Begins(line, "# mysql dump")) note(strong, Dialect::mysql);
        if (hash) continue;
        if (whole && Same(line, "go")) {
            rules.batches = true;
            note(strong, Dialect::mssql);
        }
        if (strong != Dialect::automatic) continue;
        const char c = Lower(line.front());
        if (line.substr(0, 2) == "(`") note(weak, Dialect::mysql);
        if (line.substr(0, 2) == "([") note(weak, Dialect::mssql);
        if (Digit(c) || c == '(' || c == '\'') continue;
        const bool plain = line.find('\'') == std::string_view::npos && line.substr(0, 2) != "--" && line.substr(0, 2) != "/*" && c != '*';
        if (Begins(line, "-- mysql dump") || Begins(line, "-- mariadb dump") || Begins(line, "-- phpmyadmin") || Begins(line, "delimiter ")
            || Begins(line, "lock tables `") || (Begins(line, "/*!") && line.size() > 3 && Digit(line[3])) || Begins(line, "/*m!")
            || (plain && (HasWord(line, "auto_increment") || Contains(line, "engine=innodb") || Contains(line, "engine=myisam") || Contains(line, "type=myisam"))))
            note(strong, Dialect::mysql);
        else if (Begins(line, "-- postgresql database") || Begins(line, "set standard_conforming_strings") || Begins(line, "set client_encoding")
            || Begins(line, "select pg_catalog.") || (Begins(line, "copy ") && Contains(line, "from stdin")))
            note(strong, Dialect::postgres);
        else if (Begins(line, "pragma ") || (plain && HasWord(line, "autoincrement")))
            note(strong, Dialect::sqlite);
        else if (Begins(line, "set identity_insert") || Begins(line, "set ansi_nulls") || Begins(line, "set quoted_identifier")
            || (plain && (Contains(line, "[dbo]") || Contains(line, "identity(1"))))
            note(strong, Dialect::mssql);
        else if (Begins(line, "insert") || Begins(line, "create table") || Begins(line, "drop table") || Begins(line, "replace into")) {
            const auto name = line.find_first_of("`[\"('");
            if (name != std::string_view::npos && line[name] == '`') note(weak, Dialect::mysql);
            if (name != std::string_view::npos && line[name] == '[') note(weak, Dialect::mssql);
        }
    }
    rules.dialect = strong != Dialect::automatic ? strong : weak != Dialect::automatic ? weak : Dialect::ansi;
    return rules;
}

Lexer::Lexer(std::string_view source, const Rules& rules) : source_(source), rules_(rules) {
    backslash = rules.dialect == Dialect::mysql;
}
std::size_t Lexer::lineEnd(std::size_t offset) const {
    const auto end = source_.find('\n', offset);
    return end == std::string_view::npos ? source_.size() : end;
}
std::uint64_t Lexer::line(std::size_t offset) const {
    const auto head = source_.substr(0, std::min(offset, source_.size()));
    return 1 + static_cast<std::uint64_t>(std::count(head.begin(), head.end(), '\n'));
}
// Nothing but an optional repeat count or a line comment follows on the line.
bool Lexer::batchLine(std::size_t from) const {
    std::size_t p = from;
    while (at(p) == ' ' || at(p) == '\t' || Digit(at(p))) ++p;
    return p >= source_.size() || at(p) == '\n' || at(p) == '\r' || (at(p) == '-' && at(p + 1) == '-');
}

void Lexer::skipSpace() {
    const bool mysql = rules_.dialect == Dialect::mysql;
    const bool nested = rules_.dialect == Dialect::postgres || rules_.dialect == Dialect::mssql;
    while (at_ < source_.size()) {
        const char c = source_[at_];
        if (Blank(c)) {
            if (c == '\n') fresh_ = true;
            ++at_;
        } else if ((c == '-' && at(at_ + 1) == '-' && (!mysql || at_ + 2 >= source_.size() || static_cast<unsigned char>(at(at_ + 2)) <= ' '))
            || (mysql && c == '#')) {
            at_ = lineEnd(at_);
        } else if (rules_.dialect == Dialect::ansi && c == '-' && (at(at_ + 1) == '\n' || (at(at_ + 1) == '\r' && at(at_ + 2) == '\n'))) {
            ++at_; // SQL*Plus: a hyphen that ends a line continues it
        } else if (mysql && version_ && c == '*' && at(at_ + 1) == '/') {
            --version_;
            at_ += 2;
        } else if (c == '/' && at(at_ + 1) == '*') {
            const std::size_t mark = at(at_ + 2) == 'M' && at(at_ + 3) == '!' ? 4 : at(at_ + 2) == '!' ? 3 : 0;
            if (mysql && mark) {
                std::size_t p = at_ + mark, digits = 0;
                while (Digit(at(p))) { ++p; ++digits; }
                // 999999 marks MariaDB's client-only "sandbox mode" comment.
                if (source_.substr(p - digits, digits) != "999999") {
                    if (++version_ > 64) Fail("limit_exceeded", "Version comments are nested too deeply.");
                    ++versionComments;
                    at_ = p;
                    continue;
                }
            }
            std::size_t depth = 1, p = at_ + 2;
            while (depth) {
                p = source_.find_first_of("*/", p);
                if (p == std::string_view::npos || p + 1 >= source_.size()) Unterminated("a comment");
                if (source_[p] == '*' && source_[p + 1] == '/') { --depth; p += 2; }
                else if (nested && source_[p] == '/' && source_[p + 1] == '*') { ++depth; p += 2; }
                else ++p;
            }
            at_ = p;
        } else {
            return;
        }
    }
}

Token Lexer::string(Token t, char form, std::size_t open) {
    const bool escapes = form == 'e' || (backslash && (form == 'p' || form == 'n'));
    const char quote = source_[open];
    t.kind = Kind::string;
    t.form = escapes && form == 'n' ? 'p' : form;
    t.quote = quote;
    t.bodyBegin = open + 1;
    const char stops[] = {quote, '\\'};
    const std::string_view stop(stops, escapes ? 2 : 1);
    for (std::size_t p = open + 1;;) {
        p = source_.find_first_of(stop, p);
        if (p == std::string_view::npos) Unterminated("a string literal");
        if (source_[p] == '\\' && escapes) {
            if (p + 1 >= source_.size()) Unterminated("a string literal");
            p += 2;
        } else if (at(p + 1) == quote) {
            p += 2;
        } else {
            t.bodyEnd = p;
            t.end = at_ = p + 1;
            return t;
        }
    }
}
Token Lexer::quoted(Token t, char form, std::size_t open) {
    const char quote = form == '[' ? ']' : form == 'u' ? '"' : form;
    // MySQL reads "..." as a string unless ANSI_QUOTES is set, so its escapes apply there.
    if (form == '"' && rules_.dialect == Dialect::mysql && backslash) {
        t = string(t, 'p', open);
        t.kind = Kind::quoted;
        t.form = '"';
        return t;
    }
    t.kind = Kind::quoted;
    t.form = form;
    t.quote = quote;
    t.bodyBegin = open + 1;
    for (std::size_t p = open + 1;;) {
        p = source_.find(quote, p);
        if (p == std::string_view::npos) Unterminated("a quoted identifier");
        if (at(p + 1) == quote) { p += 2; continue; }
        t.bodyEnd = p;
        t.end = at_ = p + 1;
        return t;
    }
}

Token Lexer::next() {
    skipSpace();
    Token t;
    t.begin = t.end = at_;
    t.lineStart = fresh_;
    fresh_ = false;
    if (at_ >= source_.size()) {
        if (version_) Unterminated("a version comment");
        return t;
    }
    const auto dialect = rules_.dialect;
    const bool ansi = dialect == Dialect::ansi;
    const char c = source_[at_], after = at(at_ + 1);
    if (source_.compare(at_, delimiter_.size(), delimiter_) == 0) {
        t.kind = Kind::delimiter;
        t.form = ';';
        t.end = at_ += delimiter_.size();
        return t;
    }
    if (c == '\'') return string(t, 'p', at_);
    if (c == '"' || c == '`') return quoted(t, c, at_);
    if (c == '[' && (ansi || dialect == Dialect::mssql || dialect == Dialect::sqlite)) return quoted(t, '[', at_);
    if (ansi && c == '/' && t.lineStart && batchLine(at_ + 1)) { // SQL*Plus "run" line
        t.kind = Kind::delimiter;
        t.form = 'G';
        t.end = ++at_;
        return t;
    }
    if (c == '0' && (after == 'x' || after == 'X' || ((after == 'b' || after == 'B') && dialect == Dialect::mysql))) {
        const bool hex = Lower(after) == 'x';
        std::size_t p = at_ + 2;
        while (hex ? Hex(at(p)) >= 0 : (at(p) == '0' || at(p) == '1')) ++p;
        if (!WordPart(at(p))) {
            t.kind = Kind::string;
            t.form = hex ? 'x' : 'b';
            t.bodyBegin = at_ + 2;
            t.bodyEnd = t.end = at_ = p;
            return t;
        }
    }
    if (Digit(c) || (c == '.' && Digit(after))) {
        std::size_t p = at_;
        while (Digit(at(p))) ++p;
        if (at(p) == '.') {
            ++p;
            while (Digit(at(p))) ++p;
        }
        if (Lower(at(p)) == 'e') {
            auto q = p + 1;
            if (at(q) == '+' || at(q) == '-') ++q;
            if (Digit(at(q))) {
                while (Digit(at(q))) ++q;
                p = q;
            }
        }
        t.kind = Kind::number;
        if (WordPart(at(p))) { // 2nd_name, 1_000: not a number this reader knows
            t.kind = Kind::word;
            while (WordPart(at(p))) ++p;
        }
        t.end = at_ = p;
        return t;
    }
    if (WordStart(c)) {
        const char l = Lower(c);
        if (after == '\'') {
            if (l == 'x' || l == 'b' || l == 'n') return string(t, l, at_ + 1);
            if (l == 'e' && (ansi || dialect == Dialect::postgres)) return string(t, 'e', at_ + 1);
        }
        if (l == 'u' && after == '&' && (at(at_ + 2) == '\'' || at(at_ + 2) == '"') && (ansi || dialect == Dialect::postgres))
            return at(at_ + 2) == '"' ? quoted(t, 'u', at_ + 2) : string(t, 'u', at_ + 2);
        if (ansi) { // Oracle q'[...]' and nq'[...]'
            const std::size_t open = l == 'q' && after == '\'' ? at_ + 1 : l == 'n' && Lower(after) == 'q' && at(at_ + 2) == '\'' ? at_ + 2 : 0;
            if (open && open + 1 < source_.size()) {
                const char first = source_[open + 1];
                const char closing[] = {first == '[' ? ']' : first == '(' ? ')' : first == '{' ? '}' : first == '<' ? '>' : first, '\''};
                const auto end = source_.find(std::string_view(closing, 2), open + 2);
                if (end == std::string_view::npos) Unterminated("a string literal");
                t.kind = Kind::string;
                t.form = 'r';
                t.bodyBegin = open + 2;
                t.bodyEnd = end;
                t.end = at_ = end + 2;
                return t;
            }
        }
        std::size_t p = at_ + 1;
        while (WordPart(at(p))) ++p;
        t.kind = Kind::word;
        t.end = at_ = p;
        if (t.lineStart && (ansi || dialect == Dialect::mssql) && Same(slice(t), "go") && batchLine(p)) {
            t.kind = Kind::delimiter;
            t.form = 'G';
            t.end = at_ = lineEnd(p);
        }
        return t;
    }
    if (c == '$' && (ansi || dialect == Dialect::postgres)) {
        std::size_t p = at_ + 1;
        while (WordPart(at(p)) && at(p) != '$') ++p;
        if (at(p) == '$' && !Digit(after)) {
            const auto tag = source_.substr(at_, p + 1 - at_);
            const auto end = source_.find(tag, p + 1);
            if (end == std::string_view::npos) Unterminated("a dollar-quoted string");
            t.kind = Kind::string;
            t.form = 'r';
            t.bodyBegin = p + 1;
            t.bodyEnd = end;
            t.end = at_ = end + tag.size();
            return t;
        }
    }
    t.kind = Kind::punct;
    t.form = c;
    ++at_;
    if ((c == ':' || c == '|') && after == c) ++at_;
    else if (c == ':' || c == '|') t.form = '?'; // a lone ':' or '|' is not the operator
    t.end = at_;
    return t;
}

std::string Lexer::decode(const Token& t, char unicodeEscape) const {
    const auto text = body(t);
    if (t.kind == Kind::string && (t.form == 'x' || t.form == 'b')) {
        std::string digits;
        for (const char c : text) {
            if (Blank(c)) continue;
            if (t.form == 'x' ? Hex(c) < 0 : (c != '0' && c != '1'))
                Fail("syntax_error", "Line " + std::to_string(line(t.begin)) + ": a hex or bit literal holds another character.");
            digits.push_back(c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c); // one spelling
        }
        return digits;
    }
    if (t.form == 'r') return std::string(text);
    const bool c89 = t.kind == Kind::string && t.form == 'e';
    const bool mysql = t.form == 'p' && backslash && rules_.dialect == Dialect::mysql;
    const bool sloppy = t.form == 'p' && backslash && !mysql; // PostgreSQL, standard_conforming_strings off
    const bool doubleQuoted = t.kind == Kind::quoted && t.form == '"' && backslash && rules_.dialect == Dialect::mysql;
    const bool continuation = rules_.dialect == Dialect::mssql && (!rules_.inferred || rules_.batches) && t.kind == Kind::string;
    std::string out;
    out.reserve(text.size());
    std::uint32_t high = 0; // pending UTF-16 high surrogate of a Unicode escape
    const auto unicode = [&](std::uint32_t value) {
        const auto bad = [&] { Fail("invalid_encoding", "Line " + std::to_string(line(t.begin)) + ": a Unicode escape is not a character."); };
        if (high) {
            if (value < 0xdc00 || value > 0xdfff) bad();
            value = 0x10000 + ((high - 0xd800) << 10) + (value - 0xdc00);
            high = 0;
        } else if (value >= 0xd800 && value <= 0xdbff) {
            high = value;
            return;
        }
        if (!AppendUtf8(out, value)) bad();
    };
    // Up to `most` digits after `i`; at least `least` of them.
    std::size_t i = 0;
    const auto number = [&](std::size_t from, std::size_t least, std::size_t most, unsigned base, std::uint32_t& value) {
        std::size_t n = 0;
        value = 0;
        while (n < most && from + n < text.size()) {
            const int digit = Hex(text[from + n]);
            if (digit < 0 || digit >= static_cast<int>(base)) break;
            value = value * base + static_cast<std::uint32_t>(digit);
            ++n;
        }
        return n >= least ? n : 0;
    };
    while (i < text.size()) {
        const char c = text[i];
        if (t.quote && c == t.quote) { // doubled: the token ends at the first single one
            out.push_back(c);
            i += 2;
            continue;
        }
        if (t.form == 'u' && c == unicodeEscape) {
            std::uint32_t value = 0;
            if (i + 1 < text.size() && text[i + 1] == unicodeEscape) { out.push_back(c); i += 2; continue; }
            const bool wide = i + 1 < text.size() && text[i + 1] == '+';
            const auto n = number(i + (wide ? 2 : 1), wide ? 6 : 4, wide ? 6 : 4, 16, value);
            if (!n) Fail("syntax_error", "Line " + std::to_string(line(t.begin)) + ": a Unicode escape is malformed.");
            unicode(value);
            i += n + (wide ? 2 : 1);
            continue;
        }
        if (c != '\\' || i + 1 >= text.size() || !(c89 || mysql || sloppy || doubleQuoted || continuation)) {
            if (high) unicode(0);
            out.push_back(c);
            ++i;
            continue;
        }
        const char e = text[i + 1];
        if (continuation) { // T-SQL: backslash + line break inside a literal vanishes
            const std::size_t n = e == '\n' ? 2 : e == '\r' && i + 2 < text.size() && text[i + 2] == '\n' ? 3 : 0;
            if (!n) out.push_back(c);
            i += n ? n : 1;
            continue;
        }
        if (mysql || doubleQuoted) {
            i += 2;
            switch (e) {
            case '0': out.push_back('\0'); break;
            case 'b': out.push_back('\b'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'Z': out.push_back('\x1a'); break;
            case '%': case '_': out.push_back('\\'); out.push_back(e); break;
            default: out.push_back(e);
            }
            continue;
        }
        std::uint32_t value = 0;
        std::size_t n = 0;
        if (e == 'u' || e == 'U') {
            n = number(i + 2, e == 'u' ? 4 : 8, e == 'u' ? 4 : 8, 16, value);
            if (!n) Fail("syntax_error", "Line " + std::to_string(line(t.begin)) + ": a Unicode escape is malformed.");
            unicode(value);
            i += 2 + n;
            continue;
        }
        if (high) unicode(0);
        if (e == 'x' && (n = number(i + 2, 1, 2, 16, value))) {
            out.push_back(static_cast<char>(value));
            i += 2 + n;
        } else if ((n = number(i + 1, 1, 3, 8, value))) {
            out.push_back(static_cast<char>(value & 0xff));
            i += 1 + n;
        } else {
            out.push_back(e == 'b' ? '\b' : e == 'f' ? '\f' : e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : e);
            i += 2;
        }
    }
    if (high) unicode(0);
    return out;
}
}
