#include "common.hpp"
#include <bit>
#include <cmath>
#include <limits>

namespace arken::fmt::binser {
namespace {
using namespace detail;

class Reader {
public:
    Reader(Source& source, Builder& build) : in_(source), build_(build) {}
    Value read(std::uint32_t depth) { // depth: containers around this value
        const auto lead = in_.u8();
        if (lead <= 0x7f) return Value::Integer(lead);
        if (lead <= 0x8f) return map(lead & 0x0f, depth);
        if (lead <= 0x9f) return array(lead & 0x0f, depth);
        if (lead <= 0xbf) return text(lead & 0x1f);
        if (lead >= 0xe0) return Value::Integer(static_cast<std::int8_t>(lead));
        switch (lead) {
            case 0xc0: return Value::Null();
            case 0xc2: return Value::Boolean(false);
            case 0xc3: return Value::Boolean(true);
            case 0xc4: return build_.bytesValue(in_.take(in_.big(1)));
            case 0xc5: return build_.bytesValue(in_.take(in_.big(2)));
            case 0xc6: return build_.bytesValue(in_.take(in_.big(4)));
            case 0xc7: return extension(in_.big(1), depth);
            case 0xc8: return extension(in_.big(2), depth);
            case 0xc9: return extension(in_.big(4), depth);
            case 0xca: return Value::Real(std::bit_cast<float>(static_cast<std::uint32_t>(in_.big(4))));
            case 0xcb: return Value::Real(std::bit_cast<double>(in_.big(8)));
            case 0xcc: return Value::Unsigned(in_.big(1));
            case 0xcd: return Value::Unsigned(in_.big(2));
            case 0xce: return Value::Unsigned(in_.big(4));
            case 0xcf: return Value::Unsigned(in_.big(8));
            case 0xd0: return Value::Integer(static_cast<std::int8_t>(in_.big(1)));
            case 0xd1: return Value::Integer(static_cast<std::int16_t>(in_.big(2)));
            case 0xd2: return Value::Integer(static_cast<std::int32_t>(in_.big(4)));
            case 0xd3: return Value::Integer(static_cast<std::int64_t>(in_.big(8)));
            case 0xd4: return extension(1, depth);
            case 0xd5: return extension(2, depth);
            case 0xd6: return extension(4, depth);
            case 0xd7: return extension(8, depth);
            case 0xd8: return extension(16, depth);
            case 0xd9: return text(in_.big(1));
            case 0xda: return text(in_.big(2));
            case 0xdb: return text(in_.big(4));
            case 0xdc: return array(in_.big(2), depth);
            case 0xdd: return array(in_.big(4), depth);
            case 0xde: return map(in_.big(2), depth);
            case 0xdf: return map(in_.big(4), depth);
            default: Fail("invalid_data", "The file holds the byte 0xC1, which MessagePack never uses.");
        }
    }

private:
    Value text(std::uint64_t length) {
        const auto bytes = in_.take(length);
        if (build_.options.invalidTextAsBytes && !ValidUtf8(bytes)) {
            build_.counters.add("invalid_text_as_bytes");
            return build_.bytesValue(bytes);
        }
        return build_.textValue(bytes);
    }
    Value array(std::uint64_t count, std::uint32_t depth) {
        build_.level(depth + 1);
        if (count > in_.remaining()) Fail("truncated", "The file ends before its data does.");
        build_.items(count, sizeof(Value));
        auto value = Value::Array();
        value.array.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) value.array.push_back(read(depth + 1));
        return value;
    }
    Value map(std::uint64_t count, std::uint32_t depth) {
        build_.level(depth + 1);
        if (count > in_.remaining() / 2) Fail("truncated", "The file ends before its data does.");
        build_.items(count, sizeof(Member));
        auto value = Value::Object();
        value.object.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) {
            auto key = read(depth + 1);
            Member member;
            if (key.kind == ValueKind::text) member.name = std::move(key.text);
            else {
                build_.items(1, 0);
                member.name = build_.keyText(key);
            }
            member.value = read(depth + 1);
            value.object.push_back(std::move(member));
        }
        build_.finishObject(value.object);
        return value;
    }
    Value extension(std::uint64_t length, std::uint32_t depth) {
        const auto type = static_cast<std::int8_t>(in_.u8());
        const auto data = in_.take(length);
        if (type == -1) {
            Source part(data);
            Instant instant;
            bool valid = true;
            if (length == 4) instant.seconds = static_cast<std::int64_t>(part.big(4));
            else if (length == 8) {
                const auto packed = part.big(8);
                instant.nanoseconds = static_cast<std::uint32_t>(packed >> 34);
                instant.seconds = static_cast<std::int64_t>(packed & 0x3ffffffffull);
            } else if (length == 12) {
                instant.nanoseconds = static_cast<std::uint32_t>(part.big(4));
                instant.seconds = static_cast<std::int64_t>(part.big(8));
            } else valid = false;
            if (valid && instant.nanoseconds < 1'000'000'000 && Representable(instant.seconds)) {
                build_.memory(32);
                return Value::Timestamp(FormatInstant(instant));
            }
            build_.counters.add("timestamps_kept_as_extension"); // malformed, or outside years 0000 to 9999
        }
        build_.counters.add("extensions");
        auto value = build_.carrier(depth + 1);
        build_.put(value, "$ext", Value::Integer(type));
        build_.put(value, "data", build_.bytesValue(data));
        return value;
    }
    Source& in_;
    Builder& build_;
};

class Writer {
public:
    Writer(Sink& out, Counters& counters, const WriteOptions& options) : out_(out), counters_(counters), options_(options) {}
    void write(const Value& value) {
        switch (value.kind) {
            case ValueKind::null: out_.u8(0xc0); break;
            case ValueKind::boolean: out_.u8(value.boolean ? 0xc3 : 0xc2); break;
            case ValueKind::integer: integer(value.integer); break;
            case ValueKind::unsignedInteger: natural(value.unsignedInteger); break;
            case ValueKind::real: real(value.real); break;
            case ValueKind::text: text(value.text); break;
            case ValueKind::bytes: bytes(value.bytes); break;
            case ValueKind::timestamp: timestamp(value); break;
            case ValueKind::array:
                header(value.array.size(), 0x90, 15, 0, 0xdc, 0xdd);
                for (const auto& item : value.array) write(item);
                break;
            case ValueKind::object:
                if (options_.extendedTypes && extension(value)) break;
                header(value.object.size(), 0x80, 15, 0, 0xde, 0xdf);
                for (const auto& member : value.object) {
                    text(member.name);
                    write(member.value);
                }
                break;
        }
    }

private:
    // One-byte form up to `most`, then the 8-, 16- and 32-bit length forms (8-bit absent when 0).
    void header(std::uint64_t count, std::uint8_t fixed, std::uint64_t most, std::uint8_t one, std::uint8_t two, std::uint8_t four) {
        if (count <= most && fixed) out_.u8(static_cast<std::uint8_t>(fixed | count));
        else if (one && count <= 0xff) { out_.u8(one); out_.big(count, 1); }
        else if (count <= 0xffff) { out_.u8(two); out_.big(count, 2); }
        else if (count <= 0xffffffffull) { out_.u8(four); out_.big(count, 4); }
        else Fail("length_limit", "A value is longer than MessagePack can store (2^32-1).");
    }
    void natural(std::uint64_t v) {
        if (v <= 0x7f) out_.u8(static_cast<std::uint8_t>(v));
        else if (v <= 0xff) { out_.u8(0xcc); out_.big(v, 1); }
        else if (v <= 0xffff) { out_.u8(0xcd); out_.big(v, 2); }
        else if (v <= 0xffffffffull) { out_.u8(0xce); out_.big(v, 4); }
        else { out_.u8(0xcf); out_.big(v, 8); }
    }
    void integer(std::int64_t v) {
        const auto bits = static_cast<std::uint64_t>(v);
        if (v >= 0) natural(bits);
        else if (v >= -32) out_.u8(static_cast<std::uint8_t>(bits & 0xff));
        else if (v >= -128) { out_.u8(0xd0); out_.big(bits, 1); }
        else if (v >= -32768) { out_.u8(0xd1); out_.big(bits, 2); }
        else if (v >= -2147483648ll) { out_.u8(0xd2); out_.big(bits, 4); }
        else { out_.u8(0xd3); out_.big(bits, 8); }
    }
    void real(double v) {
        const bool fits = std::isinf(v) || std::fabs(v) <= static_cast<double>(std::numeric_limits<float>::max());
        if (options_.smallestFloats && fits && static_cast<double>(static_cast<float>(v)) == v) {
            out_.u8(0xca);
            out_.big(std::bit_cast<std::uint32_t>(static_cast<float>(v)), 4);
            return;
        }
        out_.u8(0xcb);
        out_.big(std::bit_cast<std::uint64_t>(v), 8);
    }
    void text(std::string_view v) { header(v.size(), 0xa0, 31, 0xd9, 0xda, 0xdb); out_.raw(v); }
    void bytes(Bytes v) { header(v.size(), 0, 0, 0xc4, 0xc5, 0xc6); out_.raw(v); }
    void extensionHeader(std::uint64_t length, std::int8_t type) {
        if (length == 1 || length == 2 || length == 4 || length == 8 || length == 16)
            out_.u8(static_cast<std::uint8_t>(0xd4 + std::countr_zero(length)));
        else header(length, 0, 0, 0xc7, 0xc8, 0xc9);
        out_.u8(static_cast<std::uint8_t>(type));
    }
    void timestamp(const Value& value) {
        Instant instant;
        if (!InstantOf(value, counters_, instant)) return text(value.text);
        const auto seconds = static_cast<std::uint64_t>(instant.seconds);
        if (instant.seconds >= 0 && seconds <= 0xffffffffull && !instant.nanoseconds) {
            extensionHeader(4, -1);
            out_.big(seconds, 4);
        } else if (instant.seconds >= 0 && seconds <= 0x3ffffffffull) {
            extensionHeader(8, -1);
            out_.big((std::uint64_t{instant.nanoseconds} << 34) | seconds, 8);
        } else {
            extensionHeader(12, -1);
            out_.big(instant.nanoseconds, 4);
            out_.big(seconds, 8);
        }
    }
    bool extension(const Value& value) {
        const auto* type = Get(value, "$ext");
        const auto* data = Get(value, "data");
        if (value.object.size() != 2 || !type || !data || type->kind != ValueKind::integer || data->kind != ValueKind::bytes
            || type->integer < -128 || type->integer > 127) return false;
        extensionHeader(data->bytes.size(), static_cast<std::int8_t>(type->integer));
        out_.raw(data->bytes);
        counters_.add("extensions_written");
        return true;
    }
    Sink& out_;
    Counters& counters_;
    const WriteOptions& options_;
};
} // namespace

ReadResult ReadMsgpack(Bytes bytes, const ReadOptions& options, const Limits& limits) {
    return Reading(bytes, limits, [&](ReadResult& result) {
        Source source(bytes);
        Builder build(options, limits);
        Reader reader(source, build);
        const auto one = [&] { build.items(1, 0); return reader.read(0); };
        result.value = build.top(source, one, "Data follows the first MessagePack value; sequence=array reads a stream of values as an array.");
        result.report = build.counters.report();
    });
}
WriteResult WriteMsgpack(const Value& value, const WriteOptions& options, const Limits& limits) {
    return Writing(value, limits, [&](Sink& sink, Counters& counters) { Writer(sink, counters, options).write(value); });
}

bool SniffMsgpack(Bytes bytes) {
    if (bytes.size() < 2) return false;
    const auto first = std::to_integer<std::uint8_t>(bytes[0]);
    if (!((first >= 0x80 && first <= 0x9f) || (first >= 0xdc && first <= 0xdf))) return false;
    try {
        Source in(bytes);
        std::uint64_t pending = 1; // values still to come; a map adds two for each entry
        for (std::uint32_t steps = 0; pending; ++steps) {
            if (steps == 1'000'000) return true;
            if (pending > in.remaining()) return false;
            --pending;
            const auto lead = in.u8();
            if (lead <= 0x7f || lead >= 0xe0) continue;
            if (lead <= 0x8f) pending += 2u * (lead & 15u);
            else if (lead <= 0x9f) pending += lead & 15u;
            else if (lead <= 0xbf) { if (!ValidUtf8(in.take(lead & 31u))) return false; }
            else if (lead == 0xc1) return false;
            else if (lead <= 0xc3) continue;
            else if (lead <= 0xc6) in.take(in.big(1u << (lead - 0xc4)));
            else if (lead <= 0xc9) in.take(in.big(1u << (lead - 0xc7)) + 1);
            else if (lead <= 0xcb) in.take(lead == 0xca ? 4 : 8);
            else if (lead <= 0xcf) in.take(1u << (lead - 0xcc));
            else if (lead <= 0xd3) in.take(1u << (lead - 0xd0));
            else if (lead <= 0xd8) in.take((1u << (lead - 0xd4)) + 1);
            else if (lead <= 0xdb) { if (!ValidUtf8(in.take(in.big(1u << (lead - 0xd9))))) return false; }
            else if (lead <= 0xdd) pending += in.big(lead == 0xdc ? 2 : 4);
            else pending += 2 * in.big(lead == 0xde ? 2 : 4);
        }
        return in.atEnd();
    } catch (const Reject&) { return false; }
}
} // namespace arken::fmt::binser
