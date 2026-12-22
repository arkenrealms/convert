#include "arken_fmt_lz4_v1/lz4.hpp"
#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
namespace lz = arken::fmt::lz4;
namespace tar = arken::fmt::tar;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using lz::Error;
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
Buffer FromHex(std::string_view text) {
    Buffer out;
    const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(static_cast<std::byte>(digit(text[i]) * 16 + digit(text[i + 1])));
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
std::uint32_t Rotate(std::uint32_t v, int by) { return (v << by) | (v >> (32 - by)); }
std::uint32_t Hash(std::span<const std::byte> b) { // XXH32 with seed 0, independent of the library
    constexpr std::uint32_t p1 = 2654435761u, p2 = 2246822519u, p3 = 3266489917u, p4 = 668265263u, p5 = 374761393u;
    const auto word = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(b[at + i]) << (8 * i);
        return v;
    };
    std::size_t at = 0;
    std::uint32_t h = p5;
    if (b.size() >= 16) {
        std::uint32_t lanes[4] = {p1 + p2, p2, 0, 0u - p1};
        for (; at + 16 <= b.size(); at += 16)
            for (std::size_t i = 0; i < 4; ++i) lanes[i] = Rotate(lanes[i] + word(at + 4 * i) * p2, 13) * p1;
        h = Rotate(lanes[0], 1) + Rotate(lanes[1], 7) + Rotate(lanes[2], 12) + Rotate(lanes[3], 18);
    }
    h += static_cast<std::uint32_t>(b.size());
    for (; at + 4 <= b.size(); at += 4) h = Rotate(h + word(at) * p3, 17) * p4;
    for (; at < b.size(); ++at) h = Rotate(h + std::to_integer<std::uint32_t>(b[at]) * p5, 11) * p1;
    h = (h ^ (h >> 15)) * p2;
    h = (h ^ (h >> 13)) * p3;
    return h ^ (h >> 16);
}
void Put(Buffer& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xff));
}
// Frame header; the size and dictionary fields follow the flags given.
Buffer Header(unsigned flags, unsigned block, std::uint64_t size = 0) {
    Buffer out;
    Put(out, 0x184d2204u, 4);
    Put(out, flags, 1);
    Put(out, block, 1);
    if (flags & 8) Put(out, size, 8);
    if (flags & 1) Put(out, 7, 4);
    Put(out, (Hash(std::span(out).subspan(4)) >> 8) & 0xff, 1);
    return out;
}
Buffer Block(std::string_view stored, bool raw, bool checksum = false) {
    Buffer out;
    const auto body = ToBytes(stored);
    Put(out, body.size() | (raw ? 0x80000000u : 0u), 4);
    out.insert(out.end(), body.begin(), body.end());
    if (checksum) Put(out, Hash(body), 4);
    return out;
}
Buffer Word(std::uint32_t value) {
    Buffer out;
    Put(out, value, 4);
    return out;
}
const Buffer end = Word(0);
Buffer Skippable(unsigned kind, std::string_view data) { return Join({Word(0x184d2a50u + kind), Word(static_cast<std::uint32_t>(data.size())), ToBytes(data)}); }
Buffer Plain(std::string_view data) { return Join({Header(0x60, 0x40), Block(data, true), end}); }
constexpr std::string_view literal7("\x70legacy\n", 8); // one literal-only block of seven bytes
Buffer Legacy(std::string_view block) { return Join({Word(0x184c2102u), Block(block, false)}); }

void Reject(const Buffer& bytes, Error error, const std::string& what, const lz::Limits& limits = {}) {
    const auto read = lz::Decompress(bytes, limits);
    Check(read.error == error && read.bytes.empty() && read.frames == 0, what + ": " + std::string(lz::ErrorCode(read.error)));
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
    for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{12}, std::size_t{65535}, std::size_t{65536}, std::size_t{65537}, std::size_t{400000}})
        for (const unsigned alphabet : {1u, 7u, 256u}) {
            const auto data = Noise(size, alphabet);
            for (int level = 1; level <= 12; ++level) {
                lz::CompressOptions options;
                options.level = level;
                options.blockKiB = level % 4 == 0 ? 64u : level % 4 == 1 ? 256u : level % 4 == 2 ? 1024u : 4096u;
                options.linkedBlocks = level % 3 == 0 || level % 4 == 0;
                options.blockChecksums = level % 2 == 0;
                const auto packed = lz::Compress(data, options);
                Check(bool(packed) && packed.bytes == lz::Compress(data, options).bytes, "compression failed or is not deterministic");
                const unsigned flags = std::to_integer<unsigned>(packed.bytes[4]);
                Check(flags == (0x44u | (options.linkedBlocks ? 0u : 0x20u) | (options.blockChecksums ? 0x10u : 0u) | (size ? 8u : 0u)), "frame flags");
                const auto read = lz::Decompress(packed.bytes);
                Check(bool(read) && read.bytes == data && read.frames == 1 && !read.uncheckedFrames, "round trip");
            }
        }
    // More than one 4 MiB block in both modes.
    const auto large = Noise((9u << 20) + 5, 5);
    for (const bool linked : {false, true})
        for (const int level : {1, 3}) {
            lz::CompressOptions options;
            options.level = level;
            options.linkedBlocks = linked;
            Check(lz::Decompress(lz::Compress(large, options).bytes).bytes == large, "large round trip");
        }
    lz::CompressOptions bad;
    for (const int level : {0, 13, -1}) {
        bad.level = level;
        Check(lz::Compress({}, bad).error == Error::invalid_option, "bad level accepted");
    }
    bad = {};
    bad.blockKiB = 128;
    Check(lz::Compress({}, bad).error == Error::invalid_option, "bad block size accepted");
}
void Variants() {
    // Written by lz4 1.9.4 from forty lines "hello hello lz4": -9 -BD -BX -B4 --content-size, then -l.
    std::string text;
    for (int i = 0; i < 40; ++i) text += "hello hello lz4\n";
    auto read = lz::Decompress(FromHex(
        "04224d187c4080020000000000006b190000006268656c6c6f2006004f6c7a340a1000ffff5a50206c7a340ab88e118c00000000c2dc6eb5"));
    Check(bool(read) && read.bytes == ToBytes(text) && !read.legacyFrames, "lz4 frame fixture");
    const auto legacy = FromHex(
        "02214c181f0000006268656c6c6f200600426c7a340a0a000206000f1000ffff4e50206c7a340a");
    read = lz::Decompress(legacy);
    Check(bool(read) && read.bytes == ToBytes(text) && read.legacyFrames == 1 && read.uncheckedFrames == 1, "lz4 legacy fixture");
    // The kernel appends the uncompressed size to its legacy stream.
    read = lz::Decompress(Join({legacy, Word(640)}));
    Check(bool(read) && read.bytes == ToBytes(text) && read.legacySizeTrailers == 1, "legacy size trailer");
    for (const std::size_t tail : {std::size_t{1}, std::size_t{3}, std::size_t{4}, std::size_t{500}}) {
        read = lz::Decompress(Join({legacy, Word(640), Noise(tail, 1), ToBytes("x"), Noise(tail, 256)}));
        Check(bool(read) && read.bytes == ToBytes(text) && read.trailingBytesIgnored == 2 * tail + 1, "rest of a boot file after the size trailer");
    }
    read = lz::Decompress(Join({legacy, Word(640), Plain("next"), Buffer(2)}));
    Check(bool(read) && read.frames == 2 && read.zeroPaddingBytes == 2 && !read.trailingBytesIgnored, "frame after the size trailer");
    Reject(Join({legacy, Word(640), Plain("next"), ToBytes("trailing")}), Error::trailing_data, "trailing data after a later frame");
    Reject(Join({legacy, Word(0x7fffffff), ToBytes("trailing")}), Error::trailing_data, "unverified size");
    Reject(Join({legacy, Word(641)}), Error::truncated, "wrong legacy size trailer");

    read = lz::Decompress(Join({Skippable(0, "user"), Plain("one"), Legacy(literal7), Legacy(literal7), Skippable(15, ""), Plain(""), Plain("two"), Buffer(9)}));
    Check(bool(read) && read.bytes == ToBytes("onelegacy\nlegacy\ntwo") && read.frames == 5 && read.legacyFrames == 2 && read.skippableFrames == 2
        && read.skippableBytes == 4 && read.zeroPaddingBytes == 9 && read.uncheckedFrames == 5, "mixed frames");
    read = lz::Decompress(Join({Word(0x184c2102u), Block(literal7, false), Block(literal7, false)}));
    Check(bool(read) && read.bytes == ToBytes("legacy\nlegacy\n") && read.frames == 1, "short inner legacy blocks");
    // A writer that flushes short blocks: the second block's size equals the bytes before it, yet it is no size trailer.
    read = lz::Decompress(Join({Word(0x184c2102u), Block(std::string_view("\x80" "12345678", 9), false), Block("p1234567", false), Block(literal7, false)}));
    Check(bool(read) && read.bytes == ToBytes("123456781234567legacy\n") && !read.legacySizeTrailers && !read.trailingBytesIgnored, "legacy block whose size equals the output so far");
    read = lz::Decompress(Join({legacy, Word(640), Buffer(640), ToBytes("x")}));
    Check(bool(read) && read.legacySizeTrailers == 1 && read.trailingBytesIgnored == 641, "zeros after the size trailer");
    Check(bool(lz::Decompress(Word(0x184c2102u))), "legacy frame of an empty file");
    // A linked block may refer to the previous block, an independent one may not: match of 4+5 at offset 7, then 5 literals.
    const std::string_view linked("\x05\x07\x00\x50" "tail\n", 9);
    const auto frame = [&](unsigned flags) { return Join({Header(flags, 0x40), Block(literal7, false), Block(linked, false), end}); };
    Check(lz::Decompress(frame(0x40)).bytes == ToBytes("legacy\nlegacy\nletail\n"), "linked blocks");
    Reject(frame(0x60), Error::invalid_block, "reference across independent blocks");
    Reject(Join({Header(0x40, 0x40), Block(linked, false), end}), Error::invalid_block, "reference before the frame");
    Reject(Join({Plain("legacy\n"), Header(0x40, 0x40), Block(linked, false), end}), Error::invalid_block, "reference into the previous frame");
    // Raw blocks are history too, an empty raw block is harmless.
    Check(lz::Decompress(Join({Header(0x40, 0x40), Block("legacy\n", true), Block("", true), Block(linked, false), end})).bytes
        == ToBytes("legacy\nlegacy\nletail\n"), "raw block as history");
}
void Rejections() {
    Reject({}, Error::not_lz4, "empty");
    Reject(ToBytes("plain text"), Error::not_lz4, "text");
    Reject(ToBytes(std::string_view("mozLz40\0abcdefgh", 16)), Error::not_lz4, "mozlz4");
    Reject(Join({Skippable(1, "x"), Word(0xfd2fb528u), Buffer(8)}), Error::not_lz4, "zstd after a skippable frame");
    Reject(Skippable(1, "x"), Error::no_data_frame, "only skippable frames");
    const Buffer body = Join({Block("data", true), end});
    for (const unsigned version : {0x20u, 0xa0u, 0xe0u}) Reject(Join({Header(version, 0x40), body}), Error::unsupported_version, "version");
    Reject(Join({Header(0x62, 0x40), body}), Error::reserved_flags, "FLG reserved bit");
    for (const unsigned block : {0x41u, 0x48u, 0xc0u}) Reject(Join({Header(0x60, block), body}), Error::reserved_flags, "BD reserved bit");
    for (const unsigned block : {0x00u, 0x10u, 0x30u}) Reject(Join({Header(0x60, block), body}), Error::unsupported_block_size, "block size");
    Reject(Join({Header(0x61, 0x40), body}), Error::unsupported_dictionary, "dictionary");
    auto bad = Join({Header(0x60, 0x40), body});
    bad[6] ^= std::byte{1};
    Reject(bad, Error::header_checksum_mismatch, "header checksum");
    Reject(Join({Header(0x68, 0x40, 3), body}), Error::size_mismatch, "content longer than declared");
    Reject(Join({Header(0x68, 0x40, 5), body}), Error::size_mismatch, "content shorter than declared");
    Reject(Join({Header(0x68, 0x40, 0), body}), Error::size_mismatch, "content despite a declared size of zero");
    Check(bool(lz::Decompress(Join({Header(0x68, 0x40, 4), body}))) && bool(lz::Decompress(Join({Header(0x68, 0x40, 0), end}))), "declared size");
    Check(bool(lz::Decompress(Join({Header(0x64, 0x40), body, Word(Hash(ToBytes("data")))}))), "content checksum");
    Reject(Join({Header(0x64, 0x40), body, Word(Hash(ToBytes("Data")))}), Error::content_checksum_mismatch, "content checksum");
    for (const bool raw : {false, true}) {
        const auto frame = Join({Header(0x70, 0x40), Block(literal7, raw, true), end});
        Check(bool(lz::Decompress(frame)), "block checksum");
        bad = frame;
        bad[13] ^= std::byte{1};
        Reject(bad, Error::block_checksum_mismatch, "block checksum");
    }
    // One block at and above the declared maximum, raw and compressed.
    const std::string full(65536, 'x');
    Check(lz::Decompress(Plain(full)).bytes.size() == 65536, "full raw block");
    Reject(Plain(full + "x"), Error::invalid_block, "oversized raw block");
    lz::CompressOptions wide;
    wide.blockKiB = 256;
    auto packed = lz::Compress(Buffer(65537), wide).bytes;
    const auto header = Header(0x60, 0x40);
    packed.erase(packed.begin(), packed.begin() + 15);
    packed.resize(packed.size() - 4);
    Reject(Join({header, packed}), Error::invalid_block, "block expanding past its maximum");
    // Offset zero is corrupt by the format; the library alone would fabricate zero bytes.
    for (const std::string_view zero : {std::string_view("\x44" "abcd\0\0\x50tail!", 13), std::string_view("\x4f" "abcd\0\0\xff\x05\x50tail!", 15)}) {
        Reject(Join({header, Block(zero, false), end}), Error::invalid_block, "zero offset");
        Reject(Join({Header(0x40, 0x40), Block("history", true), Block(zero, false), end}), Error::invalid_block, "zero offset, linked");
        Reject(Legacy(zero), Error::invalid_block, "zero offset, legacy");
    }
    Reject(Join({header, Word(0), ToBytes("trailing")}), Error::trailing_data, "trailing data");
    Reject(Join({Plain("a"), Buffer(5), Plain("b")}), Error::trailing_data, "frame after padding");
    Reject(Join({Plain("a"), ToBytes("xyz")}), Error::trailing_data, "short trailing data");
    Reject(Join({Plain("a"), ToBytes("\x04\x22")}), Error::truncated, "partial next magic");
}
void Bounds() {
    // 32 MiB of zeros in about 130 KiB: stopped by the budget, not by memory.
    const Buffer zeros(32u << 20);
    auto bomb = lz::Compress(zeros).bytes;
    Check(bomb.size() < 140000, "bomb is not a bomb");
    lz::Limits limits;
    limits.maximumExpandedBytes = zeros.size();
    Check(lz::Decompress(bomb, limits).bytes.size() == zeros.size(), "expansion at its limit");
    limits.maximumExpandedBytes = zeros.size() - 1;
    Reject(bomb, Error::expansion_limit, "declared expansion", limits);
    // The same blocks without a declared size.
    bomb = Join({Header(0x64, 0x70), Buffer(bomb.begin() + 15, bomb.end())});
    Reject(bomb, Error::expansion_limit, "undeclared expansion", limits);
    limits.maximumExpandedBytes = 0;
    Reject(bomb, Error::expansion_limit, "zero expansion limit", limits);
    Check(bool(lz::Decompress(Plain(""), limits)), "empty content within a zero limit");
    Reject(Join({Header(0x68, 0x40, ~std::uint64_t{0}), end}), Error::expansion_limit, "absurd declared size");
    Reject(Join({Header(0x68, 0x40, 512u << 20), end}), Error::size_mismatch, "large declared size without data");
    // The budgets are totals over all frames.
    const auto pair = Join({Plain("12345"), Legacy(literal7)});
    limits.maximumExpandedBytes = 12;
    Check(bool(lz::Decompress(pair, limits)), "two frames at the limit");
    limits.maximumExpandedBytes = 11;
    Reject(pair, Error::expansion_limit, "two frames above the limit", limits);
    limits = {};
    const auto three = Join({Skippable(0, "x"), pair});
    limits.maximumFrames = 3;
    Check(bool(lz::Decompress(three, limits)), "frames at the limit");
    limits.maximumFrames = 2;
    Reject(three, Error::frame_limit, "frame limit", limits);
    limits = {};
    limits.maximumSourceBytes = pair.size();
    Check(bool(lz::Decompress(pair, limits)), "source at its limit");
    --limits.maximumSourceBytes;
    Reject(pair, Error::source_limit, "source limit", limits);
    limits = {};
    for (const auto& data : {Buffer{}, Noise(200000, 256)}) {
        limits.maximumOutputBytes = lz::Compress(data).bytes.size();
        Check(bool(lz::Compress(data, {}, limits)), "output at its limit");
        --limits.maximumOutputBytes;
        Check(lz::Compress(data, {}, limits).error == Error::output_limit, "output limit");
    }
    limits.maximumOutputBytes = 0;
    Check(lz::Compress({}, {}, limits).error == Error::output_limit, "zero output limit");
}
void Sweeps() {
    lz::CompressOptions options;
    options.blockKiB = 64;
    options.linkedBlocks = true;
    options.blockChecksums = true;
    const auto first = lz::Compress(Noise(1500, 9), options).bytes;
    const auto skip = Skippable(3, "note");
    const auto good = Join({first, skip, Header(0x40, 0x40), Block(literal7, false), end, Word(0x184c2102u), Block(literal7, false), Block(literal7, false)});
    // Legacy frames have no end mark, so a cut at one of their block boundaries is a complete stream.
    const std::size_t total = good.size();
    const std::set<std::size_t> complete{first.size(), first.size() + skip.size(), total - 28, total - 24, total - 12};
    for (std::size_t cut = 0; cut < total; ++cut) {
        const auto read = lz::Decompress(std::span(good).first(cut));
        Check(bool(read) == complete.contains(cut), "truncation at " + std::to_string(cut));
        Check(read || read.error == (cut < 4 ? Error::not_lz4 : Error::truncated), "truncation error at " + std::to_string(cut) + ": " + std::string(lz::ErrorCode(read.error)));
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    // The second source carries no checksum, so mutations reach the block decoder and its history.
    const Buffer noise = Noise(150000, 3);
    options.blockChecksums = false;
    auto bare = lz::Compress(noise, options).bytes;
    bare = Join({Header(0x40, 0x40), Buffer(bare.begin() + 15, bare.end() - 4)});
    Check(lz::Decompress(bare).bytes == noise, "unchecked frame");
    unsigned valid = 0;
    lz::Limits limits;
    limits.maximumExpandedBytes = 1u << 20;
    for (int round = 0; round < 40000; ++round) {
        const bool large = round % 20 == 0;
        auto bytes = large ? bare : good;
        for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i) {
            const auto span = round % 3 == 1 ? 40u : static_cast<unsigned>(bytes.size());
            const auto at = next() % span;
            bytes[round % 3 == 2 && !large ? bytes.size() - 1 - at % 60 : at] = static_cast<std::byte>(next());
        }
        const auto read = lz::Decompress(bytes, limits);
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
    arken_fmt_lz4_register(formats);
    arken_fmt_tar_register(formats);
    for (const char* name : {"a.lz4", "a.TAR.LZ4"}) Check(formats.formatForFileName(name) == formats.format("lz4"), name);
    const auto& sniff = formats.format("lz4")->sniff;
    Check(sniff(Join({Skippable(2, "skip"), Plain("x")})) && !sniff(Skippable(2, "skip")) && !sniff(Buffer(3)), "sniff");
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "lz4") continue;
        ++samples;
        Check(sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("lz4", "lz4", sample.bytes);
        Check(bool(converted) && converted.mediaType == "application/x-lz4" && (sample.name == "legacy" || converted.bytes == sample.bytes), "sample route " + sample.name);
        const auto unpacked = formats.convert("lz4", "tar", sample.bytes);
        Check(bool(unpacked) && bool(tar::TarRead(unpacked.bytes)), "lz4 to tar");
        const auto packed = formats.convert("tar", "lz4", unpacked.bytes);
        Check(bool(packed) && lz::Decompress(packed.bytes).bytes == lz::Decompress(converted.bytes).bytes, "tar to lz4");
    }
    Check(samples == 3, "samples missing");

    // One file: bare stream; name, directory, mode and time do not travel and that is reported.
    models::Archive one;
    one.entries = {File("dir/one.txt", "one")};
    const auto single = tar::TarWrite(one).bytes;
    auto made = formats.convert("tar", "lz4", single);
    Check(bool(made) && lz::Decompress(made.bytes).bytes == ToBytes("one") && Value(made.report, "payload_written") == "file"
        && Value(made.report, "entry_name_dropped") == "true" && Value(made.report, "entry_metadata_dropped") == "true", "one-file archive");
    registry::Options options;
    options.set("container", "tar");
    made = formats.convert("tar", "lz4", single, options);
    Check(bool(made) && lz::Decompress(made.bytes).bytes == single && Value(made.report, "payload_written") == "tar"
        && Value(made.report, "entry_name_dropped").empty(), "container=tar");
    const auto back = formats.convert("lz4", "tar", made.bytes);
    Check(bool(back) && back.bytes == single && Value(back.report, "payload") == "tar" && Value(back.report, "files") == "1", "tar payload expands");
    options.set("level", "12");
    options.set("block_size_kib", "64");
    options.set("block_mode", "linked");
    options.set("block_checksum", "true");
    const auto all = formats.convert("tar", "lz4", single, options);
    Check(bool(all) && lz::Decompress(all.bytes).bytes == single && all.bytes[4] == std::byte{0x5c} && all.bytes[5] == std::byte{0x40}, "every option");
    options = {};
    options.set("expand_tar", "false");
    const auto kept = formats.convert("lz4", "tar", made.bytes, options);
    Check(bool(kept) && tar::TarRead(kept.bytes).archive.entries[0].data == single && tar::TarRead(kept.bytes).archive.entries[0].path == "data", "expand_tar=false");
    for (const auto& [name, value] : {std::pair{"level", "0"}, std::pair{"level", "13"}, std::pair{"level", "x"}, std::pair{"block_size_kib", "128"},
             std::pair{"block_mode", "none"}, std::pair{"block_checksum", "1"}, std::pair{"container", "zip"}, std::pair{"other", "1"}}) {
        options = {};
        options.set(name, value);
        Check(formats.convert("tar", "lz4", single, options).failure->code == "invalid_options", std::string("bad option ") + name);
    }
    options = {};
    options.set("expand_tar", "1");
    Check(formats.convert("lz4", "tar", made.bytes, options).failure->code == "invalid_options", "bad expand_tar");
    // Drops are counted; inadmissible tar payloads are refused.
    const auto dropped = formats.convert("lz4", "tar", Join({Skippable(0, "12345"), Plain("x"), Buffer(2)}));
    Check(bool(dropped) && Value(dropped.report, "skippable_frames_dropped") == "1" && Value(dropped.report, "skippable_bytes_dropped") == "5"
        && Value(dropped.report, "zero_padding_bytes") == "2" && Value(dropped.report, "frames_without_checksum") == "1", "drop counts");
    Check(formats.convert("lz4", "tar", lz::Compress(std::span(single).first(600)).bytes).failure->code == "truncated", "truncated tar payload accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 1u << 20;
    Check(formats.convert("lz4", "lz4", lz::Compress(Buffer((1u << 20) + 1)).bytes, {}, limits).failure->code == "model_limit", "registry expansion limit");
}

// Oracle modes for tests/lz4_oracle.py; source limits are raised so real files are not cut short.
int Expand(const std::string& from, const std::string& to) {
    lz::Limits limits;
    limits.maximumSourceBytes = limits.maximumExpandedBytes = 2ull << 30;
    const auto read = lz::Decompress(Load(from), limits);
    if (!read) {
        std::printf("%s\n", std::string(lz::ErrorCode(read.error)).c_str());
        return 1;
    }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(read.bytes.data()), static_cast<std::streamsize>(read.bytes.size()));
    std::printf("frames=%llu legacy=%llu skippable=%llu trailer=%llu ignored=%llu padding=%llu\n", static_cast<unsigned long long>(read.frames),
        static_cast<unsigned long long>(read.legacyFrames), static_cast<unsigned long long>(read.skippableFrames), static_cast<unsigned long long>(read.legacySizeTrailers),
        static_cast<unsigned long long>(read.trailingBytesIgnored),
        static_cast<unsigned long long>(read.zeroPaddingBytes));
    return 0;
}
int Pack(char** argv) { // --compress FROM TO LEVEL KIB LINKED CHECKSUMS
    lz::CompressOptions options;
    options.level = std::stoi(argv[4]);
    options.blockKiB = static_cast<std::uint32_t>(std::stoul(argv[5]));
    options.linkedBlocks = !std::strcmp(argv[6], "1");
    options.blockChecksums = !std::strcmp(argv[7], "1");
    lz::Limits limits;
    limits.maximumOutputBytes = 2ull << 30;
    const auto written = lz::Compress(Load(argv[2]), options, limits);
    if (!written) {
        std::printf("%s\n", std::string(lz::ErrorCode(written.error)).c_str());
        return 1;
    }
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
int Route(const std::string& from) { // lz4 -> tar through the registry
    registry::Registry formats;
    arken_fmt_lz4_register(formats);
    arken_fmt_tar_register(formats);
    registry::Limits limits;
    limits.maximumOutputBytes = 1ull << 30;
    const auto made = formats.convert("lz4", "tar", Load(from), {}, limits);
    if (!made) std::printf("%s", made.failure->code.c_str());
    for (const auto& [name, value] : made.report) std::printf("%s=%s ", name.c_str(), value.c_str());
    std::printf("\n");
    return made ? 0 : 1;
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) {
            std::printf("%s\n", std::string(lz::revision).c_str());
            return 0;
        }
        if (argc == 4 && !std::strcmp(argv[1], "--expand")) return Expand(argv[2], argv[3]);
        if (argc == 3 && !std::strcmp(argv[1], "--route")) return Route(argv[2]);
        if (argc == 8 && !std::strcmp(argv[1], "--compress")) return Pack(argv);
        RoundTrips();
        Variants();
        Rejections();
        Bounds();
        Sweeps();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("LZ4 format checks passed: %u\n", checks);
    return 0;
}
