#include "arken_fmt_bzip2_v1/bzip2.hpp"
#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace bz = arken::fmt::bzip2;
namespace tar = arken::fmt::tar;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using bz::Error;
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
std::uint32_t Crc32(const Buffer& bytes) { // the reflected (zlib) CRC the listing oracle uses
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
std::uint32_t BlockCrc(const Buffer& bytes) { // bzip2's most-significant-bit-first CRC, independent of the library
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b) << 24;
        for (int i = 0; i < 8; ++i) crc = (crc << 1) ^ (0x04c11db7u & (0u - (crc >> 31)));
    }
    return ~crc;
}
// 32 bits at a bit position, most significant first.
void PutBits32(Buffer& bytes, std::size_t bit, std::uint32_t value) {
    for (std::size_t i = 0; i < 32; ++i, ++bit) {
        const auto mask = static_cast<std::byte>(0x80u >> (bit % 8));
        if ((value >> (31 - i)) & 1) bytes[bit / 8] |= mask;
        else bytes[bit / 8] &= ~mask;
    }
}
std::uint32_t GetBits32(const Buffer& bytes, std::size_t bit) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 32; ++i, ++bit) value = (value << 1) | ((std::to_integer<unsigned>(bytes[bit / 8]) >> (7 - bit % 8)) & 1);
    return value;
}
const Buffer empty = ToBytes(std::string_view("BZh9\x17\x72\x45\x38\x50\x90\0\0\0\0", 14));
Buffer Noise(std::size_t size, unsigned alphabet) {
    Buffer out;
    std::uint32_t seed = 88172645u;
    for (std::size_t i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(static_cast<std::byte>((seed >> 16) % alphabet));
    }
    return out;
}
bz::DecompressResult Read(const Buffer& bytes, const bz::Limits& limits = {}) { return bz::Decompress(bytes, {}, limits); }
void Reject(const Buffer& bytes, Error error, const std::string& what, const bz::Limits& limits = {}) {
    const auto read = Read(bytes, limits);
    Check(read.error == error && read.bytes.empty() && read.streams == 0, what + ": " + std::string(bz::ErrorCode(read.error)));
}

void RoundTrips() {
    // Around the run-length boundaries, the output step and the level 1 block size.
    for (const std::size_t size : {0u, 1u, 3u, 4u, 5u, 255u, 259u, 260u, 65535u, 65536u, 65537u, 99980u, 99981u, 100000u, 400000u})
        for (const unsigned alphabet : {1u, 2u, 7u, 256u})
            for (int level = 1; level <= 9; level += size > 1000 ? 4 : 1) {
                const auto data = Noise(size, alphabet);
                const auto packed = bz::Compress(data, level);
                Check(bool(packed) && packed.bytes == bz::Compress(data, level).bytes, "compression failed or is not deterministic");
                Check(bz::LooksLikeBzip2(packed.bytes) && packed.bytes[3] == static_cast<std::byte>('0' + level), "level is not stored");
                const auto read = Read(packed.bytes);
                Check(bool(read) && read.bytes == data && read.streams == 1 && !read.zeroPaddingBytes && !read.trailingBytesIgnored, "round trip");
            }
    Check(bz::Compress({}).bytes == empty, "empty stream");
    for (const int level : {-1, 0, 10}) Check(bz::Compress({}, level).error == Error::invalid_option, "bad level accepted");
}
void Variants() {
    const std::string directory = std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/";
    const auto greeting = ToBytes("Hello from the bzip2 command.\n");
    const auto file = Load(directory + "greeting.txt.bz2");
    Check(Read(file).bytes == greeting, "bzip2 command fixture");
    Check(bz::Compress(greeting, 1).bytes == file, "output differs from the bzip2 command");

    // Several streams with different block sizes, empty ones included, and zero padding.
    auto joined = Join({empty, bz::Compress(ToBytes("one"), 1).bytes, empty, bz::Compress(ToBytes("two"), 9).bytes, bz::Compress(ToBytes("three"), 5).bytes});
    auto read = Read(joined);
    Check(bool(read) && read.bytes == ToBytes("onetwothree") && read.streams == 5, "streams");
    joined.resize(joined.size() + 512);
    read = Read(joined);
    Check(bool(read) && read.bytes == ToBytes("onetwothree") && read.zeroPaddingBytes == 512, "zero padding");

    // Several blocks in one stream: the stream CRC combines the block CRCs.
    const auto large = Noise(350000, 200);
    Check(Read(bz::Compress(large, 1).bytes).bytes == large, "multi-block stream");

    // Randomised blocks (written by bzip2 before 0.9.5). Setting the flag of an ordinary block
    // flips the low bit of the bytes that the format's fixed interval table selects: 619 - 2, then
    // 719 and 126 further on. The CRCs of the flipped data make the stream valid.
    auto flipped = Noise(1400, 200);
    auto randomised = bz::Compress(flipped).bytes;
    const auto crc = GetBits32(randomised, 80);
    Check(crc == BlockCrc(flipped), "block CRC");
    for (const std::size_t at : {std::size_t{617}, std::size_t{1337}}) flipped[at] ^= std::byte{1};
    randomised[14] |= std::byte{0x80};
    Reject(randomised, Error::corrupt_data, "randomised block with the old checksum");
    PutBits32(randomised, 80, BlockCrc(flipped));
    // The stream CRC sits in the last bits, before up to seven padding bits.
    bool placed = false;
    for (std::size_t pad = 0; pad < 8 && !placed; ++pad) {
        const auto bit = randomised.size() * 8 - pad - 32;
        if (GetBits32(randomised, bit) != crc) continue;
        PutBits32(randomised, bit, BlockCrc(flipped));
        placed = true;
    }
    Check(placed, "stream CRC not found");
    read = Read(randomised);
    Check(bool(read) && read.bytes == flipped, "randomised block: " + std::string(bz::ErrorCode(read.error)));
}
void Rejections() {
    const auto good = bz::Compress(ToBytes("payload payload payload")).bytes;
    const auto patched = [&](std::size_t at, unsigned flip) {
        auto bytes = good;
        bytes[at] ^= static_cast<std::byte>(flip);
        return bytes;
    };
    Reject({}, Error::not_bzip2, "empty");
    Reject(ToBytes("plain text"), Error::not_bzip2, "text");
    Reject(ToBytes("BZip"), Error::not_bzip2, "BZip");
    Reject(ToBytes("BZh0aaaaaaaaaaaaaa"), Error::not_bzip2, "level 0");
    Reject(ToBytes("BZ0aaaaaaaaaaaaaaa"), Error::unsupported_version, "bzip 1");
    Reject(ToBytes("BZh9 not a stream"), Error::corrupt_data, "header only");
    Reject(patched(5, 1), Error::corrupt_data, "block marker");
    Reject(patched(10, 1), Error::corrupt_data, "block CRC");
    Reject(patched(good.size() - 2, 0x10), Error::corrupt_data, "stream CRC");
    auto crc = empty;
    crc[13] = std::byte{1};
    Reject(crc, Error::corrupt_data, "CRC of an empty stream");
    Reject(Join({good, patched(10, 1)}), Error::corrupt_data, "bad second stream");

    // After the last stream.
    const auto garbage = Join({good, ToBytes("trailing")});
    Reject(garbage, Error::trailing_data, "trailing data");
    Reject(Join({good, Buffer(3), good}), Error::trailing_data, "stream after padding");
    for (const char* part : {"B", "BZ", "BZh"}) Reject(Join({good, ToBytes(part)}), Error::truncated, "part of a header");
    bz::DecompressOptions options;
    options.ignoreTrailingData = true;
    auto read = bz::Decompress(garbage, options);
    Check(bool(read) && read.bytes == Read(good).bytes && read.trailingBytesIgnored == 8 && read.zeroPaddingBytes == 0, "ignored trailing data");
    read = bz::Decompress(Join({good, Buffer(3), good}), options);
    Check(bool(read) && read.streams == 1 && read.trailingBytesIgnored == 3 + good.size(), "stream after padding is trailing data");
    Check(bz::Decompress(Join({good, patched(10, 1)}), options).error == Error::corrupt_data, "a bad stream is not trailing data");
    Check(bz::Decompress(ToBytes("trailing"), options).error == Error::not_bzip2, "no stream at all");
}
void Bounds() {
    // 64 MiB of zeros in two blocks and under 100 bytes. The second block is broken: reaching the
    // budget first proves that expansion stops there and does not run to the end.
    const Buffer zeros(64u << 20);
    const auto bomb = bz::Compress(zeros).bytes;
    Check(bomb.size() < 200, "bomb is not a bomb");
    auto broken = bomb;
    broken[broken.size() - 2] ^= std::byte{0x20};
    Reject(broken, Error::corrupt_data, "broken end");
    bz::Limits limits;
    limits.maximumExpandedBytes = 10u << 20;
    Reject(broken, Error::expansion_limit, "early stop", limits);
    limits.maximumExpandedBytes = zeros.size();
    Check(Read(bomb, limits).bytes.size() == zeros.size(), "expansion at its limit");
    limits.maximumExpandedBytes = zeros.size() - 1;
    Reject(bomb, Error::expansion_limit, "expansion limit", limits);
    limits.maximumExpandedBytes = 0;
    Reject(bomb, Error::expansion_limit, "zero expansion limit", limits);
    Check(bool(Read(empty, limits)), "empty stream within a zero budget");
    // The budget is a total over streams.
    const auto one = bz::Compress(ToBytes("12345")).bytes;
    const auto pair = Join({one, one});
    limits.maximumExpandedBytes = 10;
    Check(bool(Read(pair, limits)), "two streams at the limit");
    limits.maximumExpandedBytes = 9;
    Reject(pair, Error::expansion_limit, "two streams above the limit", limits);
    limits = {};
    limits.maximumStreams = 2;
    Check(bool(Read(pair, limits)), "streams at the limit");
    limits.maximumStreams = 1;
    Reject(pair, Error::stream_limit, "stream limit", limits);
    limits = {};
    limits.maximumSourceBytes = pair.size();
    Check(bool(Read(pair, limits)), "source at the limit");
    --limits.maximumSourceBytes;
    Reject(pair, Error::source_limit, "source limit", limits);
    limits = {};
    for (const auto& data : {Buffer{}, Noise(200000, 256)}) {
        limits.maximumOutputBytes = bz::Compress(data).bytes.size();
        Check(bool(bz::Compress(data, 9, limits)), "output at its limit");
        --limits.maximumOutputBytes;
        Check(bz::Compress(data, 9, limits).error == Error::output_limit, "output limit");
    }
    // Very many tiny streams stay cheap.
    Buffer many;
    for (int i = 0; i < 200000; ++i) many.insert(many.end(), empty.begin(), empty.end());
    Check(Read(many).streams == 200000, "many streams");
}
void Sweeps() {
    const auto first = bz::Compress(Noise(3000, 9)).bytes;
    const auto good = Join({first, bz::Compress(ToBytes("second"), 1).bytes});
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto read = Read(Buffer(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
        Check(bool(read) == (cut == first.size()), "truncation at " + std::to_string(cut));
        Check(read || read.error == (cut == 0 ? Error::not_bzip2 : Error::truncated), "truncation error at " + std::to_string(cut) + ": " + std::string(bz::ErrorCode(read.error)));
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    unsigned valid = 0;
    std::vector<unsigned> seen(16);
    bz::Limits limits;
    limits.maximumExpandedBytes = 1u << 20;
    bz::DecompressOptions options;
    for (int round = 0; round < 40000; ++round) {
        auto bytes = good;
        options.ignoreTrailingData = round % 4 == 3;
        for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i) bytes[next() % (round % 2 ? 60 : bytes.size())] = static_cast<std::byte>(next());
        const auto read = bz::Decompress(bytes, options, limits);
        ++checks;
        ++seen.at(static_cast<std::size_t>(read.error));
        // The checksums leave no room for a changed payload.
        if (read) {
            ++valid;
            if (read.bytes != Read(good).bytes && read.bytes != Read(first).bytes) throw std::runtime_error("mutation changed the data");
        } else if (!read.bytes.empty()) throw std::runtime_error("failure with data");
    }
    Check(valid > 50 && valid < 20000 && seen[static_cast<std::size_t>(Error::corrupt_data)] > 20000, "mutations are not informative: " + std::to_string(valid));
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
    arken_fmt_bzip2_register(formats);
    arken_fmt_tar_register(formats);
    const auto* info = formats.format("bzip2");
    for (const char* name : {"a.bz2", "a.TBZ2", "a.tbz", "a.tar.bz2"}) Check(formats.formatForFileName(name) == info, name);
    Check(!info->sniff(ToBytes("BZh9 some ordinary text")) && !info->sniff(ToBytes("BZh")) && info->sniff(empty), "sniff");
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "bzip2") continue;
        ++samples;
        Check(info->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("bzip2", "bzip2", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/x-bzip2", "sample route " + sample.name);
        const auto unpacked = formats.convert("bzip2", "tar", sample.bytes);
        Check(bool(unpacked) && bool(tar::TarRead(unpacked.bytes)), "bzip2 to tar");
        const auto packed = formats.convert("tar", "bzip2", unpacked.bytes);
        Check(bool(packed) && !packed.bytes.empty(), "tar to bzip2");
    }
    Check(samples == 2, "samples missing");

    const auto fixture = formats.convert("bzip2", "tar", Load(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/gnu.tar.bz2"));
    Check(bool(fixture), "GNU tar fixture");
    const auto entries = tar::TarRead(fixture.bytes).archive.entries;
    Check(entries.size() == 3 && entries[1].path == "docs/hi.txt" && entries[1].data == ToBytes("hi\n") && entries[2].linkTarget == "docs/hi.txt"
        && Value(fixture.report, "payload") == "tar", "GNU tar fixture entries");

    // One file: bare stream; name, directory, mode and time are not carried and that is reported.
    models::Archive one;
    one.entries = {File("dir/one.txt", "one")};
    const auto single = tar::TarWrite(one).bytes;
    auto made = formats.convert("tar", "bzip2", single);
    Check(bool(made) && Read(made.bytes).bytes == ToBytes("one") && Value(made.report, "payload_written") == "file"
        && Value(made.report, "file_name_dropped") == "true" && Value(made.report, "entry_metadata_dropped") == "true", "one-file archive");
    registry::Options options;
    options.set("level", "3");
    options.set("container", "tar");
    made = formats.convert("tar", "bzip2", single, options);
    Check(bool(made) && made.bytes[3] == std::byte{'3'} && Read(made.bytes).bytes == single && Value(made.report, "payload_written") == "tar"
        && Value(made.report, "file_name_dropped").empty(), "container=tar, level=3");
    const auto back = formats.convert("bzip2", "tar", made.bytes);
    Check(bool(back) && back.bytes == single && Value(back.report, "payload") == "tar" && Value(back.report, "files") == "1", "tar payload expands");
    options = {};
    options.set("expand_tar", "false");
    const auto kept = formats.convert("bzip2", "tar", made.bytes, options);
    Check(bool(kept) && tar::TarRead(kept.bytes).archive.entries[0].data == single && tar::TarRead(kept.bytes).archive.entries[0].path == "data", "expand_tar=false");
    options = {};
    const auto garbage = Join({made.bytes, ToBytes("xyz")});
    Check(formats.convert("bzip2", "tar", garbage).failure->code == "trailing_data", "trailing data");
    options.set("ignore_trailing_data", "true");
    const auto ignored = formats.convert("bzip2", "tar", garbage, options);
    Check(bool(ignored) && ignored.bytes == single && Value(ignored.report, "compressed_trailing_bytes_ignored") == "3", "ignore_trailing_data=true");
    for (const auto& [name, value] : {std::pair{"level", "0"}, std::pair{"level", "10"}, std::pair{"level", "x"}, std::pair{"container", "zip"}, std::pair{"other", "1"}}) {
        options = {};
        options.set(name, value);
        Check(formats.convert("tar", "bzip2", single, options).failure->code == "invalid_options", std::string("bad option ") + name);
    }
    for (const char* name : {"expand_tar", "ignore_trailing_data"}) {
        options = {};
        options.set(name, "1");
        Check(formats.convert("bzip2", "tar", made.bytes, options).failure->code == "invalid_options", std::string("bad ") + name);
    }

    // Tar payloads are bounded by the model budget, not by the compressed source budget.
    models::Archive wide;
    wide.entries = {File("a", std::string(100000, 'a')), File("b", "b")};
    const auto packed = bz::Compress(tar::TarWrite(wide).bytes).bytes;
    registry::Limits limits;
    limits.maximumSourceBytes = packed.size();
    Check(bool(formats.convert("bzip2", "tar", packed, {}, limits)), "payload larger than the source limit");
    const auto truncatedTar = bz::Compress(std::span(single).first(600)).bytes;
    Check(formats.convert("bzip2", "tar", truncatedTar).failure->code == "truncated", "truncated tar payload accepted");
    limits = {};
    limits.maximumModelBytes = 10u << 20;
    Check(formats.convert("bzip2", "bzip2", bz::Compress(Buffer((10u << 20) + 1)).bytes, {}, limits).failure->code == "model_limit", "registry expansion limit");
    Check(bool(formats.convert("bzip2", "bzip2", bz::Compress(Buffer(10u << 20)).bytes, {}, limits)), "registry expansion at its limit");
}

// Oracle modes for bzip2_oracle.py.
int Expand(const std::string& path, const std::string& to, bool ignoreTrailing) {
    bz::DecompressOptions options;
    options.ignoreTrailingData = ignoreTrailing;
    const auto read = bz::Decompress(Load(path), options);
    if (!read) { std::printf("%s\n", std::string(bz::ErrorCode(read.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(read.bytes.data()), static_cast<std::streamsize>(read.bytes.size()));
    std::printf("streams %llu\n", static_cast<unsigned long long>(read.streams));
    return 0;
}
int Pack(const std::string& path, const std::string& to, const std::string& level) {
    const auto written = bz::Compress(Load(path), std::stoi(level));
    if (!written) { std::printf("%s\n", std::string(bz::ErrorCode(written.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
int List(const std::string& path) {
    auto stream = bz::Decompress(Load(path));
    if (!stream) { std::printf("%s\n", std::string(bz::ErrorCode(stream.error)).c_str()); return 1; }
    const auto read = tar::StreamToArchive(std::move(stream.bytes));
    if (!read) { std::printf("%s\n", std::string(tar::ErrorCode(read.error)).c_str()); return 1; }
    for (const auto& e : read.archive.entries)
        std::printf("%s\t%o\t%lld\t%zu\t%08x\t%s\t%s\n", e.kind == Kind::file ? "file" : e.kind == Kind::directory ? "directory" : "symlink", e.mode,
            static_cast<long long>(e.modifiedUnixSeconds), e.data.size(), Crc32(e.data), e.path.c_str(), e.linkTarget.c_str());
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(bz::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--list")) return List(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--expand")) return Expand(argv[2], argv[3], false);
        if (argc == 4 && !std::strcmp(argv[1], "--expand-ignore-trailing")) return Expand(argv[2], argv[3], true);
        if (argc == 5 && !std::strcmp(argv[1], "--compress")) return Pack(argv[2], argv[3], argv[4]);
        RoundTrips(); Variants(); Rejections(); Bounds(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("bzip2 format checks passed: %u\n", checks);
    return 0;
}
