#include "internal.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <charconv>
#include <cmath>

namespace arken::fmt::biblio::detail {
namespace {
class Parser {
public:
    Parser(Context& context, std::string_view s) : context_(context), s_(s) {}
    Value document() {
        auto value = parse(0);
        skip();
        if (at_ != s_.size()) error("text follows the JSON value");
        return value;
    }

private:
    [[noreturn]] void error(const char* what) const {
        std::size_t line = 1;
        for (std::size_t i = 0; i < at_ && i < s_.size(); ++i) line += s_[i] == '\n';
        if (at_ >= s_.size()) Fail("truncated", "The JSON text ends early.");
        Fail("invalid_json", "The JSON text is malformed at line " + std::to_string(line) + ": " + what + ".");
    }
    void skip() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t' || s_[at_] == '\n' || s_[at_] == '\r')) ++at_;
    }
    bool take(char c) {
        skip();
        if (at_ < s_.size() && s_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }
    char32_t hex() {
        if (s_.size() - at_ < 4) {
            at_ = s_.size();
            error("");
        }
        char32_t v = 0;
        for (int i = 0; i < 4; ++i, ++at_) {
            const char c = s_[at_];
            const int d = IsDigit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) error("a \\u escape is not hexadecimal");
            v = v * 16 + static_cast<char32_t>(d);
        }
        return v;
    }
    std::string string() {
        if (!take('"')) error("a string is expected");
        std::string out;
        while (true) {
            const auto start = at_;
            while (at_ < s_.size() && s_[at_] != '"' && s_[at_] != '\\' && s_[at_] != '\n') ++at_;
            context_.text(at_ - start);
            out.append(s_.substr(start, at_ - start));
            if (at_ >= s_.size()) error("");
            const char c = s_[at_];
            if (c == '\n') error("a string holds a line break");
            ++at_;
            if (c == '"') return out;
            if (at_ >= s_.size()) error("");
            const char e = s_[at_++];
            switch (e) {
                case '"': case '\\': case '/': out += e; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    char32_t v = hex();
                    if (v >= 0xdc00 && v <= 0xdfff) error("a surrogate is unpaired");
                    if (v >= 0xd800 && v <= 0xdbff) {
                        if (s_.substr(at_, 2) != "\\u") error("a surrogate is unpaired");
                        at_ += 2;
                        const auto low = hex();
                        if (low < 0xdc00 || low > 0xdfff) error("a surrogate is unpaired");
                        v = 0x10000 + ((v - 0xd800) << 10) + (low - 0xdc00);
                    }
                    if (v == 0) error("a string holds a NUL character");
                    AppendUtf8(out, v);
                    break;
                }
                default: error("an escape sequence is unknown");
            }
        }
    }
    Value number() {
        const auto start = at_;
        if (at_ < s_.size() && s_[at_] == '-') ++at_;
        const auto digits = [&] {
            const auto first = at_;
            while (at_ < s_.size() && IsDigit(s_[at_])) ++at_;
            if (first == at_) error("a number has no digits");
            return at_ - first;
        };
        const auto lead = at_;
        const bool zero = lead < s_.size() && s_[lead] == '0';
        if (digits() > 1 && zero) error("a number has a leading zero");
        bool real = false;
        if (at_ < s_.size() && s_[at_] == '.') {
            real = true;
            ++at_;
            digits();
        }
        if (at_ < s_.size() && (s_[at_] == 'e' || s_[at_] == 'E')) {
            real = true;
            ++at_;
            if (at_ < s_.size() && (s_[at_] == '-' || s_[at_] == '+')) ++at_;
            digits();
        }
        const auto* first = s_.data() + start;
        const auto* last = s_.data() + at_;
        if (!real) {
            std::int64_t whole = 0;
            if (std::from_chars(first, last, whole).ec == std::errc{}) return Value::Integer(whole);
            std::uint64_t big = 0;
            if (*first != '-' && std::from_chars(first, last, big).ec == std::errc{}) return Value::Unsigned(big);
        }
        double value = 0;
        if (arken::number_text::FromChars(first, last, value).ec != std::errc{} || !std::isfinite(value)) Fail("invalid_json", "A JSON number is out of range.");
        return Value::Real(value);
    }
    bool word(std::string_view w) {
        if (s_.substr(at_, w.size()) != w) return false;
        at_ += w.size();
        return true;
    }
    Value parse(std::uint32_t depth) {
        if (depth > context_.limits.maximumDepth || depth > models::maximumValueDepth) Fail("nesting_limit", "The JSON values are nested too deeply.");
        context_.node();
        skip();
        if (at_ >= s_.size()) error("");
        const char c = s_[at_];
        if (c == '"') return Value::Text(string());
        if (c == '{') {
            ++at_;
            auto object = Value::Object();
            std::unordered_set<std::string> names;
            if (take('}')) return object;
            do {
                skip();
                auto name = string();
                if (!names.insert(name).second) Fail("duplicate_member", "A JSON object repeats a member name.");
                if (!take(':')) error("a colon is expected");
                auto value = parse(depth + 1);
                object.object.push_back(models::Member{std::move(name), std::move(value)});
            } while (take(','));
            if (!take('}')) error("a comma or a closing brace is expected");
            return object;
        }
        if (c == '[') {
            ++at_;
            auto array = Value::Array();
            if (take(']')) return array;
            do array.array.push_back(parse(depth + 1));
            while (take(','));
            if (!take(']')) error("a comma or a closing bracket is expected");
            return array;
        }
        if (c == '-' || IsDigit(c)) return number();
        if (word("true")) return Value::Boolean(true);
        if (word("false")) return Value::Boolean(false);
        if (word("null")) return Value::Null();
        if (s_.size() - at_ < 5) {
            const auto rest = s_.substr(at_);
            for (const std::string_view w : {"true", "false", "null"})
                if (w.substr(0, rest.size()) == rest) at_ = s_.size();
        }
        error("a value is expected");
    }
    Context& context_;
    std::string_view s_;
    std::size_t at_ = 0;
};

class Writer {
public:
    explicit Writer(Context& context) : context_(context) {}
    std::string out;
    void value(const Value& v, std::uint32_t depth) {
        if (depth > models::maximumValueDepth) Fail("nesting_limit", "The values are nested too deeply.");
        CheckOutput(context_, out.size());
        switch (v.kind) {
            case Kind::null: out += "null"; break;
            case Kind::boolean: out += v.boolean ? "true" : "false"; break;
            case Kind::integer: out += std::to_string(v.integer); break;
            case Kind::unsignedInteger: out += std::to_string(v.unsignedInteger); break;
            case Kind::real: {
                if (!std::isfinite(v.real)) Fail("invalid_number", "JSON cannot represent NaN or an infinity.");
                char buffer[40];
                const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, v.real).ptr;
                const std::string_view text(buffer, static_cast<std::size_t>(end - buffer));
                out += text;
                if (text.find_first_of(".e") == std::string_view::npos) out += ".0";
                break;
            }
            case Kind::text: case Kind::timestamp: string(v.text); break;
            case Kind::bytes: {
                static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                context_.tally.add("bytes_as_base64");
                out += '"';
                for (std::size_t i = 0; i < v.bytes.size(); i += 3) {
                    std::uint32_t n = 0;
                    for (std::size_t k = 0; k < 3; ++k) n = n << 8 | (i + k < v.bytes.size() ? std::to_integer<std::uint32_t>(v.bytes[i + k]) : 0u);
                    for (std::size_t k = 0; k < 4; ++k) out += i + k > v.bytes.size() ? '=' : digits[(n >> (18 - 6 * k)) & 63];
                }
                out += '"';
                break;
            }
            case Kind::array: {
                bool flat = true; // date-parts stay on one line
                for (const auto& one : v.array) flat = flat && one.kind == Kind::integer;
                out += '[';
                for (std::size_t i = 0; i < v.array.size(); ++i) {
                    if (i) out += flat ? ", " : ",";
                    if (!flat) line(depth + 1);
                    value(v.array[i], depth + 1);
                }
                if (!flat) line(depth);
                out += ']';
                break;
            }
            case Kind::object:
                out += '{';
                for (std::size_t i = 0; i < v.object.size(); ++i) {
                    if (i) out += ',';
                    line(depth + 1);
                    string(v.object[i].name);
                    out += ": ";
                    value(v.object[i].value, depth + 1);
                }
                if (!v.object.empty()) line(depth);
                out += '}';
                break;
        }
    }

private:
    void line(std::uint32_t depth) {
        out += '\n';
        out.append(depth * 2, ' ');
    }
    void string(std::string_view s) {
        static constexpr char digits[] = "0123456789abcdef";
        out += '"';
        for (const char c : s) {
            CheckOutput(context_, out.size());
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (c == '\n') out += "\\n";
            else if (c == '\t') out += "\\t";
            else if (c == '\r') out += "\\r";
            else if (static_cast<unsigned char>(c) < 0x20) {
                out += "\\u00";
                out += digits[static_cast<unsigned char>(c) >> 4];
                out += digits[static_cast<unsigned char>(c) & 15];
            } else out += c;
        }
        out += '"';
    }
    Context& context_;
};
}
Value ParseJson(Context& context, std::string_view text) { return Parser(context, text).document(); }
std::string WriteJson(Context& context, const Value& value) {
    Writer writer(context);
    writer.value(value, 0);
    writer.out += '\n';
    return std::move(writer.out);
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
ReadResult ReadCslJson(Bytes source, const Limits& limits) {
    return detail::Reading(source, limits, [](detail::Context& context, std::string_view text) {
        const auto parsed = detail::ParseJson(context, text);
        context.items = 0; // the parsed tree and the normalised copy each have the full value budget
        return detail::NormaliseCsl(context, parsed);
    });
}
WriteResult WriteCslJson(const Value& items, const Limits& limits) {
    return detail::Writing(items, limits, [](detail::Context& context, const Value& normalised) { return detail::WriteJson(context, normalised); });
}
} // namespace arken::fmt::biblio
