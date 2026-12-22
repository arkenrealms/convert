#include "arken_fmt_libarchive_v1/libarchive.hpp"
#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

namespace {
namespace la = arken::fmt::libarchive;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
using la::Error;
using la::Format;
using Bytes = std::vector<std::byte>;
constexpr Format formats[] = {Format::rar, Format::cab, Format::lha, Format::cpio, Format::ar, Format::iso};
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::uint32_t Crc32(std::span<const std::byte> bytes, std::uint32_t crc = 0) {
    static const auto table = [] {
        std::vector<std::uint32_t> values(256);
        for (std::uint32_t i = 0; i < 256; ++i) {
            values[i] = i;
            for (int bit = 0; bit < 8; ++bit) values[i] = values[i] >> 1 ^ (values[i] & 1 ? 0xedb88320u : 0);
        }
        return values;
    }();
    crc = ~crc;
    for (const auto b : bytes) crc = crc >> 8 ^ table[(crc ^ std::to_integer<std::uint32_t>(b)) & 255];
    return ~crc;
}
std::span<const std::byte> View(std::string_view text) { return std::as_bytes(std::span(text)); }
Bytes Make(std::string_view text) { const auto view = View(text); return {view.begin(), view.end()}; }
std::string Listing(const models::Archive& archive) {
    std::string out;
    const char* kinds[] = {"file", "directory", "symlink"};
    for (const auto& e : archive.entries) {
        char line[128];
        std::snprintf(line, sizeof line, "%s\t%o\t%s\t%zu\t%08x\t", kinds[static_cast<int>(e.kind)], e.mode,
            e.hasModified ? std::to_string(e.modifiedUnixSeconds).c_str() : "-", e.data.size(), Crc32(e.data));
        out += line + e.path + "\t" + e.linkTarget + "\n";
    }
    return out;
}
std::string Load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
bool Find(std::string_view id, Format& out) {
    for (const auto format : formats)
        if (la::FormatId(format) == id) { out = format; return true; }
    return false;
}
std::string ReportText(const la::ReadStatistics& statistics) {
    registry::Report report;
    la::AppendReport(report, statistics);
    std::string out;
    for (const auto& [name, value] : report) out += (out.empty() ? "" : " ") + name + "=" + value;
    return out;
}

// Any accepted result must be a well-formed archive model.
void Valid(const la::ReadResult& read, const std::string& what) {
    if (!read) {
        Check(read.archive.entries.empty() && !la::ErrorCode(read.error).empty(), what + ": failure left entries behind");
        return;
    }
    for (const auto& e : read.archive.entries) {
        Check(arken::fmt::archive_rules::CheckPath(e.path) == arken::fmt::archive_rules::PathError::none, what + ": bad path accepted");
        Check(e.kind == models::ArchiveEntryKind::file || e.data.empty(), what + ": data on a non-file");
        Check((e.kind == models::ArchiveEntryKind::symlink) == !e.linkTarget.empty(), what + ": link target on a non-link");
    }
    Check(arken::fmt::archive_rules::CheckTree(read.archive.entries) == arken::fmt::archive_rules::TreeError::none, what + ": bad tree accepted");
}
void Expect(Format format, std::span<const std::byte> source, Error error, const std::string& what, const la::Limits& limits = {}) {
    const auto read = la::Read(format, source, limits);
    Check(read.error == error, what + ": expected " + std::string(la::ErrorCode(error)) + ", got " + std::string(la::ErrorCode(read.error)));
    Valid(read, what);
}
la::ReadResult Accept(Format format, std::span<const std::byte> source, const std::string& what) {
    auto read = la::Read(format, source);
    Check(bool(read), what + ": rejected as " + std::string(la::ErrorCode(read.error)) + " at entry " + std::to_string(read.entry));
    Valid(read, what);
    return read;
}

void Samples() {
    const std::map<Format, std::string> expected = {
        {Format::rar, "file\t644\t1700000000\t16\tXX\tdocs/hello.txt\t\nsymlink\t777\t1700000000\t0\t00000000\tlatest\tdocs/hello.txt\n"},
        {Format::cab, "file\t666\t1700000000\t16\tXX\tdocs/hello.txt\t\n"},
        {Format::lha, "file\t666\t1700000000\t16\tXX\tdocs/hello.txt\t\n"},
        {Format::cpio, "directory\t755\t1700000000\t0\t00000000\tdocs\t\nfile\t644\t1700000000\t16\tXX\tdocs/hello.txt\t\n"
            "symlink\t777\t1700000000\t0\t00000000\tlatest\tdocs/hello.txt\n"},
        {Format::ar, "file\t644\t1700000000\t16\tXX\thello.txt\t\nfile\t644\t1700000000\t16\tXX\ta-longer-member-name.txt\t\n"},
        {Format::iso, "directory\t700\t1700000000\t0\t00000000\tDOCS\t\nfile\t400\t1700000000\t16\tXX\tDOCS/HELLO.TXT\t\n"}};
    char crc[9];
    std::snprintf(crc, sizeof crc, "%08x", Crc32(View("Hello, archive.\n")));
    for (const auto format : formats) {
        const std::string id(la::FormatId(format));
        const auto bytes = la::SampleArchive(format);
        Check(la::LooksLike(format, bytes), id + ": sniff rejects the sample");
        for (const auto other : formats) Check(other == format || !la::LooksLike(other, bytes), id + ": sample sniffs as another format");
        const auto read = Accept(format, bytes, id + " sample");
        auto text = expected.at(format);
        for (auto at = text.find("XX"); at != std::string::npos; at = text.find("XX")) text.replace(at, 2, crc);
        Check(Listing(read.archive) == text, id + " sample reads as\n" + Listing(read.archive) + "not\n" + text);
        Check(Listing(la::Read(format, bytes).archive) == text, id + ": not deterministic");
        // Every prefix fails, or holds everything (padding, end marker), or, where the format has no end marker
        // to miss (ar, LHA), ends exactly between two members.
        std::size_t complete = 0;
        const std::size_t step = format == Format::iso ? 61 : 1;
        for (std::size_t cut = 0; cut < bytes.size(); cut += step) {
            const auto partial = la::Read(format, std::span(bytes).first(cut));
            Valid(partial, id + " prefix");
            if (!partial) continue;
            const auto listing = Listing(partial.archive);
            if (listing == text) { ++complete; continue; }
            Check(format == Format::ar && text.starts_with(listing), id + ": prefix of " + std::to_string(cut) + " bytes accepted");
        }
        Check(format == Format::iso || complete <= 3, id + ": too many prefixes accepted");
        const auto size = Bytes(bytes.begin(), bytes.end());
        la::Limits limits;
        limits.maximumSourceBytes = bytes.size();
        Check(bool(la::Read(format, bytes, limits)), id + ": source limit is off by one");
        --limits.maximumSourceBytes;
        Expect(format, bytes, Error::source_limit, id + " source limit", limits);
        limits = {}; limits.maximumEntryBytes = 16;
        Check(bool(la::Read(format, bytes, limits)), id + ": entry size limit is off by one");
        limits.maximumEntryBytes = 15;
        Expect(format, bytes, Error::entry_size_limit, id + " entry size limit", limits);
        std::uint64_t used = 0, stored = 0;
        for (const auto& e : read.archive.entries) used += sizeof(e) + e.path.size() + e.linkTarget.size() + e.data.size();
        stored = read.archive.entries.size() + read.statistics.rootEntriesSkipped + read.statistics.symbolTablesSkipped;
        limits = {}; limits.maximumModelBytes = used;
        Check(bool(la::Read(format, bytes, limits)), id + ": model limit is off by one");
        --limits.maximumModelBytes;
        Expect(format, bytes, Error::model_limit, id + " model limit", limits);
        limits = {}; limits.maximumEntries = stored;
        Check(bool(la::Read(format, bytes, limits)), id + ": entry limit is off by one");
        --limits.maximumEntries;
        Expect(format, bytes, Error::entry_limit, id + " entry limit", limits);
    }
}

// cpio -----------------------------------------------------------------------------------------
struct CpioFile {
    std::string name;
    unsigned mode;
    std::string data;
    unsigned inode = 1, links = 1;
};
enum class Cpio { newc, crc, odc, little, big };
std::string MakeCpio(Cpio kind, std::vector<CpioFile> files, unsigned sumError = 0) {
    std::string out;
    files.push_back({"TRAILER!!!", 0, "", 0, 1});
    for (const auto& f : files) {
        char buffer[160];
        const unsigned name = static_cast<unsigned>(f.name.size()) + 1, size = static_cast<unsigned>(f.data.size());
        if (kind == Cpio::newc || kind == Cpio::crc) {
            unsigned sum = 0;
            for (const char c : f.data) sum += static_cast<unsigned char>(c);
            if (size) sum += sumError;
            std::snprintf(buffer, sizeof buffer, "07070%d%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x", kind == Cpio::crc ? 2 : 1,
                f.inode, f.mode, 0u, 0u, f.links, 1000u, size, 8u, 1u, 0u, 0u, name, kind == Cpio::crc ? sum : 0u);
            out += buffer + f.name + '\0';
            out.resize((out.size() + 3) / 4 * 4, '\0');
            out += f.data;
            out.resize((out.size() + 3) / 4 * 4, '\0');
        } else if (kind == Cpio::odc) {
            std::snprintf(buffer, sizeof buffer, "070707%06o%06o%06o%06o%06o%06o%06o%011o%06o%011o", 1u, f.inode, f.mode, 0u, 0u, f.links, 0u, 1000u, name, size);
            out += buffer + f.name + '\0' + f.data;
        } else {
            const auto word = [&](unsigned value) {
                const char low = static_cast<char>(value & 255), high = static_cast<char>(value >> 8 & 255);
                out += kind == Cpio::little ? std::string{low, high} : std::string{high, low};
            };
            for (const unsigned value : {070707u, 1u, f.inode, f.mode, 0u, 0u, f.links, 0u, 0u, 1000u, name, size >> 16, size & 0xffff}) word(value);
            out += f.name + '\0';
            if (name % 2) out += '\0';
            out += f.data;
            if (size % 2) out += '\0';
        }
    }
    return out;
}
void CpioVariants() {
    const std::vector<CpioFile> files = {{".", 0040755, ""}, {"dir", 0040750, "", 2, 2}, {"dir/a", 0100640, "alpha", 3, 1},
        {"pipe", 0010644, "", 4}, {"tty", 0020620, "", 5}, {"disk", 0060660, "", 6}, {"sock", 0140777, "", 7}, {"s", 0120777, "dir/a", 8}};
    const std::map<Cpio, std::string> names = {{Cpio::newc, "cpio-newc"}, {Cpio::crc, "cpio-newc-crc"}, {Cpio::odc, "cpio-odc"},
        {Cpio::little, "cpio-binary-little-endian"}, {Cpio::big, "cpio-binary-big-endian"}};
    for (const auto& [kind, name] : names) {
        const auto read = Accept(Format::cpio, View(MakeCpio(kind, files)), name);
        Check(read.statistics.variant == name && read.archive.entries.size() == 3 && read.statistics.specialEntriesSkipped == 4
            && read.statistics.rootEntriesSkipped == 1, name + ": " + ReportText(read.statistics));
        Check(read.archive.entries[1].path == "dir/a" && read.archive.entries[1].data == Make("alpha") && read.archive.entries[1].mode == 0640
            && read.archive.entries[1].modifiedUnixSeconds == 1000 && read.archive.entries[2].linkTarget == "dir/a", name + ": wrong entries");
        // Hard links: bytes with every link, or with the last one only.
        for (const bool everywhere : {true, false}) {
            const std::string data = everywhere ? "shared" : "";
            const auto linked = Accept(Format::cpio, View(MakeCpio(kind, {{"x", 0100644, data, 9, 3}, {"other", 0100644, "o", 10, 2},
                {"y", 0100644, data, 9, 3}, {"z", 0100644, "shared", 9, 3}})), name + " links");
            Check(linked.statistics.hardLinksCopied == 2 && linked.archive.entries[0].data == Make("shared") && linked.archive.entries[1].data == Make("o")
                && linked.archive.entries[2].data == Make("shared") && linked.archive.entries[3].data == Make("shared"), name + ": links not joined");
        }
        const auto source = MakeCpio(kind, files);
        for (std::size_t cut = 0; cut + 4 < source.size(); ++cut) {
            const auto partial = la::Read(Format::cpio, View(std::string_view(source).substr(0, cut)));
            if (partial) Check(Listing(partial.archive) == Listing(read.archive), name + ": truncation accepted");
        }
        Check(Accept(Format::cpio, View(source + std::string(512, '\0')), name).statistics.trailingBytesIgnored == 0, name + ": padding counted");
        Check(Accept(Format::cpio, View(source + std::string(512, '\0') + source), name).statistics.trailingBytesIgnored == source.size(),
            name + ": second archive not counted");
        const auto path = [&](const std::string& text, Error error) { Expect(Format::cpio, View(MakeCpio(kind, {{text, 0100644, "d"}})), error, name + " " + text); };
        path("/etc/passwd", Error::unsafe_path); path("../up", Error::unsafe_path); path("a/../../up", Error::unsafe_path); path("a//b", Error::unsafe_path);
        path("a\\b", Error::unsafe_path); path("C:evil", Error::unsafe_path); path("a\nb", Error::unsafe_path); path("./a", Error::dot_segment_path);
        path("a\xff", Error::invalid_path_encoding); path(std::string(4097, 'n'), Error::path_limit);
        path("caf\xc3\xa9", Error::none); path("cafe\xcc\x81", Error::none);
        Expect(Format::cpio, View(MakeCpio(kind, {{"a", 0100644, "1"}, {"a", 0100644, "2", 2}})), Error::duplicate_path, name + " duplicate");
        Expect(Format::cpio, View(MakeCpio(kind, {{"a", 0120777, "/etc"}, {"a/passwd", 0100644, "2", 2}})), Error::path_conflict, name + " symlink parent");
        Expect(Format::cpio, View(MakeCpio(kind, {{"a", 0120777, ""}})), Error::invalid_link_target, name + " empty link");
        Expect(Format::cpio, View(MakeCpio(kind, {{"a", 0130644, "1"}})), Error::unsupported_entry_type, name + " unknown type");
        Check(!la::Read(Format::cpio, View(MakeCpio(kind, files).substr(0, 200) + "garbage" + MakeCpio(kind, files))), name + ": garbage between entries accepted");
    }
    const auto decomposed = Accept(Format::cpio, View(MakeCpio(Cpio::newc, {{"cafe\xcc\x81", 0100644, "d"}})), "decomposed name");
    Check(decomposed.archive.entries[0].path == "cafe\xcc\x81", "a name was normalised");
    Expect(Format::cpio, View(MakeCpio(Cpio::crc, files, 1)), Error::checksum_mismatch, "newc checksum");
    // A copy per link is charged before it is made.
    std::vector<CpioFile> many;
    for (int i = 0; i < 100; ++i) many.push_back({"l" + std::to_string(i), 0100644, "", 5, 101});
    many.push_back({"last", 0100644, std::string(1000, 'x'), 5, 101});
    la::Limits limits; limits.maximumModelBytes = 100 * 1000;
    Expect(Format::cpio, View(MakeCpio(Cpio::newc, many)), Error::model_limit, "link expansion", limits);
    // Many multiply-linked files stay linear.
    many.clear();
    for (unsigned i = 0; i < 200000; ++i) many.push_back({"f" + std::to_string(i), 0100644, "", i + 1, 2});
    const auto source = MakeCpio(Cpio::newc, many);
    const auto start = std::clock();
    Check(la::Read(Format::cpio, View(source)).archive.entries.size() == many.size(), "many links rejected");
    Check((std::clock() - start) / CLOCKS_PER_SEC < 20, "joining links is not linear");
}

// ar -------------------------------------------------------------------------------------------
std::string Member(const std::string& name, const std::string& data, std::size_t size = std::string::npos) {
    char header[64];
    std::snprintf(header, sizeof header, "%-16s%-12u%-6u%-6u%-8o%-10zu`\n", name.c_str(), 1000u, 0u, 0u, 0100644u, size == std::string::npos ? data.size() : size);
    return header + data + (data.size() % 2 ? "\n" : "");
}
void ArVariants() {
    const std::string magic = "!<arch>\n";
    Check(Accept(Format::ar, View(magic), "empty ar").archive.entries.empty(), "empty ar has entries");
    auto read = Accept(Format::ar, View(magic + Member("/", "\0\0\0\0") + Member("/SYM64/", "12345678") + Member("//", "very-long-member-name.o/\n")
        + Member("/0", "odd") + Member("b.o/", "even")), "gnu ar");
    Check(read.statistics.symbolTablesSkipped == 3 && read.archive.entries.size() == 2 && read.archive.entries[0].path == "very-long-member-name.o"
        && read.archive.entries[0].data == Make("odd") && read.archive.entries[1].path == "b.o" && read.statistics.variant == "ar-gnu", "gnu ar entries");
    read = Accept(Format::ar, View(magic + Member("#1/20", std::string("__.SYMDEF SORTED\0\0\0\0table", 25)) + Member("#1/12", std::string("with space.o") + "data")
        + Member("plain.o", "x")), "bsd ar");
    Check(read.statistics.symbolTablesSkipped == 1 && read.archive.entries.size() == 2 && read.archive.entries[0].path == "with space.o"
        && read.archive.entries[0].data == Make("data") && read.archive.entries[1].path == "plain.o" && read.statistics.variant == "ar-bsd", "bsd ar entries");
    Expect(Format::ar, View(magic + Member("a.o/", "1") + Member("a.o/", "2")), Error::duplicate_path, "ar duplicates");
    Expect(Format::ar, View("!<thin>\n" + Member("a.o/", "")), Error::unsupported_variant, "thin ar");
    Expect(Format::ar, View(magic + Member("/77", "1")), Error::invalid_header, "ar without name table");
    Expect(Format::ar, View(magic + Member("a.o/", "1234", 5000)), Error::truncated, "ar short member");
    Expect(Format::ar, View(magic + Member("#1/12", "../../evil.o1")), Error::unsafe_path, "ar traversal");
    auto broken = magic + Member("a.o/", "1");
    broken[8 + 58] = 'X';
    Expect(Format::ar, View(broken), Error::invalid_header, "ar member magic");
}

// RAR ------------------------------------------------------------------------------------------
std::string Little(std::uint64_t value, unsigned bytes) {
    std::string out;
    for (unsigned i = 0; i < bytes; ++i) out += static_cast<char>(value >> (8 * i) & 255);
    return out;
}
std::string Number(std::uint64_t value) {
    std::string out;
    do {
        const auto low = value & 127;
        value >>= 7;
        out += static_cast<char>(low | (value ? 128 : 0));
    } while (value);
    return out;
}
const std::string rar5Magic("Rar!\x1a\x07\x01\x00", 8), rar4Magic("Rar!\x1a\x07\x00", 7);
std::string Block5(const std::string& header) {
    const auto sized = Number(header.size()) + header;
    return Little(Crc32(View(sized)), 4) + sized;
}
struct File5 {
    std::string name, data, extra;
    unsigned type = 2, flags = 0, method = 0, dictionary = 0;
    std::int64_t unpacked = -1;
    std::uint32_t crcError = 0;
    bool directory = false;
};
std::string Make5(const File5& f) {
    std::string header = Number(f.type) + Number(f.flags | (f.extra.empty() ? 0 : 1) | (f.directory ? 0 : 2));
    if (!f.extra.empty()) header += Number(f.extra.size());
    if (!f.directory) header += Number(f.data.size());
    header += Number(f.directory ? 1 : 4) + Number(f.unpacked < 0 ? f.data.size() : static_cast<std::uint64_t>(f.unpacked)) + Number(f.directory ? 040755 : 0100644);
    if (!f.directory) header += Little(Crc32(View(f.data)) + f.crcError, 4);
    header += Number(f.method << 7 | f.dictionary << 10) + Number(1) + Number(f.name.size()) + f.name + f.extra;
    return Block5(header) + f.data;
}
std::string Record5(unsigned type, const std::string& body) { return Number(Number(type).size() + body.size()) + Number(type) + body; }
std::string Redirect(unsigned kind, const std::string& target) { return Record5(5, Number(kind) + Number(0) + Number(target.size()) + target); }
std::string Rar5(const std::string& blocks, unsigned mainFlags = 0, unsigned endFlags = 0) {
    return rar5Magic + Block5(Number(1) + Number(0) + Number(mainFlags)) + blocks + Block5(Number(5) + Number(0) + Number(endFlags));
}
std::string Block4(unsigned type, unsigned flags, const std::string& body, const std::string& data = {}) {
    const auto header = Little(type, 1) + Little(flags, 2) + Little(7 + body.size(), 2) + body;
    return Little(Crc32(View(header)) & 0xffff, 2) + header + data;
}
std::string File4(const std::string& name, const std::string& data, unsigned flags = 0, unsigned version = 29, unsigned type = 0x74, unsigned method = 0x30, unsigned mode = 0100644) {
    return Block4(type, 0x8000 | flags, Little(data.size(), 4) + Little(data.size(), 4) + Little(3, 1) + Little(Crc32(View(data)), 4) + Little(0x576eb1aa, 4)
        + Little(version, 1) + Little(method, 1) + Little(name.size(), 2) + Little(mode, 4) + name, data);
}
const std::string main4 = Block4(0x73, 0, std::string(6, '\0')), end4 = Block4(0x7b, 0x4000, "");
void RarVariants() {
    const auto five = [](const std::string& source, Error error, const std::string& what) { Expect(Format::rar, View(source), error, "rar5 " + what); };
    auto read = Accept(Format::rar, View(Rar5(Make5({.name = "d", .data = {}, .extra = {}, .directory = true}) + Make5({"d/a", "alpha", Record5(3, Number(3) + Little(5, 4))})
        + Make5({"d/hard", "", Redirect(4, "d/a")}) + Make5({"d/copy", "", Redirect(5, "d/a")}) + Make5({"d/junction", "", Redirect(3, "C:\\Users")})
        + Make5({"d/win", "", Redirect(2, "a")}) + Make5({.name = "CMT", .data = "hi", .extra = {}, .type = 3}) + Make5({.name = "STM", .data = ":x", .extra = {}, .type = 3})
        + Make5({.name = "RR", .data = "rr", .extra = {}, .type = 3}) + Make5({.name = "QO", .data = "qo", .extra = {}, .type = 3})) + "junk"), "rar5 records");
    const auto& s = read.statistics;
    Check(s.variant == "rar5" && s.directories == 1 && s.files == 3 && s.symlinks == 2 && s.hardLinksCopied == 2 && s.junctionsAsSymlinks == 1 && s.commentsDropped == 1
        && s.streamsDropped == 1 && s.serviceRecordsDropped == 1 && s.trailingBytesIgnored == 4, "rar5 statistics: " + ReportText(s));
    for (const int i : {1, 2, 3}) Check(read.archive.entries[static_cast<std::size_t>(i)].data == Make("alpha"), "rar5 link data");
    Check(read.archive.entries[4].linkTarget == "C:\\Users" && read.archive.entries[5].linkTarget == "a", "rar5 link targets");
    const auto file = Make5({"a", "alpha", ""});
    five(Rar5(file, 1), Error::multi_volume, "volume");
    five(Rar5(file, 0, 1), Error::multi_volume, "more volumes");
    five(Rar5(Make5({.name = "a", .data = "x", .extra = {}, .flags = 16})), Error::multi_volume, "split file");
    five(Rar5(Block5(Number(4) + Number(0) + Number(0) + Number(0) + Number(15) + std::string(16, 's')) + file), Error::encrypted, "encrypted headers");
    five(Rar5(Make5({"a", "alpha", Record5(1, std::string(40, '\0'))})), Error::encrypted, "encrypted file");
    five(Rar5(Make5({"x", "", Redirect(4, "missing")})), Error::broken_hard_link, "missing link target");
    five(Rar5(Make5({"x", "", Redirect(5, "missing")})), Error::broken_hard_link, "missing copy source");
    five(Rar5(Make5({"x", "", Redirect(9, "a")})), Error::unsupported_entry_type, "unknown redirection");
    five(Rar5(Make5({.name = "a", .data = "alpha", .extra = {}, .crcError = 1})), Error::checksum_mismatch, "crc");
    five(Rar5(Make5({.name = "a", .data = "alpha", .extra = {}, .unpacked = 9})), Error::size_mismatch, "short file");
    five(Rar5(Make5({.name = "a", .data = "alpha", .extra = {}, .method = 6})), Error::unsupported_compression, "method 6");
    five(Rar5(Make5({.name = "a", .data = "alpha", .extra = {}, .method = 1, .dictionary = 11})), Error::dictionary_limit, "256 MiB dictionary");
    five(Rar5(Make5({"../a", "alpha", ""})), Error::unsafe_path, "traversal");
    five(Rar5(Make5({"/a", "alpha", ""})), Error::unsafe_path, "absolute");
    five(Rar5(Make5({"\xff", "alpha", ""})), Error::invalid_path_encoding, "name encoding");
    five(Rar5(file + file), Error::duplicate_path, "duplicate");
    five(rar5Magic + Block5(Number(1) + Number(0) + Number(0)) + file, Error::truncated, "no end block");
    five(Rar5(Block5(Number(9) + Number(0))), Error::unsupported_variant, "unknown block");
    Check(Accept(Format::rar, View(Rar5(Block5(Number(9) + Number(4)) + file)), "rar5 skippable block").statistics.serviceRecordsDropped == 1, "skippable block not counted");
    five(std::string("Rar!\x1a\x07\x02\x00", 8) + file, Error::unsupported_variant, "future version");

    const auto four = [](const std::string& source, Error error, const std::string& what) { Expect(Format::rar, View(source), error, "rar4 " + what); };
    read = Accept(Format::rar, View(rar4Magic + main4 + File4("d\\a.txt", "alpha", 0, 29) + File4("CMT", "c", 0, 29, 0x7a) + File4("link", "d/a.txt", 0, 29, 0x74, 0x30, 0120777) + end4), "rar4");
    Check(read.statistics.variant == "rar4" && read.statistics.commentsDropped == 1 && read.archive.entries.size() == 2 && read.archive.entries[0].path == "d/a.txt"
        && read.archive.entries[0].data == Make("alpha") && read.archive.entries[0].modifiedUnixSeconds == 1700000000 && read.archive.entries[1].linkTarget == "d/a.txt", "rar4 entries");
    Check(Accept(Format::rar, View(rar4Magic + main4 + File4("a", "alpha", 0, 20)), "rar4 without end").statistics.endMarkerMissing, "missing end not reported");
    four(rar4Magic + main4 + File4("a", "alpha"), Error::truncated, "no end block");
    four(rar4Magic + Block4(0x73, 1, std::string(6, '\0')) + File4("a", "alpha") + end4, Error::multi_volume, "volume");
    four(rar4Magic + Block4(0x73, 0x80, std::string(6, '\0')) + File4("a", "alpha") + end4, Error::encrypted, "encrypted headers");
    four(rar4Magic + main4 + File4("a", "alpha", 4) + end4, Error::encrypted, "encrypted file");
    four(rar4Magic + main4 + File4("a", "alpha", 2) + end4, Error::multi_volume, "split file");
    four(rar4Magic + main4 + File4("a", "alpha", 0x10) + end4, Error::solid_archive, "solid");
    four(rar4Magic + main4 + File4("a", "alpha", 0, 29, 0x74, 0x39) + end4, Error::unsupported_compression, "method");
    four(rar4Magic + main4 + File4("a", "alpha", 0, 20, 0x74, 0x33) + end4, Error::unsupported_compression, "old compression");
    four(rar4Magic + main4 + File4("..\\a", "alpha") + end4, Error::unsafe_path, "traversal");
    auto bad = rar4Magic + main4 + File4("a", "alpha") + end4;
    bad[bad.size() - 9] ^= 1;
    four(bad, Error::checksum_mismatch, "crc");
    four("RE~^" + std::string(20, '\0'), Error::unsupported_variant, "before 1.50");
    four("MZ" + rar4Magic + main4, Error::wrong_format, "self-extracting");
}

void CabAndLha() {
    auto bytes = la::SampleArchive(Format::cab);
    auto bad = bytes; bad[30] = std::byte{2};
    Expect(Format::cab, bad, Error::multi_volume, "cab with next cabinet");
    bad = bytes; bad[42] = std::byte{2}; // Quantum
    Expect(Format::cab, bad, Error::unsupported_compression, "quantum cab");
    bad = bytes; bad[bad.size() - 24] ^= std::byte{1};
    Expect(Format::cab, bad, Error::checksum_mismatch, "cab checksum");
    bad = bytes; bad.push_back(std::byte{7});
    Check(Accept(Format::cab, bad, "cab with a tail").statistics.trailingBytesIgnored == 1, "cab tail not counted");
    Expect(Format::cab, View("ISc(" + std::string(60, 'x')), Error::unsupported_variant, "installshield");
    bad = bytes; std::memcpy(bad.data() + 60, "..", 2);
    std::memcpy(bad.data() + 62, "\\\\", 2);
    Expect(Format::cab, bad, Error::unsafe_path, "cab traversal");

    bytes = la::SampleArchive(Format::lha);
    bad = bytes; bad[bad.size() - 3] ^= std::byte{1};
    Expect(Format::lha, bad, Error::checksum_mismatch, "lha crc");
    bad = bytes; bad[5] = std::byte{'1'}; bad[1] = static_cast<std::byte>(std::to_integer<unsigned>(bad[1]) + 1); // lh1
    Expect(Format::lha, bad, Error::unsupported_compression, "lh1");
    bad = bytes; bad[1] ^= std::byte{1};
    Expect(Format::lha, bad, Error::checksum_mismatch, "lha header sum");
    bad = bytes; bad.pop_back();
    Check(Accept(Format::lha, bad, "lha without end").statistics.endMarkerMissing, "lha end not reported");
}

// Losses libarchive does not mention: each must be a failure or be counted ------------------------
std::string IsoRecord(unsigned extent, unsigned size, const std::string& name, const std::string& systemUse, bool directory = false) {
    const auto both = [](unsigned value) {
        std::string out = Little(value, 4);
        return out + std::string(out.rbegin(), out.rend());
    };
    std::string body = std::string(1, '\0') + both(extent) + both(size) + std::string("\x7b\x0b\x0e\x16\x0d\x14\0", 7) + (directory ? '\2' : '\0') + std::string(2, '\0')
        + std::string("\1\0\0\1", 4) + Little(name.size(), 1) + name + (name.size() % 2 ? "" : std::string(1, '\0')) + systemUse;
    return Little(body.size() + 1, 1) + body;
}
std::string Px(unsigned mode, unsigned serial) {
    std::string out("PX\x2c\1", 4);
    for (const unsigned value : {mode, 1u, 0u, 0u, serial}) {
        const auto low = Little(value, 4);
        out += low + std::string(low.rbegin(), low.rend());
    }
    return out;
}
void SilentLosses() {
    // ar cut inside a member header, malformed sizes, text behind a BSD name.
    const std::string magic = "!<arch>\n";
    const auto archive = magic + Member("a.o/", "12") + Member("b.o/", "34");
    for (std::size_t cut = 0; cut < archive.size(); ++cut)
        Check(bool(la::Read(Format::ar, View(std::string_view(archive).substr(0, cut)))) == (cut == 8 || cut == 70), "ar prefix of " + std::to_string(cut) + " bytes");
    Check(Accept(Format::ar, View(archive + "\n"), "ar with final newline").archive.entries.size() == 2, "ar final newline");
    auto broken = magic + Member("a.o/", "");
    broken.replace(8 + 48, 2, "zz");
    Expect(Format::ar, View(broken), Error::invalid_header, "ar size digits");
    Expect(Format::ar, View(magic + Member("#1/8", std::string("a\0evil\0\0x", 9))), Error::invalid_header, "ar hidden name");

    for (const auto kind : {Cpio::newc, Cpio::crc, Cpio::odc, Cpio::little, Cpio::big}) {
        Expect(Format::cpio, View(MakeCpio(kind, {{std::string("good\0evil", 9), 0100644, "x"}})), Error::invalid_header, "cpio hidden name");
        Expect(Format::cpio, View(MakeCpio(kind, {{"s", 0120777, std::string("a\0evil", 6)}})), Error::invalid_header, "cpio hidden target");
        Expect(Format::cpio, View(MakeCpio(kind, {{"d", 0040755, "bytes"}})), Error::invalid_header, "cpio directory with data");
        Accept(Format::cpio, View(MakeCpio(kind, {{std::string("padded\0\0\0", 9), 0100644, "x"}, {"s", 0120777, std::string("a\0", 2)}})), "cpio padded name");
    }
    // Checksummed entries behind an entry without a checksum.
    auto mixed = MakeCpio(Cpio::newc, {{"a", 0100644, "1"}});
    mixed.resize(mixed.find("070701", 6));
    Accept(Format::cpio, View(mixed + MakeCpio(Cpio::crc, {{"b", 0100644, "2"}})), "mixed cpio");
    Expect(Format::cpio, View(mixed + MakeCpio(Cpio::crc, {{"b", 0100644, "2"}}, 1)), Error::checksum_mismatch, "mixed cpio checksum");

    Expect(Format::rar, View(Rar5(Make5({std::string("a\0b", 3), "x", ""}))), Error::unsafe_path, "rar5 NUL in name");
    Expect(Format::rar, View(Rar5(Make5({"a", "", Redirect(1, std::string("t\0u", 3))}))), Error::invalid_link_target, "rar5 NUL in target");
    Expect(Format::rar, View(rar4Magic + main4 + File4(std::string("a\0b", 3), "x") + end4), Error::unsafe_path, "rar4 NUL in name");

    // LHA comments: after the name (Amiga) and in an extended header.
    const std::string name("a\0note", 6);
    auto header = std::string("-lh0-") + std::string(12, '\0') + "\x20" + std::string(1, '\0') + Little(name.size(), 1) + name + std::string(2, '\0');
    const auto summed = [](const std::string& text) {
        unsigned sum = 0;
        for (const char c : text) sum += static_cast<unsigned char>(c);
        return Little(text.size(), 1) + Little(sum & 255, 1) + text;
    };
    Check(Accept(Format::lha, View(summed(header) + '\0'), "lha note").statistics.commentsDropped == 1, "lha note not counted");
    header = std::string("-lh0-\7") + std::string(11, '\0') + "\x20\1\1b" + std::string(2, '\0') + "U" + Little(7, 2);
    Check(Accept(Format::lha, View(summed(header) + "\x3fnote" + Little(0, 2) + '\0'), "lha comment").statistics.commentsDropped == 1, "lha comment not counted");

    // Rock Ridge files that all carry serial number 0, as pycdlib writes them, are not links.
    const auto image = [](const std::string& root, const std::string& docs) {
        auto bytes = la::SampleArchive(Format::iso);
        const auto put = [&](std::size_t sector, const std::string& text) {
            std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(sector * 2048), 2048, std::byte{0});
            std::memcpy(bytes.data() + sector * 2048, text.data(), text.size());
        };
        const std::string sp("SP\x07\1\xbe\xef\0", 7), self(1, '\0'), parent(1, '\1');
        put(20, IsoRecord(20, 2048, self, sp + Px(040755, 0), true) + IsoRecord(20, 2048, parent, Px(040755, 0), true) + root);
        put(21, IsoRecord(21, 2048, self, Px(040755, 0), true) + IsoRecord(20, 2048, parent, Px(040755, 0), true) + docs);
        put(22, "alpha"); put(23, "bravo!");
        return bytes;
    };
    const auto docs = IsoRecord(21, 2048, "DOCS", Px(040755, 0), true);
    const auto serials = Accept(Format::iso, image(IsoRecord(22, 5, "A.;1", Px(0100644, 0)) + IsoRecord(23, 6, "B.;1", Px(0100644, 0)) + IsoRecord(23, 6, "C.;1", Px(0100644, 0)) + docs, ""),
        "iso equal serials");
    Check(serials.statistics.files == 3 && serials.statistics.hardLinksCopied == 1, "iso equal serials: " + ReportText(serials.statistics));
    for (const auto& e : serials.archive.entries)
        if (e.kind == models::ArchiveEntryKind::file) Check(e.data == Make(e.path == "A" ? "alpha" : "bravo!"), "iso equal serials: wrong bytes for " + e.path);
    // A relocated directory that is nowhere, and a record that runs over the end of its sector.
    const auto place = Little(23, 4);
    Expect(Format::iso, image(docs, IsoRecord(22, 5, "LOST.;1", Px(0100644, 7) + std::string("CL\x0c\1", 4) + place + std::string(place.rbegin(), place.rend()))), Error::invalid_header, "iso lost directory");
    std::string many;
    while (many.size() < 1700) many += IsoRecord(22, 5, "F" + std::to_string(many.size()) + ".;1", Px(0100644, 0));
    Accept(Format::iso, image(many + docs, ""), "iso full sector");
    Expect(Format::iso, image(many + docs + std::string(1, '\xff'), ""), Error::invalid_header, "iso record over the sector end");
}

// Archives written by the original tools, from the pinned libarchive source tree ------------------
Bytes Uudecode(const std::string& text) {
    Bytes out;
    std::size_t at = text.find("begin ");
    at = at == std::string::npos ? text.size() : text.find('\n', at) + 1;
    while (at < text.size()) {
        const auto line = std::string_view(text).substr(at, text.find('\n', at) - at);
        at += line.size() + 1;
        if (line.starts_with("end") || line.empty()) break;
        const auto value = [&](std::size_t i) { return i < line.size() ? (static_cast<unsigned>(static_cast<unsigned char>(line[i])) - 32) & 63 : 0; };
        const auto count = value(0);
        for (unsigned i = 0, from = 1; i < count; i += 3, from += 4) {
            const auto word = value(from) << 18 | value(from + 1) << 12 | value(from + 2) << 6 | value(from + 3);
            for (unsigned b = 0; b < 3 && i + b < count; ++b) out.push_back(static_cast<std::byte>(word >> (16 - 8 * b) & 255));
        }
    }
    return out;
}
struct Golden {
    Format format;
    const char* name;
    Error error;
    unsigned listing; // CRC-32 of the listing, cross-checked with 7z, unar, lha, cabextract or cpio by archive_oracle.py
};
const Golden goldens[] = {
#include "goldens.inc"
};
void Upstream(bool print) {
    for (const auto& golden : goldens) {
        const auto text = Load(std::string(ARKEN_LIBARCHIVE_TEST_DATA) + "/" + golden.name + ".uu");
        const auto bytes = Uudecode(text);
        Check(!bytes.empty(), std::string(golden.name) + ": missing from the pinned source tree");
        const auto read = la::Read(golden.format, bytes);
        Valid(read, golden.name);
        const auto listing = Listing(read.archive);
        if (print) {
            std::printf("    {Format::%s, \"%s\", Error::%s, 0x%08x},\n", std::string(la::FormatId(golden.format)).c_str(), golden.name,
                std::string(la::ErrorCode(read.error)).c_str(), read ? Crc32(View(listing)) : 0);
            continue;
        }
        Check(read.error == golden.error, std::string(golden.name) + ": got " + std::string(la::ErrorCode(read.error)));
        if (!read) continue;
        Check(Crc32(View(listing)) == golden.listing, std::string(golden.name) + ": listing changed\n" + listing);
        const std::size_t step = std::max<std::size_t>(1, bytes.size() / 60);
        for (std::size_t cut = 0; cut < bytes.size(); cut += step) {
            const auto partial = la::Read(golden.format, std::span(bytes).first(cut));
            Valid(partial, golden.name);
            if (partial && Listing(partial.archive) != listing)
                Check((golden.format == Format::ar || partial.statistics.endMarkerMissing) && listing.starts_with(Listing(partial.archive)), std::string(golden.name) + ": prefix accepted");
        }
    }
}

struct Random {
    std::uint64_t state;
    std::uint64_t next() {
        state ^= state << 13; state ^= state >> 7; state ^= state << 17;
        return state;
    }
};
void Mutations(unsigned rounds) {
    std::vector<std::pair<Format, Bytes>> seeds;
    for (const auto format : formats) seeds.push_back({format, la::SampleArchive(format)});
    for (const auto kind : {Cpio::newc, Cpio::crc, Cpio::odc, Cpio::little, Cpio::big})
        seeds.push_back({Format::cpio, Make(MakeCpio(kind, {{"d", 0040755, ""}, {"d/a", 0100644, "abc", 3, 2}, {"s", 0120777, "d/a", 4}, {"b", 0100644, "abc", 3, 2}}))});
    seeds.push_back({Format::rar, Make(rar4Magic + main4 + File4("d\\a.txt", "alpha") + File4("CMT", "c", 0, 29, 0x7a) + end4)});
    for (const auto& golden : goldens) {
        auto bytes = Uudecode(Load(std::string(ARKEN_LIBARCHIVE_TEST_DATA) + "/" + golden.name + ".uu"));
        if (golden.error == Error::none && bytes.size() < 200000) seeds.push_back({golden.format, std::move(bytes)});
    }
    la::Limits limits;
    limits.maximumModelBytes = 64 * 1024 * 1024;
    Random random{0x9e3779b97f4a7c15ull};
    unsigned accepted = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        const auto& [format, original] = seeds[round % seeds.size()];
        auto bytes = original;
        // Headers sit early in most files and at sector 16 on for ISO images.
        const std::size_t base = format == Format::iso ? 32768 : 0;
        for (auto edits = 1 + random.next() % 4; edits > 0; --edits) {
            const auto window = random.next() % 2 ? bytes.size() - base : std::min<std::size_t>(bytes.size() - base, format == Format::iso ? 24576 : 256);
            const auto at = base + random.next() % window;
            switch (random.next() % 4) {
                case 0: bytes[at] ^= static_cast<std::byte>(1u << random.next() % 8); break;
                case 1: bytes[at] = static_cast<std::byte>(random.next()); break;
                case 2: bytes[at] = random.next() % 2 ? std::byte{0xff} : std::byte{0}; break;
                default: bytes[at] = bytes[random.next() % bytes.size()];
            }
        }
        if (random.next() % 8 == 0) bytes.resize(1 + random.next() % bytes.size());
        // Half of the RAR 5 headers get a matching CRC again, so the edit reaches the parsers behind it.
        if (format == Format::rar && bytes.size() > 13 && bytes[6] == std::byte{1} && random.next() % 2) {
            for (std::size_t at = 8; at + 6 < bytes.size();) {
                std::size_t p = at + 4, size = 0;
                for (unsigned shift = 0; shift < 21 && p < bytes.size(); shift += 7) {
                    const auto b = std::to_integer<std::size_t>(bytes[p++]);
                    size |= (b & 127) << shift;
                    if (!(b & 128)) break;
                }
                if (!size || size > bytes.size() - p) break;
                const auto crc = Crc32(std::span(bytes).subspan(at + 4, p + size - at - 4));
                for (unsigned i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::byte>(crc >> (8 * i));
                if (std::to_integer<unsigned>(bytes[p]) != 1) break; // only the main header has no data to step over
                at = p + size;
            }
        }
        const auto read = la::Read(format, bytes, limits);
        Valid(read, "mutation " + std::to_string(round));
        accepted += read ? 1 : 0;
    }
    Check(accepted > 0 && accepted < rounds, "mutations are all accepted or all rejected");
}

void Environment() { // neither the time zone nor the locale of the process may change a result
    std::map<Format, std::string> before;
    for (const auto format : formats) before[format] = Listing(la::Read(format, la::SampleArchive(format)).archive);
    const auto unicode = Make(Rar5(Make5({"\xe6\x97\xa5\xe6\x9c\xac/\xf0\x9f\x98\x80", "alpha", ""})));
    const auto name = la::Read(Format::rar, unicode);
    Check(name && name.archive.entries[0].path == "\xe6\x97\xa5\xe6\x9c\xac/\xf0\x9f\x98\x80", "unicode name");
    setenv("TZ", "Asia/Kolkata", 1);
    tzset();
    for (const char* locale : {"C", "C.UTF-8", "POSIX"}) {
        std::setlocale(LC_ALL, locale);
        for (const auto format : formats) Check(Listing(la::Read(format, la::SampleArchive(format)).archive) == before[format], "result depends on the environment");
        const auto again = la::Read(Format::rar, unicode);
        Check(again && again.archive.entries[0].path == name.archive.entries[0].path, "name depends on the locale");
    }
    std::setlocale(LC_ALL, "C");
}

void Registry() {
    registry::Registry target;
    arken_fmt_libarchive_register(target);
    arken_fmt_tar_register(target);
    const std::map<std::string, std::string> media = {{"rar", "application/vnd.rar"}, {"cab", "application/vnd.ms-cab-compressed"}, {"lha", "application/x-lzh-compressed"},
        {"cpio", "application/x-cpio"}, {"ar", "application/x-archive"}, {"iso", "application/x-iso9660-image"}};
    for (const auto& [id, type] : media) {
        const auto* info = target.format(id);
        Check(info && info->mediaType == type && info->family == "archive", id + ": registration");
        Check(target.canConvert(id, "tar") && !target.canConvert("tar", id), id + ": must be read only");
    }
    Check(target.formatForFileName("X.LZH") == target.format("lha") && target.formatForFileName("libm.a") == target.format("ar"), "extensions");
    for (const auto& sample : target.samples()) {
        if (sample.format == "tar") continue;
        Check(target.format(sample.format)->sniff(sample.bytes), sample.format + ": sniff");
        const auto converted = target.convert(sample.format, "tar", sample.bytes);
        Check(bool(converted) && !converted.report.empty(), sample.format + ": sample does not convert");
        Format format{};
        Check(Find(sample.format, format), "sample format");
        Check(Listing(arken::fmt::tar::TarRead(converted.bytes).archive) == Listing(la::Read(format, sample.bytes).archive), sample.format + ": tar differs");
        registry::Options options; options.set("password", "x");
        Check(target.convert(sample.format, "tar", sample.bytes, options).failure->code == "invalid_options", "unknown option accepted");
        registry::Limits limits; limits.maximumModelBytes = 64;
        Check(target.convert(sample.format, "tar", sample.bytes, {}, limits).failure->code == "model_limit", "registry model limit ignored");
        limits = {}; limits.maximumItems = 0;
        Check(target.convert(sample.format, "tar", sample.bytes, {}, limits).failure->code == "entry_limit", "registry item limit ignored");
    }
}

int List(const char* id, const char* path) {
    Format format{};
    if (!Find(id, format)) return 2;
    const auto read = la::Read(format, View(Load(path)));
    if (!read) {
        const auto failure = la::MakeFailure(read.error, read.entry);
        std::printf("%s: %s\n", failure.code.c_str(), failure.message.c_str());
        return 1;
    }
    std::fputs(Listing(read.archive).c_str(), stdout);
    std::fprintf(stderr, "# %s\n", ReportText(read.statistics).c_str());
    return 0;
}
}

// No arguments: every check. --list <format> <file>: the listing archive_oracle.py compares.
// --goldens: reprint tests/goldens.inc. --mutate <rounds>: a longer sweep.
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(la::revision).c_str()); return 0; }
    if (argc == 4 && !std::strcmp(argv[1], "--list")) return List(argv[2], argv[3]);
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--goldens")) { Upstream(true); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--mutate")) { Mutations(static_cast<unsigned>(std::atoi(argv[2]))); return 0; }
        const std::pair<const char*, std::function<void()>> groups[] = {{"samples", Samples}, {"cpio", CpioVariants}, {"ar", ArVariants}, {"rar", RarVariants},
            {"cab and lha", CabAndLha}, {"silent losses", SilentLosses}, {"upstream", [] { Upstream(false); }}, {"mutations", [] { Mutations(30000); }}, {"registry", Registry}, {"environment", Environment}};
        for (const auto& [name, run] : groups) {
            const auto start = std::clock();
            run();
            std::printf("%s: ok (%.1f s)\n", name, static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("libarchive format checks passed: %u\n", checks);
    return 0;
}
