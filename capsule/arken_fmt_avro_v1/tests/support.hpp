#pragma once
#include "arken_fmt_avro_v1/avro.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

// Shared by the test executables: a tiny Avro writer (container and primitives only) and
// the canonical text dump that tests/oracle.py also writes.
namespace test {
namespace avro = arken::fmt::avro;
namespace models = arken::file_conversion::v1::models;
namespace tabular = arken::document::v1::tabular;
using Buffer = std::vector<std::byte>;
inline unsigned checks = 0;
inline void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
inline Buffer operator+(Buffer a, const Buffer& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
inline Buffer Raw(std::initializer_list<unsigned> values) {
    Buffer out;
    for (const auto v : values) out.push_back(static_cast<std::byte>(v));
    return out;
}
inline Buffer Chars(std::string_view text) {
    Buffer out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
inline Buffer Long(std::int64_t value) {
    Buffer out;
    auto v = (static_cast<std::uint64_t>(value) << 1) ^ (value < 0 ? ~std::uint64_t(0) : 0);
    for (; v >= 0x80; v >>= 7) out.push_back(static_cast<std::byte>((v & 0x7f) | 0x80));
    out.push_back(static_cast<std::byte>(v));
    return out;
}
inline Buffer Text(std::string_view text) { return Long(static_cast<std::int64_t>(text.size())) + Chars(text); }
inline Buffer Sized(const Buffer& bytes) { return Long(static_cast<std::int64_t>(bytes.size())) + bytes; }
inline Buffer Sync() { return Chars("0123456789abcdef"); }
inline Buffer Header(std::string_view schema, std::string_view codec = "null") {
    return Raw({'O', 'b', 'j', 1}) + Long(2) + Text("avro.schema") + Text(schema) + Text("avro.codec") + Text(codec) + Long(0) + Sync();
}
inline Buffer Block(std::int64_t count, const Buffer& stored) { return Long(count) + Sized(stored) + Sync(); }
inline Buffer File(std::string_view schema, std::int64_t count, const Buffer& body) { return Header(schema) + Block(count, body); }

inline std::string Hex(std::uint64_t v, int digits) {
    std::string out;
    for (int i = digits - 1; i >= 0; --i) out.push_back("0123456789abcdef"[(v >> (4 * i)) & 15]);
    return out;
}
inline void Dump(const models::Value& v, std::string& out) {
    using K = models::ValueKind;
    const auto text = [&](const std::string& s) { out += std::to_string(s.size()) + ":" + s; };
    switch (v.kind) {
        case K::null: out += "n;"; return;
        case K::boolean: out += v.boolean ? "b1;" : "b0;"; return;
        case K::integer: out += "i" + std::to_string(v.integer) + ";"; return;
        case K::unsignedInteger: out += "u" + std::to_string(v.unsignedInteger) + ";"; return;
        case K::real: out += std::isnan(v.real) ? std::string("rnan;") : "r" + Hex(std::bit_cast<std::uint64_t>(v.real), 16) + ";"; return;
        case K::text: out += "s"; text(v.text); return;
        case K::timestamp: { // fraction digits depend on the unit, which the oracle does not expose: compare without trailing zeros
            std::string t = v.text;
            const bool utc = t.back() == 'Z';
            if (utc) t.pop_back();
            if (t.find('.') != std::string::npos)
                while (t.back() == '0') t.pop_back();
            out += "t" + t + (utc ? "Z;" : ";");
            return;
        }
        case K::bytes:
            out += "x";
            for (const auto b : v.bytes) out += Hex(std::to_integer<std::uint64_t>(b), 2);
            out += ";";
            return;
        case K::array:
            out += "[";
            for (const auto& item : v.array) Dump(item, out);
            out += "]";
            return;
        case K::object:
            out += "{";
            for (const auto& member : v.object) { text(member.name); Dump(member.value, out); }
            out += "}";
            return;
    }
}
inline std::string Dump(const models::Value& v) { std::string out; Dump(v, out); return out; }
inline bool Fails(const avro::DecodeResult& r, avro::Error error) { return r.error == error && r.value.kind == models::ValueKind::null && r.info.records == 0; }
inline bool Fails(const avro::TableResult& r, avro::Error error) { return r.error == error && r.table.rows.empty() && r.info.records == 0; }
}
