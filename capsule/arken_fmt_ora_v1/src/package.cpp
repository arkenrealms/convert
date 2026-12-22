#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::ora::detail {
namespace {
constexpr std::uint32_t localSignature = 0x04034b50, centralSignature = 0x02014b50, endSignature = 0x06054b50,
    zip64LocatorSignature = 0x07064b50;
constexpr std::uint32_t encryptedFlags = 0x0001 | 0x0040 | 0x2000, patchedFlag = 0x0020, descriptorFlag = 0x0008;
constexpr std::uint32_t aesMethod = 99, stored = 0, deflated = 8;
constexpr std::uint32_t aesExtra = 0x9901, zip64Marker = 0xffffffffu;

std::uint32_t Crc32(Bytes bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            values[i] = c;
        }
        return values;
    }();
    auto c = 0xffffffffu;
    for (const auto b : bytes) c = table[(c ^ std::to_integer<std::uint32_t>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}
std::string_view Text(Bytes bytes, std::uint64_t at, std::uint64_t size) {
    return {reinterpret_cast<const char*>(bytes.data()) + at, static_cast<std::size_t>(size)};
}
[[noreturn]] void Malformed(std::string message) { Fail("zip_malformed", std::move(message)); }
[[noreturn]] void Zip64() { Fail("zip_zip64_unsupported", "The package uses ZIP64 records, which are not supported."); }
[[noreturn]] void Encrypted() { Fail("zip_encrypted", "The package contains encrypted members."); }
// A ZIP64 record is not refused by itself: some Krita builds put an empty one in the local header of
// every member. It only means something when a 32-bit size or offset holds the ZIP64 marker, and
// that is refused where those fields are read.
void CheckExtra(Bytes extra) {
    for (std::size_t p = 0; p < extra.size();) {
        if (extra.size() - p < 4) return; // padding written by some producers; carries no record
        const auto id = U16(extra, p), size = U16(extra, p + 2);
        if (extra.size() - p - 4 < size) Malformed("A ZIP member has a malformed extra field.");
        if (id == aesExtra) Encrypted();
        p += 4 + std::size_t{size};
    }
}
}

Package::Package(Bytes bytes, const Limits& limits) : bytes_(bytes), budget_(limits.maximumInflatedBytes) {
    if (bytes.size() > limits.maximumSourceBytes) Fail("source_limit", "The package is larger than this conversion admits.");
    if (bytes.size() < 4 || U32(bytes, 0) != localSignature)
        Fail("wrong_magic", "The file is not a ZIP package.");
    if (bytes.size() < 22) Fail("truncated", "The ZIP package is truncated.");
    // The end record closes the file exactly (its comment reaches the last byte).
    std::uint64_t end = bytes.size();
    const std::uint64_t last = bytes.size() - 22, first = last > 65535 ? last - 65535 : 0;
    for (auto p = last + 1; p-- > first;)
        if (U32(bytes, p) == endSignature && p + 22 + U16(bytes, p + 20) == bytes.size()) {
            end = p;
            break;
        }
    if (end == bytes.size()) Fail("truncated", "The ZIP package has no end record; the file is truncated or damaged.");
    if (end >= 20 && U32(bytes, end - 20) == zip64LocatorSignature) Zip64();
    const auto diskEntries = U16(bytes, end + 8), entries = U16(bytes, end + 10);
    const std::uint64_t centralSize = U32(bytes, end + 12);
    centralOffset_ = U32(bytes, end + 16);
    if (entries == 0xffff || centralSize == zip64Marker || centralOffset_ == zip64Marker) Zip64();
    if (U16(bytes, end + 4) || U16(bytes, end + 6) || diskEntries != entries)
        Fail("zip_unsupported", "Multi-volume ZIP packages are not supported.");
    if (centralOffset_ + centralSize != end) Malformed("The ZIP directory does not match its end record.");
    if (std::uint64_t{entries} * 46 > centralSize) Malformed("The ZIP directory is too small for its member count.");
    entries_.reserve(entries);
    index_.reserve(entries);
    auto p = centralOffset_;
    for (std::uint32_t i = 0; i < entries; ++i) {
        if (end - p < 46 || U32(bytes, p) != centralSignature) Malformed("The ZIP directory is damaged.");
        const std::uint64_t nameSize = U16(bytes, p + 28), extraSize = U16(bytes, p + 30);
        const auto record = 46 + nameSize + extraSize + U16(bytes, p + 32);
        if (end - p < record) Malformed("The ZIP directory is damaged.");
        Entry entry;
        entry.flags = U16(bytes, p + 8);
        entry.method = U16(bytes, p + 10);
        entry.crc = U32(bytes, p + 16);
        entry.compressed = U32(bytes, p + 20);
        entry.expanded = U32(bytes, p + 24);
        entry.localOffset = U32(bytes, p + 42);
        entry.name = Text(bytes, p + 46, nameSize);
        if ((entry.flags & encryptedFlags) || entry.method == aesMethod) Encrypted();
        if (entry.compressed == zip64Marker || entry.expanded == zip64Marker || entry.localOffset == zip64Marker) Zip64();
        if (U16(bytes, p + 34)) Fail("zip_unsupported", "Multi-volume ZIP packages are not supported.");
        CheckExtra(bytes.subspan(p + 46 + nameSize, extraSize));
        entries_.push_back(entry);
        if (!index_.emplace(entry.name, i).second) entries_[index_.at(entry.name)].duplicate = true;
        p += record;
    }
    if (p != end) Malformed("The ZIP directory does not match its member count.");
}

// `name` may come from stack.xml, so it is only used for the lookup and never repeated in a message.
std::vector<std::byte> Package::read(std::string_view name, std::uint64_t maximumBytes) {
    const auto found = index_.find(name);
    if (found == index_.end()) Fail("missing_member", "A file that the package needs is not in it.");
    auto& entry = entries_[found->second];
    if (entry.duplicate) Malformed("The package holds two members with the same name.");
    if (entry.flags & patchedFlag) Fail("zip_unsupported", "A ZIP member holds patch data, which is not supported.");
    if (entry.method != stored && entry.method != deflated)
        Fail("zip_unsupported", "A ZIP member uses compression method " + std::to_string(entry.method) + "; only stored and deflate are supported.");
    const std::uint64_t at = entry.localOffset;
    if (centralOffset_ < 30 || at > centralOffset_ - 30 || U32(bytes_, at) != localSignature) Malformed("A ZIP member header is damaged.");
    const auto flags = U16(bytes_, at + 6);
    const std::uint64_t nameSize = U16(bytes_, at + 26), extraSize = U16(bytes_, at + 28);
    const auto data = at + 30 + nameSize + extraSize;
    if (data > centralOffset_ || entry.compressed > centralOffset_ - data) Malformed("A ZIP member reaches past the member area.");
    if (flags & encryptedFlags) Encrypted();
    if (U16(bytes_, at + 8) != entry.method || Text(bytes_, at + 30, nameSize) != entry.name)
        Malformed("A ZIP member header disagrees with the directory.");
    CheckExtra(bytes_.subspan(at + 30 + nameSize, extraSize));
    if (U32(bytes_, at + 18) == zip64Marker || U32(bytes_, at + 22) == zip64Marker) Zip64();
    const auto agrees = [&](std::uint32_t local, std::uint32_t central) {
        return local == central || ((flags & descriptorFlag) && local == 0);
    };
    if (!agrees(U32(bytes_, at + 14), entry.crc) || !agrees(U32(bytes_, at + 18), entry.compressed)
        || !agrees(U32(bytes_, at + 22), entry.expanded))
        Malformed("A ZIP member header disagrees with the directory.");
    if (entry.expanded > maximumBytes) Fail("limit_exceeded", "A package member is larger than this conversion admits.");
    if (entry.expanded > budget_) Fail("limit_exceeded", "The package members are larger in total than this conversion admits.");
    // Deflate cannot expand by more than 1032:1, so a larger claim is a lie: refuse it unallocated.
    if (entry.method == stored ? entry.compressed != entry.expanded : entry.expanded > std::uint64_t{entry.compressed} * 1032)
        Malformed("A ZIP member declares an impossible size.");
    budget_ -= entry.expanded;
    const auto packed = bytes_.subspan(static_cast<std::size_t>(data), entry.compressed);
    std::vector<std::byte> output;
    if (entry.method == stored) output.assign(packed.begin(), packed.end());
    else if (!InflateExact(packed, entry.expanded, output)) Fail("zip_corrupt_data", "A ZIP member's compressed data is damaged.");
    if (Crc32(output) != entry.crc) Fail("zip_crc_mismatch", "A ZIP member failed its checksum.");
    if (!entry.wasRead) {
        entry.wasRead = true;
        ++read_;
    }
    return output;
}
} // namespace arken::fmt::ora::detail
