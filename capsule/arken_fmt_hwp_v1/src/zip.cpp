#include "detail.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::hwp::detail {
Zip::Zip(Bytes source, std::uint64_t maximumExpanded) : source_(source), remaining_(maximumExpanded), unread_(source.size()) {
    constexpr std::size_t endSize = 22, maximumEntries = 65535, maximumName = 4096;
    if (source.size() < endSize) Fail(Error::not_hwpx);
    // The last end record whose comment fits the rest of the file.
    std::size_t end = source.size() - endSize;
    const std::size_t lowest = end > 65535 ? end - 65535 : 0;
    while (U32(source, end) != 0x06054b50 || U16(source, end + 20) > source.size() - end - endSize) {
        if (end == lowest) Fail(U32(source, 0) == 0x04034b50 ? Error::invalid_package : Error::not_hwpx, "The ZIP package is truncated: its directory is missing.");
        --end;
    }
    const std::size_t count = U16(source, end + 10);
    const std::uint64_t size = U32(source, end + 12), start = U32(source, end + 16);
    if (count == maximumEntries || size == 0xffffffffu || start == 0xffffffffu) Fail(Error::unsupported_package, "ZIP64 packages are not supported.");
    if (U16(source, end + 4) || U16(source, end + 6) || U16(source, end + 8) != count) Fail(Error::unsupported_package, "Multi-volume ZIP packages are not supported.");
    if (start > end || size > end - start) Fail(Error::invalid_package);
    auto at = static_cast<std::size_t>(start);
    const auto stop = static_cast<std::size_t>(start + size);
    entries_.reserve(std::min<std::size_t>(count, (stop - at) / 46 + 1));
    for (std::size_t i = 0; i < count; ++i) {
        if (stop - at < 46 || U32(source, at) != 0x02014b50) Fail(Error::invalid_package);
        const std::size_t name = U16(source, at + 28), extra = U16(source, at + 30), comment = U16(source, at + 32);
        if (name > maximumName || stop - at - 46 < name + extra + comment) Fail(Error::invalid_package);
        ZipEntry entry;
        entry.name = std::string_view(reinterpret_cast<const char*>(source.data() + at + 46), name);
        entry.method = U16(source, at + 10);
        if (U16(source, at + 8) & 0x2041) entry.method = 0xffff; // encrypted; reported when the member is needed
        entry.crc = U32(source, at + 16);
        entry.compressed = U32(source, at + 20);
        entry.expanded = U32(source, at + 24);
        entry.offset = U32(source, at + 42);
        entries_.push_back(entry);
        if (const auto [known, added] = index_.emplace(entry.name, i); !added) known->second = noIndex;
        at += 46 + name + extra + comment;
    }
}
const ZipEntry* Zip::find(std::string_view name) const {
    const auto found = index_.find(name);
    if (found == index_.end()) return nullptr;
    if (found->second == noIndex) Fail(Error::invalid_package, "The ZIP package holds two members with one name.");
    return &entries_[found->second];
}
std::string Zip::read(const ZipEntry& entry) {
    if (entry.method == 0xffff) Fail(Error::encrypted_package);
    if (entry.method != 0 && entry.method != 8) Fail(Error::unsupported_package, "A ZIP member uses a compression method other than stored or deflate.");
    if (entry.compressed == 0xffffffffu || entry.expanded == 0xffffffffu || entry.offset == 0xffffffffu)
        Fail(Error::unsupported_package, "ZIP64 packages are not supported.");
    if (entry.expanded > remaining_) Fail(Error::expansion_limit);
    const auto size = source_.size();
    if (entry.offset > size || size - entry.offset < 30) Fail(Error::invalid_package);
    const auto local = static_cast<std::size_t>(entry.offset);
    if (U32(source_, local) != 0x04034b50) Fail(Error::invalid_package);
    const std::size_t name = U16(source_, local + 26), extra = U16(source_, local + 28);
    if (size - local - 30 < name + extra || name != entry.name.size()) Fail(Error::invalid_package);
    if (std::memcmp(source_.data() + local + 30, entry.name.data(), name) != 0) Fail(Error::invalid_package, "A ZIP member's name differs between its headers.");
    const auto data = local + 30 + name + extra;
    if (entry.compressed > size - data) Fail(Error::invalid_package);
    const auto body = source_.subspan(data, static_cast<std::size_t>(entry.compressed));
    if (entry.compressed > unread_) Fail(Error::invalid_package, "ZIP members overlap.");
    unread_ -= entry.compressed;
    remaining_ -= entry.expanded;
    std::string out;
    if (entry.method == 0) {
        if (entry.compressed != entry.expanded) Fail(Error::invalid_package);
        out.assign(reinterpret_cast<const char*>(body.data()), body.size());
        if (Crc32(body) != entry.crc) Fail(Error::corrupt_stream, "A ZIP member does not match its checksum.");
        return out;
    }
    if (!entry.expanded) return out;
    const auto inflated = InflateRaw(body, entry.expanded, entry.expanded);
    if (inflated.consumed != body.size()) Fail(Error::corrupt_stream, "Unexpected data follows a compressed stream.");
    if (Crc32(inflated.bytes) != entry.crc) Fail(Error::corrupt_stream, "A ZIP member does not match its checksum.");
    out.assign(reinterpret_cast<const char*>(inflated.bytes.data()), inflated.bytes.size());
    return out;
}
} // namespace arken::fmt::hwp::detail
