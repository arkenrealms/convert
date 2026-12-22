#pragma once
#include "text.hpp"

// Tokenizer for SQL scripts. It is a cursor over the source: tokens are slices, literals are
// decoded only on demand, and copying the lexer is the look-ahead mechanism.
namespace arken::fmt::sql::detail {
struct Rules {
    Dialect dialect = Dialect::ansi;
    bool batches = false;      // the script has lines holding only GO
    bool inferred = false;     // the dialect was detected, not given
};
// Reads marker statements and comments at line starts; the first decisive one wins.
[[nodiscard]] Rules DetectDialect(std::string_view source);

enum class Kind : std::uint8_t { end, word, quoted, string, number, punct, delimiter };
struct Token {
    Kind kind = Kind::end;
    // string: 'p' plain, 'e' C-style escapes, 'n' national, 'x' hex, 'b' bits, 'u' Unicode
    //         escapes, 'r' raw (dollar or q quoting).
    // quoted: '"', '`', '[' or 'u'. punct: the character, ':' for "::", '|' for "||".
    // delimiter: ';' for a statement end, 'G' for a batch separator line.
    char form = 0;
    bool lineStart = false;    // first token on its line
    char quote = 0;            // string/quoted: closing quote, 0 when raw
    std::size_t begin = 0, end = 0, bodyBegin = 0, bodyEnd = 0;
};

class Lexer {
public:
    Lexer(std::string_view source, const Rules& rules);
    [[nodiscard]] Token next();
    [[nodiscard]] std::string_view slice(const Token& t) const { return source_.substr(t.begin, t.end - t.begin); }
    [[nodiscard]] std::string_view body(const Token& t) const { return source_.substr(t.bodyBegin, t.bodyEnd - t.bodyBegin); }
    // Content of a string or quoted token with quotes and escapes resolved; not validated as
    // UTF-8. Hex and bit literals come back as their digits.
    [[nodiscard]] std::string decode(const Token&, char unicodeEscape = '\\') const;
    [[nodiscard]] std::uint64_t line(std::size_t offset) const;

    // Raw access for line-oriented constructs (COPY data, client commands).
    [[nodiscard]] std::size_t position() const { return at_; }
    void seek(std::size_t offset) { at_ = offset; fresh_ = true; }
    [[nodiscard]] std::size_t lineEnd(std::size_t offset) const; // offset of '\n' or the end
    [[nodiscard]] std::string_view source() const { return source_; }

    [[nodiscard]] const Rules& rules() const { return rules_; }
    bool backslash = false;           // plain strings use backslash escapes
    std::uint64_t versionComments = 0; // MySQL /*! ... */ comments read as statements
    void setDelimiter(std::string value) { delimiter_ = std::move(value); }
    [[nodiscard]] bool customDelimiter() const { return delimiter_ != ";"; }

private:
    void skipSpace();
    Token string(Token t, char form, std::size_t open);
    Token quoted(Token t, char form, std::size_t open);
    [[nodiscard]] bool batchLine(std::size_t from) const;
    [[nodiscard]] char at(std::size_t i) const { return i < source_.size() ? source_[i] : '\0'; }

    std::string_view source_;
    Rules rules_;
    std::string delimiter_ = ";";
    std::size_t at_ = 0;
    std::uint32_t version_ = 0;       // open /*! comments
    bool fresh_ = true;               // only blanks since the last line break
};
}
