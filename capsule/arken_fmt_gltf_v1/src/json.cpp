#include "json.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::gltf::detail {
void Fail(std::string code, std::string message) { throw Failure{std::move(code), std::move(message)}; }

namespace {
[[noreturn]] void Broken() { Fail("invalid_json", "The JSON part of the file has a syntax error."); }
[[noreturn]] void Ended() { Fail("truncated", "The JSON part of the file ends early."); }
[[noreturn]] void WrongType() { Fail("invalid_document", "A property of the glTF document has the wrong type."); }
bool IsDigit(char c) noexcept { return c >= '0' && c <= '9'; }
int Hex(char c) noexcept {
    if (IsDigit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
        return;
    }
    const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    constexpr unsigned lead[] = {0, 0xc0, 0xe0, 0xf0};
    out += static_cast<char>(lead[more] | (c >> (6 * more)));
    for (int i = more - 1; i >= 0; --i) out += static_cast<char>(0x80 | ((c >> (6 * i)) & 0x3f));
}
// Length of the well-formed UTF-8 sequence at the start of `s`, or 0.
std::size_t Utf8Length(std::string_view s) noexcept {
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const auto lead = at(0);
    if (lead < 0x80) return 1;
    const std::size_t length = lead >= 0xc2 && lead < 0xe0 ? 2 : (lead & 0xf0) == 0xe0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
    if (!length || s.size() < length) return 0;
    for (std::size_t i = 1; i < length; ++i)
        if ((at(i) & 0xc0) != 0x80) return 0;
    if ((lead == 0xe0 && at(1) < 0xa0) || (lead == 0xed && at(1) >= 0xa0) || (lead == 0xf0 && at(1) < 0x90) || (lead == 0xf4 && at(1) >= 0x90)) return 0;
    return length;
}
} // namespace

Json::Json(std::string_view text, bool trailingZeros, std::uint64_t maximumValues, std::uint32_t maximumDepth)
    : text_(text), maximumValues_(std::min<std::uint64_t>(maximumValues, 0xfffffffeu)), maximumDepth_(maximumDepth) {
    if (text_.size() >= 0xffffffffu) Fail("limit_exceeded", "The JSON part of the file is larger than this conversion admits.");
    if (trailingZeros)
        while (!text_.empty() && text_.back() == '\0') text_.remove_suffix(1);
    if (text_.starts_with("\xef\xbb\xbf")) at_ = 3;
    space();
    if (peek() != '{') Fail("invalid_json", "The file does not hold a glTF JSON object.");
    parse(0);
    space();
    if (at_ != text_.size()) Broken();
}
void Json::space() noexcept {
    while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\n' || text_[at_] == '\r' || text_[at_] == '\t')) ++at_;
}
char Json::peek() const {
    if (at_ >= text_.size()) Ended();
    return text_[at_];
}
void Json::scanString(std::uint32_t& begin, std::uint32_t& size) {
    if (peek() != '"') Broken();
    begin = static_cast<std::uint32_t>(++at_);
    for (;;) {
        const char c = peek();
        if (c == '"') break;
        if (static_cast<unsigned char>(c) < 0x20) Broken();
        ++at_;
        if (c != '\\') continue;
        const char escape = peek();
        ++at_;
        if (escape == 'u') {
            for (int i = 0; i < 4; ++i, ++at_)
                if (Hex(peek()) < 0) Broken();
        } else if (std::string_view("\"\\/bfnrt").find(escape) == std::string_view::npos) {
            Broken();
        }
    }
    size = static_cast<std::uint32_t>(at_ - begin);
    ++at_;
}
void Json::scanNumber() {
    const auto digits = [&] {
        if (!IsDigit(peek())) Broken();
        while (at_ < text_.size() && IsDigit(text_[at_])) ++at_;
    };
    if (peek() == '-') ++at_;
    if (peek() == '0') ++at_;
    else digits();
    if (at_ < text_.size() && text_[at_] == '.') {
        ++at_;
        digits();
    }
    if (at_ < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
        ++at_;
        if (peek() == '+' || peek() == '-') ++at_;
        digits();
    }
}
Json::Ref Json::parse(std::uint32_t depth) {
    if (values_.size() >= maximumValues_) Fail("limit_exceeded", "The glTF document has more JSON values than this conversion admits.");
    const auto self = static_cast<Ref>(values_.size());
    values_.emplace_back();
    const char c = peek();
    Value value;
    value.begin = static_cast<std::uint32_t>(at_);
    if (c == '{' || c == '[') {
        if (depth >= maximumDepth_) Fail("limit_exceeded", "The glTF document is nested deeper than this conversion admits.");
        const bool object = c == '{';
        const char close = object ? '}' : ']';
        value.type = object ? Type::object : Type::array;
        ++at_;
        space();
        Ref last = 0;
        if (peek() != close) {
            for (;;) {
                std::uint32_t keyBegin = 0, keySize = 0;
                if (object) {
                    scanString(keyBegin, keySize);
                    space();
                    if (peek() != ':') Broken();
                    ++at_;
                    space();
                }
                const auto child = parse(depth + 1);
                if (const auto name = text_.substr(keyBegin, keySize); object && name.find('\\') != std::string_view::npos) {
                    keyBegin = static_cast<std::uint32_t>(escapedKeys_.size());
                    escapedKeys_.push_back(unescape(name));
                    values_[child].keyEscaped = true;
                }
                values_[child].keyBegin = keyBegin;
                values_[child].keySize = keySize;
                if (last) values_[last].next = child;
                else value.child = child;
                last = child;
                ++value.count;
                space();
                if (peek() == close) break;
                if (peek() != ',') Broken();
                ++at_;
                space();
            }
        }
        ++at_;
    } else if (c == '"') {
        value.type = Type::string;
        scanString(value.begin, value.size);
    } else if (c == '-' || IsDigit(c)) {
        value.type = Type::number;
        scanNumber();
    } else {
        value.type = c == 'n' ? Type::null : Type::boolean;
        const std::string_view word = c == 'n' ? "null" : c == 't' ? "true" : "false";
        for (const char expected : word) {
            if (peek() != expected) Broken();
            ++at_;
        }
    }
    if (value.type != Type::string) value.size = static_cast<std::uint32_t>(at_ - value.begin);
    values_[self] = value;
    if (value.type == Type::object) uniqueKeys(self);
    return self;
}
void Json::uniqueKeys(Ref object) {
    if (count(object) < 2) return;
    std::vector<std::string_view> keys;
    keys.reserve(count(object));
    for (Ref v = first(object); v; v = next(v)) keys.push_back(key(v));
    std::sort(keys.begin(), keys.end());
    if (std::adjacent_find(keys.begin(), keys.end()) != keys.end()) Fail("invalid_json", "A JSON object in the file repeats a key.");
}
Json::Ref Json::find(Ref object, std::string_view name) const noexcept {
    if (type(object) != Type::object) return 0;
    for (Ref v = first(object); v; v = next(v))
        if (key(v) == name) return v;
    return 0;
}
Json::Ref Json::member(Ref object, std::string_view name, Type expected) const {
    const auto v = find(object, name);
    if (v && type(v) != expected) WrongType();
    return v;
}
std::vector<Json::Ref> Json::elements(Ref object, std::string_view name, Type elementType) const {
    std::vector<Ref> list;
    const auto array = member(object, name, Type::array);
    if (!array) return list;
    list.reserve(count(array));
    for (Ref v = first(array); v; v = next(v)) {
        if (type(v) != elementType) WrongType();
        list.push_back(v);
    }
    return list;
}
double Json::number(Ref v) const {
    if (type(v) != Type::number) WrongType();
    const auto token = raw(v);
    double value = 0;
    const auto parsed = arken::number_text::FromChars(token.data(), token.data() + token.size(), value);
    if (parsed.ec == std::errc::result_out_of_range) {
        // Too small for a double is zero. Without an exponent that takes a leading "0.".
        const auto exponent = token.find_first_of("eE");
        const bool small = exponent != std::string_view::npos ? token.substr(exponent + 1).starts_with('-')
                                                              : token.starts_with("0.") || token.starts_with("-0.");
        if (small) return 0.0;
    }
    if (parsed.ec != std::errc{} || !std::isfinite(value)) Fail("invalid_document", "A number in the glTF document is out of range.");
    return value;
}
std::uint64_t Json::integer(Ref v) const {
    const double value = number(v);
    if (!(value >= 0) || value > 9007199254740992.0 || value != std::floor(value))
        Fail("invalid_document", "A property of the glTF document must be a whole number that is not negative.");
    return static_cast<std::uint64_t>(value);
}
std::uint64_t Json::integer(Ref object, std::string_view name, std::uint64_t absent) const {
    const auto v = find(object, name);
    return v ? integer(v) : absent;
}
std::string Json::string(Ref v) const {
    if (type(v) != Type::string) WrongType();
    return unescape(raw(v));
}
std::string Json::unescape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    const auto unit = [&](std::size_t at) {
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < 4; ++i) value = value * 16 + static_cast<std::uint32_t>(Hex(text[at + i]));
        return value;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\') {
            out += text[i];
            continue;
        }
        const char escape = text[++i]; // the scanner proved that every escape is complete
        if (escape == 'u') {
            auto code = unit(i + 1);
            i += 4;
            if (code >= 0xd800 && code < 0xdc00 && text.substr(i + 1).starts_with("\\u")) {
                const auto low = unit(i + 3);
                if (low >= 0xdc00 && low < 0xe000) {
                    code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                    i += 6;
                }
            }
            AppendUtf8(out, code >= 0xd800 && code < 0xe000 ? 0xfffd : code);
        } else {
            constexpr std::string_view from = "bfnrt", to = "\b\f\n\r\t";
            const auto at = from.find(escape);
            out += at == std::string_view::npos ? escape : to[at];
        }
    }
    return out;
}

std::string CleanName(std::string_view name, bool& changed) {
    std::string clean;
    for (std::size_t i = 0; i < name.size() && clean.size() < 256;) {
        const auto length = Utf8Length(name.substr(i));
        const auto c = static_cast<unsigned char>(name[i]);
        if (!length) clean += '?';
        else if (c < 0x20 || c == 0x7f) clean += ' ';
        else clean += name.substr(i, length);
        i += length ? length : 1;
    }
    const auto begin = std::min(clean.find_first_not_of(' '), clean.size());
    clean.erase(0, begin);
    if (clean.size() > 200) {
        std::size_t cut = 200;
        while ((static_cast<unsigned char>(clean[cut]) & 0xc0) == 0x80) --cut;
        clean.resize(cut);
    }
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    changed = clean != name;
    return clean;
}
} // namespace arken::fmt::gltf::detail
