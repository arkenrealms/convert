#include "arken_fmt_binser_v1/binser.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace bs = arken::fmt::binser;
namespace registry = arken::file_conversion::v1::registry;
using arken::file_conversion::v1::models::Member;
using arken::file_conversion::v1::models::Value;
using arken::file_conversion::v1::models::ValueKind;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
Buffer Hex(std::string_view text) {
    Buffer out;
    int high = -1;
    for (const char c : text) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) continue;
        if (high < 0) high = d;
        else { out.push_back(static_cast<std::byte>(high * 16 + d)); high = -1; }
    }
    return out;
}
std::string ToHex(const Buffer& bytes) {
    std::string out;
    for (const auto b : bytes) {
        out += "0123456789abcdef"[std::to_integer<unsigned>(b) >> 4];
        out += "0123456789abcdef"[std::to_integer<unsigned>(b) & 15];
    }
    return out;
}
// Diagnostic text of a tree: i/u integers, h'' bytes, t'' timestamps.
std::string Show(const Value& v) {
    char buffer[64];
    std::string out;
    switch (v.kind) {
        case ValueKind::null: return "null";
        case ValueKind::boolean: return v.boolean ? "true" : "false";
        case ValueKind::integer: return std::to_string(v.integer);
        case ValueKind::unsignedInteger: return std::to_string(v.unsignedInteger) + "u";
        case ValueKind::real: std::snprintf(buffer, sizeof buffer, "%.17gf", v.real); return buffer;
        case ValueKind::text: return '"' + v.text + '"';
        case ValueKind::timestamp: return "t'" + v.text + "'";
        case ValueKind::bytes: return "h'" + ToHex(v.bytes) + "'";
        case ValueKind::array:
            for (const auto& item : v.array) out += (out.empty() ? "" : ", ") + Show(item);
            return "[" + out + "]";
        case ValueKind::object:
            for (const auto& m : v.object) out += (out.empty() ? "" : ", ") + m.name + ": " + Show(m.value);
            return "{" + out + "}";
    }
    return "?";
}
using Read = bs::ReadResult (*)(bs::Bytes, const bs::ReadOptions&, const bs::Limits&);
using Write = bs::WriteResult (*)(const Value&, const bs::WriteOptions&, const bs::Limits&);
struct Format { const char* id; Read read; Write write; bool (*sniff)(bs::Bytes); };
const Format msgpack{"msgpack", bs::ReadMsgpack, bs::WriteMsgpack, bs::SniffMsgpack}, cbor{"cbor", bs::ReadCbor, bs::WriteCbor, bs::SniffCbor},
    bson{"bson", bs::ReadBson, bs::WriteBson, bs::SniffBson};

std::string Reported(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report) if (key == name) return value;
    return "";
}
void Reads(const Format& f, std::string_view hex, const std::string& expected, const bs::ReadOptions& options = {}, std::string_view reported = {}) {
    const auto result = f.read(Hex(hex), options, {});
    const auto got = result ? Show(result.value) : result.failure->code;
    Check(got == expected, std::string(f.id) + " " + std::string(hex) + " read as " + got + ", expected " + expected);
    if (!reported.empty()) Check(!Reported(result.report, reported).empty(), std::string(hex) + " did not report " + std::string(reported));
}
void Writes(const Format& f, const Value& value, std::string_view hex, const bs::WriteOptions& options = {}, std::string_view reported = {}) {
    const auto result = f.write(value, options, {});
    const auto got = result ? ToHex(result.bytes) : result.failure->code;
    const auto expected = result ? ToHex(Hex(hex)) : std::string(hex);
    Check(got == expected, std::string(f.id) + " " + Show(value) + " written as " + got + ", expected " + std::string(hex));
    if (!reported.empty()) Check(!Reported(result.report, reported).empty(), Show(value) + " did not report " + std::string(reported));
}
// Reads as `expected` and writes back as `back` (the same bytes when empty).
void Both(const Format& f, std::string_view hex, const std::string& expected, std::string_view back = {}) {
    Reads(f, hex, expected);
    const auto value = f.read(Hex(hex), {}, {}).value;
    Writes(f, value, back.empty() ? hex : back);
}
Value Object(std::vector<Member> members) { auto v = Value::Object(); v.object = std::move(members); return v; }
Value Array(std::vector<Value> items) { auto v = Value::Array(); v.array = std::move(items); return v; }
Value Raw(std::string_view hex) { return Value::Bytes(Hex(hex)); }

void Msgpack() {
    for (const auto& [hex, text] : std::initializer_list<std::pair<const char*, const char*>>{
        {"c0", "null"}, {"c2", "false"}, {"c3", "true"}, {"00", "0"}, {"7f", "127"}, {"cc80", "128"}, {"ccff", "255"}, {"cd0100", "256"},
        {"cdffff", "65535"}, {"ce00010000", "65536"}, {"ceffffffff", "4294967295"}, {"cf0000000100000000", "4294967296"},
        {"cf7fffffffffffffff", "9223372036854775807"}, {"cf8000000000000000", "9223372036854775808u"}, {"cfffffffffffffffff", "18446744073709551615u"},
        {"ff", "-1"}, {"e0", "-32"}, {"d0df", "-33"}, {"d080", "-128"}, {"d1ff7f", "-129"}, {"d18000", "-32768"}, {"d2ffff7fff", "-32769"},
        {"d280000000", "-2147483648"}, {"d3ffffffff7fffffff", "-2147483649"}, {"d38000000000000000", "-9223372036854775808"},
        {"cb3ff8000000000000", "1.5f"}, {"cb8000000000000000", "-0f"}, {"cb7ff0000000000000", "inff"},
        {"a0", "\"\""}, {"a161", "\"a\""}, {"c400", "h''"}, {"c403010203", "h'010203'"}, {"90", "[]"}, {"80", "{}"}, {"9301a16102", "[1, \"a\", 2]"},
        {"82a16101a162c0", "{a: 1, b: null}"},
        {"d40510", "{$ext: 5, data: h'10'}"}, {"d505aabb", "{$ext: 5, data: h'aabb'}"}, {"d680aabbccdd", "{$ext: -128, data: h'aabbccdd'}"},
        {"d8" "7f" "000102030405060708090a0b0c0d0e0f", "{$ext: 127, data: h'000102030405060708090a0b0c0d0e0f'}"}, {"c70001", "{$ext: 1, data: h''}"},
        {"c70301aabbcc", "{$ext: 1, data: h'aabbcc'}"},
        {"d6ff5a4af6a5", "t'2018-01-02T03:04:05Z'"}, {"d7ffa1dcd7c85a4af6a5", "t'2018-01-02T03:04:05.678901234Z'"}, {"d6ffffffffff", "t'2106-02-07T06:28:15Z'"},
        {"d7ff0000000100000000", "t'2106-02-07T06:28:16Z'"}, {"c70cff000000000000000400000000", "t'2514-05-30T01:53:04Z'"},
        {"c70cff3b9ac9ffffffffffffffffff", "t'1969-12-31T23:59:59.999999999Z'"}, {"c70cff00000000fffffff1868b8400", "t'0000-01-01T00:00:00Z'"},
        {"c70cff000000000000003afff4417f", "t'9999-12-31T23:59:59Z'"},
        {"c70cff000000000000003afff44180", "{$ext: -1, data: h'000000000000003afff44180'}"}, {"d4ff00", "{$ext: -1, data: h'00'}"},
        {"d7ffffffffff00000000", "{$ext: -1, data: h'ffffffff00000000'}"}})
        Both(msgpack, hex, text);
    // Longer than necessary forms are read and written back in their shortest form.
    Both(msgpack, "cf0000000000000001", "1", "01");
    Both(msgpack, "d3ffffffffffffffff", "-1", "ff");
    Both(msgpack, "ca3fc00000", "1.5f", "cb3ff8000000000000");
    Both(msgpack, "d90161", "\"a\"", "a161");
    Both(msgpack, "da000161", "\"a\"", "a161");
    Both(msgpack, "db0000000161", "\"a\"", "a161");
    Both(msgpack, "c500010a", "h'0a'", "c4010a");
    Both(msgpack, "c6000000010a", "h'0a'", "c4010a");
    Both(msgpack, "dc0001c0", "[null]", "91c0");
    Both(msgpack, "dd00000001c0", "[null]", "91c0");
    Both(msgpack, "de0001a161c0", "{a: null}", "81a161c0");
    Both(msgpack, "df00000001a161c0", "{a: null}", "81a161c0");
    Both(msgpack, "c80001070a", "{$ext: 7, data: h'0a'}", "d4070a");
    Both(msgpack, "c900000001070a", "{$ext: 7, data: h'0a'}", "d4070a");
    bs::WriteOptions small; small.smallestFloats = true;
    Writes(msgpack, Value::Real(1.5), "ca3fc00000", small);
    Writes(msgpack, Value::Real(0.1), "cb3fb999999999999a", small);
    Writes(msgpack, Value::Real(1e300), "cb7e37e43c8800759c", small);
    // Length boundaries.
    for (const std::size_t n : {31u, 32u, 255u, 256u, 65535u, 65536u}) {
        auto list = Value::Array();
        list.array.resize(n);
        auto object = Value::Object();
        for (std::size_t i = 0; i < n; ++i) object.object.push_back({std::to_string(i), Value::Null()});
        for (const auto& v : {Value::Text(std::string(n, 'x')), Value::Bytes(Buffer(n)), list, object}) {
            for (const auto* f : {&msgpack, &cbor}) {
                bs::WriteOptions source; source.sourceKeyOrder = true;
                const auto bytes = f->write(v, source, {});
                const auto back = f->read(bytes.bytes, {}, {});
                Check(bytes && back && Show(back.value) == Show(v), "length boundary changed the value");
            }
        }
    }
    Reads(msgpack, "8301a16102a162c3a163", "{1: \"a\", 2: \"b\", true: \"c\"}", {}, "keys_stringified");
    Reads(msgpack, "85c001cb3ff00000000000000292010203c4020102048 1a16101 05", "{null: 1, 1.0: 2, [1,2]: 3, AQI: 4, {\"a\":1}: 5}", {}, "keys_stringified");
    Reads(msgpack, "8201c0a131c0", "duplicate_key");
    Reads(msgpack, "82a16101a16102", "duplicate_key");
    bs::ReadOptions options; options.duplicates = bs::Duplicates::first;
    Reads(msgpack, "84a16101a16202a16103a16104", "{a: 1, b: 2}", options, "duplicate_keys_dropped");
    options.duplicates = bs::Duplicates::last;
    Reads(msgpack, "84a16101a16202a16103a16104", "{b: 2, a: 4}", options, "duplicate_keys_dropped");
    options = {}; options.rejectNonTextKeys = true;
    Reads(msgpack, "8101c0", "non_text_key", options);
    Reads(msgpack, "a2c328", "invalid_utf8");
    options = {}; options.invalidTextAsBytes = true;
    Reads(msgpack, "a2c328", "h'c328'", options, "invalid_text_as_bytes");
    Reads(msgpack, "c1", "invalid_data");
    Reads(msgpack, "0102", "trailing_data");
    options = {}; options.sequence = bs::Sequence::array;
    Reads(msgpack, "0102", "[1, 2]", options, "sequence_values");
    Reads(msgpack, "01", "[1]", options);
    options.sequence = bs::Sequence::automatic;
    Reads(msgpack, "01", "1", options);
    Reads(msgpack, "0190", "[1, []]", options);
    for (const auto* bomb : {"dfffffffff", "ddffffffff0000", "c6ffffffff00", "dbffffffff", "c9ffffffff05", "dfffffffff00000000"}) Reads(msgpack, bomb, "truncated");
    // Timestamps: offsets are applied, values without an instant stay text.
    Writes(msgpack, Value::Timestamp("2018-01-02T05:04:05+02:00"), "d6ff5a4af6a5", {}, "timestamp_offsets_normalized");
    Writes(msgpack, Value::Timestamp("2018-01-02 03:04:05.0000000001Z"), "d6ff5a4af6a5", {}, "timestamps_rounded");
    Writes(msgpack, Value::Timestamp("2018-01-02"), "aa323031382d30312d3032", {}, "timestamps_as_text");
    Writes(msgpack, Value::Timestamp("nonsense"), "a86e6f6e73656e7365", {}, "timestamps_as_text");
    // Near misses of the carrier object are ordinary maps.
    Writes(msgpack, Object({{"$ext", Value::Integer(128)}, {"data", Raw("00")}}), "82a424657874cc80a464617461c40100");
    bs::WriteOptions literal; literal.extendedTypes = false;
    Writes(msgpack, Object({{"$ext", Value::Integer(1)}, {"data", Raw("00")}}), "82a42465787401a464617461c40100", literal);
}
void Cbor() {
    for (const auto& [hex, text] : std::initializer_list<std::pair<const char*, const char*>>{ // RFC 8949 appendix A
        {"00", "0"}, {"17", "23"}, {"1818", "24"}, {"1903e8", "1000"}, {"1a000f4240", "1000000"}, {"1b000000e8d4a51000", "1000000000000"},
        {"1bffffffffffffffff", "18446744073709551615u"}, {"20", "-1"}, {"3863", "-100"}, {"3b7fffffffffffffff", "-9223372036854775808"},
        {"f90000", "0f"}, {"f98000", "-0f"}, {"f93c00", "1f"}, {"fb3ff199999999999a", "1.1000000000000001f"}, {"f97bff", "65504f"}, {"fa47c35000", "100000f"},
        {"fa7f7fffff", "3.4028234663852886e+38f"}, {"fb7e37e43c8800759c", "1.0000000000000001e+300f"}, {"f90001", "5.9604644775390625e-08f"},
        {"f90400", "6.103515625e-05f"}, {"f9c400", "-4f"}, {"fbc010666666666666", "-4.0999999999999996f"}, {"f97c00", "inff"}, {"f9fc00", "-inff"},
        {"f903ff", "6.0975551605224609e-05f"}, {"fa33000000", "2.9802322387695312e-08f"}, {"fa387fe000", "6.1005353927612305e-05f"},
        {"f4", "false"}, {"f6", "null"}, {"f0", "{$simple: 16}"}, {"f8ff", "{$simple: 255}"},
        {"c074323031332d30332d32315432303a30343a30305a", "t'2013-03-21T20:04:00Z'"}, {"d903ec6a323031332d30332d3231", "t'2013-03-21'"},
        {"d818456449455446", "{$tag: 24, value: h'6449455446'}"}, {"d82063687474", "{$tag: 32, value: \"htt\"}"},
        {"40", "h''"}, {"4401020304", "h'01020304'"}, {"60", "\"\""}, {"62c3bc", "\"\xc3\xbc\""}, {"8301820203820405", "[1, [2, 3], [4, 5]]"},
        {"a26161016162820203", "{a: 1, b: [2, 3]}"}, {"c06161", "{$tag: 0, value: \"a\"}"}, {"c1f97e00", "{$tag: 1, value: nanf}"}, {"c26161", "{$tag: 2, value: \"a\"}"}})
        Both(cbor, hex, text);
    Both(cbor, "f7", "null", "f6");
    Both(cbor, "f97e00", "nanf", "f97e00");
    Both(cbor, "fb7ff8000000000001", "nanf", "f97e00");
    Both(cbor, "1800", "0", "00");
    Both(cbor, "1b0000000000000001", "1", "01");
    Both(cbor, "fb3ff8000000000000", "1.5f", "f93e00");
    Both(cbor, "c11a514b67b0", "t'2013-03-21T20:04:00Z'", "c074323031332d30332d32315432303a30343a30305a");
    Reads(cbor, "c1fb41d452d9ec200000", "t'2013-03-21T20:04:00.5Z'");
    Reads(cbor, "c1fbbff8000000000000", "t'1969-12-31T23:59:58.5Z'");
    Reads(cbor, "c120", "t'1969-12-31T23:59:59Z'");
    Reads(cbor, "c1fb3fb999999999999a", "t'1970-01-01T00:00:00.1Z'");
    Reads(cbor, "c1fbbe112e0be826d695", "t'1969-12-31T23:59:59.999999999Z'");
    Reads(cbor, "c1fb3ddb7cdfd9d7bdbb", "t'1970-01-01T00:00:00Z'", {}, "timestamps_rounded");
    Reads(cbor, "c11b0000003afff44180", "{$tag: 1, value: 253402300800}", {}, "tags_with_unexpected_content");
    Reads(cbor, "d86419 3c18", "t'2012-02-14'"); // day 15384
    Reads(cbor, "d864390a5b", "t'1962-09-28'"); // day -2652
    // Bignums.
    Both(cbor, "c249010000000000000000", "\"18446744073709551616\"", "74" "3138343436373434303733373039353531363136");
    Reads(cbor, "c349010000000000000000", "\"-18446744073709551617\"", {}, "bignums_as_text");
    Reads(cbor, "3bffffffffffffffff", "\"-18446744073709551616\"", {}, "bignums_as_text");
    Reads(cbor, "3b8000000000000000", "\"-9223372036854775809\"");
    Reads(cbor, "c240", "0");
    Reads(cbor, "c340", "-1");
    Reads(cbor, "c24a0000ffffffffffffffff", "18446744073709551615u");
    Reads(cbor, "c2583000000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", // 2^352-1
        "\"9173994463960286046443283581208347763186259956673124494950355357547691504353939232280074212440502746218495\"");
    bs::ReadOptions options; options.bignumsAsTags = true;
    for (const auto* big : {"c249010000000000000000", "c349010000000000000000", "3bffffffffffffffff"})
        Writes(cbor, cbor.read(Hex(big), options, {}).value, big);
    const auto large = [](std::size_t size) { // tag 2 with a `size`-byte string of 0x01
        auto bytes = Hex("c259");
        bytes.push_back(static_cast<std::byte>(size >> 8));
        bytes.push_back(static_cast<std::byte>(size & 255));
        bytes.resize(bytes.size() + size, std::byte{1});
        return bs::ReadCbor(bytes);
    };
    Check(large(512).value.kind == ValueKind::text && large(512).value.text.size() == 1231, "512-byte bignum");
    Check(large(513).value.kind == ValueKind::object && Reported(large(513).report, "bignums_as_tags") == "1", "513-byte bignum");
    // Indefinite lengths.
    Reads(cbor, "5f42010243030405ff", "h'0102030405'");
    Reads(cbor, "7f657374726561646d696e67ff", "\"streaming\"");
    Reads(cbor, "9f018202039f0405ffff", "[1, [2, 3], [4, 5]]");
    Reads(cbor, "bf61610161629f0203ffff", "{a: 1, b: [2, 3]}");
    Reads(cbor, "9fff", "[]");
    Reads(cbor, "bfff", "{}");
    Reads(cbor, "5fff", "h''");
    // Not well-formed.
    for (const auto* bad : {"ff", "1c", "1d", "1e", "1f", "3f", "df00", "fc", "fd", "fe", "f800", "f818", "f81f", "5f00ff", "5f6161ff", "5f5f4100ffff", "7f4100ff", "81ff",
             "8200ff", "a100ff", "bf00ff", "a1ff00", "5c", "9c", "bc", "dc"})
        Reads(cbor, bad, "invalid_data");
    for (const auto* cut : {"18", "19", "1a010203", "41", "61", "5affffffff00", "5bffffffffffffffff010203", "7affffffff00", "7b7fffffffffffffff010203", "81", "9b0000000100000000",
             "9bffffffffffffffff", "a1", "a16161", "bbffffffffffffffff", "c0", "f9", "f900", "fb00", "f8", "9f", "9f01", "bf", "bf6161", "5f", "5f4100", "8181818181"})
        Reads(cbor, cut, "truncated");
    Reads(cbor, "62c328", "invalid_utf8");
    Reads(cbor, "7f61c361a8ff", "invalid_utf8"); // a character split across chunks
    Reads(cbor, "0000", "trailing_data");
    options = {}; options.sequence = bs::Sequence::array;
    Reads(cbor, "008101", "[0, [1]]", options);
    Reads(cbor, "a201020304", "{1: 2, 3: 4}", {}, "keys_stringified");
    Reads(cbor, "a2016161613100", "duplicate_key");
    Reads(cbor, "d9d9f783010203", "[1, 2, 3]", {}, "self_described_tags_dropped");
    Reads(cbor, "d64101", "h'01'", {}, "encoding_hints_dropped");
    options = {}; options.tags = bs::Tags::drop;
    Reads(cbor, "d82063687474", "\"htt\"", options, "tags_dropped");
    options.tags = bs::Tags::reject;
    Reads(cbor, "d82063687474", "unsupported_tag", options);
    // Deterministic key order: shorter names first, then bytewise.
    const auto mixed = Object({{"b", Value::Integer(1)}, {"aa", Value::Integer(2)}, {"a", Value::Integer(3)}, {"", Value::Integer(4)}, {"\xc3\xa9", Value::Integer(5)}});
    Writes(cbor, mixed, "a5 6004 616103 616201 62616102 62c3a905", {}, "maps_reordered");
    bs::WriteOptions write; write.sourceKeyOrder = true;
    Writes(cbor, mixed, "a5 616201 62616102 616103 6004 62c3a905", write);
    write = {}; write.epochTimestamps = true;
    Writes(cbor, Value::Timestamp("2013-03-21T20:04:00Z"), "c11a514b67b0", write);
    Writes(cbor, Value::Timestamp("2013-03-21T20:04:00.5Z"), "c1fb41d452d9ec200000", write);
    Writes(cbor, Value::Timestamp("2013-03-21T20:04:00.123456789Z"), "c1fb41d452d9ec07e6b7", write, "timestamps_rounded");
    Writes(cbor, Value::Timestamp("2013-03-21 20:04:00z"), "c074323031332d30332d32315432303a30343a30305a");
    Writes(cbor, Value::Timestamp("20:04:00"), "6832303a30343a3030", {}, "timestamps_as_text");
    Writes(cbor, Object({{"$simple", Value::Integer(24)}}), "a1672473696d706c651818");
    // Every half-precision pattern survives as the same half.
    for (unsigned bits = 0; bits < 0x10000; ++bits) {
        if ((bits & 0x7c00) == 0x7c00 && (bits & 0x3ff)) continue; // NaN
        Buffer half{std::byte{0xf9}, static_cast<std::byte>(bits >> 8), static_cast<std::byte>(bits & 255)};
        const auto value = bs::ReadCbor(half);
        if (!value || bs::WriteCbor(value.value).bytes != half) Check(false, "half " + ToHex(half) + " changed");
    }
    ++checks;
}
void Bson() {
    for (const auto& [hex, text] : std::initializer_list<std::pair<const char*, const char*>>{
        {"0500000000", "{}"}, {"100000000161000000 0000000 0f83f00", "{a: 1.5f}"}, {"0e00000002610002000000620000", "{a: \"b\"}"},
        {"140000000461000c0000001030000a0000000000", "{a: [10]}"}, {"0d000000036100050000000000", "{a: {}}"},
        {"0f0000000561000200000000ffff00", "{a: h'ffff'}"}, {"0f0000000561000200000004ffff00", "{a: {$binary: h'ffff', subType: 4}}"},
        {"13000000056100060000000202000000ffff00", "{a: {$binary: h'ffff', subType: 2}}"},
        {"1400000007610056e1fc72e0c917e9c471416100", "{a: {$oid: \"56e1fc72e0c917e9c4714161\"}}"}, {"090000000861000100", "{a: true}"},
        {"10000000096100c5d8d6cc3b01000000", "{a: t'2012-12-24T12:15:30.501Z'}"}, {"10000000096100c33ce7b9bdffffff00", "{a: t'1960-12-24T12:15:30.499Z'}"},
        {"1000000009610000dc1fd277e6000000", "{a: {$date: 253402300800000}}"}, {"080000000a610000", "{a: null}"},
        {"0f0000000b610061626300696d0000", "{a: {$regularExpression: {pattern: \"abc\", options: \"im\"}}}"},
        {"1a0000000c610002000000620056e1fc72e0c917e9c471416100", "{a: {$dbPointer: {$ref: \"b\", $id: {$oid: \"56e1fc72e0c917e9c4714161\"}}}}"},
        {"0e0000000d610002000000620000", "{a: {$code: \"b\"}}"}, {"0e0000000e610002000000620000", "{a: {$symbol: \"b\"}}"},
        {"170000000f61000f000000020000006200050000000000", "{a: {$code: \"b\", $scope: {}}}"},
        {"0c0000001061000000008000", "{a: -2147483648}"}, {"100000001161002a00000015cd5b0700", "{a: {$timestamp: {t: 123456789, i: 42}}}"},
        {"10000000126100ffffffffffffff7f00", "{a: 9223372036854775807}"}, {"08000000ff610000", "{a: {$minKey: 1}}"}, {"080000007f610000", "{a: {$maxKey: 1}}"}})
        Both(bson, hex, text);
    Both(bson, "10000000126100010000000000000000", "{a: 1}", "0c0000001061000100000000");
    Reads(bson, "0800000006610000", "{a: null}", {}, "undefined_as_null");
    Reads(bson, "130000000461000b00000010000a0000000000", "{a: [10]}", {}, "array_indexes_ignored");
    // Decimal128.
    const char* const tenth = "180000001364000100000000000000000000000000403000";
    Reads(bson, tenth, "{d: \"1\"}", {}, "decimals_as_text");
    bs::ReadOptions options; options.decimalsAsObjects = true;
    for (const auto& [text, expected] : std::initializer_list<std::pair<const char*, const char*>>{
        {"0", "0"}, {"-0", "-0"}, {"0.1", "0.1"}, {"-1.25", "-1.25"}, {"1E+6111", "1E+6111"}, {"9.999999999999999999999999999999999E+6144", "9.999999999999999999999999999999999E+6144"},
        {"1E-6176", "1E-6176"}, {"1E+6144", "1.000000000000000000000000000000000E+6144"}, {"0E+9999", "0E+6111"}, {"0e-9999", "0E-6176"}, {"10E-6177", "1E-6176"},
        {"0.000001", "0.000001"}, {"0.0000001", "1E-7"}, {"NaN", "NaN"}, {"-inf", "-Infinity"}, {"Infinity", "Infinity"}, {"0.1000", "0.1000"},
        {"1234567890123456789012345678901234", "1234567890123456789012345678901234"}, {"12345678901234567890123456789012340", "1.234567890123456789012345678901234E+34"}}) {
        const auto written = bs::WriteBson(Object({{"d", Object({{"$numberDecimal", Value::Text(text)}})}}));
        Check(bool(written), "decimal write");
        const auto got = Show(bson.read(written.bytes, options, {}).value);
        Check(got == "{d: {$numberDecimal: \"" + std::string(expected) + "\"}}", std::string("decimal ") + text + " became " + got);
    }
    for (const auto* bad : {"", ".", "+", "1e", "1e+", "e5", "1.2.3", "0x1", "1E-6177", "1E+6145", "12345678901234567890123456789012345", " 1", "nanx"}) {
        const auto written = bs::WriteBson(Object({{"d", Object({{"$numberDecimal", Value::Text(bad)}})}}));
        Check(written && written.bytes[4] == std::byte{3}, std::string("inexact decimal accepted: ") + bad);
    }
    // Malformed.
    for (const auto* bad : {"0000000000", "0400000000", "ffffffff00", "0600000000 00", "0900000008610002 00", "0c000000026100000000 0000", "0d0000000261000100000001 00",
             "0800000014610000", "0900000008610000 01", "0a000000086100 0000 01", "0c00000002610000000000 00", "0800000008616161"})
        Reads(bson, bad, "invalid_data");
    Reads(bson, "0e00000002610002000000c30000", "invalid_utf8");
    Reads(bson, "0e000000026100020000006200", "truncated");
    Reads(bson, "ffffff7f00", "truncated");
    Reads(bson, "0b0000000a61000a610000", "duplicate_key");
    Reads(bson, "05000000000500000000", "trailing_data");
    options = {}; options.sequence = bs::Sequence::automatic;
    Reads(bson, "05000000000500000000", "[{}, {}]", options, "sequence_values");
    Reads(bson, "0500000000", "{}", options);
    // The top level.
    const auto list = Array({Object({{"a", Value::Null()}}), Object({})});
    Writes(bson, list, "root_not_document");
    Writes(bson, Value::Integer(1), "root_not_document");
    bs::WriteOptions write; write.root = bs::Root::sequence;
    Writes(bson, list, "080000000a6100000500000000", write, "documents_written");
    Writes(bson, Array({}), "root_not_document", write);
    Writes(bson, Array({Value::Null()}), "root_not_document", write);
    write.root = bs::Root::wrap;
    Writes(bson, Value::Integer(1), "100000001076616c7565000100000000", write, "root_wrapped");
    Writes(bson, Array({Value::Null()}), "140000000476616c7565000800000 00a30000000", write, "root_wrapped");
    write = {}; write.int64Only = true;
    Writes(bson, Object({{"a", Value::Integer(1)}}), "10000000126100010000000000000000", write);
    const auto high = Object({{"d", Value::Unsigned(UINT64_MAX)}});
    Writes(bson, high, "integer_range");
    write = {}; write.unsignedAsDecimal = true;
    Writes(bson, high, "1800000013 6400 ffffffffffffffff 0000000000004030 00", write, "integers_as_decimal128");
    Writes(bson, Object({{std::string("a\0b", 3), Value::Null()}}), "invalid_name");
    Writes(bson, Object({{"a", Value::Timestamp("2012-12-24T12:15:30.5019Z")}}), "10000000096100c5d8d6cc3b01000000", {}, "timestamps_rounded");
    // Extended JSON v2 spellings.
    const auto one = [](const char* name, Value v) { return Object({{"a", Object({{name, std::move(v)}})}}); };
    Writes(bson, one("$numberLong", Value::Text("1")), "10000000126100010000000000000000");
    Writes(bson, one("$numberInt", Value::Text("1")), "0c0000001061000100000000");
    Writes(bson, one("$numberDouble", Value::Text("1.5")), "10000000016100000000000000f83f00");
    Writes(bson, one("$date", Value::Text("2012-12-24T12:15:30.501Z")), "10000000096100c5d8d6cc3b01000000");
    Writes(bson, one("$date", Object({{"$numberLong", Value::Text("1356351330501")}})), "10000000096100c5d8d6cc3b01000000");
    Writes(bson, one("$binary", Object({{"base64", Value::Text("//8=")}, {"subType", Value::Text("00")}})), "0f0000000561000200000000ffff00");
    Writes(bson, one("$undefined", Value::Boolean(true)), "0800000006610000");
    write = {}; write.extendedTypes = false;
    Writes(bson, one("$numberInt", Value::Text("1")), "1f0000000361001700000002246e756d626572496e7400020000003100 0000", write);
}
void Limited() {
    for (const auto* f : {&msgpack, &cbor}) { // depth: 256 nested arrays pass, 257 do not
        const auto lead = f == &msgpack ? std::byte{0x91} : std::byte{0x81};
        for (const std::size_t depth : {256u, 257u, 300u, 100000u}) {
            Buffer deep(depth, lead);
            deep.push_back(std::byte{0});
            const auto read = f->read(deep, {}, {});
            Check(depth == 256 ? bool(read) : !read && read.failure->code == "depth_limit", std::string(f->id) + " depth " + std::to_string(depth));
            if (depth != 256) continue;
            Check(f->write(read.value, {}, {}).bytes == deep, "deep value did not round trip");
            auto more = Value::Array();
            more.array.push_back(read.value);
            Check(f->write(more, {}, {}).failure->code == "depth_limit", "writer depth limit ignored");
            bs::ReadOptions sequence; sequence.sequence = bs::Sequence::array;
            Check(f->read(deep, sequence, {}).failure->code == "depth_limit", "sequence depth limit ignored");
        }
        bs::Limits limits;
        limits.maximumItems = 4; // the array and three numbers
        const auto three = f == &msgpack ? Hex("93010203") : Hex("83010203"), four = f == &msgpack ? Hex("9401020304") : Hex("8401020304");
        Check(bool(f->read(three, {}, limits)), "item limit too tight");
        Check(f->read(four, {}, limits).failure->code == "item_limit", "item limit ignored");
        Check(f->write(f->read(four, {}, {}).value, {}, limits).failure->code == "item_limit", "writer item limit ignored");
        limits = {}; limits.maximumModelBytes = 3 * sizeof(Value);
        Check(bool(f->read(three, {}, limits)), "model limit too tight");
        Check(f->read(four, {}, limits).failure->code == "model_limit", "model limit ignored");
        limits = {}; limits.maximumSourceBytes = 4;
        Check(bool(f->read(three, {}, limits)) && f->read(four, {}, limits).failure->code == "source_limit", "source limit");
        limits = {}; limits.maximumOutputBytes = 4;
        Check(bool(f->write(f->read(three, {}, {}).value, {}, limits)) && f->write(f->read(four, {}, {}).value, {}, limits).failure->code == "output_limit", "output limit");
    }
    { // tag chains recurse, so they count as levels; maps of maps as keys stay bounded
        Buffer tags(100000, std::byte{0xd6});
        tags.push_back(std::byte{0});
        Check(bs::ReadCbor(tags).failure->code == "depth_limit", "tag chain accepted");
        Buffer keys;
        for (int i = 0; i < 200; ++i) keys.push_back(std::byte{0x81});
        keys.push_back(std::byte{0xa1}); keys.push_back(std::byte{'"'});
        for (int i = 0; i < 200; ++i) keys.push_back(std::byte{0});
        Check(bs::ReadMsgpack(keys).failure->code == "key_limit", "exponential key text accepted");
    }
    auto deep = Value::Object(); // BSON
    for (int i = 0; i < 255; ++i) deep = Object({{"a", std::move(deep)}});
    const auto written = bs::WriteBson(deep);
    Check(written && bs::ReadBson(written.bytes), "256 nested documents rejected");
    bs::Limits looser; looser.maximumDepth = 257;
    const auto deeper = bs::WriteBson(Object({{"a", deep}}), {}, looser);
    Check(deeper && bs::ReadBson(deeper.bytes).failure->code == "depth_limit", "257 nested documents accepted");
    Check(bs::WriteMsgpack(Value::Text("\xff")).failure->code == "invalid_utf8", "writer accepted invalid UTF-8");
    Check(bs::WriteMsgpack(Object({{"a", {}}, {"a", {}}})).failure->code == "duplicate_key", "writer accepted duplicate names");
    Check(!bs::ReadMsgpack({}) && !bs::ReadCbor({}) && !bs::ReadBson({}), "empty source accepted");
}
const Format& Named(std::string_view id) { return id == "msgpack" ? msgpack : id == "cbor" ? cbor : bson; }
void Registry() {
    registry::Registry formats;
    arken_fmt_binser_register(formats);
    Check(formats.formats().size() == 3 && formats.formatForFileName("A.MPK")->id == "msgpack" && formats.formatForFileName("a.cbor")->id == "cbor"
        && formats.formatForFileName("dump.bson")->id == "bson", "format lookup failed");
    for (const auto& sample : formats.samples()) {
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample " + sample.name);
        for (const auto& to : formats.formats()) {
            const auto label = sample.format + "/" + sample.name + " to " + to.id;
            const auto converted = formats.convert(sample.format, to.id, sample.bytes);
            Check(bool(converted), label + ": " + (converted ? "" : converted.failure->message));
            Check(converted.bytes == formats.convert(sample.format, to.id, sample.bytes).bytes && converted.mediaType == to.mediaType, label + " is not deterministic");
            Check(to.sniff(converted.bytes), label + " is not sniffed");
            const auto again = formats.convert(to.id, to.id, converted.bytes);
            Check(again && again.bytes == converted.bytes, label + " is not a fixed point");
        }
    }
    // Declared options and their values are accepted, others are not.
    const auto exercise = [&](const std::string& format, const std::vector<registry::OptionSpec>& specs) {
        for (const auto& spec : specs) {
            std::string choices = spec.type == "boolean" ? "true|false" : spec.type.substr(7);
            for (std::size_t at = 0; at <= choices.size();) {
                const auto end = std::min(choices.find('|', at), choices.size());
                registry::Options options;
                options.set(spec.name, choices.substr(at, end - at));
                for (const auto& sample : formats.samples()) {
                    if (sample.format != format) continue;
                    const auto result = formats.convert(format, format, sample.bytes, options);
                    Check(result || result.failure->code != "invalid_options", format + " refuses " + spec.name);
                }
                at = end + 1;
            }
            registry::Options options;
            options.set(spec.name, "nonsense");
            const auto valid = std::ranges::find_if(formats.samples(), [&](const auto& sample) { return sample.format == format; });
            Check(formats.convert(format, format, valid->bytes, options).failure->code == "invalid_options", format + " accepts nonsense for " + spec.name);
        }
    };
    for (const auto& decoder : formats.decoders()) exercise(decoder.format, decoder.options);
    for (const auto& encoder : formats.encoders()) exercise(encoder.format, encoder.options);
    registry::Options unknown;
    unknown.set("quality", "5");
    Check(formats.convert("cbor", "bson", formats.samples()[2].bytes, unknown).failure->code == "invalid_options", "unknown option accepted");
    registry::Options wrap;
    wrap.set("top_level", "wrap");
    const auto wrapped = formats.convert("msgpack", "bson", Hex("9101"), wrap);
    Check(wrapped && Reported(wrapped.report, "root_wrapped") == "1", "top_level=wrap failed");
    Check(formats.convert("msgpack", "bson", Hex("9101")).failure->code == "root_not_document", "array written as BSON");
    // Losses in a reader or a writer are flagged, and counted once per value.
    const auto reported = [&](const char* from, const char* to, std::string_view hex, const char* option, const char* value, const char* counter, bool lossy) {
        registry::Options chosen;
        if (*option) chosen.set(option, value);
        const auto result = formats.convert(from, to, Hex(hex), chosen);
        Check(result && Reported(result.report, counter) == "1" && (Reported(result.report, "lossy_output") == "true") == lossy,
            std::string(hex) + " to " + to + " did not report " + counter);
    };
    reported("cbor", "cbor", "c1fb3fbf9add3746f4c5", "", "", "timestamps_rounded", true); // 0.12345678901234...
    reported("cbor", "cbor", "d82001", "unknown_tags", "drop", "tags_dropped", true);
    reported("cbor", "cbor", "d82001", "", "", "tags_kept", false);
    reported("msgpack", "msgpack", "82a16101a16102", "duplicate_keys", "last", "duplicate_keys_dropped", true);
    const std::string_view fine = "a16174c0781f323032302d30312d30315430303a30303a30302e313233343536373839315a"; // {"t": 0("2020-01-01T00:00:00.1234567891Z")}
    reported("cbor", "bson", fine, "", "", "timestamps_rounded", true);
    reported("cbor", "cbor", fine, "timestamps", "epoch", "timestamps_rounded", true);
    reported("cbor", "msgpack", fine, "", "", "timestamps_rounded", true);
    for (const auto* nan : {"f97e01", "f97d00", "fa7fc00001", "fb7ff8000000000123"}) reported("cbor", "cbor", nan, "", "", "nan_payloads_dropped", false);
    for (const auto* nan : {"f97e00", "f9fe00", "fa7fc00000", "fb7ff8000000000000"})
        Check(Reported(formats.convert("cbor", "cbor", Hex(nan)).report, "nan_payloads_dropped").empty(), "plain NaN counted");
    const auto half = formats.convert("cbor", "msgpack", Hex("f9fe01"));
    Check(half && ToHex(half.bytes) == "cbfff8040000000000", "half NaN payload lost");
    // Sniffers must not claim ordinary files.
    for (const std::string_view text : {"hello world", "{\"a\": 1}", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", "PK\x03\x04", "\xef\xbb\xbftext", "\xff\xfe" "a", "GIF89a", "\xff\xd8\xff\xe0", "\xdf\xbf text"})
        for (const auto* f : {&msgpack, &cbor, &bson}) Check(!f->sniff(std::as_bytes(std::span(text))), std::string(f->id) + " sniffs foreign bytes");
}
void Sweeps() {
    registry::Registry formats;
    arken_fmt_binser_register(formats);
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    const auto next = [&] { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; };
    std::size_t accepted = 0, rejected = 0;
    for (const auto& sample : formats.samples()) {
        const auto& f = Named(sample.format);
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut) {
            const auto partial = f.read(bs::Bytes(sample.bytes).first(cut), {}, {});
            Check(!partial && partial.failure->code == "truncated" && partial.value.kind == ValueKind::null, sample.name + " truncated at " + std::to_string(cut) + " was accepted");
            (void)f.sniff(bs::Bytes(sample.bytes).first(cut));
        }
        for (int round = 0; round < 60000; ++round) {
            auto bytes = sample.bytes;
            for (auto edits = 1 + next() % 4; edits--;) {
                const auto at = next() % bytes.size();
                switch (next() % 4) {
                    case 0: bytes[at] = static_cast<std::byte>(next() & 255); break;
                    case 1: bytes[at] ^= static_cast<std::byte>(1u << (next() % 8)); break;
                    case 2: bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::byte>(next() & 255)); break;
                    default: if (bytes.size() > 1) bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at)); break;
                }
            }
            (void)f.sniff(bytes);
            bs::ReadOptions options;
            options.sequence = static_cast<bs::Sequence>(next() % 3);
            options.duplicates = static_cast<bs::Duplicates>(next() % 3);
            options.invalidTextAsBytes = next() % 2;
            options.tags = static_cast<bs::Tags>(next() % 2);
            options.bignumsAsTags = next() % 2;
            options.decimalsAsObjects = next() % 2;
            const auto read = f.read(bytes, options, {});
            if (!read) { ++rejected; Check(!read.failure->code.empty() && read.value.kind == ValueKind::null, "untyped failure"); continue; }
            ++accepted;
            // Whatever is accepted can be written by every writer that has a form for it, and read again.
            for (const auto* to : {&msgpack, &cbor, &bson}) {
                bs::WriteOptions write;
                write.root = bs::Root::wrap;
                write.unsignedAsDecimal = true;
                write.epochTimestamps = next() % 2;
                write.smallestFloats = next() % 2;
                const auto written = to->write(read.value, write, {});
                if (!written) {
                    Check(to == &bson && written.failure->code == "invalid_name", "writer failed: " + written.failure->code);
                    continue;
                }
                const auto back = to->read(written.bytes, {}, {});
                Check(bool(back), std::string(to->id) + " cannot read its own output " + ToHex(written.bytes));
                Check(to->write(back.value, write, {}).bytes == to->write(to->read(written.bytes, {}, {}).value, write, {}).bytes, "not deterministic");
            }
        }
    }
    Check(accepted > 10000 && rejected > 10000, "the mutation sweep is one-sided");
    std::printf("mutations: %zu accepted, %zu rejected\n", accepted, rejected);
}
// Oracle bridge (tests/oracle.py): one request per line on stdin, "<from> <to> <hex> [name=value ...]";
// the answer is "ok <hex> [name=value ...]" or "error <code>". No files are touched.
int Bridge() {
    registry::Registry formats;
    arken_fmt_binser_register(formats);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::vector<std::string> words;
        for (std::size_t at = 0; at <= line.size();) {
            const auto end = std::min(line.find(' ', at), line.size());
            words.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        if (words.size() < 3) return 2;
        registry::Options options;
        for (std::size_t i = 3; i < words.size(); ++i) {
            const auto split = words[i].find('=');
            if (split == std::string::npos) return 2;
            options.set(words[i].substr(0, split), words[i].substr(split + 1));
        }
        const auto result = formats.convert(words[0], words[1], Hex(words[2]), options);
        if (!result) { std::printf("error %s\n", result.failure->code.c_str()); continue; }
        std::printf("ok %s", ToHex(result.bytes).c_str());
        for (const auto& [name, value] : result.report) std::printf(" %s=%s", name.c_str(), value.c_str());
        std::printf("\n");
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(bs::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--bridge")) return Bridge();
    }
    try { Msgpack(); Cbor(); Bson(); Limited(); Registry(); Sweeps(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Binary serialisation checks passed: %u\n", checks);
    return 0;
}
