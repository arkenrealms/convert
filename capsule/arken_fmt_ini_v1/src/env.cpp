#include "text.hpp"

namespace arken::fmt::ini {
namespace {
using namespace detail;
constexpr bool Break(char c) noexcept { return c == '\n' || c == '\r'; }

class Reader {
public:
    Reader(std::string_view text, Duplicates duplicates, const Limits& limits) : text_(text), builder_(limits, duplicates) {}
    void run(DecodeResult& result) {
        result.value = Value::Object();
        while (skipToEntry()) entry(result.value);
        auto& report = result.report;
        report.emplace_back("keys", std::to_string(keys_));
        Count(report, "comments_dropped", comments_);
        Count(report, "export_prefixes_dropped", exports_);
        Count(report, "keys_without_value", bare_);
        Count(report, "references_not_expanded", references_);
        Count(report, "duplicate_values_dropped", builder_.replaced);
        Count(report, "duplicate_keys_as_arrays", builder_.arrays);
    }

private:
    [[noreturn]] void reject(Error error) const { throw Rejected{error, line_}; }
    [[nodiscard]] char peek() const noexcept { return at_ < text_.size() ? text_[at_] : '\0'; } // the source has no NUL
    void blanks() noexcept {
        while (Blank(peek())) ++at_;
    }
    void lineBreak() noexcept {
        if (peek() == '\r') {
            ++at_;
            if (peek() == '\n') ++at_;
        } else {
            ++at_;
        }
        ++line_;
    }
    void restOfLine() noexcept {
        while (at_ < text_.size() && !Break(text_[at_])) ++at_;
    }
    bool skipToEntry() noexcept {
        for (;;) {
            blanks();
            if (at_ >= text_.size()) return false;
            if (Break(text_[at_])) {
                lineBreak();
            } else if (text_[at_] == '#') {
                ++comments_;
                restOfLine();
            } else {
                return true;
            }
        }
    }
    void entry(Value& root) {
        const auto start = line_;
        ++keys_;
        constexpr std::string_view prefix = "export";
        if (text_.substr(at_, prefix.size()) == prefix) {
            auto next = at_ + prefix.size();
            const auto word = next;
            while (next < text_.size() && Blank(text_[next])) ++next;
            // "export = x" and a lone "export" name a variable called export.
            if (next > word && next < text_.size() && !Break(text_[next]) && text_[next] != '=' && text_[next] != '#') {
                at_ = next;
                ++exports_;
            }
        }
        auto name = key();
        blanks();
        Value value;
        if (peek() == '=') {
            ++at_;
            const bool spaced = Blank(peek());
            blanks();
            value = Value::Text(spaced && peek() == '#' ? std::string() : read());
        } else {
            ++bare_;
        }
        blanks();
        if (peek() == '#') {
            ++comments_;
            restOfLine();
        }
        if (at_ < text_.size() && !Break(text_[at_])) reject(Error::unexpected_text);
        builder_.add(root, scope_, std::move(name), std::move(value), false, start);
    }
    std::string key() {
        if (peek() == '\'') return quoted('\'', true);
        const auto start = at_;
        while (at_ < text_.size() && !Blank(text_[at_]) && !Break(text_[at_]) && text_[at_] != '=' && text_[at_] != '#') ++at_;
        if (at_ == start) reject(Error::missing_key);
        return std::string(text_.substr(start, at_ - start));
    }
    std::string read() {
        const char first = peek();
        if (first == '\'' || first == '"') return quoted(first, false);
        const auto start = at_;
        restOfLine();
        auto value = text_.substr(start, at_ - start);
        for (std::size_t i = 1; i < value.size(); ++i)
            if (value[i] == '#' && Blank(value[i - 1])) {
                ++comments_;
                value = value.substr(0, i);
                break;
            }
        value = TrimRight(value);
        note(value);
        return std::string(value);
    }
    std::string quoted(char quote, bool isKey) {
        const auto start = line_;
        std::string out;
        ++at_;
        for (;;) {
            if (at_ >= text_.size()) throw Rejected{Error::unterminated_quote, start};
            const char c = text_[at_];
            if (c == quote) break;
            if (Break(c)) {
                lineBreak();
                out.push_back('\n');
                continue;
            }
            ++at_;
            if (c != '\\' || isKey || at_ >= text_.size() || Break(text_[at_])) {
                out.push_back(c);
                continue;
            }
            const char next = text_[at_++];
            const char decoded = quote == '"' ? escape(next) : next == '\\' || next == '\'' ? next : '\0';
            if (decoded) {
                out.push_back(decoded);
            } else {
                out.push_back('\\');
                out.push_back(next);
            }
        }
        ++at_;
        if (isKey && out.empty()) reject(Error::missing_key);
        if (quote == '"') note(out);
        return out;
    }
    static char escape(char c) noexcept {
        switch (c) {
            case '\\': case '\'': case '"': return c;
            case 'a': return '\a';
            case 'b': return '\b';
            case 'f': return '\f';
            case 'n': return '\n';
            case 'r': return '\r';
            case 't': return '\t';
            case 'v': return '\v';
            default: return '\0';
        }
    }
    void note(std::string_view value) noexcept {
        for (std::size_t i = 0; i + 1 < value.size(); ++i) {
            const char next = value[i + 1];
            if (value[i] == '$' && (next == '{' || next == '(' || next == '_' || (next >= 'A' && next <= 'Z') || (next >= 'a' && next <= 'z'))) {
                ++references_;
                return;
            }
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
    std::uint64_t line_ = 1;
    Builder builder_;
    Builder::Scope scope_;
    std::uint64_t keys_ = 0, comments_ = 0, exports_ = 0, bare_ = 0, references_ = 0;
};
}

DecodeResult DecodeEnv(Bytes bytes, const TextReadOptions& options, const Limits& limits) noexcept {
    return Reading([&](DecodeResult& result) {
        Source source;
        LoadSource(bytes, options.encoding, false, limits, source);
        result.report.emplace_back("source_encoding", std::string(source.encoding));
        Reader(source.text, options.duplicates, limits).run(result);
    });
}
} // namespace arken::fmt::ini
