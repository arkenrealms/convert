#pragma once
// A small Matroska writer for tests: every structure is spelled out, nothing is inferred.
#include "arken_fmt_matroska_v1/matroska.hpp"
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mk {
using Buffer = std::vector<std::byte>;
inline unsigned checks = 0;
inline void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
inline Buffer O(std::initializer_list<unsigned> values) {
    Buffer out;
    for (const auto v : values) out.push_back(std::byte(v & 0xFF));
    return out;
}
inline Buffer T(std::string_view text) {
    Buffer out;
    for (const char c : text) out.push_back(std::byte(static_cast<unsigned char>(c)));
    return out;
}
inline Buffer Cat(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}
inline void Id(Buffer& out, std::uint32_t id) {
    for (int shift = 24; shift >= 0; shift -= 8)
        if (id >> shift) out.push_back(std::byte((id >> shift) & 0xFF));
}
// Shortest size form unless `width` asks for a longer one.
inline Buffer Vint(std::uint64_t value, unsigned width = 0) {
    unsigned n = width ? width : 1;
    if (!width)
        while (value >= (std::uint64_t(1) << (7 * n)) - 1) ++n;
    const auto coded = value | (std::uint64_t(1) << (7 * n));
    Buffer out;
    for (unsigned i = n; i-- > 0;) out.push_back(std::byte((coded >> (8 * i)) & 0xFF));
    return out;
}
inline Buffer E(std::uint32_t id, const Buffer& payload, unsigned width = 0) {
    Buffer out;
    Id(out, id);
    const auto size = Vint(payload.size(), width);
    out.insert(out.end(), size.begin(), size.end());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
inline Buffer Unsized(std::uint32_t id, const Buffer& payload, unsigned width = 8) {
    Buffer out;
    Id(out, id);
    const auto size = Vint((std::uint64_t(1) << (7 * width)) - 1, width);
    out.insert(out.end(), size.begin(), size.end());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
inline Buffer Be(std::uint64_t value, unsigned bytes) {
    Buffer out;
    for (unsigned i = bytes; i-- > 0;) out.push_back(std::byte((value >> (8 * i)) & 0xFF));
    return out;
}
inline Buffer U(std::uint32_t id, std::uint64_t value) {
    unsigned n = 1;
    while (n < 8 && value >> (8 * n)) ++n;
    return E(id, Be(value, n));
}
inline Buffer F(std::uint32_t id, double value) {
    std::uint64_t raw = 0;
    static_assert(sizeof raw == sizeof value);
    std::memcpy(&raw, &value, 8);
    return E(id, Be(raw, 8));
}
inline Buffer Header(std::string_view docType = "matroska", unsigned docReadVersion = 2) {
    return E(0x1A45DFA3, Cat({U(0x4286, 1), U(0x42F7, 1), U(0x42F2, 4), U(0x42F3, 8), E(0x4282, T(docType)), U(0x4287, 4), U(0x4285, docReadVersion)}));
}
inline Buffer Info() { return E(0x1549A966, Cat({U(0x2AD7B1, 1000000), E(0x4D80, T("test")), E(0x5741, T("test"))})); }
inline Buffer Audio(unsigned number, std::string_view codec, double rate, unsigned channels, unsigned bits, const Buffer& extra = {}) {
    return E(0xAE, Cat({U(0xD7, number), U(0x73C5, number), U(0x83, 2), E(0x86, T(codec)), extra,
        E(0xE1, Cat({F(0xB5, rate), U(0x9F, channels), bits ? U(0x6264, bits) : Buffer{}}))}));
}
inline Buffer Tracks(const Buffer& entries) { return E(0x1654AE6B, entries); }
inline Buffer BlockBody(unsigned track, int time, unsigned lacing, const Buffer& body, unsigned flags = 0x80) {
    return Cat({Vint(track), Be(std::uint16_t(std::int16_t(time)), 2), O({flags | (lacing << 1)}), body});
}
inline Buffer Simple(unsigned track, int time, const Buffer& body, unsigned lacing = 0) { return E(0xA3, BlockBody(track, time, lacing, body)); }
inline Buffer Group(unsigned track, int time, const Buffer& body, std::int64_t discard = 0, unsigned lacing = 0) {
    return E(0xA0, Cat({E(0xA1, BlockBody(track, time, lacing, body, 0)), discard ? E(0x75A2, Be(std::uint64_t(discard), 8)) : Buffer{}}));
}
enum : unsigned { xiph = 1, fixedSize = 2, ebml = 3 };
inline Buffer Lace(unsigned lacing, const std::vector<Buffer>& frames) {
    Buffer out = O({unsigned(frames.size() - 1)});
    for (std::size_t i = 0; i + 1 < frames.size(); ++i) {
        const auto size = frames[i].size();
        Buffer coded;
        if (lacing == xiph) {
            for (auto rest = size;; rest -= 255) {
                coded.push_back(std::byte(rest >= 255 ? 255 : rest));
                if (rest < 255) break;
            }
        } else if (lacing == ebml) {
            if (i == 0) {
                coded = Vint(size);
            } else {
                const auto difference = std::int64_t(size) - std::int64_t(frames[i - 1].size());
                unsigned n = 1;
                while (difference > (std::int64_t(1) << (7 * n - 1)) - 1 || difference < -((std::int64_t(1) << (7 * n - 1)) - 1)) ++n;
                coded = Vint(std::uint64_t(difference + (std::int64_t(1) << (7 * n - 1)) - 1), n);
            }
        }
        out.insert(out.end(), coded.begin(), coded.end());
    }
    for (const auto& f : frames) out.insert(out.end(), f.begin(), f.end());
    return out;
}
inline Buffer Cluster(std::uint64_t time, const Buffer& blocks) { return E(0x1F43B675, Cat({U(0xE7, time), blocks})); }
inline Buffer Segment(const Buffer& content) { return E(0x18538067, content); }
inline Buffer File(const Buffer& tracks, const Buffer& clusters, std::string_view docType = "matroska") {
    return Cat({Header(docType), Segment(Cat({Info(), Tracks(tracks), clusters}))});
}
} // namespace mk
