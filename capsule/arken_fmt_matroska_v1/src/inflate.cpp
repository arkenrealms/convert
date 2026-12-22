#include "detail.hpp"
#include <cstdlib>
#include <cstring>

// Only stb_image's memory-only zlib inflater is used, always with a fixed caller-owned
// output buffer, so it never allocates. Every image decoder is compiled out or unused.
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

namespace arken::fmt::matroska::detail {
bool InflateZlib(Bytes input, std::vector<unsigned char>& source, std::vector<char>& output, std::size_t& produced) {
    if (input.size() < 8 || input.size() > 0x7fffff00u) return false; // 2-byte header, data, 4-byte Adler-32
    constexpr std::size_t guard = 8; // the inflater reads ahead; keep that inside real memory
    source.assign(input.size() + guard, 0);
    std::memcpy(source.data(), input.data(), input.size());
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    if (!stbi__do_zlib(&z, output.data(), int(output.size()), 0, 1)) return false;
    produced = std::size_t(z.zout - z.zout_start);
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < produced; ++i) {
        a = (a + static_cast<unsigned char>(output[i])) % 65521u;
        b = (b + a) % 65521u;
    }
    const auto* tail = source.data() + input.size() - 4;
    const std::uint32_t stored = (std::uint32_t(tail[0]) << 24) | (std::uint32_t(tail[1]) << 16)
        | (std::uint32_t(tail[2]) << 8) | tail[3];
    return stored == ((b << 16) | a);
}
} // namespace arken::fmt::matroska::detail
