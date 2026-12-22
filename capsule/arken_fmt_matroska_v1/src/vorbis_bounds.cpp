#include "detail.hpp"

namespace arken::fmt::matroska::detail {
namespace {
// One codebook: libvorbis sorts its entries in 12 bytes of stack each. Real encoders stay below 2^14.
constexpr std::uint32_t maximumBookEntries = 1u << 16;
constexpr std::uint64_t maximumEntries = 1u << 20;  // all codebooks together
constexpr std::uint64_t maximumValues = 1u << 22;   // decoded vector floats of all codebooks

struct Bits { // LSB-first, as Vorbis I packs
    Bytes data;
    std::uint64_t at = 0;
    bool ok = true;
    std::uint32_t read(unsigned count) noexcept {
        if (!ok || at + count > std::uint64_t(data.size()) * 8) {
            ok = false;
            return 0;
        }
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++at)
            value |= std::uint32_t((U8(data, std::size_t(at >> 3)) >> (at & 7)) & 1u) << i;
        return value;
    }
    void skip(std::uint64_t count) noexcept {
        if (!ok || count > std::uint64_t(data.size()) * 8 - at) ok = false;
        else at += count;
    }
};
unsigned Ilog(std::uint32_t v) noexcept {
    unsigned n = 0;
    for (; v; v >>= 1) ++n;
    return n;
}
// Largest v with v^dimensions <= entries.
std::uint64_t LatticeValues(std::uint64_t entries, std::uint32_t dimensions) noexcept {
    if (dimensions == 1) return entries;
    std::uint64_t v = 1;
    for (;; ++v) {
        std::uint64_t power = 1;
        for (std::uint32_t i = 0; i < dimensions && power <= entries; ++i) power *= v + 1;
        if (power > entries) return v;
    }
}
} // namespace

bool VorbisSetupBounded(Bytes setup) noexcept {
    if (setup.size() < 8) return false;
    Bits bits{setup.subspan(7), 0, true};
    const std::uint32_t books = bits.read(8) + 1;
    std::uint64_t totalEntries = 0, totalValues = 0;
    for (std::uint32_t book = 0; book < books; ++book) {
        if (bits.read(24) != 0x564342u) return false;
        const std::uint32_t dimensions = bits.read(16), entries = bits.read(24);
        if (!bits.ok || dimensions == 0 || entries == 0 || entries > maximumBookEntries) return false;
        totalEntries += entries;
        if (totalEntries > maximumEntries) return false;
        if (bits.read(1)) {
            bits.read(5);
            for (std::uint32_t done = 0; done < entries;) {
                const auto run = bits.read(Ilog(entries - done));
                if (!bits.ok || run > entries - done) return false;
                done += run; // a zero run is legal; each read consumes bits, so the packet bounds the loop
            }
        } else if (bits.read(1)) {
            for (std::uint32_t i = 0; i < entries && bits.ok; ++i)
                if (bits.read(1)) bits.skip(5);
        } else {
            bits.skip(std::uint64_t(entries) * 5);
        }
        const auto lookup = bits.read(4);
        if (!bits.ok || lookup > 2) return false;
        if (lookup) {
            totalValues += std::uint64_t(entries) * dimensions;
            if (totalValues > maximumValues) return false;
            bits.skip(64);
            const auto width = bits.read(4) + 1;
            bits.skip(1);
            bits.skip((lookup == 1 ? LatticeValues(entries, dimensions) : std::uint64_t(entries) * dimensions) * width);
        }
        if (!bits.ok) return false;
    }
    return true;
}
} // namespace arken::fmt::matroska::detail
