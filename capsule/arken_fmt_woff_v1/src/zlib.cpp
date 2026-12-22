#include "detail.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>

// Private instantiations: only stb_image's zlib inflater (always into a fixed, caller-owned
// buffer, so it never allocates output) and stb_image_write's deterministic zlib compressor.
// The unused image entry points are static to this file and discarded.
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::woff::detail {
namespace {
std::uint32_t Adler32(Bytes data) {
    std::uint32_t a = 1, b = 0;
    std::size_t at = 0;
    while (at < data.size()) {
        const auto end = std::min(data.size(), at + 5552);
        for (; at < end; ++at) {
            a += std::to_integer<std::uint32_t>(data[at]);
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}
} // namespace

InflateStatus InflateZlib(Bytes input, std::size_t expected, std::vector<std::byte>& output) {
    // The inflater substitutes zero bits at the end of input. Explicit zero guard bytes keep every
    // legitimate read-ahead inside real memory, so the consumed bit count stays observable.
    constexpr std::size_t guard = 8;
    constexpr std::size_t slack = 259; // one maximal match: tells "too long" from "corrupt"
    constexpr auto largest = std::size_t(std::numeric_limits<int>::max()) - 1024;
    if (expected > largest || input.size() > largest) return InflateStatus::overflow;
    if (input.size() < 8) return InflateStatus::corrupt; // header, one block, Adler-32
    const auto cmf = Byte(input, 0), flags = Byte(input, 1);
    if ((cmf & 15) != 8 || (cmf >> 4) > 7 || (cmf * 256 + flags) % 31 || (flags & 0x20)) return InflateStatus::corrupt;
    // Deflate cannot expand by more than 1032:1, so a huge claim fails before its allocation.
    if (expected / 1032 > input.size()) return InflateStatus::short_output;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    std::memcpy(source.data(), input.data(), input.size());
    output.assign(expected + slack, std::byte{0});
    stbi__zbuf z{};
    z.zbuffer = source.data() + 2;
    z.zbuffer_end = source.data() + source.size();
    const auto ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), static_cast<int>(output.size()), 0, 0);
    const auto produced = static_cast<std::size_t>(z.zout - z.zout_start);
    if (produced > expected) return InflateStatus::overflow;
    if (!ok || z.hit_zeof_once || z.num_bits < 0) return InflateStatus::corrupt;
    const auto loaded = std::uint64_t(z.zbuffer - source.data()) * 8;
    if (loaded < std::uint64_t(z.num_bits)) return InflateStatus::corrupt;
    const auto consumed = (loaded - std::uint64_t(z.num_bits) + 7) / 8;
    if (consumed + 4 != input.size()) return InflateStatus::corrupt; // Adler-32 ends the stream and the input
    output.resize(produced);
    if (Adler32(output) != Be32(input, static_cast<std::size_t>(consumed))) return InflateStatus::corrupt;
    return produced == expected ? InflateStatus::ok : InflateStatus::short_output;
}

bool DeflateZlib(Bytes input, int effort, std::vector<std::byte>& output) {
    output.clear();
    if (input.empty() || input.size() > std::size_t(std::numeric_limits<int>::max() / 4)) return false;
    // stb takes a mutable pointer but only reads it.
    auto* data = const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(input.data()));
    int size = 0;
    const std::unique_ptr<unsigned char, decltype(&std::free)> compressed(
        stbi_zlib_compress(data, static_cast<int>(input.size()), &size, effort), std::free);
    if (!compressed || size <= 0) return false;
    const auto* first = reinterpret_cast<const std::byte*>(compressed.get());
    output.assign(first, first + size);
    return true;
}
} // namespace arken::fmt::woff::detail
