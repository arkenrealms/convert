#include "arken_fmt_tar_v1/tar.hpp"
#include "arken_fmt_zstd_v1/zstd.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace zs = arken::fmt::zstd;
namespace tar = arken::fmt::tar;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using zs::Error;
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
Buffer Fixture(const char* name) { return Load(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/fixtures/" + name); }
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
void Put(Buffer& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
}
std::uint64_t Get(const Buffer& in, std::size_t at, unsigned bytes) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) value |= std::to_integer<std::uint64_t>(in[at + i]) << (8 * i);
    return value;
}
std::uint64_t Xxh64(const Buffer& in) { // seed 0, written from the specification, independent of the library
    constexpr std::uint64_t p1 = 11400714785074694791ull, p2 = 14029467366897019727ull, p3 = 1609587929392839161ull,
        p4 = 9650029242287828579ull, p5 = 2870177450012600261ull;
    const auto round = [&](std::uint64_t acc, std::uint64_t lane) { return std::rotl(acc + lane * p2, 31) * p1; };
    std::uint64_t hash = p5;
    std::size_t at = 0;
    if (in.size() >= 32) {
        std::uint64_t acc[4] = {p1 + p2, p2, 0, 0 - p1};
        for (; in.size() - at >= 32; at += 32)
            for (unsigned i = 0; i < 4; ++i) acc[i] = round(acc[i], Get(in, at + 8 * i, 8));
        hash = std::rotl(acc[0], 1) + std::rotl(acc[1], 7) + std::rotl(acc[2], 12) + std::rotl(acc[3], 18);
        for (const auto lane : acc) hash = (hash ^ round(0, lane)) * p1 + p4;
    }
    hash += in.size();
    for (; in.size() - at >= 8; at += 8) hash = std::rotl(hash ^ round(0, Get(in, at, 8)), 27) * p1 + p4;
    if (in.size() - at >= 4) {
        hash = std::rotl(hash ^ (Get(in, at, 4) * p1), 23) * p2 + p3;
        at += 4;
    }
    for (; at < in.size(); ++at) hash = std::rotl(hash ^ (Get(in, at, 1) * p5), 11) * p1;
    hash = (hash ^ (hash >> 33)) * p2;
    hash = (hash ^ (hash >> 29)) * p3;
    return hash ^ (hash >> 32);
}

// Hand-built frames, independent of the encoder.
constexpr std::uint32_t frameMagic = 0xFD2FB528u;
Buffer Block(unsigned type, std::string_view data, std::uint32_t size, bool last) {
    Buffer out;
    Put(out, (last ? 1u : 0u) | (type << 1) | (size << 3), 3);
    const auto body = ToBytes(data);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
Buffer Raw(std::string_view data, bool last = true) { return Block(0, data, static_cast<std::uint32_t>(data.size()), last); }
Buffer Rle(char value, std::uint32_t size, bool last = true) { return Block(1, std::string_view(&value, 1), size, last); }
// descriptor: size flag << 6 | single segment 0x20 | reserved 0x08 | checksum 0x04 | dictionary flag
Buffer Frame(unsigned descriptor, const Buffer& fields, const Buffer& blocks, const Buffer& content = {}) {
    Buffer out;
    Put(out, frameMagic, 4);
    Put(out, descriptor, 1);
    out = Join({out, fields, blocks});
    if (descriptor & 4) Put(out, Xxh64(content), 4);
    return out;
}
Buffer Field(std::uint64_t value, unsigned bytes) {
    Buffer out;
    Put(out, value, bytes);
    return out;
}
Buffer Window(unsigned log, unsigned mantissa = 0) { return Field(((log - 10) << 3) | mantissa, 1); }
Buffer Skippable(std::string_view data, unsigned variant = 0) { return Join({Field(0x184D2A50u + variant, 4), Field(data.size(), 4), ToBytes(data)}); }

void Reject(const Buffer& bytes, Error error, const std::string& what, const zs::Limits& limits = {}) {
    const auto read = zs::Decompress(bytes, limits);
    Check(read.error == error && read.bytes.empty() && read.frames == 0, what + ": " + std::string(zs::ErrorCode(read.error)));
}
Buffer Noise(std::size_t size, unsigned alphabet) {
    Buffer out;
    out.reserve(size);
    std::uint32_t seed = 88172645u;
    for (std::size_t i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(static_cast<std::byte>((seed >> 16) % alphabet));
    }
    return out;
}
Buffer Words(std::size_t size) { // compressible with sequences, literals and repeated offsets
    std::string out;
    std::uint32_t seed = 12345u;
    while (out.size() < size) {
        seed = seed * 1664525u + 1013904223u;
        out += "word" + std::to_string((seed >> 16) % 500) + (seed & 0x10000 ? " " : ", ");
    }
    return ToBytes(std::string_view(out).substr(0, size));
}
std::string Greeting() {
    std::string out;
    for (int i = 0; i < 100; ++i) out += "hello hello zstandard\n";
    return out;
}

void RoundTrips() {
    const auto exact = [](const Buffer& data, int level) {
        zs::CompressOptions options;
        options.level = level;
        const auto packed = zs::Compress(data, options);
        Check(bool(packed) && packed.bytes == zs::Compress(data, options).bytes, "compression failed or is not deterministic");
        // Header: checksum flag set, no dictionary, content size present; checksum is XXH64 of the content.
        const auto descriptor = std::to_integer<unsigned>(packed.bytes[4]);
        Check((descriptor & 0x0f) == 4 && (descriptor >> 6 || descriptor & 0x20), "frame descriptor");
        const unsigned sizeBytes = descriptor >> 6 ? 1u << (descriptor >> 6) : 1u;
        const auto stored = Get(packed.bytes, descriptor & 0x20 ? 5 : 6, sizeBytes) + (sizeBytes == 2 ? 256 : 0);
        Check(stored == data.size(), "content size field");
        Check(Get(packed.bytes, packed.bytes.size() - 4, 4) == (Xxh64(data) & 0xffffffffu), "checksum field");
        const auto read = zs::Decompress(packed.bytes);
        Check(bool(read) && read.bytes == data && read.frames == 1 && !read.framesWithoutChecksum && !read.skippableFrames, "round trip");
    };
    for (const std::size_t size : {0u, 1u, 255u, 256u, 65791u, 65792u, 131071u, 131072u, 131073u, 400000u})
        for (int level = 1; level <= 19; ++level) {
            exact(Words(size), level);
            if (level % 6 == 1) {
                exact(Noise(size, 1), level);
                exact(Noise(size, 7), level);
                exact(Noise(size, 256), level);
            }
        }
    for (const int level : {1, 3}) exact(Words((8u << 20) + 77), level); // larger than the level's window
    for (const int level : {-5, 0, 20, 22}) {
        zs::CompressOptions bad;
        bad.level = level;
        Check(zs::Compress({}, bad).error == Error::invalid_option, "level " + std::to_string(level) + " accepted");
    }
}
void Variants() {
    const auto reads = [](const Buffer& bytes, std::string_view expected, const std::string& what) {
        const auto read = zs::Decompress(bytes);
        Check(bool(read) && read.bytes == ToBytes(expected), what + ": " + std::string(zs::ErrorCode(read.error)));
        return read;
    };
    // Every content size width, with and without the single segment flag; unknown size; every block type.
    const auto abc = Raw("abc");
    reads(Frame(0x20, Field(3, 1), abc), "abc", "1-byte size");
    const std::string long300(300, 'x');
    reads(Frame(0x60, Field(300 - 256, 2), Rle('x', 300)), long300, "2-byte size, RLE");
    reads(Frame(0x40, Join({Window(10), Field(300 - 256, 2)}), Rle('x', 300)), long300, "2-byte size with window");
    reads(Frame(0xa0, Field(3, 4), abc), "abc", "4-byte size");
    reads(Frame(0x80, Join({Window(17), Field(3, 4)}), abc), "abc", "4-byte size with window");
    reads(Frame(0xe0, Field(3, 8), abc), "abc", "8-byte size");
    reads(Frame(0xc0, Join({Window(17), Field(3, 8)}), abc), "abc", "8-byte size with window");
    reads(Frame(0x00, Window(10), Join({Raw("ab", false), Raw("", false), Rle('c', 2, false), Raw("")})), "abcc", "unknown size, several blocks");
    reads(Frame(0x10, Window(10), abc), "abc", "unused descriptor bit"); // the format says decoders ignore it
    reads(Frame(0x20, Field(0, 1), Raw("")), "", "empty content");
    reads(Frame(0x24, Field(3, 1), abc, ToBytes("abc")), "abc", "checksum");
    for (unsigned width = 1; width <= 3; ++width) // a dictionary id field holding zero means no dictionary
        reads(Frame(0x20 | width, Join({Field(0, 1u << (width - 1)), Field(3, 1)}), abc), "abc", "zero dictionary id");
    // Frames of every kind in sequence.
    const auto read = reads(Join({Skippable("note", 0), Frame(0x24, Field(3, 1), abc, ToBytes("abc")), Skippable("", 7), Frame(0x20, Field(0, 1), Raw("")),
        zs::Compress(ToBytes("more")).bytes, Skippable("12345", 15)}), "abcmore", "frames");
    Check(read.frames == 3 && read.framesWithoutChecksum == 1 && read.skippableFrames == 3 && read.skippableBytes == 9, "frame counts");

    // Files written by other software (tests/fixtures/make.sh).
    auto other = reads(Fixture("cli-file.zst"), Greeting(), "zstd -19");
    Check(other.frames == 1 && !other.framesWithoutChecksum, "zstd -19 counts");
    other = reads(Fixture("cli-pipe-long27.zst"), Greeting(), "zstd --long=27 --no-check from a pipe");
    Check(other.framesWithoutChecksum == 1, "no checksum");
    other = reads(Fixture("pzstd.zst"), Greeting(), "pzstd");
    Check(other.frames >= 1 && other.skippableFrames == other.frames && other.skippableBytes == 4 * other.frames, "pzstd counts");
    reads(Fixture("python-flushed.zst"), Greeting(), "python-zstandard with a flush");

    Check(zs::LooksLikeZstd(Fixture("pzstd.zst")) && zs::LooksLikeZstd(Join({Skippable("ab", 3), Skippable(""), Frame(0x20, Field(3, 1), abc)})), "sniff past skippable frames");
    for (const auto& bytes : {Buffer{}, ToBytes("(\xb5/"), ToBytes("text file"), Skippable("only"), Field(0x184D2A50u, 4), Join({Field(0x184D2A50u, 4), Field(0xffffffffu, 4)}), Join({Skippable("x"), ToBytes("text")})})
        Check(!zs::LooksLikeZstd(bytes), "sniff accepted something else");
}
void Rejections() {
    const auto good = Frame(0x24, Field(3, 1), Raw("abc"), ToBytes("abc"));
    const auto patched = [&](std::size_t at, unsigned value) {
        auto bytes = good;
        bytes[at] = static_cast<std::byte>(value);
        return bytes;
    };
    Reject({}, Error::not_zstd, "empty");
    Reject(ToBytes("plain text"), Error::not_zstd, "text");
    for (std::uint32_t version = 0xFD2FB522u; version <= 0xFD2FB527u; ++version) Reject(Join({Field(version, 4), Buffer(20)}), Error::legacy_format, "legacy");
    Reject(Join({Field(0x1EB52FFDu, 4), Buffer(20)}), Error::legacy_format, "legacy 0.1");
    Reject(Join({good, Field(0xFD2FB527u, 4), Buffer(20)}), Error::legacy_format, "legacy second frame");
    Reject(Join({Field(0xEC30A437u, 4), Buffer(20)}), Error::dictionary_file, "dictionary file");
    Reject(Fixture("dictionary-required.zst"), Error::dictionary_required, "dictionary frame");
    for (unsigned width = 1; width <= 3; ++width)
        Reject(Frame(0x20 | width, Join({Field(77, 1u << (width - 1)), Field(3, 1)}), Raw("abc")), Error::dictionary_required, "dictionary id");
    Reject(patched(4, 0x2c), Error::reserved_flags, "reserved descriptor bit");
    Reject(patched(6, 0x07 | (3 << 3)), Error::invalid_data, "reserved block type");
    Reject(patched(9, 'x'), Error::checksum_mismatch, "changed data");
    Reject(patched(good.size() - 1, std::to_integer<unsigned>(good.back()) ^ 1), Error::checksum_mismatch, "changed checksum");
    for (const unsigned size : {0u, 2u, 4u, 200u}) Reject(patched(5, size), Error::invalid_data, "wrong content size");
    Reject(Frame(0x00, Window(10), Rle('x', 1025)), Error::invalid_data, "block above the window");
    Reject(Frame(0x00, Window(20), Rle('x', (1u << 17) + 1)), Error::invalid_data, "block above 128 KiB");
    Reject(Frame(0x00, Window(20), Block(2, std::string_view("\x03\0\0\0\0", 5), 5, true)), Error::invalid_data, "repeated Huffman table without a first");
    Reject(Frame(0x00, Window(20), Block(2, std::string_view("\0\x01\0\0", 4), 4, true)), Error::invalid_data, "sequences without a bit stream");
    Reject(Skippable("only"), Error::no_data_frame, "skippable frames only");
    Reject(Join({good, ToBytes("trailing")}), Error::trailing_data, "trailing data");
    Reject(Join({good, Buffer(512)}), Error::trailing_data, "zero padding");
    for (const char* tail : {"\n", "(x", "(\xb5!", "Q*x"}) Reject(Join({good, ToBytes(tail)}), Error::trailing_data, "short trailing data");
    for (const char* tail : {"(", "(\xb5", "(\xb5/", "Q", "_*", "P*M"}) Reject(Join({good, ToBytes(tail)}), Error::truncated, "cut magic number");
    Reject(Join({good, Skippable("abcd"), patched(9, 'x')}), Error::checksum_mismatch, "bad second frame");
    auto cut = Skippable("abcd");
    cut.pop_back();
    Reject(Join({good, cut}), Error::truncated, "cut skippable frame");
}
void Bounds() {
    // 32 MiB of zeros in about 1 KiB: stopped by the budget, not by memory.
    const Buffer zeros(32u << 20);
    Buffer blocks;
    for (unsigned i = 0; i < 256; ++i) blocks = Join({blocks, Rle('\0', 1u << 17, i == 255)});
    zs::Limits limits;
    for (const auto& bomb : {zs::Compress(zeros).bytes, Frame(0x00, Window(17), blocks)}) { // size declared, size unknown
        Check(bomb.size() < 5000, "bomb is not a bomb");
        limits.maximumExpandedBytes = zeros.size();
        Check(zs::Decompress(bomb, limits).bytes == zeros, "expansion at its limit");
        for (const std::uint64_t maximum : {std::uint64_t(zeros.size() - 1), std::uint64_t{0}}) {
            limits.maximumExpandedBytes = maximum;
            Reject(bomb, Error::expansion_limit, "expansion limit", limits);
        }
    }
    limits = {};
    Reject(Frame(0xe0, Field(~std::uint64_t{2}, 8), Raw("abc")), Error::expansion_limit, "absurd content size");
    // The budget is a total over frames.
    const auto five = Frame(0x20, Field(5, 1), Raw("12345"));
    const auto pair = Join({five, Skippable("s"), five});
    limits.maximumExpandedBytes = 10;
    Check(bool(zs::Decompress(pair, limits)), "two frames at the limit");
    limits.maximumExpandedBytes = 9;
    Reject(pair, Error::expansion_limit, "two frames above the limit", limits);
    limits = {};
    limits.maximumFrames = 3;
    Check(bool(zs::Decompress(pair, limits)), "frames at the limit");
    limits.maximumFrames = 2;
    Reject(pair, Error::frame_limit, "frame limit", limits);
    limits = {};
    limits.maximumSourceBytes = pair.size();
    Check(bool(zs::Decompress(pair, limits)), "source at its limit");
    --limits.maximumSourceBytes;
    Reject(pair, Error::source_limit, "source limit", limits);

    // Window: exact boundary, mantissa included; a known content size caps what a frame needs.
    limits = {};
    limits.maximumWindowBytes = (1u << 20) + (3u << 17);
    Check(bool(zs::Decompress(Frame(0x00, Window(20, 3), Raw("abc")), limits)), "window at its limit");
    --limits.maximumWindowBytes;
    Reject(Frame(0x00, Window(20, 3), Raw("abc")), Error::window_limit, "window above its limit", limits);
    limits.maximumWindowBytes = 1024;
    Reject(Frame(0x00, Window(20), Raw("abc")), Error::window_limit, "window limit", limits);
    Check(bool(zs::Decompress(Frame(0x80, Join({Window(31), Field(3, 4)}), Raw("abc")), limits)), "2 GiB window with a tiny content size");
    Check(bool(zs::Decompress(Frame(0xa0, Field(1024, 4), Rle('x', 1024)), limits)), "single segment at the window limit");
    Reject(Frame(0xa0, Field(1025, 4), Rle('x', 1025)), Error::window_limit, "single segment above the window limit", limits);
    limits = {};
    Check(bool(zs::Decompress(Frame(0x00, Window(29), Raw("abc")), limits)), "512 MiB window");
    Reject(Frame(0x00, Window(29, 1), Raw("abc")), Error::window_limit, "576 MiB window", limits);
    Reject(Fixture("cli-pipe-long27.zst"), Error::window_limit, "zstd --long=27", [] { zs::Limits small; small.maximumWindowBytes = 1u << 26; return small; }());
    limits.maximumWindowBytes = ~std::uint64_t{0};
    for (const unsigned descriptor : {0x00u, 0x80u}) // beyond libzstd, whatever the limits say
        Reject(Frame(descriptor, descriptor ? Join({Field(0xff, 1), Field(3, 4)}) : Field(0xff, 1), Raw("abc")), Error::window_limit, "3.75 TiB window", limits);

    limits = {};
    for (const auto& data : {Buffer{}, Words(300000), Noise(200000, 256)}) {
        limits.maximumOutputBytes = zs::Compress(data).bytes.size();
        Check(bool(zs::Compress(data, {}, limits)), "output at its limit");
        --limits.maximumOutputBytes;
        Check(zs::Compress(data, {}, limits).error == Error::output_limit, "output limit");
    }
}
void Sweeps() {
    const auto first = zs::Compress(Words(6000)).bytes;
    const auto second = Join({first, Skippable("abcd")});
    const auto good = Join({second, Frame(0x44, Join({Window(10), Field(44, 2)}), Join({Raw("abc", false), Rle('z', 297)}), ToBytes("abc" + std::string(297, 'z'))),
        zs::Compress(Noise(3000, 9)).bytes});
    const auto third = second.size() + 8 + 6 + 4 + 4; // header, raw block, RLE block, checksum
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto read = zs::Decompress(std::span(good).first(cut));
        Check(bool(read) == (cut == first.size() || cut == second.size() || cut == third), "truncation at " + std::to_string(cut));
        Check(read || (read.error == (cut < 4 ? Error::not_zstd : Error::truncated) && read.bytes.empty()), "truncation error at " + std::to_string(cut) + ": " + std::string(zs::ErrorCode(read.error)));
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    zs::Limits limits;
    limits.maximumExpandedBytes = 1u << 20;
    limits.maximumWindowBytes = 1u << 20;
    // Without a checksum damage reaches the entropy and sequence decoders and may survive as valid data.
    auto bare = zs::Compress(Words(6000)).bytes;
    bare[4] &= std::byte{0xfb};
    bare.resize(bare.size() - 4);
    Check(zs::Decompress(bare, limits).bytes == Words(6000), "frame with the checksum removed");
    unsigned valid[2] = {};
    for (int round = 0; round < 60000; ++round) {
        const auto& base = round % 2 ? bare : good;
        auto bytes = base;
        for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i) bytes[next() % (round % 4 < 2 ? 200 : bytes.size())] = static_cast<std::byte>(next());
        if (round % 16 == 0) bytes.resize(next() % bytes.size());
        const auto read = zs::Decompress(bytes, limits);
        ++checks;
        if (read) ++valid[round % 2];
        else if (!read.bytes.empty()) throw std::runtime_error("failure with data");
    }
    Check(valid[0] > 20 && valid[0] < 15000 && valid[1] > 100, "mutations are not informative: " + std::to_string(valid[0]) + ", " + std::to_string(valid[1]));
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
    arken_fmt_zstd_register(formats);
    arken_fmt_tar_register(formats);
    for (const char* name : {"a.zst", "a.TZST", "a.tar.zst"}) Check(formats.formatForFileName(name) == formats.format("zstd"), name);
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "zstd") continue;
        ++samples;
        Check(formats.format("zstd")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("zstd", "zstd", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/zstd", "sample route " + sample.name);
        const auto unpacked = formats.convert("zstd", "tar", sample.bytes);
        Check(bool(unpacked) && bool(tar::TarRead(unpacked.bytes)), "zstd to tar");
        const auto packed = formats.convert("tar", "zstd", unpacked.bytes);
        Check(bool(packed) && !packed.bytes.empty(), "tar to zstd");
    }
    Check(samples == 2, "samples missing");

    // One file: bare stream; name, directory, mode and time do not travel and that is reported.
    models::Archive one;
    one.entries = {File("dir/one.txt", "one")};
    const auto single = tar::TarWrite(one).bytes;
    auto made = formats.convert("tar", "zstd", single);
    Check(bool(made) && zs::Decompress(made.bytes).bytes == ToBytes("one") && Value(made.report, "payload_written") == "file"
        && Value(made.report, "entry_metadata_dropped") == "true" && Value(made.report, "file_name_dropped") == "true", "one-file archive");
    registry::Options options;
    options.set("container", "tar");
    options.set("level", "19");
    made = formats.convert("tar", "zstd", single, options);
    Check(bool(made) && zs::Decompress(made.bytes).bytes == single && Value(made.report, "payload_written") == "tar"
        && Value(made.report, "file_name_dropped").empty(), "container=tar");
    const auto back = formats.convert("zstd", "tar", made.bytes);
    Check(bool(back) && back.bytes == single && Value(back.report, "payload") == "tar" && Value(back.report, "files") == "1", "tar payload expands");
    options = {};
    options.set("expand_tar", "false");
    const auto kept = formats.convert("zstd", "tar", made.bytes, options);
    Check(bool(kept) && tar::TarRead(kept.bytes).archive.entries[0].data == single && tar::TarRead(kept.bytes).archive.entries[0].path == "data", "expand_tar=false");
    for (const auto& [name, value] : {std::pair{"level", "0"}, std::pair{"level", "20"}, std::pair{"level", "x"}, std::pair{"container", "zip"}, std::pair{"other", "1"}}) {
        options = {};
        options.set(name, value);
        Check(formats.convert("tar", "zstd", single, options).failure->code == "invalid_options", std::string("bad option ") + name);
    }
    options = {};
    options.set("expand_tar", "1");
    Check(formats.convert("zstd", "tar", made.bytes, options).failure->code == "invalid_options", "bad expand_tar");

    const auto gnu = formats.convert("zstd", "tar", Fixture("gnu-tar.tar.zst"));
    const auto entries = tar::TarRead(gnu.bytes).archive.entries;
    Check(bool(gnu) && entries.size() == 3 && entries[0].path == "d" && entries[1].linkTarget == "one.txt" && entries[2].path == "d/one.txt"
        && entries[2].data == ToBytes("one") && entries[2].modifiedUnixSeconds == 1700000000, "GNU tar through zstd");
    const auto mixed = formats.convert("zstd", "zstd", Join({Skippable("note"), Frame(0x20, Field(3, 1), Raw("abc"))}));
    Check(bool(mixed) && Value(mixed.report, "frames") == "1" && Value(mixed.report, "frames_without_checksum") == "1"
        && Value(mixed.report, "skippable_frames_dropped") == "1" && Value(mixed.report, "skippable_bytes_dropped") == "4", "dropped content is reported");
    Check(formats.convert("zstd", "tar", zs::Compress(std::span(single).first(600)).bytes).failure->code == "truncated", "truncated tar payload accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 1u << 20;
    Check(formats.convert("zstd", "zstd", zs::Compress(Buffer((1u << 20) + 1)).bytes, {}, limits).failure->code == "model_limit", "registry expansion limit");
    Check(formats.convert("zstd", "zstd", Frame(0x00, Window(21), Raw("abc")), {}, limits).failure->code == "window_limit", "registry window limit");
}

// Oracle modes for tests/zstd_oracle.py.
int Save(const std::string& path, const Buffer& bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return 0;
}
int Expand(const std::string& from, const std::string& to) {
    const auto read = zs::Decompress(Load(from));
    if (!read) { std::printf("%s\n", std::string(zs::ErrorCode(read.error)).c_str()); return 1; }
    return Save(to, read.bytes);
}
int Pack(const std::string& level, const std::string& from, const std::string& to) {
    zs::CompressOptions options;
    options.level = std::stoi(level);
    const auto made = zs::Compress(Load(from), options);
    if (!made) { std::printf("%s\n", std::string(zs::ErrorCode(made.error)).c_str()); return 1; }
    return Save(to, made.bytes);
}
int ToTar(const std::string& from, const std::string& to) { // the registry route
    registry::Registry formats;
    arken_fmt_zstd_register(formats);
    arken_fmt_tar_register(formats);
    registry::Limits limits;
    limits.maximumOutputBytes = limits.maximumModelBytes;
    const auto made = formats.convert("zstd", "tar", Load(from), {}, limits);
    if (!made) { std::printf("%s: %s\n", made.failure->code.c_str(), made.failure->message.c_str()); return 1; }
    for (const auto& [name, value] : made.report) std::printf("%s=%s ", name.c_str(), value.c_str());
    std::printf("\n");
    return Save(to, made.bytes);
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(zs::revision).c_str()); return 0; }
        if (argc == 4 && !std::strcmp(argv[1], "--expand")) return Expand(argv[2], argv[3]);
        if (argc == 4 && !std::strcmp(argv[1], "--to-tar")) return ToTar(argv[2], argv[3]);
        if (argc == 5 && !std::strcmp(argv[1], "--pack")) return Pack(argv[2], argv[3], argv[4]);
        RoundTrips(); Variants(); Rejections(); Bounds(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("zstd format checks passed: %u\n", checks);
    return 0;
}
