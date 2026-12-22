#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::shapefile::detail {
namespace {
constexpr std::uint32_t localSignature = 0x04034b50, centralSignature = 0x02014b50, endSignature = 0x06054b50;
constexpr std::uint32_t end64Signature = 0x06064b50, locator64Signature = 0x07064b50;
constexpr std::uint32_t none32 = 0xffffffffu;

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
    std::uint32_t c = none32;
    for (const auto b : bytes) c = table[(c ^ std::to_integer<std::uint8_t>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}
[[noreturn]] void Malformed() { Fail("zip_malformed", "The ZIP directory is damaged or inconsistent."); }
} // namespace

Zip::Zip(Bytes bytes, const Limits& limits) : bytes_(bytes), expansion_(limits.maximumExpandedBytes) {
    // The end record's comment must reach the end of the file; the last such record wins.
    if (bytes.size() < 22) Fail("not_a_zip", "The file is not a ZIP archive.");
    std::uint64_t end = bytes.size() - 22;
    const std::uint64_t lowest = end > 65535 ? end - 65535 : 0;
    while (Le32(bytes, end) != endSignature || end + 22 + Le16(bytes, end + 20) != bytes.size()) {
        if (end == lowest) Fail("not_a_zip", "The file is not a ZIP archive, or it is cut short.");
        --end;
    }
    std::uint64_t disk = Le16(bytes, end + 4), count = Le16(bytes, end + 10), size = Le32(bytes, end + 12);
    std::uint64_t onDisk = Le16(bytes, end + 8), directoryEnd = end;
    directory_ = Le32(bytes, end + 16);
    if (end >= 20 && Le32(bytes, end - 20) == locator64Signature) {
        const auto at = Le64(bytes, end - 12);
        if (!Range(bytes.first(static_cast<std::size_t>(end - 20)), at, 56) || Le32(bytes, at) != end64Signature) Malformed();
        disk = Le32(bytes, at + 16);
        onDisk = Le64(bytes, at + 24);
        count = Le64(bytes, at + 32);
        size = Le64(bytes, at + 40);
        directory_ = Le64(bytes, at + 48);
        directoryEnd = at;
    }
    if (disk != 0 || onDisk != count) Fail("zip_unsupported", "Split ZIP archives are not supported.");
    if (directory_ > directoryEnd || size != directoryEnd - directory_) Malformed();
    if (count > limits.maximumZipEntries) Fail("zip_entry_limit", "The ZIP archive has more entries than this conversion admits.");
    if (count > size / 46) Malformed();
    entries_.reserve(static_cast<std::size_t>(count));
    auto at = directory_;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (directoryEnd - at < 46 || Le32(bytes, at) != centralSignature) Malformed();
        ZipEntry entry;
        entry.flags = Le16(bytes, at + 8);
        entry.method = Le16(bytes, at + 10);
        entry.crc = Le32(bytes, at + 16);
        entry.compressed = Le32(bytes, at + 20);
        entry.expanded = Le32(bytes, at + 24);
        entry.localOffset = Le32(bytes, at + 42);
        const std::uint64_t nameLength = Le16(bytes, at + 28), extraLength = Le16(bytes, at + 30), commentLength = Le16(bytes, at + 32);
        if (46 + nameLength + extraLength + commentLength > directoryEnd - at) Malformed();
        entry.rawName = Text(bytes.subspan(static_cast<std::size_t>(at + 46), static_cast<std::size_t>(nameLength)));
        TextStats ignored;
        entry.name = DecodeText(entry.rawName, ValidUtf8(entry.rawName) ? Encoding::utf8 : Encoding::cp437, false, ignored);
        std::replace(entry.name.begin(), entry.name.end(), '\\', '/'); // separators of some Windows writers
        const auto extra = bytes.subspan(static_cast<std::size_t>(at + 46 + nameLength), static_cast<std::size_t>(extraLength));
        for (std::uint64_t p = 0; extra.size() - p >= 4;) {
            const auto id = Le16(extra, p), length = Le16(extra, p + 2);
            if (length > extra.size() - p - 4) {
                entry.badExtra = true;
                break;
            }
            if (id == 1) { // ZIP64: only the fields the entry marks, in this order
                auto q = p + 4;
                const auto last = q + length;
                for (auto* field : {&entry.expanded, &entry.compressed, &entry.localOffset}) {
                    if (*field != none32) continue;
                    if (last - q < 8) {
                        entry.badExtra = true;
                        break;
                    }
                    *field = Le64(extra, q);
                    q += 8;
                }
            }
            p += 4 + length;
        }
        entries_.push_back(std::move(entry));
        at += 46 + nameLength + extraLength + commentLength;
    }
    if (at != directoryEnd) Malformed();
}

std::vector<std::byte> Zip::read(const ZipEntry& entry) {
    if ((entry.flags & 0x2041) != 0 || entry.method == 99) Fail("zip_encrypted", "The shapefile in the ZIP archive is encrypted.");
    if ((entry.flags & 0x20) != 0 || (entry.method != 0 && entry.method != 8))
        Fail("zip_unsupported", "The shapefile in the ZIP archive uses a compression method other than stored or deflate.");
    if (entry.badExtra) Malformed();
    const auto area = bytes_.first(static_cast<std::size_t>(directory_));
    const auto at = entry.localOffset;
    if (!Range(area, at, 30) || Le32(area, at) != localSignature) Malformed();
    const std::uint64_t nameLength = Le16(area, at + 26), extraLength = Le16(area, at + 28);
    if (!Range(area, at + 30, nameLength + extraLength)) Malformed();
    if (Text(area.subspan(static_cast<std::size_t>(at + 30), static_cast<std::size_t>(nameLength))) != entry.rawName || Le16(area, at + 8) != entry.method) Malformed();
    const auto data = at + 30 + nameLength + extraLength;
    if (!Range(area, data, entry.compressed)) Malformed();
    // Checked before the output is allocated. Deflate cannot expand by more than 1032 to 1.
    if (entry.expanded > expansion_) Fail("expansion_limit", "The shapefile in the ZIP archive expands beyond what this conversion admits.");
    if (entry.method == 0 ? entry.expanded != entry.compressed : entry.expanded / 1032 > entry.compressed) Malformed();
    expansion_ -= entry.expanded;
    const auto packed = area.subspan(static_cast<std::size_t>(data), static_cast<std::size_t>(entry.compressed));
    std::vector<std::byte> out;
    if (entry.method == 0) out.assign(packed.begin(), packed.end());
    else if (InflateRaw(packed, static_cast<std::size_t>(entry.expanded), out) != InflateStatus::ok)
        Fail("zip_corrupt_member", "A shapefile member of the ZIP archive does not decompress to its declared size.");
    if (Crc32(out) != entry.crc) Fail("zip_corrupt_member", "A shapefile member of the ZIP archive fails its checksum.");
    return out;
}
} // namespace arken::fmt::shapefile::detail
