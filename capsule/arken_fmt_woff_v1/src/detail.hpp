#pragma once
#include "arken_fmt_woff_v1/woff.hpp"
#include <cstdint>
#include <vector>

namespace arken::fmt::woff::detail {
inline std::uint32_t Byte(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
inline std::uint32_t Be16(Bytes b, std::size_t p) { return (Byte(b, p) << 8) | Byte(b, p + 1); }
inline std::uint32_t Be32(Bytes b, std::size_t p) { return (Be16(b, p) << 16) | Be16(b, p + 2); }
inline void Put16(std::vector<std::byte>& out, std::uint32_t v) {
    out.push_back(std::byte((v >> 8) & 0xff));
    out.push_back(std::byte(v & 0xff));
}
inline void Put32(std::vector<std::byte>& out, std::uint32_t v) {
    Put16(out, v >> 16);
    Put16(out, v & 0xffff);
}
inline void Set32(std::vector<std::byte>& out, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = std::byte((v >> (24 - 8 * i)) & 0xff);
}
constexpr std::uint32_t Tag(const char (&t)[5]) {
    return (std::uint32_t(std::uint8_t(t[0])) << 24) | (std::uint32_t(std::uint8_t(t[1])) << 16)
         | (std::uint32_t(std::uint8_t(t[2])) << 8) | std::uint32_t(std::uint8_t(t[3]));
}
inline std::uint64_t Padded(std::uint64_t size) { return (size + 3) & ~std::uint64_t(3); }
inline constexpr std::uint32_t versionTrueType = 0x00010000u, versionApple = Tag("true"), versionCff = Tag("OTTO");

struct Failure { // thrown inside the capsule only, never across the public API
    Error error;
    std::uint32_t tag = 0;
};
struct Table {
    std::uint32_t tag = 0;
    std::uint32_t checksum = 0;
    Bytes data;
};
struct Face {
    std::uint32_t version = 0;
    std::vector<Table> tables; // ascending by tag after SortTables
};
// A byte range of the source that something owns.
struct Range {
    std::uint64_t begin = 0, end = 0;
    std::uint32_t owner = 0;     // face index
    std::uint32_t tag = 0;       // 0 for headers, directories and blocks
    bool shareable = false;      // an identical range of another face is sharing, not overlap
};

// The registered name of a tag for messages; empty for unknown tags (never echo source bytes).
std::string KnownTag(std::uint32_t tag);
std::uint32_t Checksum(Bytes table);                           // zero padded big-endian word sum
std::uint32_t TableChecksum(std::uint32_t tag, Bytes table);   // head with checkSumAdjustment taken as zero
bool SupportedVersion(std::uint32_t version);
void RequirePrintableTag(std::uint32_t tag);
void SortTables(Face&, Statistics&);                           // rejects duplicates
std::uint64_t SfntSize(const Face&);
void VerifyChecksums(Face&, const ReadOptions&, Statistics&);  // replaces declared by actual values
void ValidateFace(Face&, const ReadOptions&, Statistics&);     // repair may correct the version
// Rejects overlaps; adds bytes nobody owns (except zero padding) to statistics.unreferencedBytes.
void CheckRanges(std::vector<Range>&, Bytes source, Statistics&);
std::vector<std::byte> BuildSfnt(const Face&); // canonical: sorted, aligned, recomputed
// Reads a canonical or foreign standalone sfnt; tables point into source.
Face ReadSfnt(Bytes source, const ReadOptions&, const Limits&, Statistics&);
Face ReadModelFace(const FontCollection&, std::size_t index, const ReadOptions&, const Limits&, Statistics&);

enum class InflateStatus { ok, corrupt, overflow, short_output };
// One complete zlib stream (header, deflate, Adler-32) filling the input and producing exactly `expected` bytes.
InflateStatus InflateZlib(Bytes input, std::size_t expected, std::vector<std::byte>& output);
// effort: stb_image_write's chain length (5 is its fastest); time grows with size times effort.
bool DeflateZlib(Bytes input, int effort, std::vector<std::byte>& output);

template <class Result, class Body> Result Guard(Body&& body) noexcept {
    Result result;
    try {
        body(result);
        return result;
    } catch (const Failure& failure) {
        Result failed;
        failed.error = failure.error;
        try { failed.table = KnownTag(failure.tag); } catch (...) { failed.table.clear(); }
        return failed;
    } catch (...) {
        Result failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
} // namespace arken::fmt::woff::detail
