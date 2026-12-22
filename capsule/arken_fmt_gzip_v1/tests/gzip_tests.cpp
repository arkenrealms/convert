#include "arken_fmt_gzip_v1/gzip.hpp"
#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace gz = arken::fmt::gzip;
namespace tar = arken::fmt::tar;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using gz::Error;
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
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
std::uint32_t Crc32(const Buffer& bytes) { // independent of zlib
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
void Put32(Buffer& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
}
// A hand-built member holding one stored DEFLATE block; `fields` follows the ten fixed bytes.
Buffer Member(std::string_view data, unsigned flags = 0, std::string_view fields = {}, std::uint32_t time = 0) {
    Buffer out = {std::byte{0x1f}, std::byte{0x8b}, std::byte{8}, static_cast<std::byte>(flags)};
    Put32(out, time);
    out.push_back(std::byte{0});
    out.push_back(std::byte{3});
    for (const char c : fields) out.push_back(static_cast<std::byte>(c));
    if (flags & 2) {
        const auto crc = Crc32(out);
        out.push_back(static_cast<std::byte>(crc & 0xff));
        out.push_back(static_cast<std::byte>((crc >> 8) & 0xff));
    }
    const auto size = static_cast<unsigned>(data.size());
    for (const unsigned value : {1u, size & 0xff, size >> 8, ~size & 0xff, (~size >> 8) & 0xff}) out.push_back(static_cast<std::byte>(value));
    const auto body = ToBytes(data);
    out.insert(out.end(), body.begin(), body.end());
    Put32(out, Crc32(body));
    Put32(out, size);
    return out;
}
void Reject(const Buffer& bytes, Error error, const std::string& what, const gz::Limits& limits = {}) {
    const auto read = gz::Decompress(bytes, limits);
    Check(read.error == error && read.bytes.empty() && read.members == 0, what + ": " + std::string(gz::ErrorCode(read.error)));
}
Buffer Noise(std::size_t size, unsigned alphabet) {
    Buffer out;
    std::uint32_t seed = 88172645u;
    for (std::size_t i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(static_cast<std::byte>((seed >> 16) % alphabet));
    }
    return out;
}

void RoundTrips() {
    for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{65535}, std::size_t{65536}, std::size_t{65537}, std::size_t{400000}})
        for (const unsigned alphabet : {1u, 7u, 256u})
            for (int level = 0; level <= 9; ++level) {
                const auto data = Noise(size, alphabet);
                gz::CompressOptions options;
                options.level = level;
                if (level % 2) options.name = "n\xc3\xa4me";
                const auto packed = gz::Compress(data, options);
                Check(bool(packed) && packed.bytes == gz::Compress(data, options).bytes, "compression failed or is not deterministic");
                Check(std::all_of(packed.bytes.begin() + 4, packed.bytes.begin() + 8, [](std::byte b) { return b == std::byte{0}; }), "time is not zero");
                const auto read = gz::Decompress(packed.bytes);
                Check(bool(read) && read.bytes == data && read.name == options.name && !read.modified && read.members == 1, "round trip");
            }
    gz::CompressOptions bad;
    bad.level = 10;
    Check(gz::Compress({}, bad).error == Error::invalid_option, "level 10 accepted");
    bad.level = -1;
    Check(gz::Compress({}, bad).error == Error::invalid_option, "level -1 accepted");
    bad = {};
    bad.name = std::string("a\0b", 3);
    Check(gz::Compress({}, bad).error == Error::invalid_option, "NUL in the name accepted");
}
void Variants() {
    // Every header field, header CRC, several members, zero padding.
    const auto full = Member("one", 2 | 4 | 8 | 16, std::string_view("\x03\0xyzname.txt\0a comment\0", 24), 1700000000);
    auto read = gz::Decompress(Join({full, Member("two", 8, std::string_view("later\0", 6)), Member(""), Member("three", 1), Buffer(700)}));
    Check(bool(read) && read.bytes == ToBytes("onetwothree") && read.members == 4 && read.name == "name.txt" && read.modified == 1700000000, "members");
    Check(read.commentsDropped == 1 && read.extraFieldsDropped == 1 && read.laterNamesDropped == 1 && read.zeroPaddingBytes == 700, "dropped counts");
    Check(gz::Decompress(Member("x", 8, std::string_view("\xe9t\xe9\0", 4))).name == "\xc3\xa9t\xc3\xa9", "Latin-1 name");
    Check(gz::Decompress(Member("x", 8, std::string_view("\xc3\xa9\0", 3))).name == "\xc3\xa9", "UTF-8 name");
    // Written by GNU gzip 1.12 -9 from a file named "greeting.txt" with time 1600000000.
    const auto fixture = Load(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/greeting.txt.gz");
    read = gz::Decompress(fixture);
    std::string expected;
    for (int i = 0; i < 100; ++i) expected += "hello hello gzip\n";
    Check(bool(read) && read.bytes == ToBytes(expected) && read.name == "greeting.txt" && read.modified == 1600000000, "GNU gzip fixture");
}
void Rejections() {
    const auto good = Member("payload");
    const auto patched = [&](std::size_t at, unsigned value) {
        auto bytes = good;
        bytes[at] = static_cast<std::byte>(value);
        return bytes;
    };
    Reject({}, Error::not_gzip, "empty");
    Reject(ToBytes("plain text"), Error::not_gzip, "text");
    Reject(patched(2, 9), Error::unsupported_method, "method 9");
    for (const unsigned flag : {0x20u, 0x40u, 0x80u}) Reject(patched(3, flag), Error::reserved_flags, "reserved flag");
    Reject(patched(10, 7), Error::invalid_deflate_data, "reserved block type");
    Reject(patched(13, 0), Error::invalid_deflate_data, "stored length complement");
    Reject(patched(15, 'P'), Error::crc_mismatch, "changed data");
    Reject(patched(good.size() - 8, 0xaa), Error::crc_mismatch, "changed CRC");
    Reject(patched(good.size() - 1, 1), Error::size_mismatch, "changed length");
    auto header = Member("x", 2 | 8, std::string_view("n\0", 2));
    header[10] = std::byte{'m'};
    Reject(header, Error::header_crc_mismatch, "header CRC");
    Reject(Join({good, ToBytes("trailing")}), Error::trailing_data, "trailing data");
    Reject(Join({good, Buffer(3), good}), Error::trailing_data, "member after padding");
    Reject(Join({good, ToBytes("\x1fz")}), Error::trailing_data, "half a magic number");
    Reject(Join({good, patched(3, 0x80)}), Error::reserved_flags, "bad second member");
}
void Bounds() {
    // 32 MiB of zeros in about 32 KiB: stopped by the budget, not by memory.
    const Buffer zeros(32u << 20);
    const auto bomb = gz::Compress(zeros).bytes;
    Check(bomb.size() < 40000, "bomb is not a bomb");
    gz::Limits limits;
    limits.maximumExpandedBytes = zeros.size();
    Check(gz::Decompress(bomb, limits).bytes.size() == zeros.size(), "expansion at its limit");
    limits.maximumExpandedBytes = zeros.size() - 1;
    Reject(bomb, Error::expansion_limit, "expansion limit", limits);
    limits.maximumExpandedBytes = 0;
    Reject(bomb, Error::expansion_limit, "zero expansion limit", limits);
    // The budget is a total over members.
    const auto pair = Join({Member("12345"), Member("12345")});
    limits.maximumExpandedBytes = 10;
    Check(bool(gz::Decompress(pair, limits)), "two members at the limit");
    limits.maximumExpandedBytes = 9;
    Reject(pair, Error::expansion_limit, "two members above the limit", limits);
    limits = {};
    limits.maximumMembers = 2;
    Check(bool(gz::Decompress(pair, limits)), "members at the limit");
    limits.maximumMembers = 1;
    Reject(pair, Error::member_limit, "member limit", limits);
    limits = {};
    limits.maximumSourceBytes = pair.size() - 1;
    Reject(pair, Error::source_limit, "source limit", limits);
    limits = {};
    for (const auto& data : {Buffer{}, Noise(200000, 256)}) {
        limits.maximumOutputBytes = gz::Compress(data).bytes.size();
        Check(bool(gz::Compress(data, {}, limits)), "output at its limit");
        --limits.maximumOutputBytes;
        Check(gz::Compress(data, {}, limits).error == Error::output_limit, "output limit");
    }
}
void Sweeps() {
    gz::CompressOptions named;
    named.name = "sweep";
    const auto first = gz::Compress(Noise(3000, 9), named).bytes;
    const auto good = Join({first, Member("second", 2 | 4 | 16, std::string_view("\x02\0abnote\0", 9))});
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto read = gz::Decompress(std::span(good).first(cut));
        Check(bool(read) == (cut == first.size()), "truncation at " + std::to_string(cut));
        Check(read || read.error == (cut < 2 ? Error::not_gzip : Error::truncated), "truncation error at " + std::to_string(cut) + ": " + std::string(gz::ErrorCode(read.error)));
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    unsigned valid = 0;
    gz::Limits limits;
    limits.maximumExpandedBytes = 1u << 20;
    for (int round = 0; round < 40000; ++round) {
        auto bytes = good;
        for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i) bytes[next() % (round % 2 ? 40 : bytes.size())] = static_cast<std::byte>(next());
        const auto read = gz::Decompress(bytes, limits);
        ++checks;
        if (read) ++valid;
        else if (!read.bytes.empty()) throw std::runtime_error("failure with data");
    }
    Check(valid > 100 && valid < 20000, "mutations are not informative: " + std::to_string(valid));
}
models::ArchiveEntry File(std::string path, std::string_view data) {
    models::ArchiveEntry entry;
    entry.path = std::move(path);
    entry.mode = 0640;
    entry.hasModified = true;
    entry.modifiedUnixSeconds = 1700000000;
    entry.data = ToBytes(data);
    return entry;
}
std::string Value(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_gzip_register(formats);
    arken_fmt_tar_register(formats);
    for (const char* name : {"a.gz", "a.TGZ", "a.tar.gz"}) Check(formats.formatForFileName(name) == formats.format("gzip"), name);
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "gzip") continue;
        ++samples;
        Check(formats.format("gzip")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("gzip", "gzip", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/gzip", "sample route " + sample.name);
        const auto unpacked = formats.convert("gzip", "tar", sample.bytes);
        Check(bool(unpacked) && bool(tar::TarRead(unpacked.bytes)), "gzip to tar");
        const auto packed = formats.convert("tar", "gzip", unpacked.bytes);
        Check(bool(packed) && !packed.bytes.empty(), "tar to gzip");
    }
    Check(samples == 2, "samples missing");

    // One file: bare stream; the name travels, directory, mode and time do not and that is reported.
    models::Archive one;
    one.entries = {File("dir/one.txt", "one")};
    const auto single = tar::TarWrite(one).bytes;
    auto made = formats.convert("tar", "gzip", single);
    Check(bool(made) && gz::Decompress(made.bytes).bytes == ToBytes("one") && gz::Decompress(made.bytes).name == "one.txt"
        && Value(made.report, "payload_written") == "file" && Value(made.report, "entry_metadata_dropped") == "true", "one-file archive");
    registry::Options options;
    options.set("store_name", "false");
    options.set("level", "9");
    made = formats.convert("tar", "gzip", single, options);
    Check(bool(made) && gz::Decompress(made.bytes).name.empty(), "store_name=false");
    options = {};
    options.set("container", "tar");
    made = formats.convert("tar", "gzip", single, options);
    Check(bool(made) && gz::Decompress(made.bytes).bytes == single && Value(made.report, "payload_written") == "tar", "container=tar");
    const auto back = formats.convert("gzip", "tar", made.bytes);
    Check(bool(back) && back.bytes == single && Value(back.report, "payload") == "tar" && Value(back.report, "files") == "1", "tar payload expands");
    options = {};
    options.set("expand_tar", "false");
    const auto kept = formats.convert("gzip", "tar", made.bytes, options);
    Check(bool(kept) && tar::TarRead(kept.bytes).archive.entries[0].data == single && tar::TarRead(kept.bytes).archive.entries[0].path == "data", "expand_tar=false");
    for (const auto& [name, value] : {std::pair{"level", "10"}, std::pair{"level", "x"}, std::pair{"store_name", "yes"}, std::pair{"container", "zip"}, std::pair{"other", "1"}}) {
        options = {};
        options.set(name, value);
        Check(formats.convert("tar", "gzip", single, options).failure->code == "invalid_options", std::string("bad option ") + name);
    }
    options = {};
    options.set("expand_tar", "1");
    Check(formats.convert("gzip", "tar", made.bytes, options).failure->code == "invalid_options", "bad expand_tar");

    // Stored names never escape the model's rules; unsafe tar payloads are refused.
    const auto named = formats.convert("gzip", "tar", Member("x", 8, std::string_view("../../etc/x\0", 12)));
    Check(bool(named) && tar::TarRead(named.bytes).archive.entries[0].path == "data" && Value(named.report, "stored_name_ignored") == "true", "unsafe stored name");
    const auto truncatedTar = gz::Compress(std::span(single).first(600)).bytes;
    Check(formats.convert("gzip", "tar", truncatedTar).failure->code == "truncated", "truncated tar payload accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 1u << 20;
    Check(formats.convert("gzip", "gzip", gz::Compress(Buffer((1u << 20) + 1)).bytes, {}, limits).failure->code == "model_limit", "registry expansion limit");
}

// Oracle modes for arken_fmt_tar_v1/tests/archive_oracle.py.
tar::StreamArchive ReadFile(const std::string& path, std::string& error) {
    auto stream = gz::Decompress(Load(path));
    tar::StreamArchive archive;
    if (!stream) error = gz::ErrorCode(stream.error);
    else {
        archive = tar::StreamToArchive(std::move(stream.bytes), stream.name, stream.modified);
        if (!archive) error = std::string(tar::ErrorCode(archive.error)) + ": entry " + std::to_string(archive.entry);
    }
    return archive;
}
int List(const std::string& path) {
    std::string error;
    const auto read = ReadFile(path, error);
    if (!error.empty()) { std::printf("%s\n", error.c_str()); return 1; }
    for (const auto& e : read.archive.entries)
        std::printf("%s\t%o\t%s\t%zu\t%08x\t%s\t%s\n", e.kind == Kind::file ? "file" : e.kind == Kind::directory ? "directory" : "symlink", e.mode,
            e.hasModified ? std::to_string(e.modifiedUnixSeconds).c_str() : "-", e.data.size(), e.kind == Kind::file ? Crc32(e.data) : 0u, e.path.c_str(), e.linkTarget.c_str());
    return 0;
}
int Rewrite(const std::string& from, const std::string& to) {
    std::string error;
    const auto read = ReadFile(from, error);
    tar::Limits limits;
    limits.maximumOutputBytes = 1ull << 30;
    const auto payload = tar::ArchiveToStream(read.archive, false, limits);
    gz::CompressOptions options;
    options.name = payload.fileName;
    const auto written = gz::Compress(payload.payload, options);
    if (!error.empty() || !payload || !written) { std::printf("%s\n", std::string(gz::ErrorCode(written.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(gz::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--list")) return List(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--rewrite")) return Rewrite(argv[2], argv[3]);
        RoundTrips(); Variants(); Rejections(); Bounds(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("gzip format checks passed: %u\n", checks);
    return 0;
}
