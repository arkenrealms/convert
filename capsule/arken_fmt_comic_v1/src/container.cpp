#include "detail.hpp"
#include <algorithm>
#include <array>
#include <set>

namespace arken::fmt::comic::detail {
namespace {
constexpr std::uint32_t localHeader = 0x04034b50, centralHeader = 0x02014b50, endRecord = 0x06054b50, zip64Locator = 0x07064b50;
constexpr std::uint32_t saturated = 0xffffffffu;
constexpr std::uint32_t descriptorFlag = 0x0008, utf8Flag = 0x0800;

[[noreturn]] void Malformed(const char* what) { Fail("invalid_zip", std::string("The ZIP container is damaged: ") + what + "."); }
[[noreturn]] void Zip64() { Fail("zip64_unsupported", "ZIP64 comic archives are not read."); }
[[noreturn]] void Encrypted(std::string_view name) {
    Fail("encrypted", "The comic archive is encrypted: member " + Quoted(name) + " needs a password.");
}

std::uint64_t FindEndRecord(Bytes b) {
    if (b.size() < 22) Fail("truncated", "The file is too short to be a ZIP container.");
    const std::uint64_t last = b.size() - 22, lowest = last > 65535 ? last - 65535 : 0;
    for (auto p = last;; --p) {
        if (Le32(b, p) == endRecord && p + 22 + Le16(b, p + 20) == b.size()) return p;
        if (p == lowest) break;
    }
    if (StartsWith(b, "PK\x03\x04")) Fail("truncated", "The ZIP container is truncated: its end record is missing.");
    Fail("wrong_container", "The file is not a ZIP container.");
}

// Extra fields matter only for WinZip AES, which hides behind method 99 and this id.
void CheckExtra(Bytes extra, std::string_view name) {
    for (std::uint64_t p = 0; p + 4 <= extra.size();) {
        if (Le16(extra, p) == 0x9901) Encrypted(name);
        p += 4 + std::uint64_t(Le16(extra, p + 2));
    }
}
}

std::uint32_t Crc32(Bytes bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = saturated;
    for (const auto b : bytes) c = table[(c ^ std::to_integer<std::uint32_t>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}

Listing ReadZip(Bytes b, const Limits& limits) {
    const auto end = FindEndRecord(b);
    if (end >= 20 && Le32(b, end - 20) == zip64Locator) Zip64();
    const auto count = Le16(b, end + 10);
    const std::uint64_t size = Le32(b, end + 12), start = Le32(b, end + 16);
    if (count == 0xffff || size == saturated || start == saturated) Zip64();
    if (Le16(b, end + 4) || Le16(b, end + 6) || Le16(b, end + 8) != count)
        Fail("multi_volume", "Split ZIP containers are not read.");
    if (count > limits.maximumMembers) Fail("member_limit", "The comic archive holds more members than this conversion admits.");
    if (start + size != end) Malformed("the directory does not end at the end record");
    if (std::uint64_t(count) * 46 > size) Malformed("the directory is shorter than its member count");

    Listing listing;
    listing.comment = end + 22 < b.size();
    listing.members.reserve(count);
    std::set<std::string, std::less<>> seen;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> spans;
    spans.reserve(count);
    auto p = start;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (p + 46 > end || Le32(b, p) != centralHeader) Malformed("a directory entry is missing");
        const auto flags = Le16(b, p + 8);
        const std::uint64_t nameLength = Le16(b, p + 28), extraLength = Le16(b, p + 30), record = 46 + nameLength + extraLength + Le16(b, p + 32);
        if (record > end - p) Malformed("a directory entry is truncated");
        Member m;
        m.name.assign(reinterpret_cast<const char*>(b.data() + p + 46), static_cast<std::size_t>(nameLength));
        m.method = Le16(b, p + 10);
        m.crc = Le32(b, p + 16);
        m.checked = true;
        m.stored = Le32(b, p + 20);
        m.expanded = Le32(b, p + 24);
        const std::uint64_t local = Le32(b, p + 42);
        if (m.name.empty()) Malformed("a member has no name");
        if ((flags & (0x0001u | 0x0040u | 0x2000u)) || m.method == 99) Encrypted(m.name);
        CheckExtra(b.subspan(static_cast<std::size_t>(p + 46 + nameLength), static_cast<std::size_t>(extraLength)), m.name);
        if (m.stored == saturated || m.expanded == saturated || local == saturated) Zip64();
        if (Le16(b, p + 34)) Fail("multi_volume", "Split ZIP containers are not read.");
        if (m.method == 0 && m.stored != m.expanded) Malformed("a stored member has two sizes");
        m.directory = m.name.back() == '/' || m.name.back() == '\\';
        if (m.directory && m.expanded) Malformed("a directory entry carries data");

        // The local header must describe the same member; only then is its data offset trusted.
        if (local > start || start - local < 30 || Le32(b, local) != localHeader) Malformed("a member header is missing");
        const std::uint64_t localName = Le16(b, local + 26), localExtra = Le16(b, local + 28);
        if (30 + localName + localExtra > start - local) Malformed("a member header is truncated");
        const auto localFlags = Le16(b, local + 6);
        if (localFlags & 0x0001u) Encrypted(m.name);
        const bool streamed = (localFlags | flags) & descriptorFlag;
        const std::uint64_t localStored = Le32(b, local + 18), localExpanded = Le32(b, local + 22);
        if (localStored == saturated || localExpanded == saturated) Zip64();
        const auto agrees = [&](std::uint64_t here, std::uint64_t directory) { return here == directory || (streamed && here == 0); };
        if (Le16(b, local + 8) != m.method || !agrees(Le32(b, local + 14), m.crc) || !agrees(localStored, m.stored)
            || !agrees(localExpanded, m.expanded) || localName != nameLength
            || !StartsWith(b, m.name, local + 30))
            Malformed("a member header disagrees with the directory");
        m.offset = local + 30 + localName + localExtra;
        if (m.stored > start - m.offset) Malformed("a member runs past the directory");
        spans.emplace_back(local, m.offset + m.stored);
        if (!m.directory && !seen.insert(m.name).second)
            Fail("duplicate_member", "The comic archive holds member " + Quoted(m.name) + " twice.");
        listing.members.push_back(std::move(m));
        p += record;
    }
    if (p != end) Malformed("the directory has unexplained bytes");
    // Overlapping members are the classic non-recursive bomb.
    std::sort(spans.begin(), spans.end());
    for (std::size_t i = 1; i < spans.size(); ++i)
        if (spans[i].first < spans[i - 1].second) Malformed("members overlap");
    return listing;
}

Listing ReadContainer(Container container, Bytes b, const Limits& limits) {
    if (b.size() > limits.maximumSourceBytes) Fail("source_limit", "The comic archive is larger than this conversion admits.");
    if (StartsWith(b, "Rar!\x1a\x07")) Fail("rar_container", "The file is a RAR archive (CBR), which this conversion does not read.");
    if (StartsWith(b, "7z\xbc\xaf\x27\x1c")) Fail("sevenzip_container", "The file is a 7-Zip archive (CB7), which this conversion does not read.");
    if (StartsWith(b, "%PDF-")) Fail("wrong_container", "The file is already a PDF document, not a comic archive.");
    const bool tar = StartsWith(b, "ustar", 257), zip = StartsWith(b, "PK\x03\x04") || StartsWith(b, "PK\x05\x06");
    if (container == Container::zip) {
        if (tar && !zip) Fail("wrong_container", "The file is a TAR archive: convert it as CBT.");
        return ReadZip(b, limits);
    }
    if (zip) Fail("wrong_container", "The file is a ZIP archive: convert it as CBZ.");
    if (StartsWith(b, "\x1f\x8b") || StartsWith(b, "BZh") || StartsWith(b, "\xfd" "7zXZ") || StartsWith(b, "\x28\xb5\x2f\xfd"))
        Fail("compressed_tar", "The TAR archive is compressed; only plain TAR comics (CBT) are read.");
    return ReadTar(b, limits);
}

std::vector<std::byte> Extract(Bytes source, const Member& m, const Limits& limits, std::uint64_t& expandedTotal) {
    if (m.expanded > limits.maximumMemberBytes)
        Fail("member_size_limit", "Member " + Quoted(m.name) + " expands beyond the size this conversion admits.");
    if (m.expanded > limits.maximumExpandedBytes - std::min(limits.maximumExpandedBytes, expandedTotal))
        Fail("expanded_limit", "The comic archive expands beyond the total size this conversion admits.");
    expandedTotal += m.expanded;
    const auto data = source.subspan(static_cast<std::size_t>(m.offset), static_cast<std::size_t>(m.stored));
    std::vector<std::byte> out;
    if (m.method == 0) {
        out.assign(data.begin(), data.end());
    } else if (m.method == 8) {
        // Deflate cannot expand by more than 1032:1, so a larger claim is false: say so before allocating.
        const bool possible = m.expanded <= m.stored * 1032;
        const auto status = possible ? InflateRaw(data, m.expanded, out) : Inflate::corrupt;
        if (status != Inflate::ok) Fail("corrupt_member", "The compressed data of member " + Quoted(m.name) + " is damaged or has a false size.");
    } else {
        Fail("unsupported_compression", "Member " + Quoted(m.name) + " uses ZIP compression method " + std::to_string(m.method)
            + "; only stored and deflated members are read.");
    }
    if (m.checked && Crc32(out) != m.crc) Fail("crc_mismatch", "Member " + Quoted(m.name) + " does not match its checksum.");
    return out;
}

} // namespace arken::fmt::comic::detail
