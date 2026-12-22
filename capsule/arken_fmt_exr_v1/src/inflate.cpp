#include "internal.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only raw-deflate inflater is used, always with a fixed output
// buffer (z_expandable=0). Every other decoder is compiled out.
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
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::exr::detail {
namespace {
std::uint32_t Adler32(Raw bytes) noexcept {
    std::uint32_t a = 1, b = 0;
    for (std::size_t at = 0; at < bytes.size();) {
        const std::size_t end = std::min<std::size_t>(bytes.size(), at + 5552);
        for (; at < end; ++at) {
            a += bytes[at];
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}
}

bool InflateZlib(Raw input, std::size_t expected, std::vector<std::uint8_t>& output) {
    if (input.size() < 6 || (input[0] & 15) != 8 || (input[0] >> 4) > 7) return false;
    if ((input[0] * 256u + input[1]) % 31 || (input[1] & 0x20)) return false;
    // The inflater reads ahead; explicit zero guard bytes keep that inside real memory and
    // make the consumed bit count observable. One maximal match of output slack separates
    // "expands past its declared size" from an exact fit.
    constexpr std::size_t guard = 8, slack = 259;
    if (expected > std::size_t(std::numeric_limits<int>::max()) - slack) return false;
    const auto body = input.subspan(2);
    std::vector<stbi_uc> source(body.size() + guard, 0);
    std::memcpy(source.data(), body.data(), body.size());
    output.assign(expected + slack, 0);
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const int ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), int(output.size()), 0, 0);
    if (!ok || std::size_t(z.zout - z.zout_start) != expected) return false;
    if (z.hit_zeof_once || z.num_bits < 0) return false;
    const auto loaded = std::uint64_t(z.zbuffer - source.data()) * 8;
    if (loaded < std::uint64_t(z.num_bits)) return false;
    const auto end = std::size_t((loaded - std::uint64_t(z.num_bits) + 7) / 8);
    if (end + 4 > body.size()) return false;
    output.resize(expected);
    const std::uint32_t declared = (std::uint32_t(body[end]) << 24) | (std::uint32_t(body[end + 1]) << 16)
        | (std::uint32_t(body[end + 2]) << 8) | body[end + 3];
    return declared == Adler32(output);
}
} // namespace arken::fmt::exr::detail
