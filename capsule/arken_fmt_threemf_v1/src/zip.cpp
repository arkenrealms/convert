#include "zip.hpp"
#include <algorithm>

namespace arken::fmt::threemf::detail {
namespace {
constexpr std::uint32_t localMagic = 0x04034b50, centralMagic = 0x02014b50, endMagic = 0x06054b50, end64Magic = 0x06064b50, locatorMagic = 0x07064b50;
constexpr std::size_t localBytes = 30, centralBytes = 46, endBytes = 22, end64Bytes = 56, locatorBytes = 20;

// `at + size <= text.size()` is the caller's duty.
std::uint64_t Get(std::string_view text, std::size_t at, std::size_t size) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size; ++i) value |= std::uint64_t{static_cast<unsigned char>(text[at + i])} << (8 * i);
    return value;
}
[[noreturn]] void Invalid() { throw Fail("invalid_package", "The ZIP directory of the package is inconsistent."); }
} // namespace

Zip::Zip(std::string_view archive, std::uint64_t budget) : archive_(archive), budget_(budget) {
    if (!LooksZip(archive)) throw Fail("wrong_magic", "The source is not a ZIP package.");
    // The end record is the last one whose comment reaches exactly to the end of the file; failing that
    // (bytes appended after the archive) the last one at all.
    std::size_t end = std::string_view::npos, loose = end;
    if (archive.size() >= endBytes) {
        const auto last = archive.size() - endBytes;
        const auto first = last > 65535 ? last - 65535 : 0;
        for (auto at = last + 1; at-- > first;) {
            if (Get(archive, at, 4) != endMagic) continue;
            if (loose == std::string_view::npos) loose = at;
            if (at + endBytes + Get(archive, at + 20, 2) == archive.size()) { end = at; break; }
        }
    }
    if (end == std::string_view::npos) end = loose;
    if (end == std::string_view::npos) throw Fail("truncated", "The ZIP package has no end record; it is incomplete.");

    std::uint64_t disk = Get(archive, end + 4, 2), directoryDisk = Get(archive, end + 6, 2), here = Get(archive, end + 8, 2),
                  count = Get(archive, end + 10, 2), size = Get(archive, end + 12, 4), offset = Get(archive, end + 16, 4);
    std::uint64_t boundary = end;
    if (end >= locatorBytes && Get(archive, end - locatorBytes, 4) == locatorMagic) {
        const auto at = Get(archive, end - locatorBytes + 8, 8);
        if (at > end - locatorBytes || end - locatorBytes - at < end64Bytes || Get(archive, static_cast<std::size_t>(at), 4) != end64Magic) Invalid();
        const auto record = static_cast<std::size_t>(at);
        disk = Get(archive, record + 16, 4);
        directoryDisk = Get(archive, record + 20, 4);
        here = Get(archive, record + 24, 8);
        count = Get(archive, record + 32, 8);
        size = Get(archive, record + 40, 8);
        offset = Get(archive, record + 48, 8);
        boundary = at;
    }
    if (disk || directoryDisk || here != count) throw Fail("unsupported_variant", "The ZIP package is split over several files.");
    if (offset > boundary || size > boundary - offset) Invalid();
    if (count > maximumEntries) throw Fail("limit_exceeded", "The package has too many parts.");
    if (count > size / centralBytes) Invalid();
    directory_ = offset;

    entries_.reserve(static_cast<std::size_t>(count));
    auto at = static_cast<std::size_t>(offset);
    const auto limit = static_cast<std::size_t>(offset + size);
    for (std::uint64_t i = 0; i < count; ++i) {
        if (limit - at < centralBytes || Get(archive, at, 4) != centralMagic) Invalid();
        Entry entry;
        entry.flags = static_cast<std::uint16_t>(Get(archive, at + 8, 2));
        entry.method = static_cast<std::uint16_t>(Get(archive, at + 10, 2));
        entry.crc = static_cast<std::uint32_t>(Get(archive, at + 16, 4));
        entry.compressed = Get(archive, at + 20, 4);
        entry.size = Get(archive, at + 24, 4);
        const auto nameBytes = static_cast<std::size_t>(Get(archive, at + 28, 2)), extraBytes = static_cast<std::size_t>(Get(archive, at + 30, 2)),
                   commentBytes = static_cast<std::size_t>(Get(archive, at + 32, 2));
        entry.offset = Get(archive, at + 42, 4);
        at += centralBytes;
        if (limit - at < nameBytes + extraBytes + commentBytes) Invalid();
        entry.name = archive.substr(at, nameBytes);
        for (auto& c : entry.name)
            if (c == '\\') c = '/';
        // ZIP64: the fields that hold the marker follow in this order.
        auto extra = archive.substr(at + nameBytes, extraBytes);
        while (extra.size() >= 4) {
            const auto bytes = static_cast<std::size_t>(Get(extra, 2, 2));
            if (bytes > extra.size() - 4) break;
            if (Get(extra, 0, 2) == 1) {
                auto field = extra.substr(4, bytes);
                for (auto* value : {&entry.size, &entry.compressed, &entry.offset}) {
                    if (*value != 0xffffffffu) continue;
                    if (field.size() < 8) Invalid();
                    *value = Get(field, 0, 8);
                    field.remove_prefix(8);
                }
                break;
            }
            extra.remove_prefix(4 + bytes);
        }
        at += nameBytes + extraBytes + commentBytes;
        entries_.push_back(std::move(entry));
    }
    index_.reserve(entries_.size());
    for (std::size_t i = 0; i < entries_.size(); ++i) index_.emplace_back(Lowered(entries_[i].name), i);
    std::sort(index_.begin(), index_.end());
}
const Zip::Entry* Zip::find(std::string_view name) const {
    const auto wanted = Lowered(name);
    const auto it = std::lower_bound(index_.begin(), index_.end(), wanted, [](const auto& item, const std::string& key) { return item.first < key; });
    if (it == index_.end() || it->first != wanted) return nullptr;
    if (it + 1 != index_.end() && (it + 1)->first == wanted) throw Fail("invalid_package", "The package has two parts with the same name.");
    return &entries_[it->second];
}
std::string Zip::read(const Entry& entry) {
    if (entry.flags & 0x2041) throw Fail("encrypted", "The package is encrypted.");
    if (entry.method != 0 && entry.method != 8) throw Fail("unsupported_variant", "The package uses a ZIP compression method other than stored or deflate.");
    if (entry.size > budget_ || entry.size > maximumMemberBytes) throw Fail("limit_exceeded", "The package expands to more data than this conversion admits.");
    if (entry.offset > directory_ || directory_ - entry.offset < localBytes || Get(archive_, static_cast<std::size_t>(entry.offset), 4) != localMagic) Invalid();
    const auto at = static_cast<std::size_t>(entry.offset);
    const auto header = localBytes + Get(archive_, at + 26, 2) + Get(archive_, at + 28, 2);
    if (header > directory_ - entry.offset || entry.compressed > directory_ - entry.offset - header) Invalid();
    const auto data = archive_.substr(static_cast<std::size_t>(entry.offset + header), static_cast<std::size_t>(entry.compressed));
    budget_ -= entry.size;
    std::string out;
    if (entry.method == 0) {
        if (entry.size != entry.compressed) Invalid();
        out = data;
    } else {
        out = Inflate(data, static_cast<std::size_t>(entry.size));
    }
    if (Crc32(out) != entry.crc) throw Fail("corrupt_package", "A part of the package does not match its checksum.");
    return out;
}

std::vector<std::byte> WriteZip(std::span<const Member> members, std::uint64_t maximumOutputBytes) {
    std::string out, directory;
    const auto put = [](std::string& to, std::uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) to += static_cast<char>((value >> (8 * i)) & 0xff);
    };
    const auto full = [&](std::uint64_t more) {
        if (more > maximumOutputBytes || out.size() + directory.size() > maximumOutputBytes - more || out.size() + more > 0xfffffffeu)
            throw Fail("output_limit", "The converted model is larger than this conversion admits.");
    };
    for (const auto& member : members) {
        const auto packed = Deflate(member.data);
        const bool deflated = packed.size() < member.data.size();
        const std::string_view data = deflated ? std::string_view(packed) : member.data;
        full(data.size() + localBytes + centralBytes + 2 * member.name.size());
        std::string shared; // fields 4..29 of the local header, 6..31 of the central one
        put(shared, 20, 2);
        put(shared, 0, 2);
        put(shared, deflated ? 8 : 0, 2);
        put(shared, 0, 2);
        put(shared, 0x0021, 2); // 1980-01-01 00:00
        put(shared, Crc32(member.data), 4);
        put(shared, data.size(), 4);
        put(shared, member.data.size(), 4);
        put(shared, member.name.size(), 2);
        put(shared, 0, 2);
        put(directory, centralMagic, 4);
        put(directory, 20, 2);
        directory += shared;
        directory.append(10, '\0'); // comment length, disk, attributes
        put(directory, out.size(), 4);
        directory += member.name;
        put(out, localMagic, 4);
        out += shared;
        out += member.name;
        out += data;
    }
    full(endBytes);
    const auto offset = out.size();
    out += directory;
    put(out, endMagic, 4);
    put(out, 0, 4);
    put(out, members.size(), 2);
    put(out, members.size(), 2);
    put(out, directory.size(), 4);
    put(out, offset, 4);
    put(out, 0, 2);
    const auto* bytes = reinterpret_cast<const std::byte*>(out.data());
    return {bytes, bytes + out.size()};
}
} // namespace arken::fmt::threemf::detail
