#include "common.hpp"
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace arken::fmt::binser {
namespace {
using namespace detail;
constexpr std::uint8_t breakByte = 0xff;
constexpr std::size_t maximumBignumBytes = 512; // decimal conversion is quadratic; longer ones stay tagged bytes
constexpr std::int64_t firstDay = -719528, lastDay = 2932896; // years 0000..9999

Bytes WithoutLeadingZeros(Bytes bytes) {
    while (!bytes.empty() && bytes.front() == std::byte{0}) bytes = bytes.subspan(1);
    return bytes;
}
std::uint64_t Natural(Bytes bytes) { // at most eight bytes
    std::uint64_t value = 0;
    for (const auto b : bytes) value = (value << 8) | std::to_integer<std::uint8_t>(b);
    return value;
}
// Decimal text of the magnitude, plus one when `increment` (tag 3 stores -1 - n).
std::string Decimal(Bytes magnitude, bool increment) {
    std::vector<std::uint32_t> limbs((magnitude.size() + 3) / 4 + 1, 0); // little-endian, one spare for the carry
    for (std::size_t i = 0; i < magnitude.size(); ++i)
        limbs[i / 4] |= std::uint32_t{std::to_integer<std::uint8_t>(magnitude[magnitude.size() - 1 - i])} << (8 * (i % 4));
    for (std::size_t i = 0; increment && i < limbs.size(); ++i) increment = ++limbs[i] == 0;
    std::string reversed;
    while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
    while (!limbs.empty()) {
        std::uint64_t rest = 0;
        for (std::size_t i = limbs.size(); i-- > 0;) {
            const auto part = (rest << 32) | limbs[i];
            limbs[i] = static_cast<std::uint32_t>(part / 1'000'000'000);
            rest = part % 1'000'000'000;
        }
        while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
        for (int digit = 0; digit < 9 && (rest || !limbs.empty()); ++digit) {
            reversed += static_cast<char>('0' + rest % 10);
            rest /= 10;
        }
    }
    if (reversed.empty()) reversed = "0";
    return {reversed.rbegin(), reversed.rend()};
}
double Half(std::uint16_t bits) {
    const int exponent = (bits >> 10) & 31, fraction = bits & 1023;
    double value = 0;
    if (exponent == 31 && fraction) // keep sign and payload, as the wider forms do
        return std::bit_cast<double>((std::uint64_t{bits} >> 15 << 63) | (0x7ffull << 52) | (static_cast<std::uint64_t>(fraction) << 42));
    if (exponent == 0) value = std::ldexp(fraction, -24);
    else if (exponent != 31) value = std::ldexp(fraction + 1024, exponent - 25);
    else value = std::numeric_limits<double>::infinity();
    return bits & 0x8000 ? -value : value;
}
// The half-precision form of a finite non-zero float, when it is exact.
bool ToHalf(float value, std::uint16_t& out) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const auto sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000);
    const int exponent = static_cast<int>((bits >> 23) & 255) - 127;
    const std::uint32_t fraction = bits & 0x7fffff;
    if (exponent >= -14 && exponent <= 15) {
        if (fraction & 0x1fff) return false;
        out = static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent + 15) << 10) | (fraction >> 13));
        return true;
    }
    if (exponent < -24 || exponent > 15) return false;
    const std::uint32_t whole = fraction | 0x800000; // value = whole * 2^(exponent-23) = n * 2^-24
    const int shift = -1 - exponent;                 // 14..23
    if (whole & ((1u << shift) - 1)) return false;
    out = static_cast<std::uint16_t>(sign | (whole >> shift));
    return true;
}

class Reader {
public:
    Reader(Source& source, Builder& build) : in_(source), build_(build) {}
    Value read(std::uint32_t depth) {
        const auto lead = in_.u8();
        const unsigned major = lead >> 5, info = lead & 31;
        if (major == 7) return simple(info, depth);
        const bool indefinite = info == 31;
        if (indefinite && (major < 2 || major == 6)) Fail("invalid_data", "An integer or tag has an indefinite length.");
        const auto argument = indefinite ? 0 : head(info);
        switch (major) {
            case 0: return Value::Unsigned(argument);
            case 1: {
                if (argument <= static_cast<std::uint64_t>(INT64_MAX)) return Value::Integer(-1 - static_cast<std::int64_t>(argument));
                std::byte magnitude[8];
                for (int i = 0; i < 8; ++i) magnitude[i] = static_cast<std::byte>((argument >> (56 - 8 * i)) & 0xff);
                return bignum(true, magnitude, depth);
            }
            case 2: return indefinite ? chunks(2) : build_.bytesValue(in_.take(argument));
            case 3: return indefinite ? chunks(3) : build_.textValue(in_.take(argument));
            case 4: return array(argument, indefinite, depth);
            case 5: return map(argument, indefinite, depth);
            default: return tag(argument, depth);
        }
    }

private:
    std::uint64_t head(unsigned info) {
        if (info < 24) return info;
        if (info > 27) Fail("invalid_data", "The file uses an additional-information value that CBOR reserves.");
        return in_.big(1u << (info - 24));
    }
    bool ended() { // true at the break that closes an indefinite-length item
        if (in_.peek() != breakByte) return false;
        in_.u8();
        return true;
    }
    Value simple(unsigned info, std::uint32_t depth) {
        switch (info) {
            case 20: return Value::Boolean(false);
            case 21: return Value::Boolean(true);
            case 22: return Value::Null();
            case 23: build_.counters.add("undefined_as_null"); return Value::Null();
            case 25: return Value::Real(Half(static_cast<std::uint16_t>(in_.big(2))));
            case 26: return Value::Real(std::bit_cast<float>(static_cast<std::uint32_t>(in_.big(4))));
            case 27: return Value::Real(std::bit_cast<double>(in_.big(8)));
            case 28: case 29: case 30: Fail("invalid_data", "The file uses an additional-information value that CBOR reserves.");
            case 31: Fail("invalid_data", "A break appears outside an indefinite-length item.");
            default: break;
        }
        const std::int64_t number = info == 24 ? static_cast<std::int64_t>(in_.u8()) : static_cast<std::int64_t>(info);
        if (info == 24 && number < 32) Fail("invalid_data", "A simple value is encoded in a form CBOR forbids.");
        build_.counters.add("simple_values");
        auto value = build_.carrier(depth + 1);
        build_.put(value, "$simple", Value::Integer(number));
        return value;
    }
    Value chunks(unsigned major) {
        auto value = major == 2 ? Value::Bytes({}) : Value::Text({});
        while (!ended()) {
            const auto lead = in_.u8();
            if (static_cast<unsigned>(lead >> 5) != major || (lead & 31) == 31)
                Fail("invalid_data", "An indefinite-length string holds something other than definite strings of its own type.");
            const auto part = in_.take(head(lead & 31));
            if (major == 3) value.text += build_.text(part);
            else {
                build_.memory(part.size());
                value.bytes.insert(value.bytes.end(), part.begin(), part.end());
            }
        }
        return value;
    }
    Value array(std::uint64_t count, bool indefinite, std::uint32_t depth) {
        build_.level(depth + 1);
        auto value = Value::Array();
        if (indefinite) {
            while (!ended()) {
                build_.items(1, sizeof(Value));
                value.array.push_back(read(depth + 1));
            }
            return value;
        }
        if (count > in_.remaining()) Fail("truncated", "The file ends before its data does.");
        build_.items(count, sizeof(Value));
        value.array.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) value.array.push_back(read(depth + 1));
        return value;
    }
    Member entry(std::uint32_t depth) {
        auto key = read(depth);
        Member member;
        if (key.kind == ValueKind::text) member.name = std::move(key.text);
        else {
            build_.items(1, 0);
            member.name = build_.keyText(key);
        }
        member.value = read(depth);
        return member;
    }
    Value map(std::uint64_t count, bool indefinite, std::uint32_t depth) {
        build_.level(depth + 1);
        auto value = Value::Object();
        if (indefinite) {
            while (!ended()) {
                build_.items(1, sizeof(Member));
                value.object.push_back(entry(depth + 1));
            }
        } else {
            if (count > in_.remaining() / 2) Fail("truncated", "The file ends before its data does.");
            build_.items(count, sizeof(Member));
            value.object.reserve(static_cast<std::size_t>(count));
            for (std::uint64_t i = 0; i < count; ++i) value.object.push_back(entry(depth + 1));
        }
        build_.finishObject(value.object);
        return value;
    }
    Value kept(std::uint64_t number, Value content, std::uint32_t depth) {
        if (build_.options.tags == Tags::reject) Fail("unsupported_tag", "The file holds a CBOR tag without a counterpart in the output model.");
        if (build_.options.tags == Tags::drop) {
            build_.counters.add("tags_dropped");
            return content;
        }
        build_.counters.add("tags_kept");
        auto value = build_.carrier(depth + 1);
        build_.put(value, "$tag", Value::Unsigned(number));
        build_.put(value, "value", std::move(content));
        return value;
    }
    Value bignum(bool negative, Bytes stored, std::uint32_t depth) {
        const auto magnitude = WithoutLeadingZeros(stored);
        if (magnitude.size() <= 8) {
            const auto natural = Natural(magnitude);
            if (!negative) return Value::Unsigned(natural);
            if (natural <= static_cast<std::uint64_t>(INT64_MAX)) return Value::Integer(-1 - static_cast<std::int64_t>(natural));
        }
        if (build_.options.bignumsAsTags || magnitude.size() > maximumBignumBytes) {
            build_.counters.add("bignums_as_tags");
            auto value = build_.carrier(depth + 1);
            build_.put(value, "$tag", Value::Integer(negative ? 3 : 2));
            build_.put(value, "value", build_.bytesValue(magnitude));
            return value;
        }
        build_.counters.add("bignums_as_text");
        build_.memory(magnitude.size() * 3 + 2);
        auto text = Decimal(magnitude, negative);
        return Value::Text(negative ? "-" + text : text);
    }
    Value tag(std::uint64_t number, std::uint32_t depth) {
        build_.level(depth + 1);
        build_.items(1, 0);
        auto content = read(depth + 1);
        const auto timestamp = [&](std::string text) { build_.memory(32); return Value::Timestamp(std::move(text)); };
        switch (number) {
            case 0:
                if (content.kind == ValueKind::text && ParseTime(content.text).shape == TimeShape::instant)
                    return Value::Timestamp(std::move(content.text));
                break;
            case 1: {
                Instant instant;
                bool rounded = false;
                if (content.kind == ValueKind::integer && Representable(content.integer)) return timestamp(FormatInstant({content.integer, 0}));
                if (content.kind == ValueKind::real && InstantFromReal(content.real, instant, rounded)) {
                    if (rounded) build_.counters.add("timestamps_rounded");
                    return timestamp(FormatInstant(instant));
                }
                break;
            }
            case 2: case 3:
                if (content.kind == ValueKind::bytes) return bignum(number == 3, content.bytes, depth);
                break;
            case 21: case 22: case 23: // base64url, base64 or base16 expected when converted to text
                build_.counters.add("encoding_hints_dropped");
                return content;
            case 100:
                if (content.kind == ValueKind::integer && content.integer >= firstDay && content.integer <= lastDay)
                    return timestamp(FormatDate(content.integer));
                break;
            case 1004:
                if (content.kind == ValueKind::text && ParseTime(content.text).shape == TimeShape::date)
                    return Value::Timestamp(std::move(content.text));
                break;
            case 55799:
                build_.counters.add("self_described_tags_dropped");
                return content;
            default: return kept(number, std::move(content), depth);
        }
        build_.counters.add("tags_with_unexpected_content"); // for example a date text that is not RFC 3339
        return kept(number, std::move(content), depth);
    }
    Source& in_;
    Builder& build_;
};

class Writer {
public:
    Writer(Sink& out, Counters& counters, const WriteOptions& options) : out_(out), counters_(counters), options_(options) {}
    void write(const Value& value) {
        switch (value.kind) {
            case ValueKind::null: out_.u8(0xf6); break;
            case ValueKind::boolean: out_.u8(value.boolean ? 0xf5 : 0xf4); break;
            case ValueKind::integer:
                if (value.integer >= 0) head(0, static_cast<std::uint64_t>(value.integer));
                else head(1, static_cast<std::uint64_t>(-1 - value.integer));
                break;
            case ValueKind::unsignedInteger: head(0, value.unsignedInteger); break;
            case ValueKind::real: real(value.real); break;
            case ValueKind::text: text(value.text); break;
            case ValueKind::bytes: head(2, value.bytes.size()); out_.raw(value.bytes); break;
            case ValueKind::timestamp: timestamp(value); break;
            case ValueKind::array:
                head(4, value.array.size());
                for (const auto& item : value.array) write(item);
                break;
            case ValueKind::object:
                if (!options_.extendedTypes || !carrier(value)) object(value);
                break;
        }
    }

private:
    void head(unsigned major, std::uint64_t argument) {
        const auto lead = major << 5;
        if (argument < 24) { out_.u8(static_cast<std::uint8_t>(lead | argument)); return; }
        const unsigned size = argument <= 0xff ? 0 : argument <= 0xffff ? 1 : argument <= 0xffffffffull ? 2 : 3;
        out_.u8(static_cast<std::uint8_t>(lead | (24 + size)));
        out_.big(argument, 1u << size);
    }
    void text(std::string_view v) { head(3, v.size()); out_.raw(v); }
    void real(double v) { // the shortest form that keeps the value (RFC 8949 section 4.2.1)
        std::uint16_t half = 0;
        if (std::isnan(v)) {
            half = 0x7e00;
            if ((std::bit_cast<std::uint64_t>(v) & 0xfffffffffffffull) != 0x8000000000000ull) counters_.add("nan_payloads_dropped");
        }
        else if (std::isinf(v)) half = v < 0 ? 0xfc00 : 0x7c00;
        else if (v == 0) half = std::signbit(v) ? 0x8000 : 0;
        else {
            const bool fits = std::fabs(v) <= static_cast<double>(std::numeric_limits<float>::max());
            const float single = fits ? static_cast<float>(v) : 0;
            if (!fits || static_cast<double>(single) != v) { out_.u8(0xfb); out_.big(std::bit_cast<std::uint64_t>(v), 8); return; }
            if (!ToHalf(single, half)) { out_.u8(0xfa); out_.big(std::bit_cast<std::uint32_t>(single), 4); return; }
        }
        out_.u8(0xf9);
        out_.big(half, 2);
    }
    void timestamp(const Value& value) {
        const auto parsed = ParseTime(value.text);
        if (parsed.shape == TimeShape::date) { head(6, 1004); return text(value.text); }
        if (options_.epochTimestamps) {
            Instant instant;
            if (!InstantOf(value, counters_, instant)) return text(value.text);
            head(6, 1);
            if (!instant.nanoseconds) return write(Value::Integer(instant.seconds));
            const double real_ = static_cast<double>(instant.seconds) + static_cast<double>(instant.nanoseconds) / 1e9;
            Instant back;
            bool rounded = false;
            if (parsed.rounded) return real(real_); // counted above
            if (!InstantFromReal(real_, back, rounded) || rounded || back.seconds != instant.seconds || back.nanoseconds != instant.nanoseconds)
                counters_.add("timestamps_rounded"); // a double holds about 0.2 microseconds today
            return real(real_);
        }
        if (parsed.shape != TimeShape::instant) {
            counters_.add("timestamps_as_text");
            return text(value.text);
        }
        head(6, 0);
        std::string strict = value.text; // RFC 3339 as RFC 4287 narrows it: upper-case T and Z
        strict[10] = 'T';
        if (strict.back() == 'z') strict.back() = 'Z';
        text(strict);
    }
    void object(const Value& value) {
        const auto& members = value.object;
        head(5, members.size());
        if (options_.sourceKeyOrder) {
            for (const auto& member : members) { text(member.name); write(member.value); }
            return;
        }
        // Bytewise order of the encoded keys: for text, shorter names first, then byte order.
        std::vector<std::uint32_t> order(members.size());
        std::iota(order.begin(), order.end(), 0u);
        const auto before = [&](std::uint32_t a, std::uint32_t b) {
            const auto &x = members[a].name, &y = members[b].name;
            return x.size() != y.size() ? x.size() < y.size() : x < y;
        };
        if (!std::is_sorted(order.begin(), order.end(), before)) {
            std::sort(order.begin(), order.end(), before);
            counters_.add("maps_reordered");
        }
        for (const auto index : order) { text(members[index].name); write(members[index].value); }
    }
    bool carrier(const Value& value) {
        if (const auto* number = Only(value, "$simple")) {
            if (number->kind != ValueKind::integer || number->integer < 0 || number->integer > 255
                || (number->integer >= 20 && number->integer < 32)) return false;
            if (number->integer < 20) out_.u8(static_cast<std::uint8_t>(0xe0 | number->integer));
            else { out_.u8(0xf8); out_.u8(static_cast<std::uint8_t>(number->integer)); }
            counters_.add("simple_values_written");
            return true;
        }
        const auto* number = Get(value, "$tag");
        const auto* content = Get(value, "value");
        if (value.object.size() != 2 || !number || !content) return false;
        std::uint64_t tag = number->unsignedInteger;
        if (number->kind == ValueKind::integer && number->integer >= 0) tag = static_cast<std::uint64_t>(number->integer);
        else if (number->kind != ValueKind::unsignedInteger) return false;
        counters_.add("tags_written");
        if ((tag == 2 || tag == 3) && content->kind == ValueKind::bytes) { // preferred serialization of integers
            const auto magnitude = WithoutLeadingZeros(content->bytes);
            if (magnitude.size() <= 8) { head(tag == 2 ? 0 : 1, Natural(magnitude)); return true; }
            head(6, tag);
            head(2, magnitude.size());
            out_.raw(magnitude);
            return true;
        }
        head(6, tag);
        write(*content);
        return true;
    }
    Sink& out_;
    Counters& counters_;
    const WriteOptions& options_;
};
} // namespace

ReadResult ReadCbor(Bytes bytes, const ReadOptions& options, const Limits& limits) {
    return Reading(bytes, limits, [&](ReadResult& result) {
        Source source(bytes);
        Builder build(options, limits);
        Reader reader(source, build);
        const auto one = [&] { build.items(1, 0); return reader.read(0); };
        result.value = build.top(source, one, "Data follows the first CBOR item; sequence=array reads a CBOR sequence as an array.");
        result.report = build.counters.report();
    });
}
WriteResult WriteCbor(const Value& value, const WriteOptions& options, const Limits& limits) {
    return Writing(value, limits, [&](Sink& sink, Counters& counters) { Writer(sink, counters, options).write(value); });
}

bool SniffCbor(Bytes bytes) {
    if (bytes.size() < 2) return false;
    const auto at = [&](std::size_t i) { return std::to_integer<std::uint8_t>(bytes[i]); };
    if (bytes.size() > 3 && at(0) == 0xd9 && at(1) == 0xd9 && at(2) == 0xf7) return true; // self-described CBOR
    if (at(0) < 0x80 || at(0) > 0xbf) return false;
    constexpr auto open = UINT64_MAX; // indefinite length
    try {
        Source in(bytes);
        std::vector<std::uint64_t> pending{1};
        for (std::uint32_t steps = 0;; ++steps) {
            while (!pending.empty() && pending.back() == 0) pending.pop_back();
            if (pending.empty()) return in.atEnd();
            if (steps == 1'000'000) return true;
            if (pending.back() == open) {
                if (in.peek() == breakByte) { in.u8(); pending.pop_back(); continue; }
            } else if (pending.back() > in.remaining()) return false;
            else --pending.back();
            const auto lead = in.u8();
            const unsigned major = lead >> 5, info = lead & 31;
            if (info >= 28 && (info != 31 || major < 2 || major > 5)) return false;
            const auto argument = info < 24 ? info : info == 31 ? open : in.big(1u << (info - 24));
            if (pending.size() > 2 * models::maximumValueDepth) return false;
            if (major == 6) pending.push_back(1);
            else if (major == 2 || major == 3) {
                if (info == 31) pending.push_back(open);
                else if (const auto part = in.take(argument); major == 3 && !ValidUtf8(part)) return false;
            } else if (major == 4) pending.push_back(argument);
            else if (major == 5) {
                if (argument != open && argument > in.remaining()) return false;
                pending.push_back(argument == open ? open : argument * 2);
            }
        }
    } catch (const Reject&) { return false; }
}
} // namespace arken::fmt::binser
