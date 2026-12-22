#include "common.hpp"
#include <algorithm>
#include <array>
#include <limits>

namespace arken::fmt::zip {
namespace {
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;

unsigned Byte(Bytes b, std::uint64_t p) { return std::to_integer<unsigned>(b[static_cast<std::size_t>(p)]); }
std::uint16_t Le16(Bytes b, std::uint64_t p) { return static_cast<std::uint16_t>(Byte(b, p) | (Byte(b, p + 1) << 8)); }
std::uint32_t Le32(Bytes b, std::uint64_t p) { return Le16(b, p) | (std::uint32_t(Le16(b, p + 2)) << 16); }
std::uint64_t Le64(Bytes b, std::uint64_t p) { return Le32(b, p) | (std::uint64_t(Le32(b, p + 4)) << 32); }
Bytes Slice(Bytes b, std::uint64_t at, std::uint64_t size) { return b.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(size)); }
std::string_view AsText(Bytes b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }

// CP437 0x80..0xFF. Control codes and backslash stay as they are and are then refused by the path rules.
constexpr std::array<char16_t, 128> cp437 = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9, 0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4, 0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248, 0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0};
std::string FromCp437(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80) { out.push_back(c); continue; }
        const unsigned value = cp437[byte - 0x80u];
        if (value < 0x800) out.push_back(static_cast<char>(0xc0 | (value >> 6)));
        else {
            out.push_back(static_cast<char>(0xe0 | (value >> 12)));
            out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
        }
        out.push_back(static_cast<char>(0x80 | (value & 0x3f)));
    }
    return out;
}
// Calls visit(id, payload) for each extra field; false when the block is malformed.
template <class Visit> bool ExtraFields(Bytes extra, Visit visit) {
    std::size_t at = 0;
    while (extra.size() - at >= 4) {
        const std::size_t size = Le16(extra, at + 2);
        if (size > extra.size() - at - 4) return false;
        visit(Le16(extra, at), extra.subspan(at + 4, size));
        at += 4 + size;
    }
    // Android zipalign and some Java tools pad with up to three zero bytes.
    return std::all_of(extra.begin() + static_cast<std::ptrdiff_t>(at), extra.end(), [](std::byte b) { return b == std::byte{0}; });
}
// ZIP64 extra field: 64-bit values for exactly the header fields that hold the sentinel, in fixed order.
bool Zip64Fields(Bytes extra, std::initializer_list<std::uint64_t*> fields) {
    Bytes payload;
    bool present = false;
    if (!ExtraFields(extra, [&](std::uint16_t id, Bytes data) {
            if (id == extraZip64 && !present) { payload = data; present = true; }
        })) return false;
    std::size_t at = 0;
    for (auto* field : fields) {
        if (*field != 0xffffffffu) continue;
        if (!present) return true; // 0xffffffff itself; the bounds checks decide
        if (payload.size() - at < 8) return false;
        *field = Le64(payload, at);
        at += 8;
    }
    return true;
}
struct Item {
    ArchiveEntry entry;
    std::uint64_t number = 0, compressed = 0, size = 0, offset = 0, dataOffset = 0, end = 0;
    std::uint32_t crc = 0;
    std::uint16_t flags = 0, method = 0;
    Bytes rawName;
    bool skipped = false;
};
struct Directory {
    std::uint64_t offset = 0, size = 0, count = 0; // absolute offset in the source
    std::uint64_t shift = 0;                       // added to every stored offset
    bool exactCount = false;                       // false: the 16-bit count may have wrapped
};
struct Inflater {
    z_stream stream{};
    bool ready = false;
    Inflater() { ready = inflateInit2(&stream, -MAX_WBITS) == Z_OK; }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
    ~Inflater() { if (ready) inflateEnd(&stream); }
};

class Reader {
public:
    Reader(Bytes source, const ReadOptions& options, const Limits& limits) : source_(source), options_(options), limits_(limits) {}
    ReadResult run() {
        Error error = locate();
        if (error == Error::none) error = parse();
        if (error == Error::none) error = layout();
        if (error == Error::none) error = expand();
        if (error != Error::none) {
            ReadResult failed;
            failed.error = error;
            failed.entry = number_;
            failed.method = method_;
            return failed;
        }
        return std::move(result_);
    }

private:
    Error locate() {
        if (source_.size() > limits_.maximumSourceBytes) return Error::source_limit;
        const bool looksLikeZip = source_.size() >= 4 && (Le32(source_, 0) == localSignature || Le32(source_, 0) == endSignature
            || Le32(source_, 0) == descriptorSignature || Le32(source_, 0) == 0x30304b50);
        const Error missing = looksLikeZip ? Error::truncated : Error::not_zip;
        if (source_.size() < 22) return missing;
        // The end record is the last one whose comment reaches exactly to the end of the file. Failing
        // that the last one counts, because some tools leave a few bytes after the archive; but when any
        // candidate's comment is cut short the file is truncated (a comment may embed an older end record).
        constexpr std::uint64_t none = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t end = none;
        bool cut = false;
        const std::uint64_t highest = source_.size() - 22, lowest = highest > 0xffff ? highest - 0xffff : 0;
        for (std::uint64_t at = highest + 1; at-- > lowest;) {
            if (Le32(source_, at) != endSignature) continue;
            if (Le16(source_, at + 20) == highest - at) { end = at; break; }
            cut = cut || Le16(source_, at + 20) > highest - at;
            if (end == none) end = at;
        }
        if (end == none || (cut && Le16(source_, end + 20) != highest - end)) return missing;
        statistics().trailingBytes = highest - end - Le16(source_, end + 20);
        statistics().archiveCommentBytes = Le16(source_, end + 20);
        std::uint64_t disk = Le16(source_, end + 4), startDisk = Le16(source_, end + 6), here = Le16(source_, end + 8), total = Le16(source_, end + 10);
        std::uint64_t size = Le32(source_, end + 12), offset = Le32(source_, end + 16), limit = end;
        if (end >= 20 && Le32(source_, end - 20) == locator64Signature) {
            const std::uint64_t locator = end - 20;
            // Data prepended to the archive shifts the stored offset; the plain 56-byte record then sits right before the locator.
            const auto record = [&](std::uint64_t at) {
                return locator >= 56 && at <= locator - 56 && Le32(source_, at) == end64Signature && Le64(source_, at + 4) == locator - at - 12;
            };
            std::uint64_t at = Le64(source_, locator + 8);
            if (!record(at) && locator >= 56) at = locator - 56;
            if (!record(at)) {
                // A name or comment may end in the locator's signature; only an end record that needs ZIP64 proves a broken one.
                const bool needed = disk == 0xffff || startDisk == 0xffff || here == 0xffff || total == 0xffff || size == 0xffffffffu || offset == 0xffffffffu;
                if (needed) return Error::malformed_directory;
                return admit(disk, startDisk, here, total, size, offset, limit);
            }
            // A version 2 record with an algorithm id announces an encrypted central directory, whose counts may be masked.
            if (Le64(source_, at + 4) >= 44 + 28 && Le16(source_, at + 14) >= 62 && Le16(source_, at + 74) != 0) return Error::encrypted;
            if (Le32(source_, locator + 4) != 0 || Le32(source_, locator + 16) > 1) return Error::multi_volume;
            const auto agree = [](std::uint64_t narrow, std::uint64_t sentinel, std::uint64_t wide) { return narrow == sentinel || narrow == wide; };
            const std::uint64_t disk64 = Le32(source_, at + 16), start64 = Le32(source_, at + 20), here64 = Le64(source_, at + 24),
                total64 = Le64(source_, at + 32), size64 = Le64(source_, at + 40), offset64 = Le64(source_, at + 48);
            if (!agree(disk, 0xffff, disk64) || !agree(startDisk, 0xffff, start64) || !agree(here, 0xffff, here64) || !agree(total, 0xffff, total64)
                || !agree(size, 0xffffffffu, size64) || !agree(offset, 0xffffffffu, offset64))
                return Error::malformed_directory;
            disk = disk64; startDisk = start64; here = here64; total = total64; size = size64; offset = offset64;
            limit = at;
            directory_.exactCount = true;
        }
        return admit(disk, startDisk, here, total, size, offset, limit);
    }
    // `limit` is where the end records start; the directory must end right there.
    Error admit(std::uint64_t disk, std::uint64_t startDisk, std::uint64_t here, std::uint64_t total, std::uint64_t size, std::uint64_t offset,
                std::uint64_t limit) {
        if (disk != 0 || startDisk != 0 || here != total) return Error::multi_volume;
        if (size > limit || offset > limit - size) return Error::malformed_directory;
        directory_.offset = limit - size;
        directory_.shift = directory_.offset - offset;
        directory_.size = size;
        directory_.count = total;
        if (total > size / 46) return Error::malformed_directory;
        if (total > limits_.maximumEntries) return Error::entry_limit;
        return Error::none;
    }
    ReadStatistics& statistics() { return result_.statistics; }
    bool charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - used_) return false;
        used_ += bytes;
        return true;
    }
    Error parse() {
        items_.reserve(static_cast<std::size_t>(directory_.count));
        std::uint64_t at = directory_.offset;
        const std::uint64_t end = at + directory_.size;
        while (at < end) {
            if (end - at >= 6 && Le32(source_, at) == digitalSignature && Le16(source_, at + 4) == end - at - 6) break;
            ++number_;
            if (end - at < 46 || Le32(source_, at) != centralSignature) return Error::malformed_directory;
            if (number_ > limits_.maximumEntries) return Error::entry_limit;
            const std::uint64_t name = Le16(source_, at + 28), extra = Le16(source_, at + 30), comment = Le16(source_, at + 32);
            if (end - at - 46 < name + extra + comment) return Error::malformed_directory;
            Item item;
            item.number = number_;
            item.rawName = Slice(source_, at + 46, name);
            if (comment) ++statistics().entryCommentsDropped;
            const auto error = central(Slice(source_, at, 46), Slice(source_, at + 46 + name, extra), item);
            if (error != Error::none) return error;
            at += 46 + name + extra + comment;
            items_.push_back(std::move(item));
        }
        number_ = 0;
        const bool counted = items_.size() == directory_.count || (!directory_.exactCount && items_.size() % 65536 == directory_.count);
        return counted ? Error::none : Error::malformed_directory;
    }
    Error central(Bytes header, Bytes extra, Item& item) {
        const unsigned host = Byte(header, 5);
        item.flags = Le16(header, 8);
        item.method = Le16(header, 10);
        item.crc = Le32(header, 16);
        item.compressed = Le32(header, 20);
        item.size = Le32(header, 24);
        item.offset = Le32(header, 42);
        const std::uint32_t attributes = Le32(header, 38);
        // Encryption first: its other fields may be deliberately masked.
        if ((item.flags & 0x2041) != 0 || item.method == 99) return Error::encrypted;
        if (item.flags & 0x20) return Error::unsupported_feature;
        if (item.method != 0 && item.method != 8) { method_ = item.method; return Error::unsupported_method; }
        if (Le16(header, 34) != 0 && Le16(header, 34) != 0xffff) return Error::multi_volume;
        if (!Zip64Fields(extra, {&item.size, &item.compressed, &item.offset})) return Error::malformed_entry;
        if (item.offset > source_.size() || item.compressed > source_.size()) return Error::malformed_entry;
        item.offset += directory_.shift;

        // Name: UTF-8 flag, then the Info-ZIP Unicode path (valid only for the name it was made for), then CP437.
        const auto raw = AsText(item.rawName);
        std::string path;
        bool unicode = (item.flags & 0x800) != 0 || archive_rules::IsAscii(raw) || options_.unflaggedNamesAreUtf8;
        bool owner = false, aes = false, timed = false, fraction = false, unknown = false;
        std::int64_t modified = 0, ntfs = 0;
        bool hasNtfs = false;
        std::string_view unicodePath;
        if (!ExtraFields(extra, [&](std::uint16_t id, Bytes data) {
                if (id == extraUnicodePath && data.size() > 5 && Byte(data, 0) == 1 && Le32(data, 1) == Crc(item.rawName)) unicodePath = AsText(data.subspan(5));
                else if (id == extraTime && data.size() >= 5 && (Byte(data, 0) & 1)) { modified = static_cast<std::int32_t>(Le32(data, 1)); timed = true; }
                else if (id == extraUnixOld && data.size() >= 8 && !timed) { modified = static_cast<std::int32_t>(Le32(data, 4)); timed = true; }
                else if (id == extraNtfs && data.size() >= 32 && Le16(data, 4) == 1 && Le16(data, 6) >= 24) {
                    const std::uint64_t ticks = Le64(data, 8);
                    ntfs = static_cast<std::int64_t>(ticks / 10'000'000) - fileTimeEpoch;
                    hasNtfs = ticks != 0;
                    fraction = ticks % 10'000'000 != 0;
                } else if (id == extraUnixUid || id == extraUnixUid16) owner = true;
                else if (id == extraAes) aes = true;
                else if (id != extraZip64 && id != extraUnicodePath && id != extraTime && id != extraUnixOld && id != extraNtfs) unknown = true;
            })) return Error::malformed_entry;
        if (aes) return Error::encrypted;
        if (!unicodePath.empty() && !(item.flags & 0x800)) { path = unicodePath; unicode = true; }
        else if (unicode) path = raw;
        else { path = FromCp437(raw); ++statistics().cp437Names; }
        if (owner) ++statistics().ownershipDropped;
        if (unknown) ++statistics().extraFieldsDropped;

        auto& entry = item.entry;
        const bool slash = path.ends_with('/');
        if (slash) path.pop_back();
        entry.kind = slash ? ArchiveEntryKind::directory : ArchiveEntryKind::file;
        if (host == 3 || host == 19) {
            const std::uint32_t mode = attributes >> 16, form = mode & 0170000;
            entry.mode = mode & 07777;
            if (form == 0120000) {
                if (slash) return Error::malformed_entry;
                entry.kind = ArchiveEntryKind::symlink;
            } else if (form == 0040000) entry.kind = ArchiveEntryKind::directory;
            // Info-ZIP marks content piped through standard input (`zip out.zip -`) as a FIFO: with data it is a file.
            else if (form == 0010000 || form == 0020000 || form == 0060000 || form == 0140000) item.skipped = item.size == 0;
        } else if (!slash && (attributes & 0x10) && item.size == 0) entry.kind = ArchiveEntryKind::directory; // DOS directory bit
        if (entry.kind == ArchiveEntryKind::directory && item.size != 0) return Error::malformed_entry;
        const auto rule = FromPathError(archive_rules::CheckPath(path));
        if (rule != Error::none) return rule;
        entry.path = std::move(path);

        entry.hasModified = true;
        if (timed) entry.modifiedUnixSeconds = modified;
        else if (hasNtfs) {
            entry.modifiedUnixSeconds = ntfs;
            if (fraction) ++statistics().subsecondTimesRounded;
        }
        else {
            const unsigned time = Le16(header, 12), date = Le16(header, 14);
            const unsigned day = date & 31, month = (date >> 5) & 15, year = 1980 + (date >> 9);
            const unsigned second = (time & 31) * 2, minute = (time >> 5) & 63, hour = time >> 11;
            const unsigned longest = month == 2 ? (year % 4 == 0 && year != 2100 ? 29 : 28) : (month == 4 || month == 6 || month == 9 || month == 11) ? 30 : 31;
            entry.hasModified = month >= 1 && month <= 12 && day >= 1 && day <= longest && hour < 24 && minute < 60 && second < 60;
            if (entry.hasModified) {
                entry.modifiedUnixSeconds = DaysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
                ++statistics().localTimesAssumedUtc;
            } else if (date != 0 || time != 0) ++statistics().invalidTimesDropped;
        }
        if (item.skipped) ++statistics().specialEntriesSkipped;
        // Everything the entry will hold is charged from its declared size, before any expansion.
        if (!charge(sizeof(ArchiveEntry) + entry.path.size()) || !charge(item.size)) return Error::model_limit;
        if (item.method == 0 && item.size != item.compressed) return Error::size_mismatch;
        // DEFLATE cannot exceed 258 bytes for every 2 bits.
        if (item.method == 8 && item.size > item.compressed * 1032) return Error::implausible_ratio;
        return Error::none;
    }
    // Checks every local header and descriptor, then that no two entries share bytes.
    Error layout() {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
        ranges.reserve(items_.size());
        for (auto& item : items_) {
            number_ = item.number;
            const auto error = local(item);
            if (error != Error::none) return error;
            ranges.emplace_back(item.offset, item.end);
        }
        number_ = 0;
        std::sort(ranges.begin(), ranges.end());
        std::uint64_t covered = 0;
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            if (i && ranges[i].first < ranges[i - 1].second) return Error::overlapping_entries;
            covered += ranges[i].second - ranges[i].first;
        }
        const std::uint64_t start = ranges.empty() ? directory_.offset : ranges.front().first;
        statistics().prefixBytes = start;
        statistics().unreferencedBytes = directory_.offset - start - covered;
        std::vector<ArchiveEntry> tree;
        tree.reserve(items_.size());
        for (auto& item : items_) tree.push_back(std::move(item.entry));
        const auto error = FromTreeError(archive_rules::CheckTree(tree));
        for (std::size_t i = 0; i < items_.size(); ++i) items_[i].entry = std::move(tree[i]);
        return error;
    }
    Error local(Item& item) {
        const std::uint64_t end = directory_.offset;
        if (item.offset > end || end - item.offset < 30) return Error::overlapping_entries;
        const auto header = Slice(source_, item.offset, 30);
        if (Le32(header, 0) != localSignature) return Error::malformed_entry;
        const std::uint64_t name = Le16(header, 26), extra = Le16(header, 28);
        item.dataOffset = item.offset + 30 + name + extra;
        if (item.dataOffset > end || item.compressed > end - item.dataOffset) return Error::overlapping_entries;
        const auto localName = Slice(source_, item.offset + 30, name);
        if (!std::equal(localName.begin(), localName.end(), item.rawName.begin(), item.rawName.end())) return Error::header_mismatch;
        const unsigned flags = Le16(header, 6);
        if ((flags & 0x2041) != 0) return Error::encrypted;
        if (Le16(header, 8) != item.method) return Error::header_mismatch;
        const std::uint32_t crc = Le32(header, 14);
        std::uint64_t compressed = Le32(header, 18), size = Le32(header, 22);
        const bool narrowOnly = compressed != 0xffffffffu && size != 0xffffffffu;
        if (!narrowOnly && !Zip64Fields(Slice(source_, item.offset + 30 + name, extra), {&size, &compressed})) return Error::malformed_entry;
        const bool same = crc == item.crc && compressed == item.compressed && size == item.size;
        item.end = item.dataOffset + item.compressed;
        if (!(flags & 8)) return same ? Error::none : Error::header_mismatch;
        // Data descriptor: optional signature, CRC, then 32-bit or 64-bit sizes.
        const std::uint64_t left = end - item.end;
        for (const unsigned skip : {4u, 0u}) {
            if (skip && (left < 4 || Le32(source_, item.end) != descriptorSignature)) continue;
            const std::uint64_t at = item.end + skip;
            for (const unsigned width : {8u, 4u}) { // a 32-bit descriptor only reads as 64-bit when zeros follow it
                if (left < skip + 4 + 2 * width || Le32(source_, at) != item.crc) continue;
                const std::uint64_t first = width == 4 ? Le32(source_, at + 4) : Le64(source_, at + 4);
                const std::uint64_t second = width == 4 ? Le32(source_, at + 8) : Le64(source_, at + 12);
                if (first != item.compressed || second != item.size) continue;
                item.end = at + 4 + 2 * width;
                return Error::none;
            }
        }
        return same ? Error::none : Error::header_mismatch; // flagged, but the sizes were known after all
    }
    Error expand() {
        Inflater inflater;
        if (!inflater.ready) return Error::allocation_failed;
        auto& entries = result_.archive.entries;
        entries.reserve(items_.size());
        for (auto& item : items_) {
            number_ = item.number;
            const auto packed = Slice(source_, item.dataOffset, item.compressed);
            std::vector<std::byte> data;
            if (item.method == 0) data.assign(packed.begin(), packed.end());
            else if (item.compressed != 0 || item.size != 0) { // some tools mark an empty entry deflate and write no stream
                const auto error = inflateInto(inflater.stream, packed, item.size, data);
                if (error != Error::none) return error;
            }
            if (Crc(data) != item.crc) return Error::crc_mismatch;
            if (item.skipped) continue;
            auto& entry = item.entry;
            if (entry.kind == ArchiveEntryKind::symlink) {
                entry.linkTarget = std::string(AsText(data));
                if (!archive_rules::CheckLinkTarget(entry.linkTarget)) return Error::invalid_link_target;
                ++statistics().symlinks;
            } else if (entry.kind == ArchiveEntryKind::directory) ++statistics().directories;
            else {
                entry.data = std::move(data);
                ++statistics().files;
            }
            entries.push_back(std::move(entry));
        }
        return Error::none;
    }
    // The output buffer has exactly the declared size (already charged); one spare byte exposes a longer stream.
    static Error inflateInto(z_stream& stream, Bytes packed, std::uint64_t size, std::vector<std::byte>& out) {
        if (inflateReset(&stream) != Z_OK) return Error::allocation_failed;
        out.resize(static_cast<std::size_t>(size));
        constexpr std::uint64_t step = 1u << 30;
        std::uint64_t in = 0, made = 0;
        std::byte spare{};
        for (;;) {
            const auto offered = static_cast<uInt>(std::min<std::uint64_t>(packed.size() - in, step));
            const bool full = made == size;
            const auto room = full ? uInt{1} : static_cast<uInt>(std::min<std::uint64_t>(size - made, step));
            stream.next_in = const_cast<Bytef*>(Pointer(packed) + in); // zlib never writes through next_in
            stream.avail_in = offered;
            stream.next_out = reinterpret_cast<Bytef*>(full ? &spare : out.data() + made);
            stream.avail_out = room;
            const int state = inflate(&stream, Z_NO_FLUSH);
            in += offered - stream.avail_in;
            if (full && stream.avail_out == 0) return Error::size_mismatch;
            if (!full) made += room - stream.avail_out;
            if (state == Z_STREAM_END) return made == size && in == packed.size() ? Error::none : Error::size_mismatch;
            if (state == Z_MEM_ERROR) return Error::allocation_failed;
            if (state != Z_OK) return Error::invalid_deflate_data; // Z_BUF_ERROR: the stream is cut short
        }
    }

    Bytes source_;
    const ReadOptions& options_;
    const Limits& limits_;
    Directory directory_;
    std::vector<Item> items_;
    std::uint64_t number_ = 0, used_ = 0;
    unsigned method_ = 0;
    ReadResult result_;
};
}

ReadResult ZipRead(Bytes source, const ReadOptions& options, const Limits& limits) noexcept {
    try {
        return Reader(source, options, limits).run();
    } catch (...) {
        ReadResult failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
} // namespace arken::fmt::zip
