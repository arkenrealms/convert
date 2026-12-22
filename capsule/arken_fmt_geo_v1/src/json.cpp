#include "arken_fmt_geo_v1/geo_support.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <cmath>

// Text, number and JSON helpers.
namespace arken::fmt::geo::detail {
std::string_view Trim(std::string_view text) noexcept {
    while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1);
    return text;
}

bool ValidUtf8(std::string_view text) noexcept {
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    for (std::size_t i = 0; i < text.size();) {
        const unsigned lead = at(i);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        const std::size_t extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
        if (lead < 0xC2 || lead > 0xF4 || text.size() - i <= extra) return false;
        const unsigned second = at(i + 1);
        if ((lead == 0xE0 && second < 0xA0) || (lead == 0xED && second > 0x9F) || (lead == 0xF0 && second < 0x90)
            || (lead == 0xF4 && second > 0x8F))
            return false;
        for (std::size_t k = 1; k <= extra; ++k)
            if ((at(i + k) & 0xC0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto byte = [&](std::uint32_t b) { out.push_back(static_cast<char>(static_cast<unsigned char>(b))); };
    if (c < 0x80) {
        byte(c);
    } else if (c < 0x800) {
        byte(0xC0 | (c >> 6));
        byte(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        byte(0xE0 | (c >> 12));
        byte(0x80 | ((c >> 6) & 0x3F));
        byte(0x80 | (c & 0x3F));
    } else {
        byte(0xF0 | (c >> 18));
        byte(0x80 | ((c >> 12) & 0x3F));
        byte(0x80 | ((c >> 6) & 0x3F));
        byte(0x80 | (c & 0x3F));
    }
}

const Value* Find(const Value& object, std::string_view name) noexcept {
    if (object.kind != ValueKind::object) return nullptr;
    for (const auto& member : object.object)
        if (member.name == name) return &member.value;
    return nullptr;
}
double NumberOf(const Value& v) noexcept {
    if (v.kind == ValueKind::integer) return static_cast<double>(v.integer);
    if (v.kind == ValueKind::unsignedInteger) return static_cast<double>(v.unsignedInteger);
    return v.real;
}
void Put(Value& object, std::string name, Value value) {
    object.object.push_back(Member{std::move(name), std::move(value)});
}

namespace {
// A decimal literal whose value does not fit a double: too large, or so small that it is zero.
bool Underflows(std::string_view literal) noexcept {
    std::int64_t exponent = 0;
    const auto e = literal.find_first_of("eE");
    if (e != std::string_view::npos) {
        auto digits = literal.substr(e + 1);
        const bool negative = !digits.empty() && digits.front() == '-';
        if (!digits.empty() && (digits.front() == '-' || digits.front() == '+')) digits.remove_prefix(1);
        for (const char c : digits)
            if (exponent < 1'000'000'000'000) exponent = exponent * 10 + (c - '0');
        if (negative) exponent = -exponent;
        literal = literal.substr(0, e);
    }
    std::int64_t magnitude = 0;
    bool point = false, significant = false;
    for (const char c : literal) {
        if (c == '.') {
            point = true;
        } else if (c >= '0' && c <= '9') {
            if (c != '0') significant = true;
            if (significant && !point) ++magnitude;
            if (!significant && point) --magnitude;
        }
    }
    return !significant || magnitude + exponent < 0;
}
// `literal` already matches the number grammar.
double LiteralToDouble(std::string_view literal) {
    double value = 0;
    const auto parsed = arken::number_text::FromChars(literal.data(), literal.data() + literal.size(), value);
    if (parsed.ec == std::errc::result_out_of_range) {
        if (!Underflows(literal)) return HUGE_VAL;
        return literal.front() == '-' ? -0.0 : 0.0;
    }
    return value;
}
std::string ShortestNumber(double value) {
    char buffer[64];
    const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
    std::string text(buffer, end);
    if (text.find_first_of(".e") == std::string::npos) text += ".0";
    return text;
}

class Parser {
public:
    Parser(std::string_view text, Budget& budget, Counts& counts) : text_(text), budget_(budget), counts_(counts) {}
    Value document(std::uint32_t depth) {
        auto value = parse(depth);
        space();
        if (at_ != text_.size())
            Fail("invalid_json", "Data follows the JSON value. Newline-delimited GeoJSON and GeoJSON text sequences are not supported.");
        return value;
    }

private:
    [[noreturn]] static void Truncated() { Fail("truncated", "The JSON text ends too early."); }
    void space() {
        while (at_ < text_.size() && IsSpace(text_[at_])) ++at_;
    }
    char peek() {
        if (at_ >= text_.size()) Truncated();
        return text_[at_];
    }
    void word(std::string_view expected) {
        const auto rest = text_.substr(at_, expected.size());
        if (rest != expected) {
            if (at_ + rest.size() == text_.size() && expected.starts_with(rest)) Truncated();
            Fail("invalid_json", "The file is not valid JSON.");
        }
        at_ += expected.size();
    }
    std::uint32_t hex4() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i, ++at_) {
            const char c = peek();
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0) Fail("invalid_json", "A JSON string holds a malformed escape.");
            value = value * 16 + static_cast<std::uint32_t>(digit);
        }
        return value;
    }
    std::string string() {
        ++at_; // the opening quote
        std::size_t close = at_;
        while (close < text_.size() && text_[close] != '"') close += text_[close] == '\\' ? 2 : 1;
        if (close >= text_.size()) Truncated();
        budget_.take(0, close - at_);
        std::string out;
        out.reserve(close - at_);
        while (at_ < close) {
            const char c = text_[at_++];
            if (static_cast<unsigned char>(c) < 0x20) Fail("invalid_json", "A JSON string holds an unescaped control character.");
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            switch (text_[at_++]) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    auto code = hex4();
                    if (code >= 0xD800 && code < 0xDC00 && text_.substr(at_, 2) == "\\u") {
                        at_ += 2;
                        const auto low = hex4();
                        if (low < 0xDC00 || low > 0xDFFF) Fail("invalid_text", "A JSON string holds an unpaired surrogate.");
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    } else if (code >= 0xD800 && code < 0xE000) {
                        Fail("invalid_text", "A JSON string holds an unpaired surrogate.");
                    }
                    AppendUtf8(out, code);
                    break;
                }
                default: Fail("invalid_json", "A JSON string holds a malformed escape.");
            }
        }
        at_ = close + 1;
        return out;
    }
    void digits() {
        if (const char c = peek(); c < '0' || c > '9') Fail("invalid_json", "The file holds a malformed number.");
        while (at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '9') ++at_;
    }
    Value number() {
        const auto start = at_;
        if (peek() == '-') ++at_;
        const auto first = at_;
        digits();
        if (text_[first] == '0' && at_ - first > 1) Fail("invalid_json", "The file holds a number with a leading zero.");
        bool whole = true;
        if (at_ < text_.size() && text_[at_] == '.') {
            whole = false;
            ++at_;
            digits();
        }
        if (at_ < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
            whole = false;
            ++at_;
            if (peek() == '+' || peek() == '-') ++at_;
            digits();
        }
        const auto literal = text_.substr(start, at_ - start);
        const auto* const begin = literal.data();
        const auto* const end = begin + literal.size();
        if (whole && literal != "-0") {
            std::int64_t integer = 0;
            if (std::from_chars(begin, end, integer).ec == std::errc{}) return Value::Integer(integer);
            std::uint64_t large = 0;
            if (literal.front() != '-' && std::from_chars(begin, end, large).ec == std::errc{}) return Value::Unsigned(large);
            counts_.add("integers_rounded");
        }
        const double value = LiteralToDouble(literal);
        if (!std::isfinite(value)) Fail("number_range", "The file holds a number that a 64-bit float cannot represent.");
        return Value::Real(value);
    }
    void uniqueNames(const Value& object) {
        const auto& members = object.object;
        bool repeated = false;
        if (members.size() <= 16) {
            for (std::size_t i = 1; i < members.size(); ++i)
                for (std::size_t k = 0; k < i; ++k) repeated = repeated || members[i].name == members[k].name;
        } else {
            std::unordered_set<std::string_view> seen;
            seen.reserve(members.size());
            for (const auto& member : members) repeated = !seen.insert(member.name).second || repeated;
        }
        if (repeated) Fail("duplicate_name", "A JSON object repeats a member name.");
    }
    Value parse(std::uint32_t depth) {
        if (depth >= models::maximumValueDepth) Fail("limit_exceeded", "The JSON is nested more deeply than this conversion admits.");
        budget_.take(1);
        space();
        switch (peek()) {
            case '{': {
                ++at_;
                auto object = Value::Object();
                space();
                if (peek() == '}') {
                    ++at_;
                    return object;
                }
                for (;;) {
                    space();
                    if (peek() != '"') Fail("invalid_json", "A JSON object member has no quoted name.");
                    auto name = string();
                    space();
                    if (peek() != ':') Fail("invalid_json", "A JSON object member has no value.");
                    ++at_;
                    auto value = parse(depth + 1);
                    object.object.push_back(Member{std::move(name), std::move(value)});
                    space();
                    const char next = peek();
                    ++at_;
                    if (next == '}') break;
                    if (next != ',') Fail("invalid_json", "JSON object members are not separated by commas.");
                }
                uniqueNames(object);
                return object;
            }
            case '[': {
                ++at_;
                auto array = Value::Array();
                space();
                if (peek() == ']') {
                    ++at_;
                    return array;
                }
                for (;;) {
                    array.array.push_back(parse(depth + 1));
                    space();
                    const char next = peek();
                    ++at_;
                    if (next == ']') return array;
                    if (next != ',') Fail("invalid_json", "JSON array elements are not separated by commas.");
                }
            }
            case '"': return Value::Text(string());
            case 't': word("true"); return Value::Boolean(true);
            case 'f': word("false"); return Value::Boolean(false);
            case 'n': word("null"); return Value::Null();
            default: break;
        }
        if (peek() != '-' && (peek() < '0' || peek() > '9')) Fail("invalid_json", "The file is not valid JSON.");
        return number();
    }

    std::string_view text_;
    Budget& budget_;
    Counts& counts_;
    std::size_t at_ = 0;
};

std::string Base64(const std::vector<std::byte>& bytes) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        std::uint32_t group = 0;
        for (std::size_t k = 0; k < 3; ++k)
            group = (group << 8) | (i + k < bytes.size() ? std::to_integer<std::uint32_t>(bytes[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k)
            out.push_back(i + k > bytes.size() ? '=' : alphabet[(group >> (18 - 6 * k)) & 63]);
    }
    return out;
}
void WriteString(std::string_view text, Output& out) {
    out.put('"');
    std::size_t plain = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        out.put(text.substr(plain, i - plain));
        plain = i + 1;
        static constexpr char hex[] = "0123456789abcdef";
        const char escape[] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
        switch (c) {
            case '"': out.put("\\\""); break;
            case '\\': out.put("\\\\"); break;
            case '\n': out.put("\\n"); break;
            case '\r': out.put("\\r"); break;
            case '\t': out.put("\\t"); break;
            default: out.put(std::string_view(escape, sizeof escape)); break;
        }
    }
    out.put(text.substr(plain));
    out.put('"');
}
bool AllScalars(const Value& array) noexcept {
    return std::none_of(array.array.begin(), array.array.end(),
        [](const Value& v) { return v.kind == ValueKind::array || v.kind == ValueKind::object; });
}
void Write(const Value& v, Output& out, Counts& counts, bool pretty, std::uint32_t depth) {
    if (depth >= models::maximumValueDepth) Fail("limit_exceeded", "The data is nested more deeply than this conversion admits.");
    const auto line = [&](std::uint32_t level) {
        out.put('\n');
        for (std::uint32_t i = 0; i < level; ++i) out.put("  ");
    };
    switch (v.kind) {
        case ValueKind::null: out.put("null"); return;
        case ValueKind::boolean: out.put(v.boolean ? "true" : "false"); return;
        case ValueKind::integer: out.put(std::to_string(v.integer)); return;
        case ValueKind::unsignedInteger: out.put(std::to_string(v.unsignedInteger)); return;
        case ValueKind::real:
            if (!std::isfinite(v.real)) Fail("number_range", "The data holds a NaN or infinite number, which JSON cannot represent.");
            out.put(ShortestNumber(v.real));
            return;
        case ValueKind::text:
        case ValueKind::timestamp: WriteString(v.text, out); return;
        case ValueKind::bytes:
            counts.add("bytes_as_base64");
            WriteString(Base64(v.bytes), out);
            return;
        case ValueKind::array: {
            const bool broken = pretty && !AllScalars(v);
            out.put('[');
            for (std::size_t i = 0; i < v.array.size(); ++i) {
                if (i) out.put(pretty && !broken ? ", " : ",");
                if (broken) line(depth + 1);
                Write(v.array[i], out, counts, pretty, depth + 1);
            }
            if (broken) line(depth);
            out.put(']');
            return;
        }
        case ValueKind::object:
            out.put('{');
            for (std::size_t i = 0; i < v.object.size(); ++i) {
                if (i) out.put(',');
                if (pretty) line(depth + 1);
                WriteString(v.object[i].name, out);
                out.put(pretty ? ": " : ":");
                Write(v.object[i].value, out, counts, pretty, depth + 1);
            }
            if (pretty && !v.object.empty()) line(depth);
            out.put('}');
            return;
    }
}
} // namespace

std::optional<double> ParseReal(std::string_view text) noexcept {
    text = Trim(text);
    if (!text.empty() && text.front() == '+') {
        text.remove_prefix(1);
        if (!text.empty() && text.front() == '-') return std::nullopt;
    }
    // Validate the grammar first: from_chars also admits "inf" and "nan".
    std::size_t i = !text.empty() && text.front() == '-' ? 1 : 0, digits = 0;
    const auto run = [&] {
        const auto start = i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
        return i - start;
    };
    digits = run();
    if (i < text.size() && text[i] == '.') {
        ++i;
        digits += run();
    }
    if (!digits) return std::nullopt;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
        if (!run()) return std::nullopt;
    }
    if (i != text.size()) return std::nullopt;
    const double value = LiteralToDouble(text);
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}
std::optional<std::int64_t> ParseInteger(std::string_view text) noexcept {
    text = Trim(text);
    if (text.size() > 1 && text.front() == '+' && text[1] != '-') text.remove_prefix(1);
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

// RFC 3339 / xsd:dateTime: YYYY-MM-DDThh:mm:ss[.f][Z|+hh:mm], optionally the bare date.
bool IsDateTime(std::string_view t, bool requireTime) noexcept {
    const auto number = [&](std::size_t at, std::size_t count, int low, int high) {
        int value = 0;
        if (t.size() < at + count) return false;
        for (std::size_t i = at; i < at + count; ++i) {
            if (t[i] < '0' || t[i] > '9') return false;
            value = value * 10 + (t[i] - '0');
        }
        return value >= low && value <= high;
    };
    if (!number(0, 4, 0, 9999) || t.size() < 10 || t[4] != '-' || t[7] != '-' || !number(5, 2, 1, 12)) return false;
    const int year = (t[0] - '0') * 1000 + (t[1] - '0') * 100 + (t[2] - '0') * 10 + (t[3] - '0');
    const int month = (t[5] - '0') * 10 + (t[6] - '0');
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    const int days = month == 2 ? (leap ? 29 : 28) : month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
    if (!number(8, 2, 1, days)) return false;
    if (t.size() == 10) return !requireTime;
    if (t.size() < 19 || t[10] != 'T' || t[13] != ':' || t[16] != ':' || !number(11, 2, 0, 23) || !number(14, 2, 0, 59)
        || !number(17, 2, 0, 60))
        return false;
    std::size_t i = 19;
    if (i < t.size() && t[i] == '.') {
        const auto start = ++i;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i;
        if (i == start) return false;
    }
    if (i == t.size()) return true;
    if (t[i] == 'Z') return i + 1 == t.size();
    return (t[i] == '+' || t[i] == '-') && t.size() == i + 6 && t[i + 3] == ':' && number(i + 1, 2, 0, 23) && number(i + 4, 2, 0, 59);
}

std::string FixedNumber(double value) {
    char buffer[1200]; // the smallest subnormal needs about 1080 characters
    return std::string(buffer, arken::number_text::ToChars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed).ptr);
}

Value ParseJson(std::string_view text, Budget& budget, Counts& counts, std::uint32_t depth) { return Parser(text, budget, counts).document(depth); }
void WriteJson(const Value& value, Output& out, Counts& counts, bool pretty) { Write(value, out, counts, pretty, 0); }
std::string ScalarText(const Value& v, std::uint64_t maximum, Counts& counts) {
    if (v.kind == ValueKind::text || v.kind == ValueKind::timestamp) return v.text;
    if (v.kind == ValueKind::bytes) {
        counts.add("bytes_as_base64");
        return Base64(v.bytes);
    }
    Output out(maximum);
    Write(v, out, counts, false, 0);
    return out.text();
}
} // namespace arken::fmt::geo::detail
