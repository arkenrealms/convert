#include "detail.hpp"
#include <cstdlib>
#include <cstring>
#include <limits>

// Only stb_image's memory-only zlib inflater is used, always with a fixed caller-owned output
// buffer (z_expandable=0), so it never allocates output. Every other decoder is compiled out.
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
// As in arken_document_extraction_v1/src/inflate.cpp: a GCC false positive, and the static API
// functions of this private implementation are intentionally unused.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::fmt::ora::detail {
namespace {
// The inflater reads ahead and substitutes zero bits at the end of input. Zero guard bytes keep
// every legitimate read-ahead inside real memory, so the consumed bit count is observable.
constexpr std::size_t guard = 8;
constexpr std::size_t slack = 259; // one maximal match past the bound separates "too long" from "corrupt"

struct Outcome {
    bool ok = false;
    std::size_t produced = 0;
    std::uint64_t unusedBits = 0; // input bits after the final block
};
Outcome Run(Bytes input, std::vector<std::byte>& output) {
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    Outcome outcome;
    const auto ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), static_cast<int>(output.size()), 0, 0);
    outcome.produced = static_cast<std::size_t>(z.zout - z.zout_start);
    if (!ok || z.hit_zeof_once || z.num_bits < 0 || z.zbuffer >= z.zbuffer_end) return outcome;
    const auto loaded = static_cast<std::uint64_t>(z.zbuffer - source.data()) * 8;
    const auto held = static_cast<std::uint64_t>(z.num_bits), available = std::uint64_t{input.size()} * 8;
    if (loaded < held || loaded - held > available) return outcome;
    outcome.unusedBits = available - (loaded - held);
    outcome.ok = true;
    return outcome;
}
bool Admitted(std::size_t input, std::size_t output) {
    constexpr auto most = static_cast<std::size_t>(std::numeric_limits<int>::max()) - slack;
    return input <= most && output <= most;
}
}
bool InflateExact(Bytes input, std::size_t expected, std::vector<std::byte>& output) {
    if (!Admitted(input.size(), expected)) return false;
    output.assign(expected + slack, std::byte{0});
    const auto outcome = Run(input, output);
    if (!outcome.ok || outcome.produced != expected || outcome.unusedBits >= 8) return false;
    output.resize(expected);
    return true;
}
bool InflateUpTo(Bytes input, std::size_t maximum, std::vector<std::byte>& output) {
    if (!Admitted(input.size(), maximum)) return false;
    output.assign(maximum + slack, std::byte{0});
    const auto outcome = Run(input, output);
    if (!outcome.ok || outcome.produced > maximum) return false;
    output.resize(outcome.produced);
    return true;
}
} // namespace arken::fmt::ora::detail
