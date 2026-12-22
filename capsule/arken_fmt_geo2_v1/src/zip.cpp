#include "internal.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

// Bounded ZIP reader for one member of a KMZ archive, over stb_image's memory-only inflater.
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
// The static API functions of this private implementation are intentionally unused here.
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

namespace arken::fmt::geo2::detail {
// As in arken_document_extraction_v1: the output buffer is fixed (never grown), zero guard bytes make
// the exact end of the stream observable, and the slack tells an oversized stream from a corrupt one.
InflateStatus InflateRaw(registry::Bytes input, std::size_t expected, std::vector<std::byte>& output) {
    constexpr std::size_t guard = 8, slack = 259;
    if (expected > static_cast<std::size_t>(std::numeric_limits<int>::max()) - slack) return InflateStatus::overflow;
    std::vector<stbi_uc> source(input.size() + guard, 0);
    if (!input.empty()) std::memcpy(source.data(), input.data(), input.size());
    output.assign(expected + slack, std::byte{0});
    stbi__zbuf z{};
    z.zbuffer = source.data();
    z.zbuffer_end = source.data() + source.size();
    const auto ok = stbi__do_zlib(&z, reinterpret_cast<char*>(output.data()), static_cast<int>(output.size()), 0, 0);
    const auto produced = static_cast<std::size_t>(z.zout - z.zout_start);
    if (produced > expected) return InflateStatus::overflow;
    if (!ok || produced != expected || z.hit_zeof_once || z.num_bits < 0 || z.zbuffer >= z.zbuffer_end) return InflateStatus::corrupt;
    const auto loaded = static_cast<std::uint64_t>(z.zbuffer - source.data()) * 8;
    if (loaded < static_cast<std::uint64_t>(z.num_bits)) return InflateStatus::corrupt;
    const auto consumed = loaded - static_cast<std::uint64_t>(z.num_bits), available = static_cast<std::uint64_t>(input.size()) * 8;
    if (consumed > available || consumed + 8 <= available) return InflateStatus::corrupt;
    output.resize(expected);
    return InflateStatus::ok;
}

namespace {
[[noreturn]] void Bad(const char* message) { Fail("invalid_archive", message); }
std::uint32_t Read(registry::Bytes bytes, std::size_t at, std::size_t size) { // the caller checked the range
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < size; ++i) v |= std::uint32_t(std::to_integer<std::uint8_t>(bytes[at + i])) << (8 * i);
    return v;
}
constexpr std::array<std::uint32_t, 256> crcTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    return table;
}();
std::uint32_t Crc32(registry::Bytes bytes) noexcept {
    std::uint32_t c = 0xFFFFFFFFu;
    for (const auto b : bytes) c = crcTable[(c ^ std::to_integer<std::uint8_t>(b)) & 0xFF] ^ (c >> 8);
    return ~c;
}
} // namespace

std::vector<ZipMember> ReadZipDirectory(registry::Bytes source, std::uint64_t maximumMembers) {
    constexpr std::size_t endSize = 22, entrySize = 46;
    if (source.size() < 4 || Read(source, 0, 2) != 0x4B50) Fail("not_kmz", "The file is not a ZIP archive.");
    if (source.size() < endSize) Fail("truncated", "The ZIP archive ends too early.");
    // The end record is the last one whose comment reaches exactly, or at most, the end of the file.
    std::optional<std::size_t> end;
    const auto lowest = source.size() - std::min<std::size_t>(source.size(), endSize + 65535);
    for (std::size_t at = source.size() - endSize + 1; at-- > lowest;)
        if (Read(source, at, 4) == 0x06054B50 && at + endSize + Read(source, at + 20, 2) <= source.size()) {
            end = at;
            break;
        }
    if (!end) Fail("truncated", "The ZIP archive has no end record: it is cut off or damaged.");
    const auto disk = Read(source, *end + 4, 2), startDisk = Read(source, *end + 6, 2), here = Read(source, *end + 8, 2), total = Read(source, *end + 10, 2);
    const std::size_t size = Read(source, *end + 12, 4), offset = Read(source, *end + 16, 4);
    if (total == 0xFFFF || size == 0xFFFFFFFF || offset == 0xFFFFFFFF) Fail("unsupported_variant", "The archive is in ZIP64 form, which is not supported.");
    if (disk || startDisk || here != total) Fail("unsupported_variant", "The archive is one part of a split ZIP, which is not supported.");
    if (total > maximumMembers) Fail("limit_exceeded", "The archive holds more members than this conversion admits.");
    if (size > *end || offset > *end - size) Bad("The ZIP directory lies outside the archive.");
    const auto shift = *end - size - offset; // bytes prepended to the archive
    std::vector<ZipMember> members;
    std::size_t at = offset + shift;
    for (std::uint32_t i = 0; i < total; ++i) {
        if (*end - at < entrySize || Read(source, at, 4) != 0x02014B50) Bad("The ZIP directory is damaged.");
        const std::size_t name = Read(source, at + 28, 2), extra = Read(source, at + 30, 2), comment = Read(source, at + 32, 2);
        if (*end - at - entrySize < name + extra + comment) Bad("The ZIP directory is damaged.");
        ZipMember member;
        member.flags = static_cast<std::uint16_t>(Read(source, at + 8, 2));
        member.method = static_cast<std::uint16_t>(Read(source, at + 10, 2));
        member.crc = Read(source, at + 16, 4);
        member.compressed = Read(source, at + 20, 4);
        member.size = Read(source, at + 24, 4);
        member.header = Read(source, at + 42, 4) + shift;
        member.name.assign(reinterpret_cast<const char*>(source.data()) + at + entrySize, name);
        members.push_back(std::move(member));
        at += entrySize + name + extra + comment;
    }
    return members;
}

std::vector<std::byte> ReadZipMember(registry::Bytes source, const ZipMember& member, std::uint64_t maximumBytes) {
    constexpr std::size_t headerSize = 30;
    if (member.flags & 0x2041) Fail("encrypted", "The KML file inside the archive is encrypted.");
    if (member.method != 0 && member.method != 8) Fail("unsupported_compression", "The KML file inside the archive uses a compression other than deflate.");
    if (member.compressed == 0xFFFFFFFF || member.size == 0xFFFFFFFF) Fail("unsupported_variant", "The archive is in ZIP64 form, which is not supported.");
    if (member.size > maximumBytes) Fail("limit_exceeded", "The KML file inside the archive is larger than this conversion admits.");
    if (member.header > source.size() || source.size() - member.header < headerSize || Read(source, member.header, 4) != 0x04034B50)
        Bad("A ZIP member has no local header where the directory says.");
    const auto skip = headerSize + Read(source, member.header + 26, 2) + Read(source, member.header + 28, 2);
    if (source.size() - member.header < skip || source.size() - member.header - skip < member.compressed) Bad("A ZIP member runs past the end of the archive.");
    const auto data = source.subspan(member.header + skip, member.compressed);
    std::vector<std::byte> out;
    if (!member.method) {
        if (member.compressed != member.size) Bad("A stored ZIP member declares two different sizes.");
        out.assign(data.begin(), data.end());
    } else {
        const auto status = InflateRaw(data, member.size, out);
        if (status == InflateStatus::overflow) Bad("A ZIP member expands past the size it declares.");
        if (status != InflateStatus::ok) Bad("The compressed data of a ZIP member is damaged.");
    }
    if (Crc32(out) != member.crc) Fail("crc_mismatch", "The checksum of the KML file inside the archive does not match.");
    return out;
}
} // namespace arken::fmt::geo2::detail
