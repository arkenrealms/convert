#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>

namespace {
namespace tar = arken::fmt::tar;
namespace rules = arken::fmt::archive_rules;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using tar::Error;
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
bool Same(const models::ArchiveEntry& a, const models::ArchiveEntry& b) {
    return a.path == b.path && a.kind == b.kind && a.mode == b.mode && a.hasModified == b.hasModified
        && a.modifiedUnixSeconds == b.modifiedUnixSeconds && a.linkTarget == b.linkTarget && a.data == b.data;
}
bool Same(const models::Archive& a, const models::Archive& b) {
    return std::equal(a.entries.begin(), a.entries.end(), b.entries.begin(), b.entries.end(),
        [](const auto& x, const auto& y) { return Same(x, y); });
}
models::ArchiveEntry Entry(std::string path, Kind kind = Kind::file, std::string_view data = {}, std::int64_t modified = 1700000000, std::uint32_t mode = 0) {
    models::ArchiveEntry entry;
    entry.path = std::move(path);
    entry.kind = kind;
    entry.mode = mode ? mode : kind == Kind::file ? 0644u : kind == Kind::directory ? 0755u : 0777u;
    entry.hasModified = true;
    entry.modifiedUnixSeconds = modified;
    if (kind == Kind::symlink) entry.linkTarget = std::string(data);
    else entry.data = ToBytes(data);
    return entry;
}

// A header builder that shares no code with the writer under test.
struct Raw {
    std::string bytes;
    Raw& header(std::string_view name, char type, std::string_view data = {}, std::string_view link = {},
                std::string_view magic = std::string_view("ustar\00000", 8), const std::function<void(std::string&)>& change = {}) {
        std::string h(512, '\0');
        h.replace(0, name.size(), name);
        char field[32];
        const auto put = [&](std::size_t at, const char* format, unsigned long long value) {
            const int n = std::snprintf(field, sizeof field, format, value);
            h.replace(at, static_cast<std::size_t>(n), field, static_cast<std::size_t>(n));
        };
        put(100, "%07llo", 0640);
        put(108, "%07llo", 0);
        put(116, "%07llo", 0);
        put(124, "%011llo", data.size());
        put(136, "%011llo", 1234567890);
        h[156] = type;
        h.replace(157, link.size(), link);
        h.replace(257, magic.size(), magic);
        if (change) change(h);
        seal(h);
        bytes += h;
        bytes += data;
        bytes.resize((bytes.size() + 511) / 512 * 512, '\0');
        return *this;
    }
    static void seal(std::string& h) {
        h.replace(148, 8, 8, ' ');
        unsigned sum = 0;
        for (const char c : h) sum += static_cast<unsigned char>(c);
        char field[16];
        std::snprintf(field, sizeof field, "%06o", sum);
        h.replace(148, 7, field, 7);
    }
    Raw& pax(std::initializer_list<std::pair<std::string, std::string>> records, char type = 'x') {
        std::string body;
        for (const auto& [key, value] : records) {
            std::size_t length = key.size() + value.size() + 3;
            std::size_t total = length + 1;
            while (length + std::to_string(total).size() != total) ++total;
            body += std::to_string(total) + " " + key + "=" + value + "\n";
        }
        return header("pax", type, body);
    }
    [[nodiscard]] Buffer end() const { return ToBytes(bytes + std::string(1024, '\0')); }
};
void Reject(const Buffer& bytes, Error error, const std::string& what, const tar::Limits& limits = {}) {
    const auto read = tar::TarRead(bytes, limits);
    Check(read.error == error && read.archive.entries.empty(), what + ": " + std::string(tar::ErrorCode(read.error)));
}
tar::ReadResult Accept(const Buffer& bytes, const std::string& what) {
    auto read = tar::TarRead(bytes);
    Check(bool(read), what + ": " + std::string(tar::ErrorCode(read.error)));
    return read;
}

void Paths() {
    using rules::PathError;
    const std::pair<std::string, PathError> cases[] = {
        {"a", PathError::none}, {"a/b.c/d", PathError::none}, {"...", PathError::none}, {"\xc3\xa9/\xf0\x9f\x98\x80", PathError::none},
        {"ab:c", PathError::none}, {"1:x", PathError::none}, {"", PathError::empty}, {"a//b", PathError::empty}, {"a/", PathError::empty},
        {"/a", PathError::absolute}, {".", PathError::dot_segment}, {"./a", PathError::dot_segment}, {"a/./b", PathError::dot_segment},
        {"a/..", PathError::parent_segment}, {"../a", PathError::parent_segment}, {"a\\b", PathError::backslash},
        {"a\nb", PathError::control_character}, {std::string("a\0b", 3), PathError::control_character}, {"a\x7f", PathError::control_character},
        {"a\xc2\x85", PathError::control_character}, {"\xc2\xa0", PathError::none}, {"C:/x", PathError::drive_prefix}, {"c:", PathError::drive_prefix},
        {"\xff", PathError::invalid_utf8}, {"\xc0\xaf", PathError::invalid_utf8}, {"\xed\xa0\x80", PathError::invalid_utf8},
        {"\xe2\x82", PathError::invalid_utf8}, {"\xf4\x90\x80\x80", PathError::invalid_utf8}, {"a\xc2", PathError::invalid_utf8},
        {std::string(4096, 'a'), PathError::none}, {std::string(4097, 'a'), PathError::too_long}};
    for (const auto& [path, error] : cases) Check(rules::CheckPath(path) == error, "path rule for '" + path + "'");
    std::string deep = "a";
    for (int i = 1; i < 256; ++i) deep += "/a";
    Check(rules::CheckPath(deep) == PathError::none && rules::CheckPath(deep + "/a") == PathError::too_long, "path depth");
    const auto tree = [](std::vector<models::ArchiveEntry> entries) { return rules::CheckTree(entries); };
    Check(tree({Entry("a/b"), Entry("a-b"), Entry("a", Kind::directory), Entry("a.c")}) == rules::TreeError::none, "valid tree");
    Check(tree({Entry("a/b"), Entry("a-b"), Entry("a")}) == rules::TreeError::conflict, "child of a file");
    Check(tree({Entry("a/b/c"), Entry("a!"), Entry("a", Kind::symlink, "x")}) == rules::TreeError::conflict, "descendant of a symlink");
    Check(tree({Entry("a"), Entry("b"), Entry("a")}) == rules::TreeError::duplicate, "duplicate path");
    Check(!rules::CheckLinkTarget("") && rules::CheckLinkTarget("/../x\\y") && !rules::CheckLinkTarget(std::string_view("a\0b", 3)), "link targets");
}
void RoundTrips() {
    models::Archive archive;
    const std::string segment(60, 's'), unicode = "caf\xc3\xa9/\xe6\x97\xa5\xe6\x9c\xac.txt";
    archive.entries = {Entry("dir", Kind::directory), Entry("empty"), Entry("dir/a", Kind::file, "x"), Entry("exact", Kind::file, std::string(512, 'e')),
        Entry("over", Kind::file, std::string(513, 'o'), 0, 04755), Entry(std::string(100, 'n')), Entry(std::string(101, 'n')),
        Entry(segment + "/" + segment, Kind::file, "ustar prefix"), Entry(std::string(155, 'p') + "/" + std::string(100, 'q')),
        Entry(std::string(156, 'p') + "/" + std::string(100, 'q')), Entry(std::string(155, 'r') + "/" + std::string(99, 'q'), Kind::directory),
        Entry(std::string(155, 't') + "/" + std::string(100, 'q'), Kind::directory), Entry(unicode, Kind::file, "unicode"),
        Entry("old", Kind::file, "before 1970", -1), Entry("far", Kind::file, "after 2242", 1ll << 40), Entry("edge", Kind::file, "", (1ll << 33) - 1),
        Entry("link", Kind::symlink, "../outside/never followed"), Entry("long-link", Kind::symlink, std::string(300, 'l')),
        Entry("unicode-link", Kind::symlink, unicode), Entry(std::string(4000, 'z'), Kind::file, "very long")};
    const auto written = tar::TarWrite(archive);
    Check(bool(written) && written.bytes.size() % 512 == 0, "write failed");
    Check(written.paxHeaders == 9, "pax headers written: " + std::to_string(written.paxHeaders));
    const auto read = Accept(written.bytes, "own output");
    Check(Same(read.archive, archive), "round trip changed the archive");
    Check(tar::TarWrite(read.archive).bytes == written.bytes, "writing is not deterministic");
    Check(read.statistics.ownershipDropped == 0 && read.statistics.paxRecordsDropped == 0, "writer stores no owner");

    models::Archive unknown;
    unknown.entries = {Entry("f"), Entry("d", Kind::directory)};
    for (auto& entry : unknown.entries) { entry.mode = 0; entry.hasModified = false; }
    const auto defaults = Accept(tar::TarWrite(unknown).bytes, "defaults");
    Check(defaults.archive.entries[0].mode == 0644 && defaults.archive.entries[1].mode == 0755 && defaults.archive.entries[0].modifiedUnixSeconds == 0,
        "unknown mode or time defaults");
    const auto none = tar::TarWrite({});
    Check(bool(none) && none.bytes.size() == 1024 && Accept(none.bytes, "empty archive").archive.entries.empty(), "empty archive");
}
void Variants() {
    // v7: no magic, directory by trailing slash, NUL type flag.
    auto read = Accept(Raw().header("old/", '\0', {}, {}, {}).header("old/f", '\0', "v7 data", {}, {}).header("old/l", '2', {}, "f", {}).end(), "v7");
    Check(read.archive.entries.size() == 3 && read.archive.entries[0].kind == Kind::directory && read.archive.entries[0].path == "old"
        && read.archive.entries[1].data == ToBytes("v7 data") && read.archive.entries[1].mode == 0640
        && read.archive.entries[1].modifiedUnixSeconds == 1234567890 && read.archive.entries[2].linkTarget == "f", "v7 content");
    // GNU long name and long link, base-256 size and negative base-256 time.
    const std::string longName = std::string(150, 'n') + "/" + std::string(150, 'm'), longLink(200, 'k');
    const std::string_view gnu("ustar  \0", 8);
    read = Accept(Raw().header("././@LongLink", 'L', longName + '\0', {}, gnu).header("short", '0', "long", {}, gnu)
        .header("././@LongLink", 'K', longLink + '\0', {}, gnu).header("sym", '2', {}, "short", gnu)
        .header("binary", '0', "12345", {}, gnu, [](std::string& h) {
            h.replace(124, 12, std::string("\x80\0\0\0\0\0\0\0\0\0\0\x05", 12));
            h.replace(136, 12, std::string(11, '\xff') + '\xfe');
        }).end(), "GNU");
    Check(read.archive.entries[0].path == longName && read.archive.entries[1].linkTarget == longLink
        && read.archive.entries[2].data == ToBytes("12345") && read.archive.entries[2].modifiedUnixSeconds == -2, "GNU content");
    // pax: overrides, deletion by empty value, dropped records, fractional and negative times, global headers.
    read = Accept(Raw().pax({{"comment", "0123456789abcdef"}}, 'g')
        .pax({{"path", "p\xc3\xa4th"}, {"mtime", "1700000000.25"}, {"size", "3"}, {"SCHILY.xattr.user.k", "v"}, {"uname", "me"}})
        .header("ignored", '0', "abc", {}, std::string_view("ustar\00000", 8), [](std::string& h) { h.replace(124, 11, 11, '0'); })
        .pax({{"mtime", "-1.5"}, {"path", ""}}).header("kept", '0').pax({{"linkpath", "t\xc3\xa4rget"}}).header("s", '2', {}, "x").end(), "pax");
    Check(read.archive.entries[0].path == "p\xc3\xa4th" && read.archive.entries[0].data == ToBytes("abc") && read.archive.entries[0].modifiedUnixSeconds == 1700000000
        && read.archive.entries[1].path == "kept" && read.archive.entries[1].modifiedUnixSeconds == -2 && read.archive.entries[2].linkTarget == "t\xc3\xa4rget", "pax content");
    Check(read.statistics.globalHeadersIgnored == 1 && read.statistics.paxRecordsDropped == 2 && read.statistics.subsecondTimesRounded == 2, "pax statistics");
    // ustar prefix and the star layout, where only 131 prefix bytes hold the path.
    read = Accept(Raw().header("name", '0', {}, {}, std::string_view("ustar\00000", 8), [](std::string& h) { h.replace(345, 155, 155, 'p'); })
        .header("name", '0', {}, {}, std::string_view("ustar\00000", 8), [](std::string& h) {
            h.replace(345, 3, "dir");
            h.replace(476, 12, "14247151711 ");
            h.replace(508, 4, std::string_view("tar\0", 4));
        }).end(), "prefix");
    Check(read.archive.entries[0].path == std::string(155, 'p') + "/name" && read.archive.entries[1].path == "dir/name", "prefix content");
    // GNU magic: atime and ctime in the prefix area, or the ustar prefix that Go before 1.8 wrote there.
    read = Accept(Raw().header("times", '0', {}, {}, gnu, [](std::string& h) {
            h.replace(345, 12, std::string_view("14247151711\0", 12));
            h.replace(357, 12, std::string_view("14247151711\0", 12));
        }).header("name", '0', {}, {}, gnu, [](std::string& h) { h.replace(345, 97, 97, 'a'); })
        .pax({{"size", "0000000000000000000000000000003"}}).header("zeros", '0', "abc").end(), "GNU prefix area");
    Check(read.archive.entries[0].path == "times" && read.archive.entries[1].path == std::string(97, 'a') + "/name"
        && read.archive.entries[2].data.size() == 3, "GNU prefix area content");
    // Hard links, special files, labels, contiguous files, owners.
    read = Accept(Raw().header("label", 'V').header("a", '7', "hello").header("b", '1', {}, "a").header("fifo", '6').header("null", '3')
        .header("sda", '4').header("fifo2", '1', {}, "fifo").header("s", '2', {}, "a").header("s2", '1', {}, "s")
        .header("owned", '0', {}, {}, std::string_view("ustar\00000", 8), [](std::string& h) { h.replace(265, 4, "root"); }).end(), "links");
    Check(read.archive.entries.size() == 5 && read.archive.entries[1].path == "b" && read.archive.entries[1].data == ToBytes("hello")
        && read.archive.entries[3].kind == Kind::symlink && read.archive.entries[3].linkTarget == "a", "link content");
    Check(read.statistics.hardLinksCopied == 2 && read.statistics.specialEntriesSkipped == 4 && read.statistics.metadataEntriesSkipped == 1
        && read.statistics.files == 3 && read.statistics.symlinks == 2 && read.statistics.ownershipDropped == 1, "link statistics");
    // Signed checksum of a historic writer; one zero block is an end marker; trailing bytes are counted.
    auto raw = Raw().header("s\xc3\xa9", '0');
    {
        int sum = 0;
        for (std::size_t i = 0; i < 512; ++i) sum += i >= 148 && i < 156 ? ' ' : static_cast<signed char>(raw.bytes[i]);
        char field[16];
        std::snprintf(field, sizeof field, "%06o", static_cast<unsigned>(sum));
        raw.bytes.replace(148, 7, field, 7);
        Accept(raw.end(), "signed checksum");
    }
    auto bytes = Raw().header("a", '0').end();
    bytes.resize(bytes.size() - 512);
    Accept(bytes, "single end block");
    bytes.push_back(std::byte{0});
    bytes.push_back(std::byte{7});
    bytes.push_back(std::byte{0});
    Check(Accept(bytes, "trailing bytes").statistics.trailingBytesIgnored == 2, "trailing bytes not counted");
}
void Rejections() {
    const auto one = [](std::string_view name, char type = '0', std::string_view data = {}, std::string_view link = {}) {
        return Raw().header(name, type, data, link).end();
    };
    Reject(ToBytes("hello"), Error::not_tar, "short file");
    Reject(ToBytes(std::string(2048, 'x')), Error::not_tar, "text file");
    Reject(Buffer(512), Error::not_tar, "one zero block");
    {
        auto damaged = Raw().header("a", '0', "one");
        damaged.bytes.resize(damaged.bytes.size() + 512, '\0');
        Reject(damaged.header("b", '0', "two").end(), Error::invalid_header, "entries behind a lone zero block");
        auto joined = Raw().header("a", '0', "one");
        joined.bytes.resize(joined.bytes.size() + 1024, '\0');
        Check(Accept(joined.header("b", '0', "two").end(), "concatenated tars").statistics.trailingBytesIgnored > 0, "concatenated tar not counted");
    }
    for (const char* name : {"/etc/passwd", "../x", "a/../b", "a//b", "a\\b", "C:/x", "a\nb", ""}) Reject(one(name), Error::unsafe_path, name);
    const auto rooted = Accept(Raw().header("./", '5').header("./a", '0', "abc")
        .header("./b", '1', {}, "./a").end(), "current directory archive");
    Check(rooted.archive.entries.size() == 2 && rooted.archive.entries[0].path == "a"
        && rooted.archive.entries[1].data == ToBytes("abc"), "root prefix and hard link");
    Reject(Raw().header("./a", '0').header("a", '0').end(), Error::duplicate_path, "normalized duplicate");
    Reject(one("./../a"), Error::unsafe_path, "parent after root prefix");
    Reject(one(".//a"), Error::unsafe_path, "absolute after root prefix");
    Reject(one("d//", '5'), Error::unsafe_path, "double trailing slash");
    Reject(one("\xe9t\xe9"), Error::invalid_path_encoding, "Latin-1 name");
    Reject(one("s", 'S'), Error::sparse_file, "GNU sparse");
    Reject(Raw().pax({{"GNU.sparse.major", "1"}}).header("s", '0').end(), Error::sparse_file, "pax sparse");
    Reject(one("m", 'M'), Error::multi_volume, "multi-volume");
    Reject(one("n", 'N'), Error::unsupported_entry_type, "old GNU name list");
    Reject(one("n", '9'), Error::unsupported_entry_type, "unknown type");
    Reject(one("h", '1', {}, "missing"), Error::broken_hard_link, "dangling hard link");
    Reject(Raw().header("d", '5').header("h", '1', {}, "d").end(), Error::broken_hard_link, "hard link to a directory");
    Reject(one("s", '2'), Error::invalid_link_target, "empty symlink");
    Reject(Raw().header("a", '0').header("a", '0').end(), Error::duplicate_path, "duplicate");
    Reject(Raw().header("a", '5').header("a/", '5').end(), Error::duplicate_path, "duplicate directory");
    Reject(Raw().header("a/b", '0').header("a", '2', {}, "/etc").end(), Error::path_conflict, "file beneath a symlink");
    Reject(one("d/", '0', "data"), Error::invalid_header, "directory with data");
    Reject(Raw().pax({{"path", "x"}}, 'g').header("a", '0').end(), Error::unsupported_global_header, "global path");
    Reject(Raw().pax({{"path", std::string("a\0b", 3)}}).header("a", '0').end(), Error::unsafe_path, "NUL in a pax path");
    Reject(Raw().pax({{"path", "x"}}).end(), Error::invalid_extended_header, "pax header without an entry");
    for (const char* body : {"5 a=b\n", "6 a=b", "x a=b\n", "99999999999999999999 a=b\n", "4 a\n", "5 =b\n", "0 a=b\n", "11 size=-1\n", "11 mtime=x\n", "10 size=x\n"})
        Reject(Raw().header("p", 'x', body).header("a", '0').end(), Error::invalid_extended_header, body);
    const auto patched = [](std::size_t at, std::string_view value) {
        return Raw().header("a", '0', {}, {}, std::string_view("ustar\00000", 8), [&](std::string& h) { h.replace(at, value.size(), value); }).end();
    };
    Reject(patched(124, "0000000008x"), Error::invalid_header, "size digits");
    Reject(patched(124, std::string(12, '\xff')), Error::invalid_header, "negative size");
    Reject(patched(124, "\x80\x01\x01\x01\x01\x01\x01\x01\x01\x01\x01\x01"), Error::invalid_header, "size above 64 bits");
    Reject(patched(124, std::string("\x80\0\0\0\x7f\xff\xff\xff\xff\xff\xff\xff", 12)), Error::truncated, "enormous size");
    Reject(patched(124, "77777777777"), Error::truncated, "size beyond the file");
    Reject(patched(100, "zz"), Error::invalid_header, "mode");
    auto bad = Raw().header("a", '0').header("b", '0').end();
    bad[512 + 5] = std::byte{1};
    Reject(bad, Error::invalid_checksum, "checksum");
    Check(tar::TarRead(bad).entry == 2, "failing entry number");

    models::Archive archive;
    const auto refuse = [&](models::ArchiveEntry entry, Error error, const std::string& what) {
        archive.entries = {Entry("ok"), std::move(entry)};
        const auto written = tar::TarWrite(archive);
        Check(written.error == error && written.bytes.empty(), "writer: " + what);
    };
    refuse(Entry("../x"), Error::unsafe_path, "unsafe path");
    refuse(Entry("ok"), Error::duplicate_path, "duplicate path");
    refuse(Entry("ok/x"), Error::path_conflict, "path conflict");
    refuse(Entry("l", Kind::symlink), Error::invalid_link_target, "empty link");
    refuse(Entry("d", Kind::directory, "data"), Error::invalid_entry, "directory data");
    auto linked = Entry("f");
    linked.linkTarget = "x";
    refuse(linked, Error::invalid_entry, "file with a link target");
}
void Bounds() {
    const auto bytes = Raw().header("a", '0', std::string(1000, 'a')).header("b", '1', {}, "a").end();
    tar::Limits limits;
    limits.maximumSourceBytes = bytes.size();
    Check(bool(tar::TarRead(bytes, limits)), "source at its limit");
    limits.maximumSourceBytes = bytes.size() - 1;
    Reject(bytes, Error::source_limit, "source limit", limits);
    limits = {};
    limits.maximumEntries = 2;
    Check(bool(tar::TarRead(bytes, limits)), "entries at their limit");
    limits.maximumEntries = 1;
    Reject(bytes, Error::entry_limit, "entry limit", limits);
    // Hard link copies are charged: find the exact budget.
    limits = {};
    const std::uint64_t exact = 2000 + 2 * (sizeof(models::ArchiveEntry) + 2 + 64);
    limits.maximumModelBytes = exact;
    Check(bool(tar::TarRead(bytes, limits)), "model at its limit");
    limits.maximumModelBytes = exact - 1;
    Reject(bytes, Error::model_limit, "model limit", limits);
    // A hard link bomb expands past the default budget and is stopped without the memory.
    Raw bomb;
    bomb.header("a", '0', std::string(1 << 20, 'a'));
    for (int i = 0; i < 600; ++i) bomb.header("l" + std::to_string(i), '1', {}, "a");
    limits.maximumModelBytes = 16u << 20;
    Reject(bomb.end(), Error::model_limit, "hard link bomb", limits);
    limits = {};
    limits.maximumMetadataBytes = 20;
    Reject(Raw().pax({{"path", std::string(30, 'x')}}).header("a", '0').end(), Error::invalid_extended_header, "metadata limit", limits);

    models::Archive archive;
    archive.entries = {Entry("a", Kind::file, "x"), Entry("\xc3\xa9")};
    const auto size = tar::TarWrite(archive).bytes.size();
    limits = {};
    limits.maximumOutputBytes = size;
    Check(bool(tar::TarWrite(archive, limits)), "output at its limit");
    limits.maximumOutputBytes = size - 1;
    Check(tar::TarWrite(archive, limits).error == Error::output_limit, "output limit");
    limits.maximumOutputBytes = 1023;
    Check(tar::TarWrite({}, limits).error == Error::output_limit, "output limit of an empty archive");
    limits = {};
    limits.maximumEntries = 1;
    Check(tar::TarWrite(archive, limits).error == Error::entry_limit, "writer entry limit");
}
void Fixtures() {
    // Written by GNU tar 1.35 (four formats) and Python tarfile (tests/fixtures/make.sh); same tree each time.
    for (const char* name : {"gnu.tar", "pax.tar", "ustar.tar", "v7.tar", "python-pax.tar", "python-gnu.tar"}) {
        const auto read = Accept(Fixture(name), name);
        const auto find = [&](std::string_view path) -> const models::ArchiveEntry& {
            for (const auto& entry : read.archive.entries)
                if (entry.path == path) return entry;
            throw std::runtime_error(std::string(name) + " lacks " + std::string(path));
        };
        Check(find("tree").kind == Kind::directory && find("tree").mode == 0755, "directory");
        Check(find("tree/hello.txt").data == ToBytes("hello\n") && find("tree/hello.txt").mode == 0640
            && find("tree/hello.txt").modifiedUnixSeconds == 1600000000, "file");
        Check(find("tree/hard.txt").data == ToBytes("hello\n"), "hard link");
        Check(find("tree/link").linkTarget == "hello.txt", "symlink");
        Check(read.statistics.hardLinksCopied == 1, "hard link count");
        if (std::string_view(name) != "v7.tar") {
            Check(read.statistics.specialEntriesSkipped == 1, "FIFO count");
            const std::string deep = "tree/" + std::string(90, 'd') + "/" + std::string(90, 'f');
            Check(find(deep).data == ToBytes("deep\n"), "long name");
        }
        if (std::string_view(name) != "v7.tar" && std::string_view(name) != "ustar.tar") {
            Check(find("tree/" + std::string(200, 'w')).data == ToBytes("wide\n"), "very long name");
            Check(find("tree/long-link").linkTarget == std::string(200, 'w'), "very long link");
        }
        const auto written = tar::TarWrite(read.archive);
        Check(bool(written) && Same(Accept(written.bytes, "rewritten").archive, read.archive), "fixture round trip");
    }
}
void Sweeps() {
    Raw raw;
    raw.pax({{"path", "p\xc3\xa4th"}, {"mtime", "1.5"}}).header("x", '0', std::string(700, 'q')).header("././@LongLink", 'L', std::string(120, 'n') + '\0')
        .header("y", '0', "abc").header("h", '1', {}, "p\xc3\xa4th").header("d", '5').header("s", '2', {}, "d");
    const auto good = raw.end();
    const auto last = raw.bytes.size();
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto read = tar::TarRead(std::span(good).first(cut));
        Check(bool(read) == (cut >= last + 512), "truncation at " + std::to_string(cut));
        Check(bool(read) || read.archive.entries.empty(), "partial result");
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    unsigned valid = 0;
    for (int round = 0; round < 30000; ++round) {
        auto bytes = good;
        std::string text;
        for (unsigned i = 0, count = 1 + next() % 4; i < count; ++i) bytes[next() % last] = static_cast<std::byte>(next() % 3 ? next() : "\0\xff 07/9"[next() % 7]);
        if (round % 4) // reseal every header so that mutations reach the parser
            for (std::size_t at = 0; at + 512 <= last; at += 512) {
                if (good[at + 154] != std::byte{0} || good[at + 155] != std::byte{' '}) continue;
                std::string h(reinterpret_cast<const char*>(bytes.data()) + at, 512);
                Raw::seal(h);
                std::memcpy(bytes.data() + at, h.data(), 512);
            }
        const auto read = tar::TarRead(bytes);
        ++checks;
        if (!read) { Check(read.archive.entries.empty(), "failure with entries"); continue; }
        ++valid;
        const auto written = tar::TarWrite(read.archive);
        Check(bool(written), "accepted archive cannot be written: " + std::string(tar::ErrorCode(written.error)));
        const auto again = tar::TarRead(written.bytes);
        Check(bool(again) && again.archive.entries.size() == read.archive.entries.size(), "mutated archive does not round trip");
    }
    Check(valid > 1000 && valid < 29000, "mutations are not informative: " + std::to_string(valid));
}
void Streams() {
    auto decoded = tar::StreamToArchive(ToBytes("plain"), "notes.txt", 5);
    Check(bool(decoded) && !decoded.tarPayload && decoded.archive.entries.size() == 1 && decoded.archive.entries[0].path == "notes.txt"
        && decoded.archive.entries[0].data == ToBytes("plain") && decoded.archive.entries[0].modifiedUnixSeconds == 5, "bare stream");
    decoded = tar::StreamToArchive({}, "/abs");
    Check(bool(decoded) && decoded.archive.entries[0].path == "data" && decoded.storedNameIgnored && !decoded.archive.entries[0].hasModified, "inadmissible stored name");
    const auto inner = Raw().header("a", '0', "1").header("b", '0', "2").end();
    decoded = tar::StreamToArchive(inner, "x.tar");
    Check(bool(decoded) && decoded.tarPayload && decoded.archive.entries.size() == 2 && decoded.statistics.files == 2, "tar stream");
    decoded = tar::StreamToArchive(inner, "x.tar", std::nullopt, false);
    Check(bool(decoded) && !decoded.tarPayload && decoded.archive.entries[0].data == inner, "tar kept as a file");
    decoded = tar::StreamToArchive(Raw().header("../a", '0').end());
    Check(decoded.error == Error::unsafe_path && decoded.tarPayload && decoded.archive.entries.empty(), "unsafe tar stream");
    tar::Limits limits;
    limits.maximumModelBytes = 4;
    Check(tar::StreamToArchive(ToBytes("plain"), {}, std::nullopt, true, limits).error == Error::model_limit, "stream model limit");

    models::Archive archive;
    archive.entries = {Entry("dir/one.txt", Kind::file, "one")};
    auto stream = tar::ArchiveToStream(archive);
    Check(bool(stream) && !stream.tarPayload && stream.fileName == "one.txt" && stream.metadataDropped && stream.payload.size() == 3, "bare payload");
    stream = tar::ArchiveToStream(archive, true);
    Check(bool(stream) && stream.tarPayload && Same(Accept(Buffer(stream.payload.begin(), stream.payload.end()), "forced tar").archive, archive), "forced tar");
    archive.entries.push_back(Entry("two"));
    auto moved = tar::ArchiveToStream(archive);
    const auto kept = std::move(moved);
    Check(kept.tarPayload && kept.payload.size() == kept.storage.size() && kept.payload.data() == kept.storage.data(), "payload survives a move");
    archive.entries = {Entry("only", Kind::directory)};
    Check(tar::ArchiveToStream(archive).tarPayload, "single directory needs a tar");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_tar_register(formats);
    Check(formats.formatForFileName("Backup.TAR") == formats.format("tar") && formats.format("tar"), "format lookup");
    Check(!formats.samples().empty(), "sample missing");
    for (const auto& sample : formats.samples()) {
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("tar", "tar", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/x-tar" && !converted.lossy, "sample route");
    }
    const auto& sample = formats.samples().front().bytes;
    registry::Options options;
    options.set("level", "5");
    Check(formats.convert("tar", "tar", sample, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumItems = 1;
    Check(formats.convert("tar", "tar", sample, {}, limits).failure->code == "entry_limit", "registry entry limit");
    limits = {};
    limits.maximumOutputBytes = 512;
    Check(formats.convert("tar", "tar", sample, {}, limits).failure->code == "output_limit", "registry output limit");
    const auto failed = formats.convert("tar", "tar", Raw().header("ok", '0').header("a/./x", '0').end());
    Check(failed.failure->code == "dot_segment_path" && failed.failure->message.ends_with("(entry 2)"), "failure names the entry");
    Check(!formats.format("tar")->sniff(Buffer(1024)), "zeros sniffed as tar");
}

std::uint32_t Crc32(const Buffer& bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
// Oracle modes for archive_oracle.py.
int List(const std::string& path) {
    const auto read = tar::TarRead(Load(path));
    if (!read) { std::printf("%s: entry %llu\n", std::string(tar::ErrorCode(read.error)).c_str(), static_cast<unsigned long long>(read.entry)); return 1; }
    for (const auto& e : read.archive.entries)
        std::printf("%s\t%o\t%lld\t%zu\t%08x\t%s\t%s\n", e.kind == Kind::file ? "file" : e.kind == Kind::directory ? "directory" : "symlink", e.mode,
            static_cast<long long>(e.modifiedUnixSeconds), e.data.size(), e.kind == Kind::file ? Crc32(e.data) : 0u, e.path.c_str(), e.linkTarget.c_str());
    return 0;
}
int Rewrite(const std::string& from, const std::string& to) {
    tar::Limits limits;
    limits.maximumOutputBytes = 1ull << 30;
    const auto written = tar::TarWrite(tar::TarRead(Load(from)).archive, limits);
    if (!written) { std::printf("%s\n", std::string(tar::ErrorCode(written.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(tar::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--list")) return List(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--rewrite")) return Rewrite(argv[2], argv[3]);
        Paths(); RoundTrips(); Variants(); Rejections(); Bounds(); Fixtures(); Sweeps(); Streams(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("tar format checks passed: %u\n", checks);
    return 0;
}
