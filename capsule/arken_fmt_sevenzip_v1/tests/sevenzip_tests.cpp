#include "arken_fmt_sevenzip_v1/sevenzip.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace sz = arken::fmt::sevenzip;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using models::ArchiveEntry;
using Kind = models::ArchiveEntryKind;
using sz::Error;
using ByteVector = std::vector<std::byte>;

unsigned checks = 0;
void Check(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
ByteVector Bytes(std::string_view text) {
    ByteVector out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
ByteVector Load(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path);
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return Bytes(content);
}
ByteVector Fixture(const std::string& name) { return Load(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/" + name + ".7z"); }
std::uint32_t Crc(const std::byte* data, std::size_t size) { // independent of the SDK's
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= std::to_integer<std::uint32_t>(data[i]);
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
void Put(ByteVector& out, std::size_t at, std::uint64_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i) out[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xff);
}
std::uint64_t Get(const ByteVector& in, std::size_t at, unsigned count) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < count; ++i) value |= std::to_integer<std::uint64_t>(in[at + i]) << (8 * i);
    return value;
}
void Reseal(ByteVector& archive) { // makes both header checksums right again, when the header is in range
    const auto offset = Get(archive, 12, 8), size = Get(archive, 20, 8);
    if (offset <= archive.size() - 32 && size <= archive.size() - 32 - offset) Put(archive, 28, Crc(archive.data() + 32 + offset, size), 4);
    Put(archive, 8, Crc(archive.data() + 12, 20), 4);
}
ByteVector Seal(const ByteVector& packed, const ByteVector& header) {
    ByteVector out(32);
    const unsigned char magic[8] = {'7', 'z', 0xbc, 0xaf, 0x27, 0x1c, 0, 4};
    for (std::size_t i = 0; i < 8; ++i) out[i] = std::byte{magic[i]};
    Put(out, 12, packed.size(), 8);
    Put(out, 20, header.size(), 8);
    out.insert(out.end(), packed.begin(), packed.end());
    out.insert(out.end(), header.begin(), header.end());
    Reseal(out);
    return out;
}
struct Header { // hand-written headers
    ByteVector bytes;
    Header& b(std::initializer_list<unsigned> values) {
        for (const auto v : values) bytes.push_back(static_cast<std::byte>(v));
        return *this;
    }
    Header& n(std::uint64_t value) { // short form below 0x80, nine-byte form otherwise
        if (value < 0x80) return b({static_cast<unsigned>(value)});
        b({0xff});
        return le(value, 8);
    }
    Header& le(std::uint64_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
        return *this;
    }
    Header& add(const Header& other) { bytes.insert(bytes.end(), other.bytes.begin(), other.bytes.end()); return *this; }
    Header& property(unsigned id, const Header& content) { return b({id}).n(content.bytes.size()).add(content); }
};
Header Names(std::initializer_list<std::u16string_view> names) {
    Header out;
    out.b({0});
    for (const auto name : names) {
        for (const auto c : name) out.le(c, 2);
        out.le(0, 2);
    }
    return out;
}
// Streams for one folder: packed sizes, folder record, coder sizes, CRC-32 of the folder's content.
Header Streams(std::initializer_list<std::uint64_t> packs, const Header& folder, std::initializer_list<std::uint64_t> sizes, std::uint32_t crc) {
    Header out;
    out.b({4, 6}).n(0).n(packs.size()).b({9});
    for (const auto size : packs) out.n(size);
    out.b({0, 7, 11, 1, 0}).add(folder).b({12});
    for (const auto size : sizes) out.n(size);
    return out.b({10, 1}).le(crc, 4).b({0, 0});
}
const Header copyFolder = Header().b({1, 1, 0});
ByteVector OneFile(const Header& folder, const ByteVector& packed, const ByteVector& content, std::initializer_list<std::uint64_t> sizes) {
    Header header;
    header.b({1}).add(Streams({packed.size()}, folder, sizes, Crc(content.data(), content.size())));
    header.b({5, 1}).property(17, Names({u"file"})).b({0, 0});
    return Seal(packed, header.bytes);
}

ArchiveEntry File(std::string path, ByteVector data, std::uint32_t mode = 0644, std::int64_t modified = 1700000000) {
    ArchiveEntry entry;
    entry.path = std::move(path); entry.data = std::move(data); entry.mode = mode;
    entry.hasModified = true; entry.modifiedUnixSeconds = modified;
    return entry;
}
ArchiveEntry Directory(std::string path) {
    auto entry = File(std::move(path), {}, 0755);
    entry.kind = Kind::directory;
    return entry;
}
ArchiveEntry Link(std::string path, std::string target) {
    auto entry = File(std::move(path), {}, 0777);
    entry.kind = Kind::symlink; entry.linkTarget = std::move(target);
    return entry;
}
bool Same(const ArchiveEntry& a, const ArchiveEntry& b) {
    return a.path == b.path && a.kind == b.kind && a.mode == b.mode && a.hasModified == b.hasModified
        && a.modifiedUnixSeconds == b.modifiedUnixSeconds && a.linkTarget == b.linkTarget && a.data == b.data;
}
bool Same(const models::Archive& a, const models::Archive& b) {
    return std::equal(a.entries.begin(), a.entries.end(), b.entries.begin(), b.entries.end(), [](const auto& x, const auto& y) { return Same(x, y); });
}
models::Archive Tree() { // the content tests/fixtures/make.sh archives, sorted by path
    std::string lines;
    for (int i = 0; i < 400; ++i) lines += "line " + std::to_string(i) + " of a compressible file\n";
    ByteVector code;
    for (int i = 0; i < 600; ++i) {
        const auto target = static_cast<std::uint32_t>(5000 - i * 9);
        for (const unsigned v : {0x55u, 0x89u, 0xe5u, 0xe8u, target, target >> 8, target >> 16, target >> 24, static_cast<unsigned>(i)})
            code.push_back(static_cast<std::byte>(v & 255u));
    }
    models::Archive tree;
    tree.entries = {Directory("empty-dir"), File("empty.txt", {}), File("hello.txt", Bytes("Hello, 7z.\n")), Link("link", "hello.txt"),
        Directory("sub"), File("sub/code.bin", code), Directory("sub/deep"),
        File("sub/deep/n\u00e4me \U0001F600.txt", Bytes("umlaut \u00e4\n")), File("sub/lines.txt", Bytes(lines), 0755)};
    return tree;
}
void Sort(models::Archive& archive) {
    std::sort(archive.entries.begin(), archive.entries.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
}

void Fixtures() {
    const auto tree = Tree();
    for (const auto* name : {"lzma2-solid", "lzma2-nonsolid", "lzma-plain-header", "ppmd-solid", "copy", "bcj2", "bcj", "delta-bcj",
             "arm", "armt", "arm64", "ppc", "sparc", "ia64"}) {
        auto read = sz::Read(Fixture(name));
        Check(bool(read), std::string(name) + ": " + sz::MakeFailure(read.error, read.entry, read.method).message);
        Sort(read.archive);
        Check(Same(read.archive, tree), std::string(name) + ": content differs");
        Check(read.statistics.files == 5 && read.statistics.directories == 3 && read.statistics.symlinks == 1, "statistics are wrong");
        Check(read.statistics.entriesWithoutChecksum == 0 && read.statistics.trailingBytesIgnored == 0, "unexpected counters");
    }
    Check(sz::Read(Fixture("lzma2-nonsolid")).statistics.folders == 5, "folder count is wrong");
    Check(sz::Read(Fixture("bcj2")).statistics.methods.find("BCJ2") != std::string::npos, "BCJ2 not reported");
    const auto refused = [](const char* name, Error error, std::string_view text) {
        const auto read = sz::Read(Fixture(name));
        Check(read.error == error && read.archive.entries.empty(), std::string(name) + ": wrong error");
        Check(sz::MakeFailure(read.error, read.entry, read.method).message.find(text) != std::string::npos, std::string(name) + ": message does not name the cause");
    };
    refused("deflate", Error::unsupported_method, "Deflate");
    refused("bzip2", Error::unsupported_method, "BZip2");
    refused("encrypted", Error::encrypted, "encrypted");
    refused("encrypted-header", Error::encrypted, "encrypted");
}

void RoundTrips() {
    const auto trip = [](const models::Archive& archive, int level) {
        const auto written = sz::Write(archive, level);
        Check(bool(written), "write failed: " + std::string(sz::ErrorCode(written.error)));
        Check(sz::Write(archive, level).bytes == written.bytes, "writing is not deterministic");
        const auto read = sz::Read(written.bytes);
        Check(bool(read), "own archive refused: " + std::string(sz::ErrorCode(read.error)));
        Check(Same(read.archive, archive), "round trip changed the archive");
        return written.bytes;
    };
    const auto tree = Tree();
    for (int level = 0; level <= 9; ++level) (void)trip(tree, level);
    Check(trip({}, 5).size() == 32, "an empty archive is the start header alone");
    models::Archive archive;
    archive.entries = {Directory("only")};
    (void)trip(archive, 5);
    archive.entries = {File("empty", {})};
    (void)trip(archive, 5);
    archive.entries = {File("one", Bytes("x"))};
    (void)trip(archive, 5);
    // Times: none, some, extremes; more than eight entries so that bit vectors span bytes.
    archive.entries.clear();
    for (int i = 0; i < 300; ++i) {
        auto entry = File("f" + std::to_string(i), i % 3 ? Bytes(std::string(static_cast<std::size_t>(i * 7), static_cast<char>('a' + i % 26))) : ByteVector{});
        if (i % 5 == 0) entry.kind = Kind::directory, entry.data.clear(), entry.mode = 0700;
        if (i % 2) entry.hasModified = false, entry.modifiedUnixSeconds = 0;
        archive.entries.push_back(std::move(entry));
    }
    archive.entries[0].modifiedUnixSeconds = -11644473600;
    archive.entries[2].modifiedUnixSeconds = -1;
    archive.entries[4].modifiedUnixSeconds = 1833029933770; // the last whole second of a FILETIME
    (void)trip(archive, 1);
    for (auto& entry : archive.entries) entry.hasModified = false, entry.modifiedUnixSeconds = 0;
    (void)trip(archive, 9);
    // 5 MiB, half noise: several LZMA2 chunks of both kinds, and content that spans reads.
    ByteVector big(5u * 1024 * 1024);
    std::uint32_t seed = 1;
    for (std::size_t i = 0; i < big.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        big[i] = static_cast<std::byte>((i >> 16) & 1 ? seed >> 24 : i >> 12);
    }
    archive.entries = {File("a", big), File("b", Bytes("tail")), File("c", big)};
    for (const int level : {0, 5}) {
        const auto bytes = trip(archive, level);
        Check(bytes.size() < 7u * 1024 * 1024, "the solid stream did not compress"); // the 32 MiB dictionary finds the repeat
        if (level == 5) Check(bytes.size() < 3u * 1024 * 1024, "the repeated file was not matched");
    }
    // Unknown modes get the documented defaults.
    archive.entries = {Directory("d"), File("f", Bytes("1")), Link("l", "f")};
    for (auto& entry : archive.entries) entry.mode = 0;
    const auto read = sz::Read(sz::Write(archive).bytes);
    Check(read && read.archive.entries[0].mode == 0755 && read.archive.entries[1].mode == 0644 && read.archive.entries[2].mode == 0777, "default modes are wrong");
}

void WriterRejections() {
    const auto refused = [](std::vector<ArchiveEntry> entries, Error error, std::uint64_t entry) {
        models::Archive archive;
        archive.entries = std::move(entries);
        const auto written = sz::Write(archive);
        Check(written.error == error && written.entry == entry && written.bytes.empty(), "writer accepted or misnamed: " + std::string(sz::ErrorCode(error)));
    };
    refused({File("../up", {})}, Error::unsafe_path, 1);
    refused({File("ok", {}), File("/root", {})}, Error::unsafe_path, 2);
    refused({File("a/./b", {})}, Error::dot_segment_path, 1);
    refused({File("bad\xff", {})}, Error::invalid_path_encoding, 1);
    refused({File(std::string(5000, 'a'), {})}, Error::path_limit, 1);
    refused({File("a", {}), File("a", {})}, Error::duplicate_path, 0);
    refused({File("a", {}), File("a/b", {})}, Error::path_conflict, 0);
    refused({Link("a", "")}, Error::invalid_link_target, 1);
    refused({File("a", {}, 0644, -11644473601)}, Error::time_range, 1);
    refused({File("a", {}, 0644, 1833029933771)}, Error::time_range, 1);
    auto directory = Directory("d");
    directory.data = Bytes("x");
    refused({directory}, Error::invalid_entry, 1);
    Check(sz::Write({}, 10).error == Error::invalid_level && sz::Write({}, -1).error == Error::invalid_level, "bad level accepted");
}

void HandBuilt() {
    const auto content = Bytes("0123456789abcdef");
    const auto good = OneFile(copyFolder, content, content, {16});
    auto read = sz::Read(good);
    Check(read && read.archive.entries.size() == 1 && read.archive.entries[0].data == content && read.archive.entries[0].mode == 0
        && !read.archive.entries[0].hasModified, "hand-written archive refused");
    const auto expect = [](const ByteVector& bytes, Error error, const char* what) {
        const auto result = sz::Read(bytes);
        Check(result.error == error && result.archive.entries.empty(), std::string(what) + ": got " + std::string(sz::ErrorCode(result.error)));
    };
    // Start header.
    expect({}, Error::not_sevenzip, "empty input");
    expect(Bytes("PK\x03\x04 not a 7z archive at all, really"), Error::not_sevenzip, "ZIP");
    auto bad = good; bad[6] = std::byte{1};
    expect(bad, Error::unsupported_version, "major version 1");
    bad = good; bad[8] ^= std::byte{1};
    expect(bad, Error::invalid_checksum, "start header checksum");
    bad = good; bad[32] ^= std::byte{1};
    expect(bad, Error::invalid_checksum, "content checksum");
    bad = good; bad.back() ^= std::byte{1};
    expect(bad, Error::invalid_checksum, "header checksum");
    bad = good; Put(bad, 12, ~std::uint64_t(0) - 8, 8); Reseal(bad);
    expect(bad, Error::truncated, "wrapping header offset");
    bad = good; Put(bad, 20, std::uint64_t(1) << 62, 8); Reseal(bad);
    expect(bad, Error::truncated, "absurd header size");
    bad = good; bad.resize(bad.size() + 5, std::byte{7});
    Check(sz::Read(bad).statistics.trailingBytesIgnored == 5, "trailing bytes not counted");

    // One Copy file with chosen files-info properties.
    const auto files = [&](const Header& properties, unsigned count = 1) {
        Header header;
        header.b({1}).add(Streams({16}, copyFolder, {16}, Crc(content.data(), 16))).b({5}).n(count).add(properties).b({0, 0});
        return Seal(content, header.bytes);
    };
    const auto named = [&](std::u16string_view name) { return files(Header().property(17, Names({name}))); };
    expect(named(u"../x"), Error::unsafe_path, "parent path");
    expect(named(u"/x"), Error::unsafe_path, "absolute path");
    expect(named(u"a\\b"), Error::unsafe_path, "backslash");
    expect(named(u"C:x"), Error::unsafe_path, "drive prefix");
    expect(named(u"a\nb"), Error::unsafe_path, "control character");
    expect(named(u"./x"), Error::dot_segment_path, "dot segment");
    const char16_t lone[] = {u'a', 0xd800, u'b', 0};
    expect(named(lone), Error::invalid_path_encoding, "lone high surrogate");
    const char16_t low[] = {u'a', 0xdc00, 0};
    expect(named(low), Error::invalid_path_encoding, "lone low surrogate");
    const char16_t last[] = {u'a', 0xd83d, 0};
    expect(named(last), Error::invalid_path_encoding, "high surrogate at the end");
    expect(named(std::u16string(4097, u'a')), Error::path_limit, "long path");
    Check(bool(sz::Read(named(std::u16string(4096, u'a')))), "4096-byte path refused");
    read = sz::Read(files({}));
    Check(read && read.archive.entries[0].path == "data" && read.statistics.unnamedEntries == 1, "unnamed single entry");
    read = sz::Read(files(Header().property(14, Header().b({0x40})), 2)); // the names property is absent altogether
    Check(read && read.archive.entries[0].path == "data-1" && read.archive.entries[1].path == "data-2" && read.statistics.unnamedEntries == 2, "unnamed entries");
    expect(files(Header().property(14, Header().b({0x40})).property(17, Names({u"a", u""})), 2), Error::missing_name, "one empty name");
    expect(files(Header().property(17, Names({u"a"})).property(17, Names({u"a"}))), Error::invalid_header, "repeated names");
    expect(files(Header().property(17, Header().b({1, 0}))), Error::unsupported_header, "external names");
    expect(files(Header().property(17, Header().b({0, 'a', 0}))), Error::invalid_header, "unterminated name");
    // Two more entries without data: b (stream bit set, not a file: a directory) and the anti mark.
    const auto pair = [&](std::u16string_view second, const Header& extra) {
        return files(Header().property(14, Header().b({0x40})).add(extra).property(17, Names({u"a", second})), 2);
    };
    read = sz::Read(pair(u"b", {}));
    Check(read && read.archive.entries[1].kind == Kind::directory, "empty stream is a directory");
    read = sz::Read(pair(u"b/", {}));
    Check(read && read.archive.entries[1].path == "b", "directory marker not stripped");
    read = sz::Read(pair(u"b", Header().property(15, Header().b({0x80}))));
    Check(read && read.archive.entries[1].kind == Kind::file && read.archive.entries[1].data.empty(), "empty file");
    expect(pair(u"b", Header().property(16, Header().b({0x80}))), Error::anti_item, "anti-item");
    Check(bool(sz::Read(pair(u"b", Header().property(16, Header().b({0}))))), "clear anti vector refused");
    expect(pair(u"a", {}), Error::duplicate_path, "duplicate path");
    expect(pair(u"a/b", {}), Error::path_conflict, "entry beneath a file");
    // Attributes.
    const auto attributes = [&](std::uint64_t value) {
        return sz::Read(files(Header().property(17, Names({u"a"})).property(21, Header().b({1, 0}).le(value, 4))));
    };
    read = attributes(0x81ed8020);
    Check(read && read.archive.entries[0].mode == 0755, "Unix mode");
    read = attributes(0x21);
    Check(read && read.archive.entries[0].mode == 0 && read.statistics.windowsAttributesDropped == 1, "Windows read-only");
    read = attributes(0x420);
    Check(read && read.statistics.reparsePointsAsFiles == 1 && read.archive.entries[0].data == content, "reparse point");
    for (const std::uint64_t type : {0010000u, 0020000u, 0060000u, 0140000u}) {
        read = attributes(((type | 0644) << 16) | 0x8000);
        Check(read && read.archive.entries.empty() && read.statistics.specialEntriesSkipped == 1, "special file not skipped");
    }
    read = attributes((0120777ull << 16) | 0x8020);
    Check(read && read.archive.entries[0].kind == Kind::symlink && read.archive.entries[0].linkTarget == "0123456789abcdef", "symlink");
    // Times, comment, start position.
    read = sz::Read(files(Header().property(17, Names({u"a"})).property(20, Header().b({1, 0}).le(116444736000000001ull, 8))
        .property(18, Header().b({1, 0}).le(1, 8)).property(19, Header().b({1, 0}).le(1, 8)).property(22, Header().b({0})).property(25, Header().b({0, 0}))));
    Check(read && read.archive.entries[0].hasModified && read.archive.entries[0].modifiedUnixSeconds == 0 && read.statistics.subsecondTimesRounded == 1
        && read.statistics.creationTimesDropped == 1 && read.statistics.accessTimesDropped == 1 && read.statistics.propertiesDropped == 1, "times and dropped properties");

    // Folders. Stored data behind filters, which 7-Zip's own folder decoder does not order this way.
    expect(OneFile(Header().b({1, 4, 6, 0xf1, 7, 1}), content, content, {16}), Error::encrypted, "AES");
    auto unknown = sz::Read(OneFile(Header().b({1, 3, 9, 9, 9}), content, content, {16}));
    Check(unknown.error == Error::unsupported_method && sz::MakeFailure(unknown.error, 0, unknown.method).message.find("0x90909") != std::string::npos, "unknown method id not named");
    const auto swapped2 = Bytes("1032547698badcfe"), swapped4 = Bytes("32107654ba98fedc");
    read = sz::Read(OneFile(Header().b({1, 3, 2, 3, 2}), content, swapped2, {16}));
    Check(read && read.archive.entries[0].data == swapped2, "Swap2");
    read = sz::Read(OneFile(Header().b({1, 3, 2, 3, 4}), content, swapped4, {16}));
    Check(read && read.archive.entries[0].data == swapped4, "Swap4");
    // Delta (distance 1) over Swap2 over Copy, filter first: coder 0 consumes coder 1, coder 1 consumes coder 2.
    auto summed = swapped2;
    for (std::size_t i = 1; i < 16; ++i) summed[i] = static_cast<std::byte>(std::to_integer<unsigned>(summed[i]) + std::to_integer<unsigned>(summed[i - 1]));
    const auto chain = Header().b({3, 0x21, 3, 1, 0, 3, 2, 3, 2, 1, 0});
    read = sz::Read(OneFile(Header().add(chain).b({0, 1, 1, 2}), content, summed, {16, 16, 16}));
    Check(read && read.archive.entries[0].data == summed, "three-coder chain");
    expect(OneFile(Header().add(chain).b({1, 1, 2, 2}), content, summed, {16, 16, 16}), Error::unsupported_coder_graph, "cyclic coders");
    expect(OneFile(Header().add(chain).b({0, 1, 0, 2}), content, summed, {16, 16, 16}), Error::invalid_header, "input bound twice");
    expect(OneFile(copyFolder, content, content, {17}), Error::corrupt_data, "stored size mismatch");
    expect(OneFile(copyFolder, content, content, {std::uint64_t(1) << 60}), Error::model_limit, "absurd unpacked size");
    expect(OneFile(copyFolder, content, content, {~std::uint64_t(0)}), Error::model_limit, "maximal unpacked size");
    expect(OneFile(Header().b({1, 0x23, 3, 4, 1, 5, 6}).le(0xf0000000u, 4), content, content, {16}), Error::method_memory_limit, "PPMd memory");
    expect(OneFile(Header().b({33}), content, content, {16}), Error::unsupported_coder_graph, "33 coders");
    {
        Header header; // packed stream beyond the packed area
        header.b({1}).add(Streams({17}, copyFolder, {17}, 0)).b({5, 1}).property(17, Names({u"a"})).b({0, 0});
        expect(Seal(content, header.bytes), Error::invalid_header, "packed stream out of range");
        header = {}; // no checksum anywhere
        header.b({1, 4, 6, 0, 1, 9, 16, 0, 7, 11, 1, 0, 1, 1, 0, 12, 16, 0, 0, 5, 1}).property(17, Names({u"a"})).b({0, 0});
        read = sz::Read(Seal(content, header.bytes));
        Check(read && read.statistics.entriesWithoutChecksum == 1, "missing checksum not counted");
        header = {}; // a million entries declared by a tiny header
        header.b({1, 5}).n(1'000'000).b({0, 0});
        expect(Seal({}, header.bytes), Error::invalid_header, "entry count without streams");
        header = {};
        header.b({1, 5}).n(1'000'001).b({0, 0});
        expect(Seal({}, header.bytes), Error::entry_limit, "entry count");
        header = {}; // folder whose content no entry owns
        header.b({1, 4, 6, 0, 1, 9, 16, 0, 7, 11, 1, 0, 1, 1, 0, 12, 16, 0, 8, 13, 0, 0, 0, 0});
        expect(Seal(content, header.bytes), Error::unsupported_header, "unowned folder");
        header = {}; // streams without a files record: content nobody owns, then nothing at all
        header.b({1, 4, 6, 0, 1, 9, 16, 0, 7, 11, 1, 0, 1, 1, 0, 12, 16, 0, 0, 0});
        expect(Seal(content, header.bytes), Error::unsupported_header, "streams without files");
        header = {};
        header.b({1, 4, 6, 0, 1, 9, 0, 0, 7, 11, 1, 0, 1, 1, 0, 12, 0, 0, 0, 0});
        read = sz::Read(Seal({}, header.bytes));
        Check(read && read.archive.entries.empty(), "empty streams without files");
        header = {};
        header.b({1, 0});
        read = sz::Read(Seal({}, header.bytes));
        Check(read && read.archive.entries.empty(), "header without records");
        header = {};
        header.b({1, 3, 0, 0});
        expect(Seal(content, header.bytes), Error::unsupported_header, "additional streams");
    }
    {   // Encoded header stored with Copy, then an encoded header inside an encoded header.
        const ByteVector inner(good.begin() + 48, good.end());
        const auto wrap = [&](const ByteVector& plain, std::uint64_t at) {
            Header header;
            header.b({23, 6}).n(at).b({1, 9}).n(plain.size()).b({0, 7, 11, 1, 0, 1, 1, 0, 12}).n(plain.size()).b({10, 1}).le(Crc(plain.data(), plain.size()), 4).b({0, 0});
            return header.bytes;
        };
        auto packed = content;
        packed.insert(packed.end(), inner.begin(), inner.end());
        const auto once = wrap(inner, 16);
        read = sz::Read(Seal(packed, once));
        Check(read && read.archive.entries[0].data == content, "stored encoded header");
        const auto at = packed.size();
        packed.insert(packed.end(), once.begin(), once.end());
        expect(Seal(packed, wrap(once, at)), Error::unsupported_header, "nested encoded header");
    }
}

void LimitBoundaries() {
    const auto archive = Tree();
    const auto bytes = sz::Write(archive).bytes;
    sz::Limits limits;
    limits.maximumSourceBytes = bytes.size();
    limits.maximumEntries = archive.entries.size();
    Check(bool(sz::Read(bytes, limits)), "exact source and entry limits refused");
    limits.maximumSourceBytes = bytes.size() - 1;
    Check(sz::Read(bytes, limits).error == Error::source_limit, "source limit ignored");
    limits = {}; limits.maximumEntries = archive.entries.size() - 1;
    Check(sz::Read(bytes, limits).error == Error::entry_limit && sz::Write(archive, 5, limits).error == Error::entry_limit, "entry limit ignored");
    std::uint64_t need = archive.entries.size() * sizeof(ArchiveEntry);
    for (const auto& entry : archive.entries) need += entry.path.size() + entry.data.size() + entry.linkTarget.size();
    limits = {}; limits.maximumModelBytes = need;
    Check(bool(sz::Read(bytes, limits)), "exact model limit refused");
    limits.maximumModelBytes = need - 1;
    Check(sz::Read(bytes, limits).error == Error::model_limit, "model limit ignored");
    limits = {}; limits.maximumOutputBytes = bytes.size();
    Check(sz::Write(archive, 5, limits).bytes == bytes, "exact output limit refused");
    for (const std::uint64_t less : {std::uint64_t(1), std::uint64_t(bytes.size() / 2), std::uint64_t(bytes.size() - 1), std::uint64_t(bytes.size())}) {
        limits.maximumOutputBytes = bytes.size() - less;
        Check(sz::Write(archive, 5, limits).error == Error::output_limit, "output limit ignored");
    }
    const auto header = Get(bytes, 20, 8);
    limits = {}; limits.maximumHeaderBytes = header;
    Check(bool(sz::Read(bytes, limits)), "exact header limit refused");
    limits.maximumHeaderBytes = header - 1;
    Check(sz::Read(bytes, limits).error == Error::header_limit, "header limit ignored");
    const auto ppmd = Fixture("ppmd-solid"); // 7-Zip reduced the model to 512 KiB
    limits = {}; limits.maximumMethodMemoryBytes = 512 * 1024 + 4096;
    Check(bool(sz::Read(ppmd, limits)), "exact method memory refused");
    --limits.maximumMethodMemoryBytes;
    Check(sz::Read(ppmd, limits).error == Error::method_memory_limit, "method memory limit ignored");
}

const std::initializer_list<const char*> sweepFixtures = {"lzma2-solid", "lzma2-nonsolid", "lzma-plain-header", "ppmd-solid", "bcj2", "bcj", "delta-bcj", "arm64"};
// Small archives that ask for work or memory out of proportion to the sizes they declare.
void Amplification() {
    const auto packed = [](const ByteVector& content) { // the LZMA2 stream of a one-file archive
        const auto archive = sz::Write({{File("f", content)}}).bytes;
        return ByteVector(archive.begin() + 32, archive.begin() + 32 + static_cast<std::ptrdiff_t>(Get(archive, 12, 8)));
    };
    // One-byte LZMA folders: each sets up its probability tables, 6 MiB with lc = 8 and lp = 4.
    const auto folders = [](std::size_t count, unsigned props) {
        const ByteVector one = {std::byte{0}, std::byte{0x30}, std::byte{0x7f}, std::byte{0xfc}, std::byte{0}, std::byte{0}}; // "a"
        ByteVector data;
        Header sizes, coders, unpacked, names;
        names.b({0});
        for (std::size_t i = 0; i < count; ++i) {
            data.insert(data.end(), one.begin(), one.end());
            sizes.n(one.size());
            coders.b({1, 0x23, 3, 1, 1, 5, props}).le(4096, 4);
            unpacked.n(1);
            for (const char c : std::to_string(i)) names.le(static_cast<unsigned char>(c), 2);
            names.le(0, 2);
        }
        Header header;
        header.b({1, 4, 6}).n(0).n(count).b({9}).add(sizes).b({0, 7, 11}).n(count).b({0}).add(coders).b({12}).add(unpacked).b({0, 0});
        header.b({5}).n(count).property(17, names).b({0, 0});
        return Seal(data, header.bytes);
    };
    const auto few = sz::Read(folders(3, 8 + 9 * (4 + 5 * 4)));
    Check(bool(few) && few.archive.entries.size() == 3 && few.archive.entries[2].data == Bytes("a"), "large LZMA tables refused");
    Check(bool(sz::Read(folders(6'000, 0x5d))), "many small LZMA folders refused");
    const auto many = sz::Read(folders(6'000, 8 + 9 * (4 + 5 * 4)));
    Check(many.error == Error::method_memory_limit && many.method == 0x030101, "LZMA table work is not bounded");

    // LZMA2 inside LZMA2: the inner stream may not be larger than a source file.
    const ByteVector content(5000);
    ByteVector inner = {std::byte{1}, std::byte{4999 >> 8}, std::byte{4999 & 0xff}};
    inner.insert(inner.end(), content.begin(), content.end());
    inner.push_back(std::byte{0});
    const auto nested = OneFile(Header().b({2, 0x21, 0x21, 1, 24, 0x21, 0x21, 1, 24, 0, 1}), packed(inner), content, {content.size(), inner.size()});
    sz::Limits limits;
    limits.maximumSourceBytes = inner.size();
    const auto exact = sz::Read(nested, limits);
    Check(bool(exact) && exact.archive.entries.at(0).data == content, "nested LZMA2 refused");
    --limits.maximumSourceBytes;
    Check(nested.size() < limits.maximumSourceBytes && sz::Read(nested, limits).error == Error::model_limit, "nested compressed data is not bounded");

    // Folders of 32 empty stored coders: the records must be bounded while the header is walked.
    Header folder;
    folder.b({32});
    for (unsigned i = 0; i < 32; ++i) folder.b({1, 0});
    for (unsigned i = 0; i < 31; ++i) folder.b({i + 1, i});
    Header header;
    header.b({1, 4, 6}).n(0).n(3).b({9, 0, 0, 0, 0, 7, 11, 3, 0}).add(folder).add(folder).add(folder).b({12});
    for (unsigned i = 0; i < 96; ++i) header.b({0});
    header.b({0, 0, 0});
    limits = {}; limits.maximumEntries = 16;
    Check(bool(sz::Read(Seal({}, header.bytes), limits)), "coder records refused");
    limits.maximumEntries = 15;
    Check(sz::Read(Seal({}, header.bytes), limits).error == Error::entry_limit, "coder records are not bounded");

    // py7zr 1.1.4 writes seven bytes of PPMd properties (order, memory, two reserved), and 7-Zip reads them.
    const ByteVector ppmd = {std::byte{0}, std::byte{0x60}, std::byte{0x9f}, std::byte{0x60}, std::byte{0x9f}, std::byte{0}}; // "a", by pyppmd
    for (const unsigned extra : {0u, 2u}) {
        Header coder;
        coder.b({1, 0x23, 3, 4, 1, 5 + extra, 6}).le(1u << 20, 4).le(0, extra);
        const auto read = sz::Read(OneFile(coder, ppmd, Bytes("a"), {1}));
        Check(bool(read) && read.archive.entries.at(0).data == Bytes("a"), "PPMd properties refused");
    }

    // Archive properties are counted when there is no files record, too.
    const auto bare = sz::Read(Seal({}, Header().b({1, 2, 25, 1, 0, 0, 0}).bytes));
    Check(bool(bare) && bare.statistics.propertiesDropped == 1, "dropped property is not reported");
}
void Truncation() {
    for (const auto* name : sweepFixtures) {
        const auto bytes = Fixture(name);
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            const auto read = sz::Read(std::span(bytes).first(cut));
            Check(!read && read.archive.entries.empty() && read.error == (cut ? Error::truncated : Error::not_sevenzip), "truncated archive accepted or misnamed");
        }
        // The same cut with the start header made consistent again: the packed data itself is short.
        for (std::size_t cut = 1; cut < Get(bytes, 12, 8); cut += 13) {
            auto shorter = bytes;
            shorter.erase(shorter.begin() + 32 + static_cast<std::ptrdiff_t>(Get(bytes, 12, 8) - cut), shorter.begin() + 32 + static_cast<std::ptrdiff_t>(Get(bytes, 12, 8)));
            Put(shorter, 12, Get(bytes, 12, 8) - cut, 8);
            Reseal(shorter);
            Check(!sz::Read(shorter), "archive with short packed data accepted");
        }
    }
}
void Mutations() {
    std::vector<ByteVector> seeds;
    for (const auto* name : sweepFixtures) seeds.push_back(Fixture(name));
    seeds.push_back(sz::Write(Tree()).bytes);
    sz::Limits limits;
    limits.maximumModelBytes = 4u * 1024 * 1024;
    limits.maximumMethodMemoryBytes = 4u * 1024 * 1024;
    std::uint32_t state = 0x7a7a7a7a;
    const auto random = [&state](std::size_t bound) {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return static_cast<std::size_t>(state) % bound;
    };
    unsigned accepted = 0;
    for (unsigned round = 0; round < 40'000; ++round) {
        auto bytes = seeds[round % seeds.size()];
        const auto header = static_cast<std::size_t>(32 + Get(bytes, 12, 8));
        const auto edits = 1 + random(4);
        for (std::size_t i = 0; i < edits; ++i) { // three quarters in the header, the rest anywhere
            const auto at = random(4) ? header + random(bytes.size() - header) : random(bytes.size());
            const auto kind = random(3);
            if (kind == 0) bytes[at] = static_cast<std::byte>(random(256));
            else if (kind == 1) bytes[at] ^= static_cast<std::byte>(1u << random(8));
            else bytes[at] = random(2) ? std::byte{0xff} : std::byte{0};
        }
        if (random(4) == 0) { // remove or repeat a run inside the header, so that records shift
            const auto at = static_cast<std::ptrdiff_t>(header + random(bytes.size() - header));
            const auto run = static_cast<std::ptrdiff_t>(1 + random(8)), left = static_cast<std::ptrdiff_t>(bytes.size()) - at;
            const auto first = bytes.begin() + at, last = first + std::min(run, left);
            const ByteVector copy(first, last);
            if (random(2)) bytes.erase(first, last);
            else bytes.insert(last, copy.begin(), copy.end());
            if (bytes.size() == header) continue;
            Put(bytes, 20, bytes.size() - header, 8);
        }
        if (random(8)) Reseal(bytes);
        const auto read = sz::Read(bytes, limits);
        Check(read ? true : read.archive.entries.empty() && !sz::ErrorCode(read.error).empty(), "failure carries content");
        if (!read) { Check(read.error != Error::internal_error, "mutation raised an internal error"); continue; }
        ++accepted;
        const auto again = sz::Write(read.archive, 1);
        Check(bool(again) || again.error == Error::time_range, "accepted archive cannot be written");
    }
    std::printf("mutations accepted: %u of 40000\n", accepted);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_sevenzip_register(formats);
    const auto* info = formats.format("sevenzip");
    Check(info && formats.formatForFileName("Backup.7Z") == info && info->family == "archive", "format lookup failed");
    for (const auto& sample : formats.samples()) {
        Check(info->sniff(sample.bytes), "sniff refused its own sample");
        const auto converted = formats.convert("sevenzip", "sevenzip", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/x-7z-compressed", "sample did not round trip");
        Check(!converted.report.empty() && converted.report[0].first == "files" && converted.report[0].second == "2", "report is wrong");
        for (const auto* level : {"0", "9"}) {
            registry::Options options;
            options.set("level", level);
            Check(bool(formats.convert("sevenzip", "sevenzip", sample.bytes, options)), "level refused");
        }
        registry::Options options;
        options.set("level", "10");
        Check(formats.convert("sevenzip", "sevenzip", sample.bytes, options).failure->code == "invalid_options", "level 10 accepted");
        registry::Limits limits;
        limits.maximumItems = 3;
        Check(formats.convert("sevenzip", "sevenzip", sample.bytes, {}, limits).failure->code == "entry_limit", "registry item limit ignored");
        limits = {}; limits.maximumModelBytes = 10;
        Check(!formats.convert("sevenzip", "sevenzip", sample.bytes, {}, limits), "registry model limit ignored");
    }
    Check(formats.convert("sevenzip", "sevenzip", Fixture("encrypted")).failure->code == "encrypted", "registry failure code");
}

// Helpers for tests/sevenzip_oracle.py: --list prints one line per entry, --rewrite converts.
int List(const char* path) {
    const auto read = sz::Read(Load(path));
    if (!read) {
        const auto failure = sz::MakeFailure(read.error, read.entry, read.method);
        std::printf("FAIL\t%s\t%s\n", failure.code.c_str(), failure.message.c_str());
        return 0;
    }
    const auto& s = read.statistics;
    std::printf("OK\t%s\tfolders=%llu special=%llu nocrc=%llu trailing=%llu dropped=%llu unnamed=%llu\n", s.methods.c_str(), static_cast<unsigned long long>(s.folders),
        static_cast<unsigned long long>(s.specialEntriesSkipped), static_cast<unsigned long long>(s.entriesWithoutChecksum),
        static_cast<unsigned long long>(s.trailingBytesIgnored), static_cast<unsigned long long>(s.propertiesDropped), static_cast<unsigned long long>(s.unnamedEntries));
    for (const auto& entry : read.archive.entries) {
        const auto content = entry.kind == Kind::symlink ? std::as_bytes(std::span(entry.linkTarget)) : std::span<const std::byte>(entry.data);
        std::printf("%c\t%o\t%s\t%zu\t%08X\t%s\n", entry.kind == Kind::file ? 'F' : entry.kind == Kind::directory ? 'D' : 'L', static_cast<unsigned>(entry.mode),
            entry.hasModified ? std::to_string(entry.modifiedUnixSeconds).c_str() : "-", content.size(), static_cast<unsigned>(Crc(content.data(), content.size())), entry.path.c_str());
    }
    return 0;
}
int Rewrite(const char* from, const char* to, const char* level) {
    const auto read = sz::Read(Load(from));
    if (!read) return 2;
    const auto written = sz::Write(read.archive, std::atoi(level));
    if (!written) { std::fprintf(stderr, "%s\n", std::string(sz::ErrorCode(written.error)).c_str()); return 3; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(sz::revision).c_str()); return 0; }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--list")) return List(argv[2]);
        if (argc == 5 && !std::strcmp(argv[1], "--rewrite")) return Rewrite(argv[2], argv[3], argv[4]);
        Fixtures(); RoundTrips(); WriterRejections(); HandBuilt(); LimitBoundaries(); Amplification(); Truncation(); Mutations(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("7z format checks passed: %u\n", checks);
    return 0;
}
