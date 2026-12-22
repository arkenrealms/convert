#include "detail.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only zlib inflater is used, always with a fixed caller-owned
// output buffer (z_expandable=0). Every other decoder is compiled out.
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
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::xcf::detail {
bool InflateExact(Bytes input, std::span<std::uint8_t> output) {
    // The inflater refills four bytes ahead. A complete stream has its four Adler-32 bytes there,
    // so touching the zero guard means the stream is cut.
    constexpr std::size_t guard = 8;
    if (output.empty() || output.size() > 1u << 20 || input.size() > 1u << 22) return false;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const int ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), static_cast<int>(output.size()), 0, 1);
    if (!ok || static_cast<std::size_t>(z.zout - z.zout_start) != output.size()) return false;
    if (z.hit_zeof_once || z.num_bits < 0) return false;
    const auto loaded = static_cast<std::uint64_t>(z.zbuffer - source.data()) * 8;
    if (loaded < static_cast<std::uint64_t>(z.num_bits)) return false;
    const auto end = (loaded - static_cast<std::uint64_t>(z.num_bits) + 7) / 8;
    if (end + 4 > input.size()) return false;
    std::uint32_t stored = 0;
    for (std::size_t i = 0; i < 4; ++i) stored = (stored << 8) | source[static_cast<std::size_t>(end) + i];
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < output.size();) {
        const std::size_t stop = std::min(output.size(), i + 5552);
        for (; i < stop; ++i) {
            a += output[i];
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return stored == ((b << 16) | a);
}
} // namespace arken::fmt::xcf::detail
