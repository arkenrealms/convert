#include "detail.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// A private instantiation of stb_image's zlib inflater, always with a fixed caller-owned
// output buffer; every image decoder is compiled out (same shape as
// arken_document_extraction_v1/src/inflate.cpp).
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::svg::detail {
namespace {
std::uint8_t At(Bytes b, std::size_t i) { return std::to_integer<std::uint8_t>(b[i]); }
std::uint32_t Le32(Bytes b, std::size_t i) {
    return std::uint32_t(At(b, i)) | (std::uint32_t(At(b, i + 1)) << 8) | (std::uint32_t(At(b, i + 2)) << 16) | (std::uint32_t(At(b, i + 3)) << 24);
}
std::uint32_t Crc32(std::string_view data) {
    std::uint32_t table[256];
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    std::uint32_t crc = 0xffffffffu;
    for (const char c : data) crc = table[(crc ^ static_cast<std::uint8_t>(c)) & 0xff] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}
// Offset of the deflate stream, or 0 when the member header is invalid or truncated.
std::size_t HeaderBytes(Bytes b) {
    if (b.size() < 18 || !IsGzip(b)) return 0;
    const auto flags = At(b, 3);
    if (flags & 0xe0) return 0;
    std::size_t at = 10;
    if (flags & 4) {
        if (at + 2 > b.size()) return 0;
        at += 2 + std::size_t(At(b, at)) + (std::size_t(At(b, at + 1)) << 8);
    }
    for (const int field : {8, 16}) { // file name, comment
        if (!(flags & field)) continue;
        while (at < b.size() && At(b, at) != 0) ++at;
        ++at;
    }
    if (flags & 2) at += 2;
    return at + 8 < b.size() ? at : 0;
}
struct Inflated { bool ok; std::size_t produced; std::size_t consumed; };
Inflated Run(Bytes input, char* output, std::size_t capacity) {
    // Eight zero guard bytes keep the inflater's read-ahead inside real memory, so the
    // consumed byte count is exact.
    std::vector<stbi_uc> source(input.size() + 8, 0);
    std::memcpy(source.data(), input.data(), input.size());
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const bool ok = stbi__do_zlib(&z, output, int(capacity), 0, 0) != 0 && !z.hit_zeof_once && z.num_bits >= 0;
    const auto bits = std::uint64_t(z.zbuffer - source.data()) * 8;
    const auto left = z.num_bits > 0 ? std::uint64_t(z.num_bits) : 0;
    const auto used = bits > left ? bits - left : 0;
    return {ok, std::size_t(z.zout - z.zout_start), std::size_t((used + 7) / 8)};
}
}
bool IsGzip(Bytes b) { return b.size() >= 3 && At(b, 0) == 0x1f && At(b, 1) == 0x8b && At(b, 2) == 8; }

std::string InflateGzip(Bytes source, std::uint64_t limit) {
    const auto header = HeaderBytes(source);
    if (header == 0) throw Failure{Error::corrupt_gzip};
    const auto body = source.subspan(header, source.size() - header - 8);
    const std::uint64_t expected = Le32(source, source.size() - 4);
    if (expected > limit || expected > 0x7ffffe00u) throw Failure{Error::inflate_limit};
    // Deflate cannot expand by more than about 1032:1, so a larger claim is a lie.
    if (expected == 0 || expected / 1032 > body.size() + 1) throw Failure{Error::corrupt_gzip};
    std::string output(std::size_t(expected) + 259, '\0'); // one maximal match of slack
    const auto result = Run(body, output.data(), output.size());
    if (!result.ok || result.produced != expected || result.consumed != body.size()) throw Failure{Error::corrupt_gzip};
    output.resize(std::size_t(expected));
    if (Crc32(output) != Le32(source, source.size() - 8)) throw Failure{Error::corrupt_gzip};
    return output;
}
std::string InflatePrefix(Bytes source, std::size_t maximum) {
    const auto header = HeaderBytes(source);
    if (header == 0) return {};
    std::string output(maximum, '\0');
    const auto window = source.subspan(header, std::min<std::size_t>(source.size() - header, 4 * maximum));
    output.resize(std::min(maximum, Run(window, output.data(), output.size()).produced));
    return output;
}
}
