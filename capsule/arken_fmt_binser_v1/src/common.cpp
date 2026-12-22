#include "common.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <cmath>
#include <numeric>

namespace arken::fmt::binser::detail {
namespace {
constexpr std::size_t maximumCompositeKeyText = 64 * 1024;

std::int64_t DaysFromCivil(std::int64_t year, unsigned month, unsigned day) {
    year -= month <= 2;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const auto yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy = (153 * (month + (month > 2 ? -3u : 9u)) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}
void Digits(std::string& out, std::uint64_t value, unsigned width) {
    char buffer[20];
    for (unsigned i = 0; i < width; ++i) {
        buffer[width - 1 - i] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
    out.append(buffer, width);
}
std::string RealText(double value) {
    char buffer[64];
    const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
    std::string text(buffer, end);
    if (text.find_first_not_of("-0123456789") == std::string::npos) text += ".0"; // never collides with an integer key
    return text;
}
void Quote(std::string& out, std::string_view text) {
    static constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (const char c : text) {
        if (out.size() > maximumCompositeKeyText) break; // reported by the caller
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (u < 0x20) { out += "\\u00"; out += hex[u >> 4]; out += hex[u & 15]; }
        else out += c;
    }
    out += '"';
}
void CompositeText(std::string& out, const Value& value) {
    if (out.size() > maximumCompositeKeyText) Fail("key_limit", "An array or map used as a key is too large to become a text key.");
    bool first = true;
    switch (value.kind) {
        case ValueKind::null: out += "null"; break;
        case ValueKind::boolean: out += value.boolean ? "true" : "false"; break;
        case ValueKind::integer: out += std::to_string(value.integer); break;
        case ValueKind::unsignedInteger: out += std::to_string(value.unsignedInteger); break;
        case ValueKind::real: out += RealText(value.real); break;
        case ValueKind::text: case ValueKind::timestamp: Quote(out, value.text); break;
        case ValueKind::bytes:
            if (value.bytes.size() > maximumCompositeKeyText) Fail("key_limit", "An array or map used as a key is too large to become a text key.");
            Quote(out, Base64Url(value.bytes));
            break;
        case ValueKind::array:
            out += '[';
            for (const auto& item : value.array) {
                if (!first) out += ',';
                first = false;
                CompositeText(out, item);
            }
            out += ']';
            break;
        case ValueKind::object:
            out += '{';
            for (const auto& member : value.object) {
                if (!first) out += ',';
                first = false;
                Quote(out, member.name);
                out += ':';
                CompositeText(out, member.value);
            }
            out += '}';
            break;
    }
}
// Indices of `members` ordered by name, equal names in source order.
std::vector<std::uint32_t> ByName(const std::vector<Member>& members) {
    std::vector<std::uint32_t> order(members.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        const int c = members[a].name.compare(members[b].name);
        return c < 0 || (c == 0 && a < b);
    });
    return order;
}
void CheckText(std::string_view text) {
    if (!ValidUtf8(std::as_bytes(std::span(text)))) Fail("invalid_utf8", "The data holds text that is not valid UTF-8.");
}
void CheckNode(const Value& value, const Limits& limits, std::uint32_t depth, std::uint64_t& count) {
    if (++count > limits.maximumItems) Fail("item_limit", "The data holds more values than this conversion admits.");
    if (value.kind == ValueKind::text || value.kind == ValueKind::timestamp) return CheckText(value.text);
    if (value.kind != ValueKind::array && value.kind != ValueKind::object) return;
    if (depth >= limits.maximumDepth) Fail("depth_limit", "The values are nested more deeply than this conversion admits.");
    for (const auto& item : value.array) CheckNode(item, limits, depth + 1, count);
    for (const auto& member : value.object) {
        CheckText(member.name);
        CheckNode(member.value, limits, depth + 1, count);
    }
    if (value.object.size() > 1) {
        const auto order = ByName(value.object);
        for (std::size_t i = 1; i < order.size(); ++i)
            if (value.object[order[i - 1]].name == value.object[order[i]].name)
                Fail("duplicate_key", "An object holds the same name twice.");
    }
}
} // namespace

void Fail(const char* code, const char* message) { throw Reject{{code, message}}; }

void Counters::add(std::string_view name, std::uint64_t amount) {
    for (auto& [known, count] : counts_)
        if (known == name) { count += amount; return; }
    counts_.emplace_back(name, amount);
}
registry::Report Counters::report() const {
    registry::Report result;
    for (const auto& [name, count] : counts_) result.emplace_back(std::string(name), std::to_string(count));
    return result;
}

std::uint8_t Source::peek() const {
    if (atEnd()) Fail("truncated", "The file ends before its data does.");
    return std::to_integer<std::uint8_t>(bytes_[at_]);
}
std::uint8_t Source::u8() {
    const auto value = peek();
    ++at_;
    return value;
}
Bytes Source::take(std::uint64_t count) {
    if (count > remaining()) Fail("truncated", "The file ends before its data does.");
    const auto part = bytes_.subspan(at_, static_cast<std::size_t>(count));
    at_ += part.size();
    return part;
}
std::uint64_t Source::big(unsigned width) {
    std::uint64_t value = 0;
    for (const auto b : take(width)) value = (value << 8) | std::to_integer<std::uint8_t>(b);
    return value;
}
std::uint64_t Source::little(unsigned width) {
    std::uint64_t value = 0;
    unsigned shift = 0;
    for (const auto b : take(width)) {
        value |= std::uint64_t{std::to_integer<std::uint8_t>(b)} << shift;
        shift += 8;
    }
    return value;
}

void Builder::items(std::uint64_t count, std::uint64_t each) {
    if (count > limits.maximumItems - items_) Fail("item_limit", "The file holds more values than this conversion admits.");
    items_ += count;
    if (each && count > limits.maximumModelBytes / each) Fail("model_limit", "The decoded data is larger than this conversion admits.");
    memory(count * each);
}
void Builder::memory(std::uint64_t bytes) {
    if (bytes > limits.maximumModelBytes - memory_) Fail("model_limit", "The decoded data is larger than this conversion admits.");
    memory_ += bytes;
}
void Builder::level(std::uint32_t depth) {
    if (depth > limits.maximumDepth) Fail("depth_limit", "The values are nested more deeply than this conversion admits.");
    deepest_ = std::max(deepest_, depth);
}
std::string Builder::text(Bytes bytes, const char* what) {
    memory(bytes.size());
    if (!ValidUtf8(bytes)) {
        if (std::string_view(what) == "name") Fail("invalid_utf8", "A name is not valid UTF-8.");
        Fail("invalid_utf8", "A text value is not valid UTF-8.");
    }
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}
Value Builder::bytesValue(Bytes bytes) {
    memory(bytes.size());
    return Value::Bytes(std::vector<std::byte>(bytes.begin(), bytes.end()));
}
void Builder::put(Value& object, std::string_view name, Value value) {
    items(1, sizeof(Member));
    object.object.push_back(Member{std::string(name), std::move(value)});
}
std::string Builder::keyText(const Value& key) {
    if (options.rejectNonTextKeys) Fail("non_text_key", "A map key is not text; non_text_keys=stringify turns such keys into text.");
    counters.add("keys_stringified");
    std::string text;
    if (key.kind == ValueKind::text || key.kind == ValueKind::timestamp) text = key.text;
    else if (key.kind == ValueKind::bytes) {
        memory(key.bytes.size() / 3 * 4 + 4);
        return Base64Url(key.bytes);
    } else CompositeText(text, key);
    if (text.size() > maximumCompositeKeyText && (key.kind == ValueKind::array || key.kind == ValueKind::object))
        Fail("key_limit", "An array or map used as a key is too large to become a text key.");
    memory(text.size());
    return text;
}
void Builder::finishObject(std::vector<Member>& members) {
    if (members.size() < 2) return;
    const auto order = ByName(members);
    std::vector<std::uint32_t> removed;
    for (std::size_t i = 1; i < order.size(); ++i) {
        if (members[order[i - 1]].name != members[order[i]].name) continue;
        if (options.duplicates == Duplicates::reject)
            Fail("duplicate_key", "A map holds the same name twice (after non-text keys became text); duplicate_keys selects which one to keep.");
        // Equal names are in source order, so dropping the earlier (or later) of each pair keeps one.
        removed.push_back(options.duplicates == Duplicates::last ? order[i - 1] : order[i]);
    }
    if (removed.empty()) return;
    counters.add("duplicate_keys_dropped", removed.size());
    std::sort(removed.begin(), removed.end());
    std::size_t next = 0, to = 0;
    for (std::size_t from = 0; from < members.size(); ++from) {
        if (next < removed.size() && removed[next] == from) { ++next; continue; }
        if (to != from) members[to] = std::move(members[from]);
        ++to;
    }
    members.resize(to);
}

void Sink::big(std::uint64_t value, unsigned width) {
    room(width);
    for (unsigned i = width; i-- > 0;) bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
}
void Sink::little(std::uint64_t value, unsigned width) {
    room(width);
    for (unsigned i = 0; i < width; ++i) bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
}

bool ValidUtf8(Bytes bytes) noexcept {
    const auto at = [&](std::size_t i) { return std::to_integer<std::uint8_t>(bytes[i]); };
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = at(i);
        if (lead < 0x80) { ++i; continue; }
        const std::size_t length = lead >= 0xc2 && lead <= 0xdf ? 2 : lead >= 0xe0 && lead <= 0xef ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        if (!length || bytes.size() - i < length) return false;
        const auto second = at(i + 1);
        if (second < (lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80) || second > (lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf)) return false;
        for (std::size_t k = 2; k < length; ++k)
            if ((at(i + k) & 0xc0) != 0x80) return false;
        i += length;
    }
    return true;
}
std::string Base64Url(Bytes bytes) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(bytes.size() / 3 * 4 + 4);
    std::uint32_t bits = 0;
    unsigned have = 0;
    for (const auto b : bytes) {
        bits = ((bits << 8) | std::to_integer<std::uint8_t>(b)) & 0xffff;
        have += 8;
        while (have >= 6) { have -= 6; out += alphabet[(bits >> have) & 63]; }
    }
    if (have) out += alphabet[(bits << (6 - have)) & 63];
    return out;
}
bool Base64Decode(std::string_view text, std::vector<std::byte>& out) {
    if (text.size() % 4) return false;
    std::size_t padding = 0;
    while (padding < 2 && !text.empty() && text.back() == '=') { text.remove_suffix(1); ++padding; }
    std::uint32_t bits = 0;
    unsigned have = 0;
    for (const char c : text) {
        std::uint32_t digit = 0;
        if (c >= 'A' && c <= 'Z') digit = static_cast<std::uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z') digit = static_cast<std::uint32_t>(c - 'a' + 26);
        else if (c >= '0' && c <= '9') digit = static_cast<std::uint32_t>(c - '0' + 52);
        else if (c == '+') digit = 62;
        else if (c == '/') digit = 63;
        else return false;
        bits = ((bits << 6) | digit) & 0xffff;
        have += 6;
        if (have >= 8) { have -= 8; out.push_back(static_cast<std::byte>((bits >> have) & 0xff)); }
    }
    return (bits & ((1u << have) - 1)) == 0;
}

std::string FormatDate(std::int64_t days) {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = static_cast<unsigned>(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const unsigned day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t year = static_cast<std::int64_t>(yoe) + era * 400 + (month <= 2);
    std::string out;
    Digits(out, static_cast<std::uint64_t>(year), 4);
    out += '-'; Digits(out, month, 2);
    out += '-'; Digits(out, day, 2);
    return out;
}
std::string FormatInstant(Instant instant) {
    std::int64_t days = instant.seconds / 86400, rest = instant.seconds % 86400;
    if (rest < 0) { rest += 86400; --days; }
    std::string out = FormatDate(days);
    const auto second = static_cast<std::uint64_t>(rest);
    out += 'T'; Digits(out, second / 3600, 2);
    out += ':'; Digits(out, second / 60 % 60, 2);
    out += ':'; Digits(out, second % 60, 2);
    if (instant.nanoseconds) {
        out += '.';
        Digits(out, instant.nanoseconds, 9);
        while (out.back() == '0') out.pop_back();
    }
    out += 'Z';
    return out;
}
ParsedTime ParseTime(std::string_view text) {
    ParsedTime result;
    std::size_t at = 0;
    const auto number = [&](unsigned width, unsigned& out) {
        if (text.size() - at < width) return false;
        out = 0;
        for (unsigned i = 0; i < width; ++i) {
            const char c = text[at + i];
            if (c < '0' || c > '9') return false;
            out = out * 10 + static_cast<unsigned>(c - '0');
        }
        at += width;
        return true;
    };
    const auto mark = [&](char c) { return at < text.size() && text[at] == c ? (++at, true) : false; };
    const auto finish = [&](TimeShape shape) { result.shape = shape; return result; };
    unsigned year = 0, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    const bool dated = text.size() >= 5 && text[4] == '-';
    if (dated) {
        if (!number(4, year) || !mark('-') || !number(2, month) || !mark('-') || !number(2, day)) return result;
        static constexpr unsigned lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
        if (month < 1 || month > 12 || day < 1 || day > lengths[month - 1] + (month == 2 && leap ? 1u : 0u)) return result;
        if (at == text.size()) return finish(TimeShape::date);
        if (!mark('T') && !mark('t') && !mark(' ')) return result;
    }
    if (!number(2, hour) || !mark(':') || !number(2, minute) || !mark(':') || !number(2, second)) return result;
    if (hour > 23 || minute > 59 || second > 60) return result;
    if (mark('.')) {
        std::uint32_t scale = 100'000'000;
        const auto start = at;
        for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {
            const auto digit = static_cast<std::uint32_t>(text[at] - '0');
            if (scale == 0) result.rounded = result.rounded || digit != 0;
            result.instant.nanoseconds += digit * scale;
            scale /= 10;
        }
        if (at == start) return result;
    }
    if (at == text.size()) return finish(dated ? TimeShape::local : TimeShape::time);
    if (!dated) return result;
    std::int64_t offset = 0;
    if (!mark('Z') && !mark('z')) {
        const bool negative = text[at] == '-';
        unsigned offsetHour = 0, offsetMinute = 0;
        if (!mark('-') && !mark('+')) return result;
        if (!number(2, offsetHour) || !mark(':') || !number(2, offsetMinute) || offsetHour > 23 || offsetMinute > 59) return result;
        offset = static_cast<std::int64_t>(offsetHour * 3600 + offsetMinute * 60) * (negative ? -1 : 1);
    }
    if (at != text.size()) return result;
    if (second == 60) result.rounded = true;
    result.offset = offset != 0;
    result.instant.seconds = DaysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second - offset;
    return finish(TimeShape::instant);
}
bool InstantFromReal(double value, Instant& out, bool& rounded) {
    if (!std::isfinite(value) || value < static_cast<double>(firstSecond) || value >= static_cast<double>(lastSecond + 1)) return false;
    // The shortest decimal that names this double is what the producer meant: 0.1, not 0.1000000000000000055.
    char buffer[512];
    const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, std::fabs(value), std::chars_format::fixed).ptr;
    std::int64_t seconds = 0;
    const char* at = buffer;
    for (; at != end && *at != '.'; ++at) seconds = seconds * 10 + (*at - '0');
    std::uint32_t nanoseconds = 0, scale = 100'000'000;
    if (at != end) ++at;
    for (; at != end; ++at) {
        const auto digit = static_cast<std::uint32_t>(*at - '0');
        if (scale == 0) rounded = rounded || digit != 0;
        nanoseconds += digit * scale;
        scale /= 10;
    }
    if (value < 0) {
        seconds = -seconds;
        if (nanoseconds) { --seconds; nanoseconds = 1'000'000'000 - nanoseconds; }
    }
    if (!Representable(seconds)) return false;
    out = {seconds, nanoseconds};
    return true;
}

void CheckModel(const Value& value, const Limits& limits) {
    std::uint64_t count = 0;
    CheckNode(value, limits, 0, count);
}
const Value* Get(const Value& object, std::string_view name) {
    if (object.kind != ValueKind::object || object.object.size() > 4) return nullptr; // carriers are small
    for (const auto& member : object.object)
        if (member.name == name) return &member.value;
    return nullptr;
}
const Value* Only(const Value& value, std::string_view name) {
    return value.kind == ValueKind::object && value.object.size() == 1 ? Get(value, name) : nullptr;
}
bool InstantOf(const Value& value, Counters& counters, Instant& out, std::uint32_t unit) {
    const auto parsed = ParseTime(value.text);
    if (parsed.shape != TimeShape::instant) {
        counters.add("timestamps_as_text"); // local date-times, bare dates and times have no instant
        return false;
    }
    if (parsed.offset) counters.add("timestamp_offsets_normalized");
    if (parsed.rounded || parsed.instant.nanoseconds % unit) counters.add("timestamps_rounded");
    out = parsed.instant;
    return true;
}
} // namespace arken::fmt::binser::detail
