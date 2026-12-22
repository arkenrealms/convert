#include "detail.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

// Private stb instantiations: only the zlib inflater (fixed caller-owned buffer) and the zlib
// compressor are called. Everything is static to this translation unit.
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

namespace arken::fmt::comic::detail {
Inflate InflateRaw(Bytes input, std::uint64_t expected, std::vector<std::byte>& output) {
    // As in arken_document_extraction_v1/src/inflate.cpp: zero guard bytes make the exact end of
    // the stream observable, and room for one more match separates "too long" from "damaged".
    constexpr std::size_t guard = 8, slack = 259;
    constexpr auto largest = static_cast<std::uint64_t>(std::numeric_limits<int>::max()) - slack;
    if (expected > largest || input.size() > largest) return Inflate::overflow;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    output.assign(static_cast<std::size_t>(expected) + slack, std::byte{0});
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const auto ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), static_cast<int>(output.size()), 0, 0);
    const auto produced = static_cast<std::uint64_t>(z.zout - z.zout_start);
    if (!ok) return produced > expected ? Inflate::overflow : Inflate::corrupt;
    if (produced != expected) return produced > expected ? Inflate::overflow : Inflate::corrupt;
    if (z.hit_zeof_once || z.num_bits < 0 || z.zbuffer >= z.zbuffer_end) return Inflate::corrupt;
    const auto loaded = static_cast<std::uint64_t>(z.zbuffer - source.data()) * 8, unused = static_cast<std::uint64_t>(z.num_bits);
    if (loaded < unused) return Inflate::corrupt;
    const auto consumed = loaded - unused, available = std::uint64_t(input.size()) * 8;
    if (consumed > available || consumed + 8 <= available) return Inflate::corrupt;
    output.resize(static_cast<std::size_t>(expected));
    return Inflate::ok;
}

std::vector<std::byte> DeflateZlib(std::span<const std::uint8_t> data) {
    if (data.empty() || data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() / 2))
        Fail("page_limit", "A page image is too large to compress.");
    int size = 0;
    // The compressor only reads its input.
    const std::unique_ptr<unsigned char, decltype(&std::free)> packed(
        stbi_zlib_compress(const_cast<unsigned char*>(data.data()), static_cast<int>(data.size()), &size, 8), std::free);
    if (!packed || size <= 0) throw std::bad_alloc();
    const auto* first = reinterpret_cast<const std::byte*>(packed.get());
    return {first, first + size};
}
} // namespace arken::fmt::comic::detail
