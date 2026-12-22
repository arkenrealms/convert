#include "arken_fmt_tar_v1/tar.hpp"
#include "arken_fmt_zip_v1/zip.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
namespace zip = arken::fmt::zip;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using zip::Error;
using Kind = models::ArchiveEntryKind;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Buffer ToBytes(std::string_view text) {
    Buffer out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
Buffer Load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    return ToBytes(text);
}
Buffer Fixture(const std::string& name) { return Load(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/" + name); }
std::uint32_t Crc32(std::string_view text) { // independent of zlib
    std::uint32_t crc = 0xffffffffu;
    for (const char c : text) {
        crc ^= static_cast<unsigned char>(c);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
std::string_view View(const Buffer& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
bool Same(const models::ArchiveEntry& a, const models::ArchiveEntry& b) {
    return a.path == b.path && a.kind == b.kind && a.mode == b.mode && a.hasModified == b.hasModified
        && a.modifiedUnixSeconds == b.modifiedUnixSeconds && a.linkTarget == b.linkTarget && a.data == b.data;
}
bool Same(const models::Archive& a, const models::Archive& b) {
    return std::equal(a.entries.begin(), a.entries.end(), b.entries.begin(), b.entries.end(),
        [](const auto& x, const auto& y) { return Same(x, y); });
}
models::ArchiveEntry Entry(std::string path, Kind kind = Kind::file, std::string_view data = {}, std::int64_t modified = 1700000001) {
    models::ArchiveEntry entry;
    entry.path = std::move(path);
    entry.kind = kind;
    entry.mode = kind == Kind::file ? 0644u : kind == Kind::directory ? 0755u : 0777u;
    entry.hasModified = true;
    entry.modifiedUnixSeconds = modified;
    if (kind == Kind::symlink) entry.linkTarget = std::string(data);
    else entry.data = ToBytes(data);
    return entry;
}

std::string Le(std::uint64_t value, unsigned width) {
    std::string out;
    for (unsigned i = 0; i < width; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
    return out;
}
std::string Extra(unsigned id, const std::string& data) { return Le(id, 2) + Le(data.size(), 2) + data; }
// One entry of a hand-built archive (shares no code with the writer); every field can be made inconsistent.
struct Raw {
    std::string name = "a", data = "data";
    unsigned host = 3, flags = 0, method = 0, localFlags = 0x10000, localMethod = 0x10000, time = 0, date = 0x5721; // 2023-09-01
    std::uint32_t attributes = 0100644u << 16;
    std::string extra = {}, localExtra = {}, comment = {}, localName = {}, descriptor = {};
    std::uint64_t size = ~0ull, compressed = ~0ull, offset = ~0ull;
    std::int64_t crc = -1;
    bool localSizesZero = false;
};
struct Tail {
    std::string prefix = {}, gap = {}, comment = {}, afterDirectory = {}, trailing = {};
    std::int64_t count = -1, directorySize = -1, directoryOffset = -1, disk = 0;
};
Buffer Build(const std::vector<Raw>& entries, const Tail& tail = {}) {
    std::string out = tail.prefix, directory;
    for (const auto& e : entries) {
        const auto crc = e.crc < 0 ? Crc32(e.data) : static_cast<std::uint32_t>(e.crc);
        const auto size = e.size == ~0ull ? e.data.size() : e.size, compressed = e.compressed == ~0ull ? e.data.size() : e.compressed;
        const auto offset = e.offset == ~0ull ? out.size() - tail.prefix.size() : e.offset;
        const auto& localName = e.localName.empty() ? e.name : e.localName;
        const auto localFlags = e.localFlags == 0x10000 ? e.flags : e.localFlags, localMethod = e.localMethod == 0x10000 ? e.method : e.localMethod;
        out += "PK\3\4" + Le(20, 2) + Le(localFlags, 2) + Le(localMethod, 2) + Le(e.time, 2) + Le(e.date, 2) + Le(e.localSizesZero ? 0 : crc, 4)
            + Le(e.localSizesZero ? 0 : compressed, 4) + Le(e.localSizesZero ? 0 : size, 4) + Le(localName.size(), 2) + Le(e.localExtra.size(), 2)
            + localName + e.localExtra + e.data + e.descriptor;
        directory += "PK\1\2" + Le(20 | (e.host << 8), 2) + Le(20, 2) + Le(e.flags, 2) + Le(e.method, 2) + Le(e.time, 2) + Le(e.date, 2) + Le(crc, 4)
            + Le(compressed, 4) + Le(size, 4) + Le(e.name.size(), 2) + Le(e.extra.size(), 2) + Le(e.comment.size(), 2) + Le(0, 2) + Le(0, 2)
            + Le(e.attributes, 4) + Le(offset, 4) + e.name + e.extra + e.comment;
    }
    out += tail.gap;
    const auto start = out.size() - tail.prefix.size();
    out += directory + tail.afterDirectory;
    const auto pick = [](std::int64_t value, std::uint64_t fallback) { return value < 0 ? fallback : static_cast<std::uint64_t>(value); };
    const auto count = pick(tail.count, entries.size());
    out += "PK\5\6" + Le(static_cast<std::uint64_t>(tail.disk), 2) + Le(static_cast<std::uint64_t>(tail.disk), 2) + Le(count, 2) + Le(count, 2)
        + Le(pick(tail.directorySize, directory.size()), 4) + Le(pick(tail.directoryOffset, start), 4) + Le(tail.comment.size(), 2) + tail.comment + tail.trailing;
    return ToBytes(out);
}
Raw With(const std::function<void(Raw&)>& change) {
    Raw raw;
    change(raw);
    return raw;
}
void Reject(const Buffer& bytes, Error error, const std::string& what, const zip::Limits& limits = {}) {
    const auto read = zip::ZipRead(bytes, {}, limits);
    Check(read.error == error && read.archive.entries.empty(), what + ": " + std::string(zip::ErrorCode(read.error)));
}
void RejectRaw(const std::function<void(Raw&)>& change, Error error, const std::string& what) { Reject(Build({With(change)}), error, what); }
zip::ReadResult Accept(const Buffer& bytes, const std::string& what, const zip::ReadOptions& options = {}) {
    auto read = zip::ZipRead(bytes, options);
    Check(bool(read), what + ": " + std::string(zip::ErrorCode(read.error)) + " entry " + std::to_string(read.entry));
    return read;
}
models::ArchiveEntry Only(const std::function<void(Raw&)>& change, const std::string& what, const zip::ReadOptions& options = {}) {
    auto read = Accept(Build({With(change)}), what, options);
    Check(read.archive.entries.size() == 1, what + " entry count");
    return read.archive.entries.front();
}
std::string Noise(std::size_t size, unsigned alphabet) {
    std::string out;
    std::uint32_t seed = 88172645u;
    for (std::size_t i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(static_cast<char>((seed >> 16) % alphabet));
    }
    return out;
}

models::Archive Tree() {
    models::Archive archive;
    archive.entries = {Entry("dir", Kind::directory), Entry("empty"), Entry("dir/one", Kind::file, "x"), Entry("dir/text", Kind::file, Noise(100000, 5)),
        Entry("noise", Kind::file, Noise(70000, 256)), Entry("zeros", Kind::file, std::string(300000, '\0')),
        Entry("caf\xc3\xa9/\xe6\x97\xa5\xe6\x9c\xac.txt", Kind::file, "unicode"), Entry("link", Kind::symlink, "../never/followed"),
        Entry("old", Kind::file, "1901", std::numeric_limits<std::int32_t>::min()), Entry("late", Kind::file, "2038", std::numeric_limits<std::int32_t>::max()),
        Entry("ntfs", Kind::file, "2242", 8589934592), Entry("ancient", Kind::file, "1700", -8520336000), Entry(std::string(4000, 'n'), Kind::file, "long name")};
    archive.entries[2].mode = 04711;
    return archive;
}
void RoundTrips() {
    const auto archive = Tree();
    std::size_t storedSize = 0;
    for (int level = 0; level <= 9; ++level)
        for (const bool wide : {false, true}) {
            zip::WriteOptions options;
            options.level = level;
            options.forceZip64 = wide;
            const auto written = zip::ZipWrite(archive, options);
            Check(bool(written) && written.bytes == zip::ZipWrite(archive, options).bytes, "write failed or is not deterministic");
            Check(written.stored + written.deflated == 11 && (level == 0) == (written.deflated == 0) && written.timesDropped == 0, "method counts");
            const auto read = Accept(written.bytes, "own output");
            Check(Same(read.archive, archive), "round trip changed the archive");
            Check(read.statistics.unreferencedBytes == 0 && read.statistics.prefixBytes == 0 && read.statistics.localTimesAssumedUtc == 0, "own output statistics");
            if (level == 0) storedSize = written.bytes.size();
            Check(level == 0 || written.bytes.size() < storedSize, "deflate did not help");
        }
    const auto none = zip::ZipWrite({});
    Check(bool(none) && none.bytes.size() == 22 && Accept(none.bytes, "empty archive").archive.entries.empty(), "empty archive");

    models::Archive unknown;
    unknown.entries = {Entry("f"), Entry("d", Kind::directory)};
    for (auto& entry : unknown.entries) { entry.mode = 0; entry.hasModified = false; }
    auto read = Accept(zip::ZipWrite(unknown).bytes, "defaults");
    Check(read.archive.entries[0].mode == 0644 && read.archive.entries[1].mode == 0755 && read.archive.entries[0].modifiedUnixSeconds == 315532800, "defaults");
    unknown.entries = {Entry("f", Kind::file, "", std::numeric_limits<std::int64_t>::max()), Entry("g", Kind::file, "", std::numeric_limits<std::int64_t>::min())};
    Check(zip::ZipWrite(unknown).timesDropped == 2, "unrepresentable times");

    // More than 65535 entries need ZIP64 on their own.
    models::Archive many;
    for (int i = 0; i < 70000; ++i) many.entries.push_back(Entry(std::to_string(i)));
    const auto written = zip::ZipWrite(many);
    read = Accept(written.bytes, "70000 entries");
    Check(Same(read.archive, many) && View(written.bytes).find("PK\6\6") != std::string_view::npos, "70000 entries round trip");
    many.entries.resize(65534);
    Check(View(zip::ZipWrite(many).bytes).find("PK\6\6") == std::string_view::npos, "ZIP64 used without need");
}
void Variants() {
    auto entry = Only([](Raw&) {}, "plain");
    Check(entry.path == "a" && View(entry.data) == "data" && entry.mode == 0644 && entry.modifiedUnixSeconds == 1693526400, "plain content");
    // Names.
    Check(Only([](Raw& r) { r.name = "\x81\x9a\xe1\xff"; }, "CP437").path == "\xc3\xbc\xc3\x9c\xc3\x9f\xc2\xa0", "CP437 name");
    Check(Only([](Raw& r) { r.name = "\xb0\xf9"; }, "CP437 box").path == "\xe2\x96\x91\xe2\x88\x99", "CP437 three-byte name");
    Check(Only([](Raw& r) { r.name = "\xc3\xbc"; r.flags = 0x800; }, "UTF-8 flag").path == "\xc3\xbc", "UTF-8 name");
    zip::ReadOptions utf8;
    utf8.unflaggedNamesAreUtf8 = true;
    Check(Only([](Raw& r) { r.name = "\xc3\xbc"; }, "unflagged UTF-8", utf8).path == "\xc3\xbc", "unflagged UTF-8 name");
    const auto unicode = [](std::string_view raw) { return Extra(0x7075, "\1" + Le(Crc32(raw), 4) + "\xe2\x82\xac"); };
    Check(Only([&](Raw& r) { r.name = "\x80"; r.extra = unicode("\x80"); }, "Unicode path").path == "\xe2\x82\xac", "Unicode path field");
    Check(Only([&](Raw& r) { r.name = "\x80"; r.extra = unicode("stale"); }, "stale Unicode path").path == "\xc3\x87", "stale Unicode path field");
    // Times: extended timestamp, old Info-ZIP field, NTFS, DOS, invalid DOS.
    Check(Only([](Raw& r) { r.extra = Extra(0x5455, "\1" + Le(5, 4)); }, "UT").modifiedUnixSeconds == 5, "extended timestamp");
    Check(Only([](Raw& r) { r.extra = Extra(0x5455, "\1" + Le(0xffffffff, 4)); }, "UT").modifiedUnixSeconds == -1, "negative extended timestamp");
    Check(Only([](Raw& r) { r.extra = Extra(0x5855, Le(1, 4) + Le(7, 4)); }, "UX").modifiedUnixSeconds == 7, "old Unix time");
    const auto ticks = Le((11644473600ull + 1234567890ull) * 10000000ull + 5, 8);
    Check(Only([&](Raw& r) { r.extra = Extra(0x000a, Le(0, 4) + Le(1, 2) + Le(24, 2) + ticks + ticks + ticks); }, "NTFS").modifiedUnixSeconds == 1234567890, "NTFS time");
    {
        const auto fields = Accept(Build({With([&](Raw& r) { r.extra = Extra(0x000a, Le(0, 4) + Le(1, 2) + Le(24, 2) + ticks + ticks + ticks) + Extra(0xcafe, ""); }),
            With([](Raw& r) { r.name = "b"; r.extra = Extra(0x5455, "\1" + Le(5, 4)); })}), "dropped extra fields");
        Check(fields.statistics.subsecondTimesRounded == 1 && fields.statistics.extraFieldsDropped == 1, "dropped extra field counts");
    }
    // An empty entry marked deflate without a stream (some writers); anything declared beyond that is still corrupt.
    Check(Only([](Raw& r) { r.method = 8; r.data.clear(); }, "empty deflate").data.empty(), "empty deflate content");
    Check(Only([](Raw& r) { r.name = "d/"; r.method = 8; r.data.clear(); }, "empty deflate directory").kind == Kind::directory, "empty deflate directory");
    RejectRaw([](Raw& r) { r.method = 8; r.data.clear(); r.crc = 1; }, Error::crc_mismatch, "empty deflate with a checksum");
    auto read = Accept(Build({With([](Raw& r) { r.date = 0; }), With([](Raw& r) { r.name = "b"; r.date = (43 << 9) | (2 << 5) | 30; })}), "bad dates");
    Check(!read.archive.entries[0].hasModified && !read.archive.entries[1].hasModified && read.statistics.invalidTimesDropped == 1, "invalid DOS dates");
    // Kinds: DOS directory bit, trailing slash, Unix types.
    Check(Only([](Raw& r) { r.host = 0; r.attributes = 0x10; r.data.clear(); }, "DOS directory").kind == Kind::directory, "DOS directory bit");
    entry = Only([](Raw& r) { r.host = 0; r.name = "d/"; r.data.clear(); r.attributes = 0; }, "slash directory");
    Check(entry.kind == Kind::directory && entry.path == "d" && entry.mode == 0, "slash directory");
    entry = Only([](Raw& r) { r.attributes = 0120777u << 16; r.data = "to/there"; }, "symlink");
    Check(entry.kind == Kind::symlink && entry.linkTarget == "to/there" && entry.data.empty() && entry.mode == 0777, "symlink content");
    read = Accept(Build({With([](Raw& r) { r.attributes = 0010644u << 16; r.data.clear(); }),
        With([](Raw& r) { r.name = "b"; r.comment = "note"; r.extra = Extra(0x7875, "x"); })}), "FIFO");
    Check(read.archive.entries.size() == 1 && read.statistics.specialEntriesSkipped == 1 && read.statistics.entryCommentsDropped == 1
        && read.statistics.ownershipDropped == 1, "skipped and dropped counts");
    entry = Only([](Raw& r) { r.name = "-"; r.attributes = 0010600u << 16; }, "piped standard input");
    Check(entry.kind == Kind::file && View(entry.data) == "data" && entry.mode == 0600, "piped standard input content");
    // Data descriptors: with and without signature, 32 and 64 bit, empty entries, flagged but known sizes.
    for (const std::string data : {"data", ""})
        for (const bool signature : {true, false})
            for (const unsigned width : {4u, 8u}) {
                Raw streamed;
                streamed.flags = 8;
                streamed.data = data;
                streamed.localSizesZero = true;
                streamed.descriptor = (signature ? "PK\7\x08" : "") + Le(Crc32(data), 4) + Le(data.size(), width) + Le(data.size(), width);
                Raw next;
                next.name = "b";
                read = Accept(Build({streamed, next}), "data descriptor");
                Check(read.statistics.unreferencedBytes == 0 && read.archive.entries.size() == 2, "descriptor bytes unaccounted");
            }
    Accept(Build({With([](Raw& r) { r.flags = 8; })}), "descriptor flag with known sizes");
    // Archive level: comment, stub prefix with unadjusted and adjusted offsets, gap, digital signature, padded extra field.
    Tail tail;
    tail.comment = "PK\5\6 not an end record";
    tail.prefix = "#!/bin/sh stub\n";
    tail.gap = "deleted";
    read = Accept(Build({Raw{}}, tail), "stub, gap and comment");
    Check(read.statistics.prefixBytes == 15 && read.statistics.unreferencedBytes == 7 && read.statistics.archiveCommentBytes == tail.comment.size(), "archive statistics");
    tail = {};
    tail.prefix = "stub";
    tail.directoryOffset = 4 + 30 + 1 + 4;
    read = Accept(Build({With([](Raw& r) { r.offset = 4; })}, tail), "adjusted stub");
    Check(read.statistics.prefixBytes == 4, "adjusted stub statistics");
    tail = {};
    tail.afterDirectory = "PK\5\5" + Le(3, 2) + "sig";
    tail.directorySize = 46 + 1 + 9;
    Accept(Build({Raw{}}, tail), "digital signature");
    tail = {};
    tail.trailing = std::string("\r\n\0", 3);
    Check(Accept(Build({Raw{}}, tail), "trailing bytes").statistics.trailingBytes == 3, "trailing bytes not counted");
    tail.trailing = std::string(65535, 'j');
    Accept(Build({Raw{}}, tail), "64 KiB of trailing bytes");
    entry = Only([](Raw& r) { r.comment = "PK\6\7" + std::string(16, '\1'); }, "locator signature in a comment");
    Only([](Raw& r) { r.extra = std::string(3, '\0'); }, "zipalign padding");
}
void Rejections() {
    Reject(ToBytes("not a zip"), Error::not_zip, "text");
    Reject(ToBytes(std::string(100000, 'x')), Error::not_zip, "large text");
    RejectRaw([](Raw& r) { r.flags = 1; }, Error::encrypted, "traditional encryption");
    RejectRaw([](Raw& r) { r.flags = 0x41; }, Error::encrypted, "strong encryption");
    RejectRaw([](Raw& r) { r.flags = 1; r.method = 99; r.extra = Extra(0x9901, Le(2, 2) + "AE" + Le(3, 1) + Le(8, 2)); }, Error::encrypted, "AES");
    RejectRaw([](Raw& r) { r.localFlags = 1; }, Error::encrypted, "local encryption flag");
    RejectRaw([](Raw& r) { r.flags = 0x20; }, Error::unsupported_feature, "patch data");
    {
        // Encrypted central directory (PKWARE): a version 2 ZIP64 record names the algorithm and masks the count.
        const std::string body = "PK\3\4masked local header and directory";
        const auto end = [&](unsigned algorithm) {
            const auto record = "PK\6\6" + Le(44 + 28, 8) + Le(62, 2) + Le(62, 2) + Le(0, 4) + Le(0, 4) + Le(0, 8) + Le(2, 8) + Le(20, 8) + Le(body.size() - 20, 8)
                + Le(8, 2) + Le(20, 8) + Le(20, 8) + Le(algorithm, 2) + Le(256, 2) + Le(1, 2) + Le(0, 4);
            return ToBytes(body + record + "PK\6\7" + Le(0, 4) + Le(body.size(), 8) + Le(1, 4) + "PK\5\6" + Le(0, 4) + Le(0, 2) + Le(0xffff, 2)
                + Le(20, 4) + Le(body.size() - 20, 4) + Le(0, 2));
        };
        Reject(end(0x6610), Error::encrypted, "encrypted central directory");
        Reject(end(0), Error::multi_volume, "version 2 record without encryption");
    }
    for (const unsigned method : {1u, 6u, 9u, 12u, 14u, 93u, 95u, 98u}) {
        RejectRaw([&](Raw& r) { r.method = method; }, Error::unsupported_method, "method");
        Check(zip::ZipRead(Build({With([&](Raw& r) { r.method = method; })})).method == method, "method number");
    }
    for (const char* name : {"/a", "../a", "a/../b", "a\\b", "C:\\x", "C:x", "a//b", "a\nb", "d//", "/"})
        RejectRaw([&](Raw& r) { r.name = name; r.data.clear(); }, Error::unsafe_path, name);
    RejectRaw([](Raw& r) { r.name = std::string("a\0b", 3); }, Error::unsafe_path, "NUL in a name");
    RejectRaw([](Raw& r) { r.name = "\x81\\x"; }, Error::unsafe_path, "backslash in a CP437 name");
    RejectRaw([](Raw& r) { r.name = "./a"; }, Error::dot_segment_path, "dot segment");
    RejectRaw([](Raw& r) { r.name = "\xff"; r.flags = 0x800; }, Error::invalid_path_encoding, "bad UTF-8");
    RejectRaw([](Raw& r) { r.name = std::string(4097, 'a'); }, Error::path_limit, "long path");
    RejectRaw([](Raw& r) { r.name = "d/"; }, Error::malformed_entry, "directory with data");
    RejectRaw([](Raw& r) { r.attributes = 0120777u << 16; r.data.clear(); }, Error::invalid_link_target, "empty symlink");
    Reject(Build({Raw{}, Raw{}}), Error::duplicate_path, "duplicate names");
    Reject(Build({Raw{}, With([](Raw& r) { r.name = "a/b"; })}), Error::path_conflict, "file beneath a file");
    RejectRaw([](Raw& r) { r.crc = 5; }, Error::crc_mismatch, "CRC");
    RejectRaw([](Raw& r) { r.size = 5; }, Error::size_mismatch, "stored size");
    RejectRaw([](Raw& r) { r.localName = "b"; }, Error::header_mismatch, "local name");
    RejectRaw([](Raw& r) { r.localMethod = 8; }, Error::header_mismatch, "local method");
    RejectRaw([](Raw& r) { r.localSizesZero = true; }, Error::header_mismatch, "local sizes");
    RejectRaw([](Raw& r) { r.localSizesZero = true; r.flags = 8; }, Error::header_mismatch, "missing descriptor");
    RejectRaw([](Raw& r) { r.method = 8; }, Error::invalid_deflate_data, "stored data marked deflate");
    RejectRaw([](Raw& r) { r.method = 8; r.size = 5000; }, Error::implausible_ratio, "implausible ratio");
    RejectRaw([](Raw& r) { r.extra = "\1\2\xff\xff"; }, Error::malformed_entry, "extra field overrun");
    RejectRaw([](Raw& r) { r.size = 0xffffffffu; r.extra = Extra(1, "1234"); }, Error::malformed_entry, "short ZIP64 field");
    RejectRaw([](Raw& r) { r.offset = 1; }, Error::malformed_entry, "offset without a header");
    // Overlaps: one local header listed twice, an entry inside another's data, data running into the directory.
    Reject(Build({Raw{}, With([](Raw& r) { r.offset = 0; })}), Error::overlapping_entries, "shared local header");
    {
        const auto inner = Build({With([](Raw& r) { r.name = "in"; r.data = "zz"; })});
        Raw outer, nested;
        outer.data = "xx" + std::string(View(inner).substr(0, 34));
        nested.name = "in";
        nested.data = "zz";
        nested.offset = 30 + 1 + 2;
        Reject(Build({outer, nested}), Error::overlapping_entries, "nested entry");
    }
    RejectRaw([](Raw& r) { r.compressed = r.size = 5; }, Error::overlapping_entries, "data running into the directory");
    Tail tail;
    tail.count = 2;
    Reject(Build({Raw{}}, tail), Error::malformed_directory, "too many entries declared");
    tail.count = 0;
    Reject(Build({Raw{}}, tail), Error::malformed_directory, "too few entries declared");
    tail = {};
    tail.directorySize = 46;
    Reject(Build({Raw{}}, tail), Error::malformed_directory, "short directory");
    tail.directorySize = 10000;
    Reject(Build({Raw{}}, tail), Error::malformed_directory, "directory size beyond the file");
    tail = {};
    tail.directoryOffset = 500;
    Reject(Build({Raw{}}, tail), Error::malformed_directory, "directory offset beyond its place");
    tail = {};
    tail.disk = 1;
    Reject(Build({Raw{}}, tail), Error::multi_volume, "split archive");
    tail = {};
    tail.trailing = std::string(65536, 'j');
    Reject(Build({Raw{}}, tail), Error::truncated, "more than 64 KiB of trailing data");
    tail = {};
    tail.comment = "cut";
    auto cut = Build({Raw{}}, tail);
    cut.pop_back();
    Reject(cut, Error::truncated, "cut comment");
    tail.comment = "PK\5\6" + std::string(18, '\0') + "an embedded older end record";
    cut = Build({Raw{}}, tail);
    cut.pop_back();
    Reject(cut, Error::truncated, "cut comment that embeds an end record");

    models::Archive archive;
    const auto refuse = [&](models::ArchiveEntry entry, Error error, const std::string& what) {
        archive.entries = {Entry("ok"), std::move(entry)};
        const auto written = zip::ZipWrite(archive);
        Check(written.error == error && written.bytes.empty(), "writer: " + what);
    };
    refuse(Entry("../x"), Error::unsafe_path, "unsafe path");
    refuse(Entry("ok"), Error::duplicate_path, "duplicate path");
    refuse(Entry("ok/x"), Error::path_conflict, "path conflict");
    refuse(Entry("l", Kind::symlink), Error::invalid_link_target, "empty link");
    refuse(Entry("d", Kind::directory, "data"), Error::invalid_entry, "directory data");
    zip::WriteOptions options;
    options.level = 10;
    Check(zip::ZipWrite({}, options).error == Error::invalid_option, "level 10 accepted");
}
void Bounds() {
    models::Archive archive;
    archive.entries = {Entry("zeros", Kind::file, std::string(8u << 20, '\0')), Entry("b", Kind::file, "12345")};
    const auto bytes = zip::ZipWrite(archive).bytes;
    Check(bytes.size() < 12000, "bomb is not a bomb");
    zip::Limits limits;
    const std::uint64_t exact = (8u << 20) + 5 + 6 + 2 * sizeof(models::ArchiveEntry);
    limits.maximumModelBytes = exact;
    Check(bool(zip::ZipRead(bytes, {}, limits)), "model at its limit");
    limits.maximumModelBytes = exact - 1;
    Reject(bytes, Error::model_limit, "model limit", limits);
    limits = {};
    limits.maximumEntries = 2;
    Check(bool(zip::ZipRead(bytes, {}, limits)) && bool(zip::ZipWrite(archive, {}, limits)), "entries at their limit");
    limits.maximumEntries = 1;
    Reject(bytes, Error::entry_limit, "entry limit", limits);
    Check(zip::ZipWrite(archive, {}, limits).error == Error::entry_limit, "writer entry limit");
    limits = {};
    limits.maximumSourceBytes = bytes.size() - 1;
    Reject(bytes, Error::source_limit, "source limit", limits);
    archive.entries[0].data.resize(5000);
    for (const bool wide : {false, true}) {
        zip::WriteOptions options;
        options.forceZip64 = wide;
        limits = {};
        limits.maximumOutputBytes = zip::ZipWrite(archive, options).bytes.size();
        Check(bool(zip::ZipWrite(archive, options, limits)), "output at its limit");
        while (limits.maximumOutputBytes > 0) {
            --limits.maximumOutputBytes;
            const auto written = zip::ZipWrite(archive, options, limits);
            Check(written.error == Error::output_limit && written.bytes.empty(), "output limit");
        }
    }
}
const models::ArchiveEntry& Find(const models::Archive& archive, std::string_view path) {
    for (const auto& entry : archive.entries)
        if (entry.path == path) return entry;
    throw std::runtime_error("missing entry " + std::string(path));
}
void Fixtures() {
    // Written by Info-ZIP 3.0, 7-Zip and Python zipfile (tests/fixtures/make.sh); the same small tree.
    std::string text;
    for (int i = 0; i < 50; ++i) text += "hello zip fixture\n";
    for (const char* name : {"infozip.zip", "7zip.zip", "python-zip64.zip", "python-stream.zip", "python-stream-zip64.zip"}) {
        const bool infozip = std::string_view(name).starts_with("infozip");
        zip::ReadOptions options;
        options.unflaggedNamesAreUtf8 = infozip; // this Info-ZIP build stores UTF-8 names without the flag
        const auto read = Accept(Fixture(name), name, options);
        const auto& file = Find(read.archive, "tree/hello.txt");
        Check(View(file.data) == text && file.modifiedUnixSeconds == 1600000000, std::string(name) + " file");
        Check(View(Find(read.archive, "tree/\xc3\xa9.txt").data) == "e\n", std::string(name) + " UTF-8 name");
        Check(Find(read.archive, "tree").kind == Kind::directory, std::string(name) + " directory");
        if (infozip)
            Check(Find(read.archive, "tree/link").linkTarget == "hello.txt" && file.mode == 0640, "Unix metadata");
        Check(Same(Accept(zip::ZipWrite(read.archive).bytes, "rewritten").archive, read.archive), "fixture round trip");
    }
    Reject(Fixture("encrypted-traditional.zip"), Error::encrypted, "Info-ZIP encryption");
    Reject(Fixture("encrypted-aes.zip"), Error::encrypted, "7-Zip AES");
}
void Sweeps() {
    models::Archive archive;
    archive.entries = {Entry("dir", Kind::directory), Entry("dir/text", Kind::file, Noise(900, 6)), Entry("n", Kind::file, "stored"), Entry("l", Kind::symlink, "n")};
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    for (const bool wide : {false, true}) {
        zip::WriteOptions options;
        options.forceZip64 = wide;
        const auto good = zip::ZipWrite(archive, options).bytes;
        for (std::size_t cut = 0; cut < good.size(); ++cut) {
            const auto read = zip::ZipRead(std::span(good).first(cut));
            Check(!read && read.archive.entries.empty(), "truncation accepted at " + std::to_string(cut));
        }
        const auto directory = View(good).find("PK\1\2");
        unsigned valid = 0;
        zip::Limits limits;
        limits.maximumModelBytes = 4u << 20;
        for (int round = 0; round < 40000; ++round) {
            auto bytes = good;
            const bool tail = round % 3 != 0; // most mutations hit the directory and the end records
            for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i)
                bytes[tail ? directory + next() % (bytes.size() - directory) : next() % bytes.size()] = static_cast<std::byte>(next() % 4 ? next() : (next() % 2 ? 0xff : 0));
            const auto read = zip::ZipRead(bytes, {}, limits);
            ++checks;
            if (!read) {
                if (!read.archive.entries.empty()) throw std::runtime_error("failure with entries");
                continue;
            }
            ++valid;
            Check(bool(zip::ZipWrite(read.archive)), "accepted archive cannot be written");
        }
        Check(valid > 1000 && valid < 39000, "mutations are not informative: " + std::to_string(valid));
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_zip_register(formats);
    arken_fmt_tar_register(formats);
    Check(formats.format("zip") && formats.formatForFileName("A.ZIP") == formats.format("zip"), "format lookup");
    Buffer bytes;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "zip") continue;
        bytes = sample.bytes;
        Check(formats.format("zip")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("zip", "zip", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/zip" && !converted.lossy, "sample route");
        const auto tarred = formats.convert("zip", "tar", sample.bytes);
        Check(bool(tarred), "zip to tar");
        Check(formats.convert("tar", "zip", tarred.bytes).bytes == sample.bytes, "tar to zip");
    }
    Check(!bytes.empty(), "sample missing");
    registry::Options options;
    options.set("level", "0");
    const auto stored = formats.convert("zip", "zip", bytes, options);
    Check(bool(stored) && stored.bytes.size() > bytes.size(), "level option");
    for (const auto& [name, value] : {std::pair{"level", "11"}, std::pair{"name_encoding", "latin1"}, std::pair{"password", "x"}}) {
        options = {};
        options.set(name, value);
        Check(formats.convert("zip", "zip", bytes, options).failure->code == "invalid_options", std::string("bad option ") + name);
    }
    options = {};
    options.set("name_encoding", "utf8");
    Check(bool(formats.convert("zip", "zip", bytes, options)), "name_encoding option");
    const auto failed = formats.convert("zip", "zip", Build({With([](Raw& r) { r.method = 12; })}));
    Check(failed.failure->code == "unsupported_method" && failed.failure->message.find("BZIP2") != std::string::npos, "failure names the method");
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(formats.convert("zip", "zip", bytes, {}, limits).failure->code == "model_limit", "registry model limit");
    limits = {};
    limits.maximumItems = 2;
    Check(formats.convert("zip", "zip", bytes, {}, limits).failure->code == "entry_limit", "registry entry limit");
}

// Oracle modes for arken_fmt_tar_v1/tests/archive_oracle.py.
int List(const std::string& path) {
    const auto read = zip::ZipRead(Load(path));
    if (!read) {
        std::printf("%s: entry %llu method %u\n", std::string(zip::ErrorCode(read.error)).c_str(), static_cast<unsigned long long>(read.entry), read.method);
        return 1;
    }
    for (const auto& e : read.archive.entries)
        std::printf("%s\t%o\t%s\t%zu\t%08x\t%s\t%s\n", e.kind == Kind::file ? "file" : e.kind == Kind::directory ? "directory" : "symlink", e.mode,
            e.hasModified ? std::to_string(e.modifiedUnixSeconds).c_str() : "-", e.data.size(), e.kind == Kind::file ? Crc32(View(e.data)) : 0u,
            e.path.c_str(), e.linkTarget.c_str());
    return 0;
}
int Rewrite(const std::string& from, const std::string& to, bool wide) {
    zip::WriteOptions options;
    options.forceZip64 = wide;
    const auto written = zip::ZipWrite(zip::ZipRead(Load(from)).archive, options);
    if (!written) {
        std::printf("%s\n", std::string(zip::ErrorCode(written.error)).c_str());
        return 1;
    }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(zip::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--list")) return List(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--rewrite")) return Rewrite(argv[2], argv[3], false);
        if (argc == 4 && !std::strcmp(argv[1], "--rewrite-zip64")) return Rewrite(argv[2], argv[3], true);
        RoundTrips(); Variants(); Rejections(); Bounds(); Fixtures(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("zip format checks passed: %u\n", checks);
    return 0;
}
