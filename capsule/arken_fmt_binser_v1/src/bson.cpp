#include "common.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <bit>
#include <cmath>
#include <limits>

namespace arken::fmt::binser {
namespace {
using namespace detail;
__extension__ typedef unsigned __int128 Wide;

enum Type : std::uint8_t {
    typeDouble = 0x01, typeString = 0x02, typeDocument = 0x03, typeArray = 0x04, typeBinary = 0x05, typeUndefined = 0x06,
    typeObjectId = 0x07, typeBoolean = 0x08, typeDatetime = 0x09, typeNull = 0x0a, typeRegex = 0x0b, typeDbPointer = 0x0c,
    typeCode = 0x0d, typeSymbol = 0x0e, typeScopedCode = 0x0f, typeInt32 = 0x10, typeTimestamp = 0x11, typeInt64 = 0x12,
    typeDecimal = 0x13, typeMaxKey = 0x7f, typeMinKey = 0xff
};
constexpr int decimalBias = 6176, decimalLowest = -6176, decimalHighest = 6111, decimalDigits = 34;

Wide MaximumCoefficient() { // 10^34 - 1
    Wide value = 1;
    for (int i = 0; i < decimalDigits; ++i) value *= 10;
    return value - 1;
}
// IEEE 754-2008 decimal128 in BSON's binary integer form -> the text the BSON specification prescribes.
std::string DecimalText(std::uint64_t low, std::uint64_t high) {
    const std::string sign = high >> 63 ? "-" : "";
    const auto combination = (high >> 58) & 31;
    if (combination == 31) return "NaN";
    if (combination == 30) return sign + "Infinity";
    int exponent = 0;
    Wide coefficient = 0;
    if (combination >= 24) exponent = static_cast<int>((high >> 47) & 0x3fff) - decimalBias; // coefficient out of range: zero
    else {
        exponent = static_cast<int>((high >> 49) & 0x3fff) - decimalBias;
        coefficient = (static_cast<Wide>(high & 0x1ffffffffffffull) << 64) | low;
        if (coefficient > MaximumCoefficient()) coefficient = 0;
    }
    std::string digits;
    do {
        digits.insert(digits.begin(), static_cast<char>('0' + static_cast<int>(coefficient % 10)));
        coefficient /= 10;
    } while (coefficient);
    const int scientific = exponent + static_cast<int>(digits.size()) - 1;
    if (exponent <= 0 && scientific >= -6) {
        if (exponent < 0) {
            const auto fraction = static_cast<std::size_t>(-exponent);
            if (digits.size() <= fraction) digits.insert(0, fraction + 1 - digits.size(), '0');
            digits.insert(digits.size() - fraction, ".");
        }
        return sign + digits;
    }
    if (digits.size() > 1) digits.insert(1, ".");
    return sign + digits + (scientific < 0 ? "E" : "E+") + std::to_string(scientific);
}
// False when the text is not a number or cannot be stored exactly.
bool ParseDecimal(std::string_view text, std::uint64_t& low, std::uint64_t& high) {
    const auto lowered = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    const auto is = [&](std::string_view word) {
        return text.size() == word.size() && std::equal(text.begin(), text.end(), word.begin(), [&](char a, char b) { return lowered(a) == b; });
    };
    low = high = 0;
    if (is("nan")) { high = 0x7c00000000000000ull; return true; }
    std::uint64_t sign = 0;
    if (!text.empty() && (text[0] == '-' || text[0] == '+')) { sign = text[0] == '-' ? 1ull << 63 : 0; text.remove_prefix(1); }
    if (is("inf") || is("infinity")) { high = sign | 0x7800000000000000ull; return true; }
    std::string digits; // significant digits, no leading zeros
    std::int64_t exponent = 0;
    bool any = false, point = false;
    std::size_t at = 0;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (c == '.' && !point) { point = true; continue; }
        if (c < '0' || c > '9') break;
        any = true;
        if (point) --exponent;
        if (c != '0' || !digits.empty()) digits += c;
    }
    if (!any) return false;
    if (at < text.size()) {
        if (lowered(text[at]) != 'e') return false;
        ++at;
        bool negative = false;
        if (at < text.size() && (text[at] == '-' || text[at] == '+')) negative = text[at++] == '-';
        if (at == text.size()) return false;
        std::int64_t shift = 0;
        for (; at < text.size(); ++at) {
            if (text[at] < '0' || text[at] > '9') return false;
            if (shift < 1'000'000'000) shift = shift * 10 + (text[at] - '0');
        }
        exponent += negative ? -shift : shift;
    }
    if (digits.empty()) exponent = std::clamp<std::int64_t>(exponent, decimalLowest, decimalHighest);
    while (!digits.empty() && digits.back() == '0' && (digits.size() > static_cast<std::size_t>(decimalDigits) || exponent < decimalLowest)) {
        digits.pop_back();
        ++exponent;
    }
    while (!digits.empty() && exponent > decimalHighest && digits.size() < static_cast<std::size_t>(decimalDigits)) {
        digits += '0';
        --exponent;
    }
    if (digits.size() > static_cast<std::size_t>(decimalDigits) || exponent < decimalLowest || exponent > decimalHighest) return false;
    Wide coefficient = 0;
    for (const char c : digits) coefficient = coefficient * 10 + static_cast<unsigned>(c - '0');
    low = static_cast<std::uint64_t>(coefficient);
    high = sign | (static_cast<std::uint64_t>(exponent + decimalBias) << 49) | static_cast<std::uint64_t>(coefficient >> 64);
    return true;
}
std::string Hex(Bytes bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const auto b : bytes) {
        const auto u = std::to_integer<unsigned>(b);
        out += digits[u >> 4];
        out += digits[u & 15];
    }
    return out;
}
bool FromHex(std::string_view text, std::vector<std::byte>& out) {
    if (text.size() % 2) return false;
    int high = -1;
    for (const char c : text) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return false;
        if (high < 0) high = digit;
        else { out.push_back(static_cast<std::byte>(high * 16 + digit)); high = -1; }
    }
    return true;
}

class Reader {
public:
    Reader(Source& source, Builder& build) : in_(source), build_(build) {}
    Value document(std::uint32_t depth, bool array) {
        build_.level(depth + 1);
        const auto start = in_.position();
        const auto size = in_.little(4);
        if (size < 5 || size > INT32_MAX) Fail("invalid_data", "A BSON document declares an impossible size.");
        if (size - 4 > in_.remaining()) Fail("truncated", "The file ends before its data does.");
        const auto end = start + static_cast<std::size_t>(size);
        auto value = array ? Value::Array() : Value::Object();
        for (;;) {
            if (in_.position() >= end) Fail("invalid_data", "A BSON document is longer than the size it declares.");
            const auto type = in_.u8();
            if (type == 0) break;
            build_.items(1, array ? sizeof(Value) : sizeof(Member));
            auto name = cstring(end);
            if (array) {
                if (name != std::to_string(value.array.size())) build_.counters.add("array_indexes_ignored");
                value.array.push_back(element(type, depth + 1, end));
            } else {
                Member member{std::move(name), {}};
                member.value = element(type, depth + 1, end);
                value.object.push_back(std::move(member));
            }
        }
        if (in_.position() != end) Fail("invalid_data", "A BSON document does not end where its size says.");
        build_.finishObject(value.object);
        return value;
    }

private:
    std::string cstring(std::size_t end) {
        // Look ahead without copying: the terminator must lie inside the document.
        auto probe = in_;
        std::size_t length = 0;
        while (probe.position() < end && probe.u8() != 0) ++length;
        if (in_.position() + length >= end) Fail("invalid_data", "A BSON name is not terminated inside its document.");
        auto text = build_.text(in_.take(length), "name");
        in_.u8();
        return text;
    }
    std::string string(std::size_t end) {
        const auto size = in_.little(4);
        if (size < 1 || size > INT32_MAX) Fail("invalid_data", "A BSON string declares an impossible length.");
        if (in_.position() > end || size > end - in_.position()) Fail("invalid_data", "A BSON string runs past its document.");
        auto text = build_.text(in_.take(size - 1));
        if (in_.u8() != 0) Fail("invalid_data", "A BSON string is not terminated.");
        return text;
    }
    Value single(std::uint32_t depth, const char* name, Value content) {
        auto value = build_.carrier(depth + 1);
        build_.put(value, name, std::move(content));
        return value;
    }
    Value objectId(std::uint32_t depth) {
        build_.counters.add("object_ids");
        build_.memory(24);
        return single(depth, "$oid", Value::Text(Hex(in_.take(12))));
    }
    // depth: containers around this element
    Value element(std::uint8_t type, std::uint32_t depth, std::size_t end) {
        switch (type) {
            case typeDouble: return Value::Real(std::bit_cast<double>(in_.little(8)));
            case typeString: return Value::Text(string(end));
            case typeDocument: return document(depth, false);
            case typeArray: return document(depth, true);
            case typeBinary: return binary(depth, end);
            case typeUndefined: build_.counters.add("undefined_as_null"); return Value::Null();
            case typeObjectId: return objectId(depth);
            case typeBoolean: {
                const auto flag = in_.u8();
                if (flag > 1) Fail("invalid_data", "A BSON boolean is neither 0 nor 1.");
                return Value::Boolean(flag == 1);
            }
            case typeDatetime: {
                const auto milliseconds = static_cast<std::int64_t>(in_.little(8));
                std::int64_t seconds = milliseconds / 1000, rest = milliseconds % 1000;
                if (rest < 0) { rest += 1000; --seconds; }
                if (!Representable(seconds)) {
                    build_.counters.add("dates_out_of_range"); // outside years 0000 to 9999
                    return single(depth, "$date", Value::Integer(milliseconds));
                }
                build_.memory(32);
                return Value::Timestamp(FormatInstant({seconds, static_cast<std::uint32_t>(rest) * 1'000'000}));
            }
            case typeNull: return Value::Null();
            case typeRegex: {
                build_.counters.add("regular_expressions");
                auto inner = build_.carrier(depth + 2);
                build_.put(inner, "pattern", Value::Text(cstring(end)));
                build_.put(inner, "options", Value::Text(cstring(end)));
                return single(depth, "$regularExpression", std::move(inner));
            }
            case typeDbPointer: {
                build_.counters.add("db_pointers");
                auto inner = build_.carrier(depth + 2);
                build_.put(inner, "$ref", Value::Text(string(end)));
                build_.put(inner, "$id", objectId(depth + 2));
                return single(depth, "$dbPointer", std::move(inner));
            }
            case typeCode: build_.counters.add("code_values"); return single(depth, "$code", Value::Text(string(end)));
            case typeSymbol: build_.counters.add("symbols"); return single(depth, "$symbol", Value::Text(string(end)));
            case typeScopedCode: {
                build_.counters.add("code_values");
                const auto start = in_.position();
                const auto size = in_.little(4);
                if (size > INT32_MAX || start > end || size > end - start) Fail("invalid_data", "BSON code runs past its document.");
                const auto stop = start + static_cast<std::size_t>(size);
                auto value = build_.carrier(depth + 1);
                build_.put(value, "$code", Value::Text(string(stop)));
                build_.put(value, "$scope", document(depth + 1, false));
                if (in_.position() != stop) Fail("invalid_data", "BSON code does not end where its size says.");
                return value;
            }
            case typeInt32: return Value::Integer(static_cast<std::int32_t>(in_.little(4)));
            case typeInt64: return Value::Integer(static_cast<std::int64_t>(in_.little(8)));
            case typeTimestamp: {
                build_.counters.add("internal_timestamps");
                const auto increment = static_cast<std::int64_t>(in_.little(4));
                const auto seconds = static_cast<std::int64_t>(in_.little(4));
                auto inner = build_.carrier(depth + 2);
                build_.put(inner, "t", Value::Integer(seconds));
                build_.put(inner, "i", Value::Integer(increment));
                return single(depth, "$timestamp", std::move(inner));
            }
            case typeDecimal: {
                const auto low = in_.little(8);
                const auto high = in_.little(8);
                auto text = DecimalText(low, high);
                std::uint64_t sameLow = 0, sameHigh = 0; // NaN payloads and over-long coefficients have no text form
                if (!ParseDecimal(text, sameLow, sameHigh) || sameLow != low || sameHigh != high) build_.counters.add("decimals_canonicalized");
                build_.memory(text.size());
                if (build_.options.decimalsAsObjects) {
                    build_.counters.add("decimals");
                    return single(depth, "$numberDecimal", Value::Text(std::move(text)));
                }
                build_.counters.add("decimals_as_text");
                return Value::Text(std::move(text));
            }
            case typeMinKey: build_.counters.add("min_max_keys"); return single(depth, "$minKey", Value::Integer(1));
            case typeMaxKey: build_.counters.add("min_max_keys"); return single(depth, "$maxKey", Value::Integer(1));
            default: Fail("invalid_data", "The file holds an element type that BSON does not define.");
        }
    }
    Value binary(std::uint32_t depth, std::size_t end) {
        auto size = in_.little(4);
        const auto subtype = in_.u8();
        if (size > INT32_MAX || in_.position() > end || size > end - in_.position()) Fail("invalid_data", "BSON binary data runs past its document.");
        if (subtype == 2) { // the old generic form repeats the length inside
            if (size < 4 || in_.little(4) != size - 4) Fail("invalid_data", "Old-style BSON binary data has inconsistent lengths.");
            size -= 4;
        }
        auto data = build_.bytesValue(in_.take(size));
        if (subtype == 0) return data;
        build_.counters.add("binary_subtypes");
        auto value = build_.carrier(depth + 1);
        build_.put(value, "$binary", std::move(data));
        build_.put(value, "subType", Value::Integer(subtype));
        return value;
    }
    Source& in_;
    Builder& build_;
};

class Writer {
public:
    Writer(Sink& out, Counters& counters, const WriteOptions& options) : out_(out), counters_(counters), options_(options) {}
    void document(const Value& value) {
        const auto start = open();
        for (const auto& member : value.object) element(member.name, member.value);
        std::size_t index = 0;
        for (const auto& item : value.array) element(std::to_string(index++), item);
        out_.u8(0);
        close(start);
    }
    void wrapped(const Value& value) {
        const auto start = open();
        element("value", value);
        out_.u8(0);
        close(start);
    }

private:
    std::size_t open() {
        const auto start = out_.bytes.size();
        out_.little(0, 4);
        return start;
    }
    void close(std::size_t start) {
        const auto size = out_.bytes.size() - start;
        if (size > INT32_MAX) Fail("length_limit", "A document is longer than BSON can store (2^31-1 bytes).");
        for (unsigned i = 0; i < 4; ++i) out_.bytes[start + i] = static_cast<std::byte>((size >> (8 * i)) & 0xff);
    }
    void cstring(std::string_view text) {
        if (text.find('\0') != std::string_view::npos) Fail("invalid_name", "A name or regular expression holds a NUL character, which BSON cannot store.");
        out_.raw(text);
        out_.u8(0);
    }
    void string(std::string_view text) {
        if (text.size() >= INT32_MAX) Fail("length_limit", "A text is longer than BSON can store (2^31-1 bytes).");
        out_.little(text.size() + 1, 4);
        out_.raw(text);
        out_.u8(0);
    }
    void head(Type type, std::string_view name) { out_.u8(type); cstring(name); }
    void integer(std::string_view name, std::int64_t v, bool wide) {
        if (!wide && v >= INT32_MIN && v <= INT32_MAX) { head(typeInt32, name); out_.little(static_cast<std::uint32_t>(v), 4); }
        else { head(typeInt64, name); out_.little(static_cast<std::uint64_t>(v), 8); }
    }
    void real(std::string_view name, double v) { head(typeDouble, name); out_.little(std::bit_cast<std::uint64_t>(v), 8); }
    void datetime(std::string_view name, std::int64_t milliseconds) {
        head(typeDatetime, name);
        out_.little(static_cast<std::uint64_t>(milliseconds), 8);
    }
    static std::int64_t Milliseconds(Instant v) { return v.seconds * 1000 + v.nanoseconds / 1'000'000; }
    void decimal(std::string_view name, std::uint64_t low, std::uint64_t high) {
        head(typeDecimal, name);
        out_.little(low, 8);
        out_.little(high, 8);
    }
    void binary(std::string_view name, Bytes data, std::uint8_t subtype) {
        if (data.size() > INT32_MAX - 4u) Fail("length_limit", "Binary data is longer than BSON can store (2^31-1 bytes).");
        head(typeBinary, name);
        out_.little(data.size() + (subtype == 2 ? 4 : 0), 4);
        out_.u8(subtype);
        if (subtype == 2) out_.little(data.size(), 4);
        out_.raw(data);
    }
    void element(std::string_view name, const Value& value) {
        switch (value.kind) {
            case ValueKind::null: head(typeNull, name); break;
            case ValueKind::boolean: head(typeBoolean, name); out_.u8(value.boolean ? 1 : 0); break;
            case ValueKind::integer: integer(name, value.integer, options_.int64Only); break;
            case ValueKind::unsignedInteger: {
                if (!options_.unsignedAsDecimal)
                    Fail("integer_range", "BSON has no integer above 9223372036854775807; large_integers=decimal128 stores such values as decimal128.");
                std::uint64_t low = 0, high = 0;
                (void)ParseDecimal(std::to_string(value.unsignedInteger), low, high); // at most 20 digits: always exact
                decimal(name, low, high);
                counters_.add("integers_as_decimal128");
                break;
            }
            case ValueKind::real: real(name, value.real); break;
            case ValueKind::text: head(typeString, name); string(value.text); break;
            case ValueKind::bytes: binary(name, value.bytes, 0); break;
            case ValueKind::timestamp: {
                Instant instant;
                if (!InstantOf(value, counters_, instant, 1'000'000)) { // BSON stores milliseconds
                    head(typeString, name);
                    string(value.text);
                    break;
                }
                datetime(name, Milliseconds(instant));
                break;
            }
            case ValueKind::array: head(typeArray, name); document(value); break;
            case ValueKind::object:
                if (options_.extendedTypes && value.object.size() <= 2 && carrier(name, value)) {
                    counters_.add("extended_types_written");
                    break;
                }
                head(typeDocument, name);
                document(value);
                break;
        }
    }
    static bool IsText(const Value* v) { return v && v->kind == ValueKind::text; }
    static bool IsUint32(const Value* v) { return v && v->kind == ValueKind::integer && v->integer >= 0 && v->integer <= 0xffffffffll; }
    static bool ObjectId(const Value* v, std::vector<std::byte>& id) {
        const auto* hex = v ? Only(*v, "$oid") : nullptr;
        return IsText(hex) && hex->text.size() == 24 && FromHex(hex->text, id);
    }
    static bool Long(const Value* v, std::int64_t& out) {
        if (!IsText(v) || v->text.empty()) return false;
        const auto* end = v->text.data() + v->text.size();
        const auto parsed = std::from_chars(v->text.data(), end, out);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    }
    // This reader's carrier objects, and the MongoDB Extended JSON v2 spellings, so that a mongoexport
    // file keeps its types. False when the object is anything else: it is then an ordinary document.
    bool carrier(std::string_view name, const Value& value) {
        if (value.object.empty()) return false;
        const auto& first = value.object.front().name;
        if (first.empty() || (first[0] != '$' && value.object.back().name[0] != '$')) return false;
        std::int64_t number = 0;
        if (value.object.size() == 1) {
            const auto& content = value.object.front().value;
            if (std::vector<std::byte> id; ObjectId(&value, id)) { head(typeObjectId, name); out_.raw(id); return true; }
            if (first == "$code" && IsText(&content)) { head(typeCode, name); string(content.text); return true; }
            if (first == "$symbol" && IsText(&content)) { head(typeSymbol, name); string(content.text); return true; }
            if (first == "$minKey" && content.kind == ValueKind::integer && content.integer == 1) { head(typeMinKey, name); return true; }
            if (first == "$maxKey" && content.kind == ValueKind::integer && content.integer == 1) { head(typeMaxKey, name); return true; }
            if (first == "$undefined" && content.kind == ValueKind::boolean && content.boolean) { head(typeUndefined, name); return true; }
            if (first == "$regularExpression") {
                const auto *pattern = Get(content, "pattern"), *flags = Get(content, "options");
                if (content.object.size() != 2 || !IsText(pattern) || !IsText(flags)) return false;
                auto sorted = flags->text; // BSON stores the options in alphabetical order
                std::sort(sorted.begin(), sorted.end());
                if (!ValidUtf8(std::as_bytes(std::span(sorted)))) sorted = flags->text;
                head(typeRegex, name);
                cstring(pattern->text);
                cstring(sorted);
                return true;
            }
            if (first == "$dbPointer") {
                const auto* reference = Get(content, "$ref");
                std::vector<std::byte> id;
                if (content.object.size() != 2 || !IsText(reference) || !ObjectId(Get(content, "$id"), id)) return false;
                head(typeDbPointer, name);
                string(reference->text);
                out_.raw(id);
                return true;
            }
            if (first == "$timestamp") {
                const auto *seconds = Get(content, "t"), *increment = Get(content, "i");
                if (content.object.size() != 2 || !IsUint32(seconds) || !IsUint32(increment)) return false;
                head(typeTimestamp, name);
                out_.little(static_cast<std::uint64_t>(increment->integer), 4);
                out_.little(static_cast<std::uint64_t>(seconds->integer), 4);
                return true;
            }
            if (first == "$numberDecimal" && IsText(&content)) {
                std::uint64_t low = 0, high = 0;
                if (!ParseDecimal(content.text, low, high)) return false;
                decimal(name, low, high);
                return true;
            }
            if (first == "$numberInt" && Long(&content, number) && number >= INT32_MIN && number <= INT32_MAX) {
                integer(name, number, false);
                return true;
            }
            if (first == "$numberLong" && Long(&content, number)) { integer(name, number, true); return true; }
            if (first == "$numberDouble" && IsText(&content)) {
                double parsed = 0;
                const auto* end = content.text.data() + content.text.size();
                const auto result = arken::number_text::FromChars(content.text.data(), end, parsed);
                if (result.ec != std::errc{} || result.ptr != end) return false;
                real(name, parsed);
                return true;
            }
            if (first == "$date") {
                if (content.kind == ValueKind::integer) { datetime(name, content.integer); return true; }
                if (Long(Only(content, "$numberLong"), number)) { datetime(name, number); return true; }
                if (content.kind != ValueKind::text && content.kind != ValueKind::timestamp) return false;
                const auto parsed = ParseTime(content.text);
                if (parsed.shape != TimeShape::instant) return false;
                if (parsed.rounded || parsed.instant.nanoseconds % 1'000'000) counters_.add("timestamps_rounded");
                datetime(name, Milliseconds(parsed.instant));
                return true;
            }
            if (first == "$binary") {
                const auto *data = Get(content, "base64"), *kind = Get(content, "subType");
                std::vector<std::byte> bytes, subtype;
                if (content.object.size() != 2 || !IsText(data) || !IsText(kind) || kind->text.empty() || kind->text.size() > 2
                    || !Base64Decode(data->text, bytes) || !FromHex(kind->text.size() == 1 ? "0" + kind->text : kind->text, subtype)) return false;
                binary(name, bytes, std::to_integer<std::uint8_t>(subtype.front()));
                return true;
            }
            return false;
        }
        if (const auto* code = Get(value, "$code"); IsText(code)) {
            const auto* scope = Get(value, "$scope");
            if (!scope || scope->kind != ValueKind::object) return false;
            head(typeScopedCode, name);
            const auto start = open();
            string(code->text);
            document(*scope);
            close(start);
            return true;
        }
        const auto *data = Get(value, "$binary"), *subtype = Get(value, "subType");
        if (!data || data->kind != ValueKind::bytes || !IsUint32(subtype) || subtype->integer > 255) return false;
        binary(name, data->bytes, static_cast<std::uint8_t>(subtype->integer));
        return true;
    }
    Sink& out_;
    Counters& counters_;
    const WriteOptions& options_;
};
} // namespace

ReadResult ReadBson(Bytes bytes, const ReadOptions& options, const Limits& limits) {
    return Reading(bytes, limits, [&](ReadResult& result) {
        Source source(bytes);
        Builder build(options, limits);
        Reader reader(source, build);
        const auto one = [&] { build.items(1, 0); return reader.document(0, false); };
        result.value = build.top(source, one, "Data follows the first BSON document; sequence=array reads a dump of several documents as an array.");
        result.report = build.counters.report();
    });
}
WriteResult WriteBson(const Value& value, const WriteOptions& options, const Limits& limits) {
    return Writing(value, limits, [&](Sink& sink, Counters& counters) {
        Writer writer(sink, counters, options);
        if (value.kind == ValueKind::object) return writer.document(value);
        if (options.root == Root::wrap) {
            counters.add("root_wrapped");
            return writer.wrapped(value);
        }
        const bool documents = value.kind == ValueKind::array && !value.array.empty()
            && std::ranges::all_of(value.array, [](const Value& item) { return item.kind == ValueKind::object; });
        if (options.root == Root::reject || !documents)
            Fail("root_not_document", "A BSON file must hold a document at the top; top_level=wrap stores other values as {value: ...} and "
                "top_level=sequence writes a non-empty array of objects as consecutive documents.");
        for (const auto& item : value.array) writer.document(item);
        counters.add("documents_written", value.array.size());
    });
}

bool SniffBson(Bytes bytes) {
    // One document or a mongodump file: a chain of plausible documents that ends with the file.
    std::size_t at = 0;
    if (bytes.size() < 5) return false;
    for (std::uint32_t steps = 0; at < bytes.size() && steps < 1'000'000; ++steps) {
        if (bytes.size() - at < 5) return false;
        std::uint64_t size = 0;
        for (unsigned i = 0; i < 4; ++i) size |= std::uint64_t{std::to_integer<std::uint8_t>(bytes[at + i])} << (8 * i);
        if (size < 5 || size > bytes.size() - at || bytes[at + static_cast<std::size_t>(size) - 1] != std::byte{0}) return false;
        const auto type = std::to_integer<std::uint8_t>(bytes[at + 4]);
        const bool empty = type == 0 && size == 5;
        if (!empty && !((type >= typeDouble && type <= typeDecimal) || type == typeMinKey || type == typeMaxKey)) return false;
        at += static_cast<std::size_t>(size);
    }
    return true;
}
} // namespace arken::fmt::binser
