#include "common.hpp"
#include <algorithm>
#include <limits>

namespace arken::fmt::zip {
namespace {
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;

struct Output {
    std::vector<std::byte>& bytes;
    void put(std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
    }
    void text(std::string_view value) {
        const auto* first = reinterpret_cast<const std::byte*>(value.data());
        bytes.insert(bytes.end(), first, first + value.size());
    }
};
struct Deflater {
    z_stream stream{};
    bool ready = false;
    explicit Deflater(int level) { ready = deflateInit2(&stream, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK; }
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;
    ~Deflater() { if (ready) deflateEnd(&stream); }
};
// What both headers of one entry share.
struct Prepared {
    std::string name;
    std::string timeExtra;
    std::uint64_t compressed = 0, size = 0, offset = 0;
    std::uint32_t crc = 0, mode = 0;
    std::uint16_t time = 0, date = 0x21, method = 0, flags = 0; // 1980-01-01 00:00:00
    ArchiveEntryKind kind = ArchiveEntryKind::file;
};
void Le(std::string& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}
// DOS time in UTC, clamped to its range, plus the exact time: extended timestamp when it fits
// 32 bits, NTFS field otherwise. False when neither can carry it.
bool SetTime(Prepared& item, std::int64_t modified) {
    const std::int64_t first = DaysFromCivil(1980, 1, 1) * 86400, last = DaysFromCivil(2108, 1, 1) * 86400 - 2;
    const std::int64_t clamped = std::clamp(modified, first, last), days = clamped / 86400, seconds = clamped % 86400;
    std::int64_t year = 0;
    unsigned month = 0, day = 0;
    CivilFromDays(days, year, month, day);
    item.date = static_cast<std::uint16_t>((static_cast<unsigned>(year - 1980) << 9) | (month << 5) | day);
    item.time = static_cast<std::uint16_t>(((seconds / 3600) << 11) | ((seconds / 60 % 60) << 5) | (seconds % 60 / 2));
    if (modified >= std::numeric_limits<std::int32_t>::min() && modified <= std::numeric_limits<std::int32_t>::max()) {
        Le(item.timeExtra, extraTime, 2);
        Le(item.timeExtra, 5, 2);
        Le(item.timeExtra, 1, 1);
        Le(item.timeExtra, static_cast<std::uint32_t>(modified), 4);
        return true;
    }
    if (modified <= -fileTimeEpoch || modified > std::numeric_limits<std::int64_t>::max() / 10'000'000 - fileTimeEpoch) return false;
    const auto ticks = static_cast<std::uint64_t>(modified + fileTimeEpoch) * 10'000'000;
    Le(item.timeExtra, extraNtfs, 2);
    Le(item.timeExtra, 32, 2);
    Le(item.timeExtra, 0, 4);
    Le(item.timeExtra, 1, 2);
    Le(item.timeExtra, 24, 2);
    for (int i = 0; i < 3; ++i) Le(item.timeExtra, ticks, 8); // modified, accessed, created
    return true;
}
// Deflates into a buffer one byte smaller than the source: no room means deflate does not help.
bool Deflate(z_stream& stream, Bytes source, std::vector<std::byte>& out) {
    if (source.size() < 2 || deflateReset(&stream) != Z_OK) return false;
    out.resize(source.size() - 1);
    constexpr std::size_t step = 1u << 30;
    std::size_t in = 0, made = 0;
    for (;;) {
        const auto offered = static_cast<uInt>(std::min(source.size() - in, step));
        const auto room = static_cast<uInt>(std::min(out.size() - made, step));
        if (room == 0) return false;
        stream.next_in = const_cast<Bytef*>(Pointer(source) + in); // zlib never writes through next_in
        stream.avail_in = offered;
        stream.next_out = reinterpret_cast<Bytef*>(out.data() + made);
        stream.avail_out = room;
        const int state = deflate(&stream, in + offered == source.size() ? Z_FINISH : Z_NO_FLUSH);
        in += offered - stream.avail_in;
        made += room - stream.avail_out;
        if (state == Z_STREAM_END) { out.resize(made); return true; }
        if (state != Z_OK) return false;
    }
}
}

WriteResult ZipWrite(const Archive& archive, const WriteOptions& options, const Limits& limits) noexcept {
    const auto fail = [](Error error, std::uint64_t entry = 0) {
        WriteResult failed;
        failed.error = error;
        failed.entry = entry;
        return failed;
    };
    try {
        if (options.level < 0 || options.level > 9) return fail(Error::invalid_option);
        if (archive.entries.size() > limits.maximumEntries) return fail(Error::entry_limit);
        std::uint64_t number = 0;
        for (const auto& entry : archive.entries) {
            ++number;
            const auto path = FromPathError(archive_rules::CheckPath(entry.path));
            if (path != Error::none) return fail(path, number);
            const bool file = entry.kind == ArchiveEntryKind::file, symlink = entry.kind == ArchiveEntryKind::symlink;
            if ((!file && !entry.data.empty()) || (!symlink && !entry.linkTarget.empty()) || (!file && !symlink && entry.kind != ArchiveEntryKind::directory))
                return fail(Error::invalid_entry, number);
            if (symlink && !archive_rules::CheckLinkTarget(entry.linkTarget)) return fail(Error::invalid_link_target, number);
        }
        const auto tree = FromTreeError(archive_rules::CheckTree(archive.entries));
        if (tree != Error::none) return fail(tree);

        Deflater deflater(options.level);
        if (!deflater.ready) return fail(Error::allocation_failed);
        WriteResult result;
        Output out{result.bytes};
        const auto fits = [&](std::uint64_t more) { return result.bytes.size() <= limits.maximumOutputBytes && more <= limits.maximumOutputBytes - result.bytes.size(); };
        std::vector<Prepared> items;
        items.reserve(archive.entries.size());
        std::vector<std::byte> packed;
        number = 0;
        for (const auto& entry : archive.entries) {
            ++number;
            Prepared item;
            item.kind = entry.kind;
            item.name = entry.kind == ArchiveEntryKind::directory ? entry.path + "/" : entry.path;
            if (!archive_rules::IsAscii(item.name)) item.flags = 0x800;
            const std::uint32_t mode = entry.mode & 07777;
            if (entry.kind == ArchiveEntryKind::directory) item.mode = 0040000 | (mode ? mode : 0755);
            else if (entry.kind == ArchiveEntryKind::symlink) item.mode = 0120000 | (mode ? mode : 0777);
            else item.mode = 0100000 | (mode ? mode : 0644);
            if (entry.hasModified && !SetTime(item, entry.modifiedUnixSeconds)) ++result.timesDropped;
            Bytes data = entry.data;
            if (entry.kind == ArchiveEntryKind::symlink) data = std::as_bytes(std::span(entry.linkTarget));
            item.size = item.compressed = data.size();
            item.crc = Crc(data);
            if (entry.kind == ArchiveEntryKind::file && options.level > 0 && Deflate(deflater.stream, data, packed)) {
                item.method = 8;
                data = packed;
                item.compressed = data.size();
            }
            if (entry.kind == ArchiveEntryKind::file) ++(item.method ? result.deflated : result.stored);
            item.offset = result.bytes.size();
            const bool wide = options.forceZip64 || item.size >= 0xffffffffu;
            if (!fits(30 + item.name.size() + item.timeExtra.size() + (wide ? 20 : 0) + item.compressed)) return fail(Error::output_limit, number);
            out.put(localSignature, 4);
            out.put(wide ? 45 : item.method || entry.kind == ArchiveEntryKind::directory ? 20 : 10, 2);
            out.put(item.flags, 2);
            out.put(item.method, 2);
            out.put(item.time, 2);
            out.put(item.date, 2);
            out.put(item.crc, 4);
            out.put(wide ? 0xffffffffu : item.compressed, 4);
            out.put(wide ? 0xffffffffu : item.size, 4);
            out.put(item.name.size(), 2);
            out.put(item.timeExtra.size() + (wide ? 20 : 0), 2);
            out.text(item.name);
            if (wide) {
                out.put(extraZip64, 2);
                out.put(16, 2);
                out.put(item.size, 8);
                out.put(item.compressed, 8);
            }
            out.text(item.timeExtra);
            result.bytes.insert(result.bytes.end(), data.begin(), data.end());
            items.push_back(std::move(item));
        }
        const std::uint64_t start = result.bytes.size();
        number = 0;
        for (const auto& item : items) {
            ++number;
            const bool wideSize = options.forceZip64 || item.size >= 0xffffffffu, wideOffset = options.forceZip64 || item.offset >= 0xffffffffu;
            const unsigned payload = (wideSize ? 16u : 0u) + (wideOffset ? 8u : 0u), extra = payload ? payload + 4 : 0;
            if (!fits(46 + item.name.size() + item.timeExtra.size() + extra)) return fail(Error::output_limit, number);
            const unsigned version = payload ? 45 : item.method || item.kind == ArchiveEntryKind::directory ? 20 : 10;
            out.put(centralSignature, 4);
            out.put(0x0300 | std::max(version, 20u), 2); // made by: Unix
            out.put(version, 2);
            out.put(item.flags, 2);
            out.put(item.method, 2);
            out.put(item.time, 2);
            out.put(item.date, 2);
            out.put(item.crc, 4);
            out.put(wideSize ? 0xffffffffu : item.compressed, 4);
            out.put(wideSize ? 0xffffffffu : item.size, 4);
            out.put(item.name.size(), 2);
            out.put(item.timeExtra.size() + extra, 2);
            out.put(0, 2); // comment
            out.put(0, 2); // disk
            out.put(0, 2); // internal attributes
            out.put((item.mode << 16) | (item.kind == ArchiveEntryKind::directory ? 0x10u : 0u), 4);
            out.put(wideOffset ? 0xffffffffu : item.offset, 4);
            out.text(item.name);
            if (payload) {
                out.put(extraZip64, 2);
                out.put(payload, 2);
                if (wideSize) {
                    out.put(item.size, 8);
                    out.put(item.compressed, 8);
                }
                if (wideOffset) out.put(item.offset, 8);
            }
            out.text(item.timeExtra);
        }
        const std::uint64_t end = result.bytes.size(), size = end - start, count = items.size();
        const bool wide = options.forceZip64 || count >= 0xffff || size >= 0xffffffffu || start >= 0xffffffffu;
        if (!fits(22 + (wide ? 76 : 0))) return fail(Error::output_limit);
        if (wide) {
            out.put(end64Signature, 4);
            out.put(44, 8);
            out.put(0x0300 | 45, 2);
            out.put(45, 2);
            out.put(0, 4);
            out.put(0, 4);
            out.put(count, 8);
            out.put(count, 8);
            out.put(size, 8);
            out.put(start, 8);
            out.put(locator64Signature, 4);
            out.put(0, 4);
            out.put(end, 8);
            out.put(1, 4);
        }
        out.put(endSignature, 4);
        out.put(0, 4);
        out.put(wide ? 0xffff : count, 2);
        out.put(wide ? 0xffff : count, 2);
        out.put(wide ? 0xffffffffu : size, 4);
        out.put(wide ? 0xffffffffu : start, 4);
        out.put(0, 2);
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}
} // namespace arken::fmt::zip
