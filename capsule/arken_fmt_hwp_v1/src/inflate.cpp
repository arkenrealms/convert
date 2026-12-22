#include "detail.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>

// Only stb_image's memory-only inflater is used, always with a fixed caller-owned output
// buffer (z_expandable = 0). Every other decoder is compiled out.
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
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::hwp::detail {
std::uint32_t Crc32(Bytes bytes) noexcept {
    std::uint32_t table[256];
    for (std::uint32_t i = 0; i < 256; ++i) {
        auto c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) crc = table[(crc ^ std::to_integer<std::uint32_t>(b)) & 0xff] ^ (crc >> 8);
    return ~crc;
}

Inflated InflateRaw(Bytes input, std::uint64_t limit, std::uint64_t expected) {
    // The inflater reads ahead and substitutes zero bits at the end of input. Explicit zero
    // guard bytes keep that inside real memory, so the consumed bit count is observable.
    constexpr std::size_t guard = 8;
    // One stored block (the largest single write) beyond the wanted size separates "too large"
    // from "corrupt": output that stops short of `capacity - slack` was not cut by the buffer.
    constexpr std::uint64_t slack = 65536 + 258;
    constexpr std::uint64_t engineLimit = 0x7fffffffull - slack;
    if (input.empty()) Fail(Error::corrupt_stream, "A compressed stream is empty.");
    if (input.size() > engineLimit) Fail(Error::expansion_limit);
    // Deflate cannot expand by more than 1032:1.
    const std::uint64_t ceiling = std::min({limit, engineLimit, std::uint64_t(input.size()) * 1032 + 1032});
    if (expected > ceiling) Fail(expected > limit ? Error::expansion_limit : Error::corrupt_stream);
    std::vector<stbi_uc> source(input.size() + guard, 0);
    std::memcpy(source.data(), input.data(), input.size());

    std::uint64_t wanted = expected ? expected : std::min<std::uint64_t>(ceiling, std::uint64_t(input.size()) * 8 + 4096);
    for (;;) {
        Inflated result;
        result.bytes.resize(static_cast<std::size_t>(wanted + slack));
        stbi__zbuf z{};
        z.zbuffer = source.data();
        z.zbuffer_end = source.data() + source.size();
        const bool ok = stbi__do_zlib(&z, reinterpret_cast<char*>(result.bytes.data()), static_cast<int>(result.bytes.size()), 0, 0) != 0;
        const auto produced = static_cast<std::uint64_t>(z.zout - z.zout_start);
        if (produced > wanted) { // does not fit; the attempt says nothing about validity
            if (expected) Fail(Error::corrupt_stream, "A compressed member is larger than declared.");
            if (wanted >= ceiling) Fail(ceiling == limit || ceiling == engineLimit ? Error::expansion_limit : Error::corrupt_stream);
            wanted = std::min(ceiling, wanted * 4);
            continue;
        }
        if (!ok || z.num_bits < 0 || z.zbuffer > z.zbuffer_end) Fail(Error::corrupt_stream);
        const auto loaded = static_cast<std::uint64_t>(z.zbuffer - source.data()) * 8;
        if (loaded < static_cast<std::uint64_t>(z.num_bits)) Fail(Error::corrupt_stream);
        const auto consumed = (loaded - static_cast<std::uint64_t>(z.num_bits) + 7) / 8;
        if (consumed > input.size() || z.hit_zeof_once) Fail(Error::corrupt_stream, "A compressed stream is truncated.");
        if (expected && produced != expected) Fail(Error::corrupt_stream, "A compressed member is smaller than declared.");
        result.consumed = static_cast<std::size_t>(consumed);
        result.bytes.resize(static_cast<std::size_t>(produced));
        return result;
    }
}
} // namespace arken::fmt::hwp::detail
