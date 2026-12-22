#pragma once
#include "lexer.hpp"

// Values of a VALUES row. Literals, and the constant expressions dump tools write around
// literals (casts, typed literals, string concatenation, char(10), replace(), ...), are folded
// to one value; anything else is kept as its source text. Nothing is looked up or executed.
namespace arken::fmt::sql::detail {
struct Cursor {
    Lexer lexer;
    Token token;
    void advance() { token = lexer.next(); }
    [[nodiscard]] Token peek() const {
        auto copy = lexer;
        return copy.next();
    }
    [[nodiscard]] bool word(std::string_view lowercase) const { return token.kind == Kind::word && Same(lexer.slice(token), lowercase); }
    [[nodiscard]] bool punct(char c) const { return token.kind == Kind::punct && token.form == c; }
    [[nodiscard]] bool finished() const { return token.kind == Kind::end || token.kind == Kind::delimiter; }
    bool accept(std::string_view lowercase) {
        if (!word(lowercase)) return false;
        advance();
        return true;
    }
    bool acceptPunct(char c) {
        if (!punct(c)) return false;
        advance();
        return true;
    }
    [[noreturn]] void syntax(const char* what) const;
};

enum class TypeClass : std::uint8_t { unknown, text, number, boolean, bit, moment, binary };
[[nodiscard]] TypeClass Classify(std::string_view typeWord) noexcept;

struct Value {
    enum class Type : std::uint8_t { null, text, number, boolean, binary, bits, moment, defaulted, expression };
    Type type = Type::null;
    std::string text; // UTF-8 for text; digits for binary (hex) and bits; the source for expression
};
struct ValueCounts {
    std::uint64_t folded = 0;        // cast, typed literal, concatenation or function resolved to its literal
    std::uint64_t expressions = 0;   // kept as source text
    std::uint64_t defaults = 0;
    std::uint64_t doubleQuoted = 0;  // "..." read as a string
};
class ValueReader {
public:
    ValueReader(Cursor& cursor, const Limits& limits, bool rejectExpressions)
        : c_(cursor), limits_(limits), reject_(rejectExpressions) {}
    // From the current token up to, not including, the ',' or ')' that ends the value.
    [[nodiscard]] Value read();
    void skip();
    ValueCounts counts;

private:
    bool expression(Value&, std::uint32_t depth);
    bool term(Value&, std::uint32_t depth);
    bool function(Value&, std::uint32_t depth);
    bool castTo(Value&, TypeClass, std::string_view typeWord);
    bool typeName(std::string& word, TypeClass&);
    bool stringToken(Value&);
    void charge(std::size_t bytes);
    [[nodiscard]] bool dialect(Dialect d) const { return c_.lexer.rules().dialect == d; }

    Cursor& c_;
    const Limits& limits_;
    bool reject_;
    bool wrapped_ = false;
    std::uint64_t work_ = 0;
};
}
