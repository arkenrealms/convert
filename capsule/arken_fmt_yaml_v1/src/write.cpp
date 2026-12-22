#include "scalar.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::yaml {
namespace {
using namespace detail;
using arken::file_conversion::v1::models::Member;
using Kind = arken::file_conversion::v1::models::ValueKind;

struct Failed { Error error; };
[[noreturn]] void Fail(Error error) { throw Failed{error}; }

// How a text can be written, from one pass over its characters.
struct TextFacts {
    bool special = false;   // needs escapes: controls, tabs outside blocks, odd line breaks, U+FEFF
    bool tab = false;
    bool lineFeed = false;
};
bool NeedsEscape(char32_t c) {
    if (c < 0x20) return c != '\n' && c != '\t';
    return (c >= 0x7f && c <= 0x9f) || c == 0x2028 || c == 0x2029 || c == 0xfeff || c == 0xfffe || c == 0xffff;
}
TextFacts Examine(std::string_view text) {
    TextFacts facts;
    for (std::size_t at = 0; at < text.size();) {
        char32_t c = 0;
        const auto length = DecodeUtf8(text, at, c);
        if (length == 0) Fail(Error::invalid_text);
        facts.special = facts.special || NeedsEscape(c);
        facts.tab = facts.tab || c == '\t';
        facts.lineFeed = facts.lineFeed || c == '\n';
        at += length;
    }
    return facts;
}
// True when the single-line printable text reads back as the same string without quotes.
bool PlainSafe(std::string_view text) {
    if (text.empty() || text.front() == ' ' || text.back() == ' ' || text.back() == ':') return false;
    constexpr std::string_view indicators = "?:,[]{}#&*!|>'\"%@`";
    if (indicators.find(text.front()) != std::string_view::npos) return false;
    if (text.front() == '-' && (text.size() == 1 || text[1] == ' ')) return false;
    if (text.starts_with("---") || text.starts_with("...")) return false;
    if (text.find(": ") != std::string_view::npos || text.find(" #") != std::string_view::npos) return false;
    return ResolveCore(text).kind == Kind::text && !LooksTypedInYaml11(text);
}

class Writer {
public:
    Writer(const EncodeOptions& options, const Limits& limits, EncodeResult& result)
        : options_(options), limits_(limits), result_(result) {}
    std::string run(const Value& root) {
        if (options_.stream && root.kind == Kind::array) {
            if (root.array.empty()) Fail(Error::invalid_value); // no documents, no output
            for (const auto& document : root.array) { put("---\n"); top(document, 1); }
        } else top(root, 0);
        return std::move(out_);
    }

private:
    void put(std::string_view text) {
        if (text.size() > limits_.maximumOutputBytes - out_.size()) Fail(Error::output_limit);
        out_ += text;
    }
    void pad(std::size_t count) {
        if (count > limits_.maximumOutputBytes - out_.size()) Fail(Error::output_limit);
        out_.append(count, ' ');
    }
    static bool Nested(const Value& v) {
        return (v.kind == Kind::array && !v.array.empty()) || (v.kind == Kind::object && !v.object.empty());
    }
    void top(const Value& value, std::uint32_t depth) {
        if (Nested(value)) collection(value, 0, false, depth);
        else { scalar(value, 0, true); put("\n"); }
    }
    // Writes a non-empty collection whose lines start at `column`; `inlineFirst` when the
    // first line's indentation is already there ("- " before a nested collection).
    void collection(const Value& value, std::size_t column, bool inlineFirst, std::uint32_t depth) {
        if (depth >= limits_.maximumDepth) Fail(Error::nesting_limit);
        bool first = inlineFirst;
        if (value.kind == Kind::array) {
            for (const auto& item : value.array) {
                if (!first) pad(column);
                first = false;
                put("-");
                if (Nested(item)) { put(" "); collection(item, column + 2, true, depth + 1); }
                else { put(" "); scalar(item, column, false); put("\n"); }
            }
            return;
        }
        rejectDuplicates(value.object);
        for (const auto& member : value.object) {
            if (!first) pad(column);
            first = false;
            const auto start = out_.size();
            key(member.name);
            if (out_.size() - start > 1000) { // simple keys end within 1024 characters
                if (2 > limits_.maximumOutputBytes - out_.size()) Fail(Error::output_limit);
                out_.insert(start, "? ");
                put("\n");
                pad(column);
            }
            put(":");
            if (Nested(member.value)) { put("\n"); collection(member.value, childColumn(member.value, column), false, depth + 1); }
            else { put(" "); scalar(member.value, column, false); put("\n"); }
        }
    }
    [[nodiscard]] std::size_t childColumn(const Value&, std::size_t column) const { return column + options_.indent; }
    static void rejectDuplicates(const std::vector<Member>& members) {
        if (members.size() < 2) return;
        std::vector<std::string_view> names;
        names.reserve(members.size());
        for (const auto& member : members) names.push_back(member.name);
        std::sort(names.begin(), names.end());
        if (std::adjacent_find(names.begin(), names.end()) != names.end()) Fail(Error::duplicate_key);
    }
    void key(std::string_view name) {
        const auto facts = Examine(name);
        flow(name, facts);
    }
    // One line: plain, single-quoted or double-quoted.
    void flow(std::string_view text, const TextFacts& facts) {
        if (facts.special || facts.tab || facts.lineFeed) { doubleQuoted(text); return; }
        if (PlainSafe(text)) { put(text); return; }
        put("'");
        for (std::size_t at = 0; at < text.size();) {
            const auto quote = text.find('\'', at);
            if (quote == std::string_view::npos) { put(text.substr(at)); break; }
            put(text.substr(at, quote + 1 - at));
            put("'");
            at = quote + 1;
        }
        put("'");
    }
    void doubleQuoted(std::string_view text) {
        constexpr std::string_view hex = "0123456789ABCDEF";
        put("\"");
        for (std::size_t at = 0; at < text.size();) {
            char32_t c = 0;
            const auto length = DecodeUtf8(text, at, c);
            if (length == 0) Fail(Error::invalid_text);
            if (c == '"') put("\\\"");
            else if (c == '\\') put("\\\\");
            else if (c == '\n') put("\\n");
            else if (c == '\t') put("\\t");
            else if (c == '\r') put("\\r");
            else if (c == 0) put("\\0");
            else if (c == 0x1b) put("\\e");
            else if (NeedsEscape(c)) {
                std::string escape = c < 0x100 ? "\\x" : "\\u";
                for (int shift = c < 0x100 ? 4 : 12; shift >= 0; shift -= 4) escape += hex[(c >> shift) & 15];
                put(escape);
            } else put(text.substr(at, length));
            at += length;
        }
        put("\"");
    }
    // A literal block when every character survives one; otherwise false and nothing written.
    bool literal(std::string_view text, std::size_t column, bool topLevel) {
        const auto lastContent = text.find_last_not_of('\n');
        if (lastContent == std::string_view::npos) return false;
        const auto lastLine = text.rfind('\n', lastContent);
        const auto tail = text.substr(lastLine == std::string_view::npos ? 0 : lastLine + 1);
        if (tail.find_first_not_of(" \t\n") == std::string_view::npos) return false; // blank last line
        // Indentation detection fails when a line up to the first content line starts with a blank.
        const auto firstContent = text.find_first_not_of('\n');
        const bool explicitIndent = text[firstContent] == ' ' || text[firstContent] == '\t';
        if (explicitIndent && topLevel) return false; // the indicator would be relative to column -1
        put("|");
        if (explicitIndent) put(std::string_view("0123456789").substr(options_.indent, 1));
        const auto breaks = text.size() - 1 - lastContent;
        if (breaks == 0) put("-");
        if (breaks > 1) put("+");
        for (std::size_t at = 0; at < text.size();) {
            auto end = text.find('\n', at);
            if (end == std::string_view::npos) end = text.size();
            put("\n");
            if (end > at) { pad(column + options_.indent); put(text.substr(at, end - at)); }
            at = end + 1;
        }
        return true; // the caller ends the last line
    }
    void scalar(const Value& value, std::size_t column, bool topLevel) {
        switch (value.kind) {
            case Kind::null: put("null"); return;
            case Kind::boolean: put(value.boolean ? "true" : "false"); return;
            case Kind::integer: put(std::to_string(value.integer)); return;
            case Kind::unsignedInteger: put(std::to_string(value.unsignedInteger)); return;
            case Kind::real: real(value.real); return;
            case Kind::text: {
                const auto facts = Examine(value.text);
                if (facts.lineFeed && !facts.special && literal(value.text, column, topLevel)) return;
                flow(value.text, facts);
                return;
            }
            case Kind::timestamp: {
                std::string normalized;
                if (ParseTimestamp(value.text, normalized)) { put(normalized); return; }
                if (!IsBareTime(value.text)) Fail(Error::invalid_value);
                ++result_.timesAsText;
                put("'"); put(value.text); put("'");
                return;
            }
            case Kind::bytes: binary(value.bytes, column); return;
            case Kind::array: put("[]"); return;
            case Kind::object: put("{}"); return;
        }
        Fail(Error::invalid_value);
    }
    // Shortest digits that read back exactly, with the "." and signed exponent YAML 1.1 readers need.
    void real(double value) {
        if (std::isnan(value)) { put(".nan"); return; }
        if (std::isinf(value)) { put(value < 0 ? "-.inf" : ".inf"); return; }
        char buffer[64];
        const auto written = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value);
        std::string text(buffer, written.ptr);
        const auto exponent = text.find('e');
        const auto digits = exponent == std::string::npos ? text.size() : exponent;
        if (text.find('.') >= digits) text.insert(digits, ".0");
        put(text);
    }
    void binary(const std::vector<std::byte>& bytes, std::size_t column) {
        ++result_.binaryValues;
        const auto encodedSize = (std::uint64_t(bytes.size()) + 2) / 3 * 4;
        if (encodedSize > limits_.maximumOutputBytes - out_.size()) Fail(Error::output_limit);
        if (bytes.empty()) { put("!!binary ''"); return; }
        std::string encoded;
        encoded.reserve(static_cast<std::size_t>(encodedSize));
        AppendBase64(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), encoded);
        if (encoded.size() <= 76) { put("!!binary "); put(encoded); return; }
        put("!!binary |-");
        for (std::size_t at = 0; at < encoded.size(); at += 76) {
            put("\n");
            pad(column + options_.indent);
            put(std::string_view(encoded).substr(at, 76));
        }
    }

    const EncodeOptions& options_;
    const Limits& limits_;
    EncodeResult& result_;
    std::string out_;
};
} // namespace

EncodeResult Encode(const Value& value, const EncodeOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [](Error error) { EncodeResult failed; failed.error = error; return failed; };
    try {
        if (options.indent < 2 || options.indent > 8) return fail(Error::invalid_options);
        const auto text = Writer(options, limits, result).run(value);
        const auto* data = reinterpret_cast<const std::byte*>(text.data());
        result.bytes.assign(data, data + text.size());
        return result;
    } catch (const Failed& failure) {
        return fail(failure.error);
    } catch (...) { // only allocation can fail here
        return fail(Error::allocation_failed);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::syntax_error: return "syntax_error";
        case Error::nesting_limit: return "nesting_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::directive_limit: return "directive_limit";
        case Error::undefined_alias: return "undefined_alias";
        case Error::recursive_alias: return "recursive_alias";
        case Error::invalid_merge: return "invalid_merge";
        case Error::duplicate_key: return "duplicate_key";
        case Error::complex_key: return "complex_key";
        case Error::invalid_tagged_value: return "invalid_tagged_value";
        case Error::unsupported_tag: return "unsupported_tag";
        case Error::document_missing: return "document_missing";
        case Error::invalid_options: return "invalid_options";
        case Error::allocation_failed: return "allocation_failed";
        case Error::invalid_text: return "invalid_text";
        case Error::invalid_value: return "invalid_value";
        case Error::output_limit: return "output_limit";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "YAML converted.";
        case Error::source_limit: return "The YAML file is larger than this conversion admits.";
        case Error::invalid_encoding: return "The YAML file is not valid UTF-8, UTF-16 or UTF-32.";
        case Error::syntax_error: return "The YAML syntax is invalid.";
        case Error::nesting_limit: return "The data is nested more deeply than this conversion admits.";
        case Error::item_limit: return "The YAML has more values, after alias expansion, than this conversion admits.";
        case Error::model_limit: return "The YAML data, after alias expansion, is larger than this conversion admits.";
        case Error::directive_limit: return "The YAML document has too many directives.";
        case Error::undefined_alias: return "A YAML alias names an anchor that is not defined before it.";
        case Error::recursive_alias: return "A YAML alias refers to a collection that contains it; recursive data cannot be converted.";
        case Error::invalid_merge: return "A YAML merge key (<<) needs a mapping or a list of mappings.";
        case Error::duplicate_key: return "A mapping has the same key more than once.";
        case Error::complex_key: return "A YAML mapping key is itself a list or mapping, which the data model cannot hold.";
        case Error::invalid_tagged_value: return "A YAML value does not match its explicit tag.";
        case Error::unsupported_tag: return "The YAML uses an application-specific tag and unknown_tags is 'reject'.";
        case Error::document_missing: return "The YAML stream has no document at the requested index.";
        case Error::invalid_options: return "A YAML option is malformed or out of range.";
        case Error::allocation_failed: return "The YAML conversion ran out of memory.";
        case Error::invalid_text: return "A text value is not valid UTF-8.";
        case Error::invalid_value: return "A value has no YAML representation.";
        case Error::output_limit: return "The YAML output is larger than this conversion admits.";
    }
    return "YAML conversion failed.";
}
} // namespace arken::fmt::yaml
