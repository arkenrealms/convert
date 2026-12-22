#include "detail.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only zlib inflater is used, always with a fixed
// caller-owned output buffer (z_expandable=0), so it never allocates output.
// Every other decoder is compiled out.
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
#if defined(__GNUC__) && !defined(__clang__)
// Same GCC false positive as arken_image_codecs_v1/src/raster.cpp; the static
// API functions of this private implementation are intentionally unused here.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif


namespace arken::fmt::xps::detail {
bool InflateRaw(Bytes input, std::size_t expected, std::string& output) {
    // The inflater reads ahead and substitutes zero bits at the end of input. Explicit zero
    // guard bytes keep that read-ahead in real memory, so the consumed length is observable:
    // the stream must end within the last real byte. `slack` leaves room for one maximal
    // match beyond the declared size, so a lying header is detected instead of clipped.
    constexpr std::size_t guard = 8, slack = 259;
    if (expected > std::size_t(std::numeric_limits<int>::max()) - slack) return false;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    output.assign(expected + slack, '\0');
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const auto ok = stbi__do_zlib(&z, output.data(), static_cast<int>(output.size()), 0, 0);
    const auto produced = static_cast<std::size_t>(z.zout - z.zout_start);
    if (!ok || produced != expected) return false;
    if (z.hit_zeof_once || z.num_bits < 0 || z.zbuffer >= z.zbuffer_end) return false;
    const auto loadedBits = std::uint64_t(z.zbuffer - source.data()) * 8;
    if (loadedBits < std::uint64_t(z.num_bits)) return false;
    const auto consumed = loadedBits - std::uint64_t(z.num_bits);
    const auto available = std::uint64_t(input.size()) * 8;
    if (consumed > available || consumed + 8 <= available) return false;
    output.resize(expected);
    return true;
}
} // namespace arken::fmt::xps::detail
