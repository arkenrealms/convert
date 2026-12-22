#include "text.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <charconv>
#include <cmath>
#include <optional>

namespace arken::fmt::ini {
namespace {
using namespace detail;

// Escapes inside a double-quoted INI string. False for an escape outside the profile.
bool Unescape(std::string_view in, std::string& out) {
    out.clear();
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '\\') {
            out.push_back(in[i]);
            continue;
        }
        if (++i == in.size()) return false;
        switch (in[i]) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'a': out.push_back('\a'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'v': out.push_back('\v'); break;
            case '0': out.push_back('\0'); break;
            case '\\': case '"': case '\'': case '/': case ';': case '#': case '=': case ':': out.push_back(in[i]); break;
            case 'x': case 'u': {
                const auto hex = [&](std::size_t at, std::size_t digits, std::uint32_t& code) {
                    if (at > in.size() || in.size() - at < digits) return false;
                    code = 0;
                    for (std::size_t d = 0; d < digits; ++d) {
                        const int digit = HexDigit(in[at + d]);
                        if (digit < 0) return false;
                        code = code << 4 | static_cast<std::uint32_t>(digit);
                    }
                    return true;
                };
                const std::size_t digits = in[i] == 'x' ? 2 : 4;
                std::uint32_t code = 0, low = 0;
                if (!hex(i + 1, digits, code)) return false;
                i += digits;
                if (code >= 0xD800 && code <= 0xDBFF) {
                    if (in.substr(i + 1, 2) != "\\u" || !hex(i + 3, 4, low) || low < 0xDC00 || low > 0xDFFF) return false;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                } else if (code >= 0xDC00 && code <= 0xDFFF) {
                    return false;
                }
                AppendUtf8(out, code);
                break;
            }
            default: return false;
        }
    }
    return true;
}
bool SameWord(std::string_view text, std::string_view lower) noexcept {
    if (text.size() != lower.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if ((text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] - 'A' + 'a') : text[i]) != lower[i]) return false;
    return true;
}
// Booleans and JSON-grammar numbers; nothing for text, including integers beyond 64 bits.
std::optional<Value> Typed(std::string_view text) {
    for (const std::string_view word : {"true", "yes", "on"})
        if (SameWord(text, word)) return Value::Boolean(true);
    for (const std::string_view word : {"false", "no", "off"})
        if (SameWord(text, word)) return Value::Boolean(false);
    std::size_t at = 0;
    const auto digits = [&] {
        const auto start = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        return at - start;
    };
    const bool negative = text.starts_with('-');
    if (negative) ++at;
    const auto first = at;
    const auto whole = digits();
    if (whole == 0 || (whole > 1 && text[first] == '0')) return std::nullopt;
    bool integral = true;
    if (at < text.size() && text[at] == '.') {
        ++at;
        integral = false;
        if (!digits()) return std::nullopt;
    }
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
        ++at;
        integral = false;
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
        if (!digits()) return std::nullopt;
    }
    if (at != text.size()) return std::nullopt;
    const auto* end = text.data() + text.size();
    if (integral && text != "-0") {
        std::int64_t number = 0;
        if (std::from_chars(text.data(), end, number).ec == std::errc{}) return Value::Integer(number);
        std::uint64_t large = 0;
        if (!negative && std::from_chars(text.data(), end, large).ec == std::errc{}) return Value::Unsigned(large);
        return std::nullopt;
    }
    double real = 0;
    const auto parsed = arken::number_text::FromChars(text.data(), end, real);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(real)) return std::nullopt;
    return Value::Real(real);
}

class Reader {
public:
    Reader(std::string_view text, const IniReadOptions& options, const Limits& limits)
        : lines_(text), options_(options), builder_(limits, options.duplicates) {
        scopes_.emplace_back(); // the root
    }
    void run(DecodeResult& result) {
        root_ = Value::Object();
        std::string_view physical;
        while (lines_.next(physical)) line(physical);
        flush();
        result.value = std::move(root_);
        auto& report = result.report;
        report.emplace_back("sections", std::to_string(scopes_.size() - 1));
        report.emplace_back("keys", std::to_string(keys_));
        Count(report, "comments_dropped", comments_);
        Count(report, "keys_without_value", bare_);
        Count(report, "continuation_lines", continuations_);
        Count(report, "literal_quoted_values", literal_);
        Count(report, "merged_sections", merged_);
        Count(report, "duplicate_values_dropped", builder_.replaced);
        Count(report, "duplicate_keys_as_arrays", builder_.arrays);
        Count(report, "typed_values", typed_);
    }

private:
    [[noreturn]] void reject(Error error) const { throw Rejected{error, lines_.number()}; }

    void line(std::string_view physical) {
        const auto body = Trim(physical);
        if (body.empty()) {
            if (pending_ && hasValue_) rest_.push_back('\n');
            return;
        }
        if (body.front() == ';' || body.front() == '#') {
            ++comments_;
            return;
        }
        const auto indent = static_cast<std::size_t>(TrimLeft(physical).data() - physical.data());
        if (options_.multiline && pending_ && indent > indent_) {
            if (!hasValue_) reject(Error::invalid_continuation);
            if (!continued_) {
                // The value turns out to be multi-line: it is plain text from its first line on.
                continued_ = true;
                first_ = std::string(plain(first_, spaced_));
            }
            const auto part = plain(body, true);
            if (!part.empty()) {
                rest_.push_back('\n');
                rest_.append(part);
            }
            ++continuations_;
            return;
        }
        flush();
        indent_ = indent;
        if (body.front() == '[') section(body);
        else option(body);
    }
    void section(std::string_view body) {
        std::string_view name;
        bool comment = false;
        if (!SectionName(body, name, comment)) reject(Error::invalid_section);
        comments_ += comment;
        auto& root = scopes_.front();
        if (const auto found = root.names.find(name); found != root.names.end()) {
            if (root_.object[found->second].value.kind != ValueKind::object) reject(Error::name_conflict);
            if (options_.duplicates == Duplicates::error) reject(Error::duplicate_section);
            ++merged_;
            section_ = sectionOf_.at(found->second);
            member_ = found->second;
            return;
        }
        member_ = root_.object.size();
        builder_.add(root_, root, std::string(name), Value::Object(), false, lines_.number());
        section_ = scopes_.size();
        scopes_.emplace_back();
        sectionOf_.emplace(member_, section_);
    }
    [[nodiscard]] bool delimiter(char c) const noexcept {
        return (c == '=' && options_.delimiters != Delimiters::colon) || (c == ':' && options_.delimiters != Delimiters::equals);
    }
    // Position of the closing double quote of `text`, which starts with one.
    [[nodiscard]] std::size_t closing(std::string_view text) const noexcept {
        for (std::size_t i = 1; i < text.size(); ++i) {
            if (text[i] == '\\' && options_.quotes == Quotes::escapes) ++i;
            else if (text[i] == '"') return i;
        }
        return std::string_view::npos;
    }
    std::string unquote(std::string_view content) {
        std::string out;
        if (options_.quotes == Quotes::escapes && content.find('\\') != std::string_view::npos) {
            if (Unescape(content, out)) return out;
            ++literal_; // not an escape sequence of the profile: a Windows path, a regular expression
        }
        return std::string(content);
    }
    void option(std::string_view body) {
        keyLine_ = lines_.number();
        ++keys_;
        std::string_view after;
        std::size_t split = std::string_view::npos;
        bool quoted = false;
        if (body.front() == '"' && options_.quotes != Quotes::keep) {
            if (const auto close = closing(body); close != std::string_view::npos) {
                const auto next = TrimLeft(body.substr(close + 1));
                if (next.empty() || next.front() == ';' || next.front() == '#' || delimiter(next.front())) {
                    quoted = true;
                    key_ = unquote(body.substr(1, close - 1));
                    if (!next.empty() && delimiter(next.front())) {
                        split = 0;
                        after = next;
                    } else {
                        comments_ += !next.empty();
                    }
                }
            }
        }
        if (!quoted) {
            for (split = 0; split < body.size() && !delimiter(body[split]);) ++split;
            if (options_.inlineComments) {
                if (const auto comment = commentAt(body, false); comment < split) {
                    ++comments_;
                    body = TrimRight(body.substr(0, comment));
                    split = body.size();
                }
            }
            key_ = std::string(TrimRight(body.substr(0, split)));
            if (key_.empty()) reject(Error::missing_key);
            if (split == body.size()) split = std::string_view::npos;
            else after = body.substr(split);
        }
        pending_ = true;
        continued_ = false;
        rest_.clear();
        first_.clear();
        hasValue_ = split != std::string_view::npos;
        if (!hasValue_) {
            if (!options_.allowNoValue) reject(Error::missing_value);
            ++bare_;
            return;
        }
        after.remove_prefix(1);
        spaced_ = !after.empty() && Blank(after.front());
        first_ = std::string(TrimLeft(after));
    }
    [[nodiscard]] static std::size_t commentAt(std::string_view text, bool spaced) noexcept {
        for (std::size_t i = 0; i < text.size(); ++i)
            if ((text[i] == ';' || text[i] == '#') && (i ? Blank(text[i - 1]) : spaced)) return i;
        return std::string_view::npos;
    }
    std::string_view plain(std::string_view text, bool spaced) {
        if (!options_.inlineComments) return text;
        const auto at = commentAt(text, spaced);
        if (at == std::string_view::npos) return text;
        ++comments_;
        return TrimRight(text.substr(0, at));
    }
    Value single() {
        const std::string_view text = first_;
        const auto ends = [&](std::size_t close) {
            const auto next = TrimLeft(text.substr(close + 1));
            if (!next.empty() && next.front() != ';' && next.front() != '#') return false;
            comments_ += !next.empty();
            return true;
        };
        if (options_.quotes != Quotes::keep && text.size() >= 2) {
            if (text.front() == '"') {
                const auto close = closing(text);
                if (close != std::string_view::npos) {
                    if (ends(close)) return Value::Text(unquote(text.substr(1, close - 1)));
                } else if (text.back() == '"') { // "C:\folder\"
                    ++literal_;
                    return Value::Text(std::string(text.substr(1, text.size() - 2)));
                }
            } else if (text.front() == '\'') {
                const auto close = text.find('\'', 1);
                if (close != std::string_view::npos && ends(close)) return Value::Text(std::string(text.substr(1, close - 1)));
            }
        }
        const auto value = plain(text, spaced_);
        if (options_.typedValues)
            if (auto typed = Typed(value)) {
                ++typed_;
                return *std::move(typed);
            }
        return Value::Text(std::string(value));
    }
    void flush() {
        if (!pending_) return;
        pending_ = false;
        Value value;
        if (hasValue_ && continued_) {
            first_ += rest_;
            while (!first_.empty() && (Blank(first_.back()) || first_.back() == '\n')) first_.pop_back();
            value = Value::Text(std::move(first_));
            first_ = {};
        } else if (hasValue_) {
            value = single();
        }
        const bool append = options_.bracketArrays && key_.size() > 2 && key_.ends_with("[]");
        if (append) key_.resize(key_.size() - 2);
        auto& object = section_ ? root_.object[member_].value : root_;
        builder_.add(object, scopes_[section_], std::move(key_), std::move(value), append, keyLine_);
        key_ = {};
    }

    Lines lines_;
    const IniReadOptions& options_;
    Builder builder_;
    Value root_;
    std::vector<Builder::Scope> scopes_;           // 0 is the root, then one per section
    std::map<std::size_t, std::size_t> sectionOf_; // root member -> scope
    std::size_t section_ = 0, member_ = 0;
    // The option whose value may still continue on the next line.
    bool pending_ = false, hasValue_ = false, continued_ = false, spaced_ = false;
    std::string key_, first_, rest_;
    std::size_t indent_ = 0;
    std::uint64_t keyLine_ = 0;
    std::uint64_t keys_ = 0, comments_ = 0, bare_ = 0, continuations_ = 0, literal_ = 0, merged_ = 0, typed_ = 0;
};
}

DecodeResult DecodeIni(Bytes bytes, const IniReadOptions& options, const Limits& limits) noexcept {
    return Reading([&](DecodeResult& result) {
        Source source;
        LoadSource(bytes, options.encoding, false, limits, source);
        result.report.emplace_back("source_encoding", std::string(source.encoding));
        Reader(source.text, options, limits).run(result);
    });
}
} // namespace arken::fmt::ini
