#include "zip.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// Private instantiation of the pinned stb_image inflater, as in
// arken_document_extraction_v1/src/inflate.cpp: fixed caller-owned output, no decoder.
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

namespace arken::fmt::officealias::detail {
bool InflateRaw(Bytes input, std::size_t expected, std::string& out) {
    // Zero guard bytes keep the inflater's read-ahead inside real memory; the slack tells
    // a stream that expands past its declared size from one that matches it.
    constexpr std::size_t guard = 8, slack = 259;
    constexpr auto most = static_cast<std::size_t>(std::numeric_limits<int>::max()) - slack;
    if (expected > most || input.size() > most) return false;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    out.assign(expected + slack, '\0');
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    if (!stbi__do_zlib(&z, out.data(), static_cast<int>(out.size()), 0, 0)) return false;
    if (static_cast<std::size_t>(z.zout - z.zout_start) != expected) return false;
    out.resize(expected);
    return true;
}
}
