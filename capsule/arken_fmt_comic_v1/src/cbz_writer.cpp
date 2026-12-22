#include "detail.hpp"
#include <algorithm>
#include <chrono>
#include <new>
#include <set>

namespace arken::fmt::comic {
namespace {
using namespace detail;
using arken::file_conversion::v1::models::Archive;
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;

bool SafePath(std::string_view path) {
    if (path.empty() || path.size() > 4096 || !ValidUtf8(path) || (path.size() > 1 && path[1] == ':')) return false;
    for (std::size_t start = 0; start <= path.size();) {
        const auto end = std::min(path.find('/', start), path.size());
        const auto part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        start = end + 1;
    }
    return std::none_of(path.begin(), path.end(), [](char c) { return static_cast<std::uint8_t>(c) < 0x20 || c == 0x7f || c == '\\'; });
}
struct Stamp {
    std::uint32_t date = 1 << 5 | 1, time = 0; // 1980-01-01, the earliest DOS date
};
Stamp DosTime(const ArchiveEntry& entry) {
    constexpr std::int64_t first = 315'532'800, last = 4'354'819'198; // 1980-01-01 .. 2107-12-31 23:59:58, UTC
    if (!entry.hasModified || entry.modifiedUnixSeconds < first || entry.modifiedUnixSeconds > last) return {};
    const auto days = entry.modifiedUnixSeconds / 86'400, seconds = entry.modifiedUnixSeconds % 86'400;
    const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{days}}};
    Stamp stamp;
    stamp.date = static_cast<std::uint32_t>(int(date.year()) - 1980) << 9 | unsigned(date.month()) << 5 | unsigned(date.day());
    stamp.time = static_cast<std::uint32_t>(seconds / 3600 << 11 | seconds / 60 % 60 << 5 | seconds % 60 / 2);
    return stamp;
}
class Writer {
public:
    void u16(std::uint32_t v) {
        for (int shift = 0; shift < 16; shift += 8) out.push_back(std::byte(v >> shift & 0xff));
    }
    void u32(std::uint64_t v) {
        u16(static_cast<std::uint32_t>(v & 0xffff));
        u16(static_cast<std::uint32_t>(v >> 16 & 0xffff));
    }
    void raw(Bytes bytes) { out.insert(out.end(), bytes.begin(), bytes.end()); }
    std::vector<std::byte> out;
};

Result Write(const Archive& archive, const Limits& limits) {
    std::vector<const ArchiveEntry*> files;
    std::uint64_t directories = 0, system = 0, images = 0, size = 22;
    std::set<std::string_view> seen;
    if (archive.entries.size() > limits.maximumMembers) Fail("member_limit", "The archive holds more members than this conversion admits.");
    for (const auto& entry : archive.entries) {
        if (!SafePath(entry.path)) Fail("invalid_model", "An archive entry has an unusable path.");
        if (!seen.insert(entry.path).second) Fail("duplicate_member", "The archive holds member " + Quoted(entry.path) + " twice.");
        if (entry.kind == ArchiveEntryKind::directory) { ++directories; continue; }
        const auto role = Classify(entry.path);
        if (role == Role::systemFile) { ++system; continue; }
        if (entry.kind != ArchiveEntryKind::file) Fail("not_images", "Only archives of images become CBZ: member " + Quoted(entry.path) + " is a link.");
        if (role == Role::page) {
            if (SniffImage(entry.data) == ImageType::unknown)
                Fail("not_images", "Only archives of images become CBZ: member " + Quoted(entry.path) + " is not a known image format.");
            ++images;
        } else if (role != Role::comicInfo) {
            Fail("not_images", "Only archives of images become CBZ: member " + Quoted(entry.path) + " is not an image.");
        }
        size += 76 + 2 * std::uint64_t(entry.path.size()) + entry.data.size();
        if (entry.data.size() > limits.maximumMemberBytes)
            Fail("member_size_limit", "Member " + Quoted(entry.path) + " is larger than this conversion admits.");
        if (size > std::min<std::uint64_t>(limits.maximumOutputBytes, 0xfffffffeu)) Fail("output_limit", "The CBZ is larger than this conversion admits.");
        files.push_back(&entry);
    }
    if (!images) Fail("no_pages", "The archive holds no page images.");
    if (images > limits.maximumPages) Fail("page_limit", "The archive holds more pages than this conversion admits.");
    std::sort(files.begin(), files.end(), [](const auto* a, const auto* b) { return NaturalLess(a->path, b->path); });

    Writer local, central;
    local.out.reserve(static_cast<std::size_t>(size));
    for (const auto* entry : files) {
        const auto name = std::as_bytes(std::span(entry->path));
        const bool ascii = std::all_of(entry->path.begin(), entry->path.end(), [](char c) { return static_cast<std::uint8_t>(c) < 0x80; });
        const auto stamp = DosTime(*entry);
        const auto offset = local.out.size();
        // Fields shared by both headers: version 2.0, UTF-8 flag, stored, time, CRC and sizes.
        const auto shared = [&, crc = Crc32(entry->data)](Writer& w) {
            w.u16(20); w.u16(ascii ? 0 : 0x0800); w.u16(0); w.u16(stamp.time); w.u16(stamp.date);
            w.u32(crc); w.u32(entry->data.size()); w.u32(entry->data.size());
            w.u16(static_cast<std::uint32_t>(name.size())); w.u16(0);
        };
        local.u32(0x04034b50);
        shared(local);
        local.raw(name);
        local.raw(entry->data);
        central.u32(0x02014b50);
        central.u16(3 << 8 | 20); // made by Unix, so the mode below counts
        shared(central);
        central.u16(0); central.u16(0); central.u16(0);
        central.u32(std::uint64_t(0100000u | (entry->mode ? entry->mode & 0777u : 0644u)) << 16);
        central.u32(offset);
        central.raw(name);
    }
    const auto start = local.out.size();
    local.raw(central.out);
    local.u32(0x06054b50);
    local.u16(0); local.u16(0);
    local.u16(static_cast<std::uint32_t>(files.size()));
    local.u16(static_cast<std::uint32_t>(files.size()));
    local.u32(central.out.size());
    local.u32(start);
    local.u16(0);
    Result result;
    result.bytes = std::move(local.out);
    result.report = {{"pages", std::to_string(images)}, {"comic_info", files.size() > images ? "kept" : "absent"}};
    if (directories) result.report.push_back({"dropped_directory_entries", std::to_string(directories)});
    if (system) result.report.push_back({"dropped_system_files", std::to_string(system)});
    return result;
}
}

Result WriteCbz(const Archive& archive, const Limits& limits) noexcept {
    Result result;
    try {
        return Write(archive, limits);
    } catch (Reject& reject) {
        result.failure = {std::move(reject.code), std::move(reject.message)};
    } catch (const std::bad_alloc&) {
        result.failure = {"allocation_failed", "The conversion ran out of memory."};
    }
    return result;
}
} // namespace arken::fmt::comic
