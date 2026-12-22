#include "arken_fmt_tar_v1/tar.hpp"
#include "arken_fmt_xz_v1/xz.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace xz = arken::fmt::xz;
namespace tar = arken::fmt::tar;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using xz::Container;
using xz::Error;
using Kind = models::ArchiveEntryKind;
using Buffer = std::vector<std::byte>;
constexpr Container containers[] = {Container::xz, Container::lzma};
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
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
std::uint32_t Crc32(std::span<const std::byte> bytes) { // independent of liblzma
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
void Put32(Buffer& bytes, std::size_t at, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xff);
}
void SealStreamHeader(Buffer& bytes) { Put32(bytes, 8, Crc32(std::span(bytes).subspan(6, 2))); }
void SealBlockHeader(Buffer& bytes) { // the first block's, right after the 12-byte stream header
    const std::size_t size = (std::to_integer<std::size_t>(bytes[12]) + 1) * 4;
    Put32(bytes, 12 + size - 4, Crc32(std::span(bytes).subspan(12, size - 4)));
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
// The plain content of the fixtures: branch-like instructions of every architecture that a BCJ
// filter knows, so that each filter changes some of it.
Buffer Plain() {
    Buffer out;
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    const auto put = [&](std::initializer_list<unsigned> values) {
        for (const auto value : values) out.push_back(static_cast<std::byte>(value & 0xff));
    };
    while (out.size() < 6000) {
        const unsigned a = next() % 4, b = next() % 64;
        switch (next() % 9) {
            case 0: put({0xe8, b, a, 0, 0, 0x90, 0x90, 0x90}); break;         // x86 call
            case 1: put({b, a, 0, 0xeb}); break;                               // ARM bl
            case 2: put({a, 0xf0, b, 0xf8}); break;                            // Thumb bl
            case 3: put({b, a, 0, 0x94, b, 0, 0, 0x90}); break;                // ARM64 bl, adrp
            case 4: put({0x48, 0, b, 1 | (a << 2 & 0xfc)}); break;             // PowerPC bl
            case 5: put({0x40, 0, a, b}); break;                               // SPARC call
            case 6: put({0xef, 0x00, b, a, 0x97, 0x02, b, 0, 0xe7, 0x80, 0x02, a}); break; // RISC-V jal, auipc + jalr
            case 7: while (out.size() % 16) put({0});
                    put({0x16, b, 0, 0, 0, 0x50, 0, 0, 0, 0, 0, b, a, 0, 0, 0x50}); break; // IA-64 br.call bundle
            default: put({a, a, a, a}); break;
        }
    }
    return out;
}
void Reject(Container container, const Buffer& bytes, Error error, const std::string& what, const xz::Limits& limits = {}) {
    const auto read = xz::Decompress(container, bytes, limits);
    Check(read.error == error && read.bytes.empty() && read.streams == 0, what + ": " + std::string(xz::ErrorCode(read.error)));
}

void RoundTrips() {
    for (const auto container : containers) {
        for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{4096}, std::size_t{4097}, std::size_t{65536}, std::size_t{65537}, std::size_t{300000}})
            for (const unsigned alphabet : {1u, 7u, 256u})
                for (int preset = 0; preset <= 9; ++preset) {
                    if (size == 300000 && preset % 3) continue;
                    const auto data = Noise(size, alphabet);
                    const auto packed = xz::Compress(container, data, preset);
                    Check(bool(packed) && packed.bytes == xz::Compress(container, data, preset).bytes, "compression failed or is not deterministic");
                    Check(xz::LooksLike(container, packed.bytes) && !packed.dictionaryReduced, "own output not recognised");
                    const auto read = xz::Decompress(container, packed.bytes);
                    Check(bool(read) && read.bytes == data && read.streams == 1 && read.paddingBytes == 0
                        && read.usedCrc64 == (container == Container::xz) && read.usedNone == (container == Container::lzma), "round trip");
                }
        Check(xz::Compress(container, {}, 10).error == Error::invalid_option && xz::Compress(container, {}, -1).error == Error::invalid_option, "bad preset accepted");
    }
}
// Files written by the xz 5.4.5 and LZMA SDK 9.22 command-line tools (tests/fixtures/make.sh).
void Variants() {
    const auto plain = Plain();
    struct Filtered { const char* name; unsigned id; Error swapped; };
    // `id` is the first filter's id in the block header; reading with another branch filter must
    // give other bytes, which the integrity check catches (arm64.xz carries none).
    for (const auto& [name, id, swapped] : {Filtered{"x86.xz", 4, Error::checksum_mismatch}, Filtered{"powerpc.xz", 5, Error::checksum_mismatch},
             Filtered{"ia64.xz", 6, Error::checksum_mismatch}, Filtered{"arm.xz", 7, Error::checksum_mismatch}, Filtered{"armthumb.xz", 8, Error::checksum_mismatch},
             Filtered{"sparc.xz", 9, Error::checksum_mismatch}, Filtered{"arm64.xz", 10, Error::none}, Filtered{"riscv.xz", 11, Error::checksum_mismatch}}) {
        auto bytes = Fixture(name);
        auto read = xz::Decompress(Container::xz, bytes);
        Check(bool(read) && read.bytes == plain && read.streams == 1, std::string(name) + ": " + std::string(xz::ErrorCode(read.error)));
        const std::size_t at = 14;
        Check(std::to_integer<unsigned>(bytes[at]) == id, std::string(name) + " does not start with its filter");
        bytes[at] = static_cast<std::byte>(id == 4 ? 7 : 4);
        SealBlockHeader(bytes);
        read = xz::Decompress(Container::xz, bytes);
        Check(read.error == swapped && read.bytes != plain, std::string(name) + " with another filter");
        bytes[at] = std::byte{0x20};
        SealBlockHeader(bytes);
        Reject(Container::xz, bytes, Error::unsupported_filter, std::string(name) + " with an unknown filter");
    }
    Check(xz::Decompress(Container::xz, Fixture("arm64.xz")).usedNone && xz::Decompress(Container::xz, Fixture("sparc.xz")).usedSha256
        && xz::Decompress(Container::xz, Fixture("arm.xz")).usedCrc32 && xz::Decompress(Container::xz, Fixture("x86.xz")).usedCrc64, "integrity check kinds");
    Check(xz::Decompress(Container::xz, Fixture("delta.xz")).bytes == plain, "delta");
    Check(xz::Decompress(Container::xz, Fixture("chain.xz")).bytes == plain, "x86 + delta + delta + LZMA2 chain");
    Check(xz::Decompress(Container::xz, Fixture("blocks.xz")).bytes == plain, "several blocks with sizes in their headers");
    auto read = xz::Decompress(Container::xz, Fixture("streams.xz"));
    Check(bool(read) && read.bytes == Join({plain, plain}) && read.streams == 3 && read.paddingBytes == 12
        && read.usedSha256 && read.usedCrc32 && read.usedCrc64 && !read.usedNone, "streams and padding");
    // Any order of streams and four-byte padding.
    const auto one = xz::Compress(Container::xz, ToBytes("one")).bytes, two = xz::Compress(Container::xz, ToBytes("two"), 0).bytes;
    read = xz::Decompress(Container::xz, Join({one, two, Buffer(4), one, Buffer(400)}));
    Check(bool(read) && read.bytes == ToBytes("onetwoone") && read.streams == 3 && read.paddingBytes == 404, "joined streams");

    for (const char* name : {"known-size.lzma", "known-size-end-marker.lzma", "end-marker.lzma", "lc0lp4pb0.lzma", "xz-tool.lzma"}) {
        const auto bytes = Fixture(name);
        read = xz::Decompress(Container::lzma, bytes);
        Check(bool(read) && read.bytes == plain && read.streams == 1 && read.usedNone, std::string(name) + ": " + std::string(xz::ErrorCode(read.error)));
        Check(xz::LooksLike(Container::lzma, bytes) && !xz::LooksLike(Container::xz, bytes), std::string("sniff ") + name);
    }
    // A dictionary field above every budget costs nothing when the content is small.
    auto wide = Fixture("known-size.lzma");
    Put32(wide, 1, 0xffffffffu);
    xz::Limits limits;
    limits.maximumCodecMemoryBytes = 1u << 20;
    Check(xz::Decompress(Container::lzma, wide, limits).bytes == plain, "4 GiB dictionary field, known size");
    wide = Fixture("end-marker.lzma");
    Put32(wide, 1, 0xffffffffu);
    Check(xz::Decompress(Container::lzma, wide).bytes == plain, "4 GiB dictionary field, unknown size");
    auto narrow = Fixture("small-dictionary.lzma");
    Check(xz::Decompress(Container::lzma, narrow).bytes == plain, "4 KiB dictionary");
    Put32(narrow, 1, 0); // below the minimum: read as 4 KiB, as every decoder does
    Check(xz::Decompress(Container::lzma, narrow).bytes == plain, "dictionary field 0");
}
void Rejections() {
    const auto good = xz::Compress(Container::xz, ToBytes("a payload that is long enough to matter")).bytes;
    const auto patched = [](Buffer bytes, std::size_t at, unsigned value) {
        bytes[at] = static_cast<std::byte>(value);
        return bytes;
    };
    Reject(Container::xz, {}, Error::not_xz, "empty");
    Reject(Container::xz, ToBytes("plain text"), Error::not_xz, "text");
    Reject(Container::xz, patched(good, 8, 0xaa), Error::corrupt_data, "stream header CRC");
    for (const auto& [at, value, error] : {std::tuple{6u, 1u, Error::unsupported_stream_flags}, std::tuple{7u, 0x14u, Error::unsupported_stream_flags},
             std::tuple{7u, 2u, Error::unsupported_check}, std::tuple{7u, 15u, Error::unsupported_check}}) {
        auto bytes = patched(good, at, value);
        SealStreamHeader(bytes);
        Reject(Container::xz, bytes, error, "stream flags");
    }
    auto bytes = patched(good, 13, std::to_integer<unsigned>(good[13]) | 0x04);
    SealBlockHeader(bytes);
    Reject(Container::xz, bytes, Error::unsupported_filter, "reserved block flag");
    Reject(Container::xz, patched(good, 14, 0x22), Error::corrupt_data, "block header CRC");
    Reject(Container::xz, patched(good, good.size() - 1, 'z'), Error::corrupt_data, "footer magic");
    Reject(Container::xz, patched(good, good.size() - 6, 7), Error::corrupt_data, "footer index size");
    // Every integrity check is verified: change one byte of the stored check itself.
    for (const auto& [name, size] : {std::pair{"arm.xz", 4u}, std::pair{"x86.xz", 8u}, std::pair{"sparc.xz", 32u}}) {
        const auto fixture = Fixture(name);
        const auto footer = std::span(fixture).last(12);
        std::size_t index = 0;
        for (unsigned i = 0; i < 4; ++i) index |= std::to_integer<std::size_t>(footer[4 + i]) << (8 * i);
        index = (index + 1) * 4;
        for (unsigned back = 1; back <= size; ++back) {
            const auto at = fixture.size() - 12 - index - back;
            Reject(Container::xz, patched(fixture, at, ~std::to_integer<unsigned>(fixture[at])), Error::checksum_mismatch, std::string("stored check of ") + name);
        }
    }
    Reject(Container::xz, Join({good, ToBytes("trailing")}), Error::trailing_data, "trailing data");
    Reject(Container::xz, Join({good, Buffer(4), ToBytes("x")}), Error::trailing_data, "data after padding");
    Reject(Container::xz, Join({good, Buffer(3)}), Error::invalid_padding, "padding of 3");
    Reject(Container::xz, Join({good, Buffer(6), good}), Error::invalid_padding, "padding of 6");
    Reject(Container::xz, Join({Buffer(4), good}), Error::not_xz, "padding first");
    Reject(Container::xz, Join({good, std::vector(good.begin(), good.begin() + 3)}), Error::truncated, "half a second magic");
    Reject(Container::xz, Join({good, patched(good, 20, 0xff)}), Error::corrupt_data, "bad second stream");
    Reject(Container::lzma, good, Error::not_lzma, "xz as lzma");
    Reject(Container::xz, Fixture("xz-tool.lzma"), Error::not_xz, "lzma as xz");

    const auto legacy = Fixture("known-size.lzma");
    Reject(Container::lzma, {}, Error::not_lzma, "empty lzma");
    Reject(Container::lzma, ToBytes("plain text, longer than a header"), Error::not_lzma, "text lzma");
    Reject(Container::lzma, patched(legacy, 0, 225), Error::not_lzma, "properties above the range");
    Reject(Container::lzma, patched(legacy, 13, 1), Error::not_lzma, "range coder start");
    Reject(Container::lzma, Fixture("lc8.lzma"), Error::unsupported_properties, "lc=8");
    Reject(Container::lzma, Join({legacy, ToBytes("x")}), Error::trailing_data, "lzma trailing data");
    Reject(Container::lzma, Join({legacy, Buffer(8)}), Error::trailing_data, "lzma zero padding");
    Reject(Container::lzma, patched(legacy, 5, std::to_integer<unsigned>(legacy[5]) + 1), Error::truncated, "size one too large");
    Reject(Container::lzma, patched(legacy, 5, std::to_integer<unsigned>(legacy[5]) - 1), Error::corrupt_data, "size one too small");
}
void Bounds() {
    const Buffer zeros(16u << 20);
    for (const auto container : containers) {
        const auto bomb = xz::Compress(container, zeros).bytes;
        Check(bomb.size() < 20000, "bomb is not a bomb");
        xz::Limits limits;
        limits.maximumExpandedBytes = zeros.size();
        Check(xz::Decompress(container, bomb, limits).bytes.size() == zeros.size(), "expansion at its limit");
        limits.maximumExpandedBytes = zeros.size() - 1;
        Reject(container, bomb, Error::expansion_limit, "expansion limit", limits);
        for (const std::uint64_t small : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{65535}, std::uint64_t{65536}}) {
            limits.maximumExpandedBytes = small;
            Reject(container, bomb, Error::expansion_limit, "small expansion limit", limits);
            Check(xz::Decompress(container, xz::Compress(container, Buffer(static_cast<std::size_t>(small))).bytes, limits).bytes.size() == small, "at a small limit");
            Reject(container, xz::Compress(container, Buffer(static_cast<std::size_t>(small) + 1)).bytes, Error::expansion_limit, "one above a small limit", limits);
        }
        // Early means early: the first tenth of the bomb already exceeds a small limit, so the rest is never read.
        const Buffer start(bomb.begin(), bomb.begin() + static_cast<std::ptrdiff_t>(bomb.size() / 10));
        Reject(container, start, Error::expansion_limit, "start of the bomb", limits);
        Reject(container, start, Error::truncated, "start of the bomb without a small limit");
        limits = {};
        limits.maximumSourceBytes = bomb.size();
        Check(bool(xz::Decompress(container, bomb, limits)), "source at its limit");
        --limits.maximumSourceBytes;
        Reject(container, bomb, Error::source_limit, "source limit", limits);
        for (const auto& data : {Buffer{}, Noise(200000, 256)}) {
            limits = {};
            limits.maximumOutputBytes = xz::Compress(container, data).bytes.size();
            Check(bool(xz::Compress(container, data, 6, limits)), "output at its limit");
            --limits.maximumOutputBytes;
            Check(xz::Compress(container, data, 6, limits).error == Error::output_limit, "output limit");
        }
        // Writing shrinks the dictionary to fit the memory budget, and says so.
        const auto wide = Noise(1u << 19, 16);
        limits = {};
        limits.maximumCodecMemoryBytes = 4u << 20;
        const auto reduced = xz::Compress(container, wide, 9, limits), full = xz::Compress(container, wide, 9);
        Check(bool(reduced) && reduced.dictionaryReduced && reduced.dictionaryBytes < full.dictionaryBytes && full.dictionaryBytes == 1u << 19, "dictionary sizes");
        Check(xz::Decompress(container, reduced.bytes).bytes == wide, "reduced dictionary round trip");
        limits.maximumCodecMemoryBytes = 1000;
        Check(xz::Compress(container, wide, 9, limits).error == Error::memory_limit, "encoder memory limit");
    }
    // Totals run over all streams.
    const auto pair = Join({xz::Compress(Container::xz, ToBytes("12345")).bytes, xz::Compress(Container::xz, ToBytes("12345")).bytes});
    xz::Limits limits;
    limits.maximumExpandedBytes = 10;
    Check(bool(xz::Decompress(Container::xz, pair, limits)), "two streams at the limit");
    limits.maximumExpandedBytes = 9;
    Reject(Container::xz, pair, Error::expansion_limit, "two streams above the limit", limits);
    limits = {};
    limits.maximumStreams = 2;
    Check(bool(xz::Decompress(Container::xz, pair, limits)), "streams at the limit");
    limits.maximumStreams = 1;
    Reject(Container::xz, pair, Error::stream_limit, "stream limit", limits);
    // Decoder memory: a 1.5 GiB dictionary is refused by default, an 8 MiB one by a smaller budget.
    Reject(Container::xz, Fixture("dictionary-1536m.xz"), Error::memory_limit, "1.5 GiB dictionary");
    const auto preset6 = Fixture("arm.xz");
    limits = {};
    limits.maximumCodecMemoryBytes = 9u << 20;
    Check(bool(xz::Decompress(Container::xz, preset6, limits)), "8 MiB dictionary within 9 MiB");
    limits.maximumCodecMemoryBytes = 8u << 20;
    Reject(Container::xz, preset6, Error::memory_limit, "8 MiB dictionary within 8 MiB", limits);
}
// Empty 16-byte blocks that alternate between a 512 MiB and a 384 MiB dictionary: each change of
// size used to map and unmap a dictionary (a minute for the 64 MiB source limit).
void DictionaryChanges() {
    const auto put = [](Buffer& out, std::initializer_list<unsigned> values) { for (const auto value : values) out.push_back(static_cast<std::byte>(value)); };
    const auto number = [&](Buffer& out, std::size_t value) {
        for (; value >= 128; value >>= 7) put(out, {static_cast<unsigned>(value & 127) | 128});
        put(out, {static_cast<unsigned>(value)});
    };
    const auto seal = [](Buffer& out, std::size_t from) {
        const auto crc = Crc32(std::span(out).subspan(from));
        out.resize(out.size() + 4);
        Put32(out, out.size() - 4, crc);
    };
    const auto block = [&](unsigned dictionary) {
        Buffer out;
        put(out, {2, 0, 0x21, 1, dictionary, 0, 0, 0});
        seal(out, 0);
        put(out, {0, 0, 0, 0}); // LZMA2 end marker and block padding, no check
        return out;
    };
    constexpr std::size_t blocks = 800'000;
    const auto seconds = [&](const Buffer& large, const Buffer& smaller) {
        Buffer file;
        put(file, {0xfd, '7', 'z', 'X', 'Z', 0, 0, 0});
        file.resize(12);
        SealStreamHeader(file);
        for (std::size_t i = 0; i < blocks; ++i) file.insert(file.end(), (i % 2 ? smaller : large).begin(), (i % 2 ? smaller : large).end());
        const auto index = file.size();
        put(file, {0});
        number(file, blocks);
        for (std::size_t i = 0; i < blocks; ++i) put(file, {13, 0}); // block size without padding, content size
        while ((file.size() - index) % 4) put(file, {0});
        seal(file, index);
        Buffer footer(4);
        Put32(footer, 0, static_cast<std::uint32_t>((file.size() - index) / 4 - 1));
        put(footer, {0, 0});
        const auto crc = Crc32(footer);
        file.resize(file.size() + 4);
        Put32(file, file.size() - 4, crc);
        file.insert(file.end(), footer.begin(), footer.end());
        put(file, {'Y', 'Z'});
        const auto start = std::clock();
        const auto read = xz::Decompress(Container::xz, file);
        const auto used = static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC;
        Check(bool(read) && read.bytes.empty() && read.streams == 1, "alternating dictionaries: " + std::string(xz::ErrorCode(read.error)));
        return used;
    };
    const auto constant = seconds(block(34), block(34)), alternating = seconds(block(34), block(33));
    Check(alternating < 4 * constant + 0.5, "alternating dictionaries took " + std::to_string(alternating) + " CPU seconds, constant ones " + std::to_string(constant));
    // A kept dictionary is reused for real content of streams with larger and smaller ones.
    const auto data = Noise(150000, 5), tiny = Noise(3000, 5);
    const auto a = xz::Compress(Container::xz, data).bytes, b = xz::Compress(Container::xz, tiny).bytes, c = Fixture("arm.xz");
    const auto mixed = xz::Decompress(Container::xz, Join({a, c, b, a, c}));
    Check(bool(mixed) && mixed.bytes == Join({data, Plain(), tiny, data, Plain()}), "streams with changing dictionaries");
}
void Sweeps() {
    const auto first = xz::Compress(Container::xz, Noise(1500, 9)).bytes;
    const auto chain = Fixture("chain.xz");
    const auto good = Join({first, chain, Buffer(8), Fixture("sparc.xz")});
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto read = xz::Decompress(Container::xz, std::span(good).first(cut));
        const auto end = first.size() + chain.size();
        const bool whole = cut == first.size() || cut == end || cut == end + 4 || cut == end + 8;
        const auto error = cut == 0 ? Error::not_xz : whole ? Error::none : cut > end && cut < end + 8 ? Error::invalid_padding : Error::truncated;
        Check(read.error == error && (read || read.bytes.empty()), "truncation at " + std::to_string(cut) + ": " + std::string(xz::ErrorCode(read.error)));
    }
    for (const char* name : {"known-size.lzma", "known-size-end-marker.lzma", "end-marker.lzma"}) {
        const auto legacy = Fixture(name);
        for (std::size_t cut = 0; cut < legacy.size(); ++cut) {
            const auto read = xz::Decompress(Container::lzma, std::span(legacy).first(cut));
            Check(read.error == (cut == 0 ? Error::not_lzma : Error::truncated) && read.bytes.empty(),
                std::string(name) + " truncation at " + std::to_string(cut) + ": " + std::string(xz::ErrorCode(read.error)));
        }
    }
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    xz::Limits limits;
    limits.maximumExpandedBytes = 1u << 20;
    limits.maximumCodecMemoryBytes = 32u << 20;
    unsigned valid[2] = {}, rounds[2] = {};
    const Buffer bases[] = {Join({first, chain}), Fixture("ia64.xz"), Fixture("arm64.xz"), Fixture("known-size.lzma"), Fixture("end-marker.lzma")};
    for (int round = 0; round < 30000; ++round) {
        const auto which = static_cast<std::size_t>(round % 5);
        const auto container = which < 3 ? Container::xz : Container::lzma;
        auto bytes = bases[which];
        const auto range = round % 2 ? std::min<std::size_t>(bytes.size(), 48) : bytes.size();
        for (unsigned i = 0, count = 1 + next() % 3; i < count; ++i) bytes[next() % range] = static_cast<std::byte>(next());
        if (which < 3 && round % 3) { // reach the code behind the header checksums
            const std::size_t size = (std::to_integer<std::size_t>(bytes[12]) + 1) * 4;
            SealStreamHeader(bytes);
            if (12 + size <= bytes.size()) SealBlockHeader(bytes);
        }
        const auto read = xz::Decompress(container, bytes, limits);
        ++checks;
        ++rounds[which < 3 ? 0 : 1];
        if (read) ++valid[which < 3 ? 0 : 1];
        else if (!read.bytes.empty()) throw std::runtime_error("failure with data");
    }
    // Without a checksum .lzma accepts many changes; .xz only those in unchecked content or to the same value.
    Check(valid[0] > 50 && valid[0] < rounds[0] / 2 && valid[1] > 50 && valid[1] < rounds[1],
        "mutations are not informative: " + std::to_string(valid[0]) + " " + std::to_string(valid[1]));
}
std::string Value(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_xz_register(formats);
    arken_fmt_tar_register(formats);
    for (const char* name : {"a.xz", "a.TXZ", "a.tar.xz"}) Check(formats.formatForFileName(name) == formats.format("xz"), name);
    for (const char* name : {"a.lzma", "a.tar.lzma"}) Check(formats.formatForFileName(name) == formats.format("lzma"), name);
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format == "tar") continue;
        ++samples;
        for (const char* id : {"xz", "lzma"}) Check(formats.format(id)->sniff(sample.bytes) == (sample.format == id), "sniff " + sample.name);
        const auto converted = formats.convert(sample.format, sample.format, sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/x-" + sample.format, "sample route " + sample.name);
        const auto other = formats.convert(sample.format, sample.format == "xz" ? "lzma" : "xz", sample.bytes);
        Check(bool(other), "xz to lzma and back");
        const auto unpacked = formats.convert(sample.format, "tar", sample.bytes);
        Check(bool(unpacked) && bool(tar::TarRead(unpacked.bytes)) && bool(formats.convert("tar", sample.format, unpacked.bytes)), "tar routes");
    }
    Check(samples == 4, "samples missing");

    models::Archive one;
    models::ArchiveEntry entry;
    entry.path = "dir/one.txt"; entry.mode = 0640; entry.hasModified = true; entry.modifiedUnixSeconds = 1700000000; entry.data = ToBytes("one");
    one.entries = {entry};
    const auto single = tar::TarWrite(one).bytes;
    for (const auto& [id, container] : {std::pair{"xz", Container::xz}, std::pair{"lzma", Container::lzma}}) {
        auto made = formats.convert("tar", id, single);
        Check(bool(made) && xz::Decompress(container, made.bytes).bytes == ToBytes("one") && Value(made.report, "payload_written") == "file"
            && Value(made.report, "entry_name_dropped") == "true" && Value(made.report, "entry_metadata_dropped") == "true", "one-file archive");
        registry::Options options;
        options.set("container", "tar");
        options.set("preset", "0");
        made = formats.convert("tar", id, single, options);
        Check(bool(made) && xz::Decompress(container, made.bytes).bytes == single && Value(made.report, "payload_written") == "tar", "container=tar");
        const auto back = formats.convert(id, "tar", made.bytes);
        Check(bool(back) && back.bytes == single && Value(back.report, "payload") == "tar" && Value(back.report, "files") == "1"
            && Value(back.report, "integrity_check") == (container == Container::xz ? "crc64" : "none"), "tar payload expands");
        options = {};
        options.set("expand_tar", "false");
        const auto kept = formats.convert(id, "tar", made.bytes, options);
        Check(bool(kept) && tar::TarRead(kept.bytes).archive.entries[0].data == single && tar::TarRead(kept.bytes).archive.entries[0].path == "data", "expand_tar=false");
        for (const auto& [name, value] : {std::pair{"preset", "10"}, std::pair{"preset", "-1"}, std::pair{"preset", "x"}, std::pair{"container", "zip"}, std::pair{"other", "1"}}) {
            options = {};
            options.set(name, value);
            Check(formats.convert("tar", id, single, options).failure->code == "invalid_options", std::string("bad option ") + name);
        }
        options = {};
        options.set("expand_tar", "1");
        Check(formats.convert(id, "tar", made.bytes, options).failure->code == "invalid_options", "bad expand_tar");
        const auto truncatedTar = xz::Compress(container, std::span(single).first(600)).bytes;
        Check(formats.convert(id, "tar", truncatedTar).failure->code == "truncated", "truncated tar payload accepted");
        registry::Limits limits;
        limits.maximumModelBytes = 1u << 20;
        Check(formats.convert(id, id, xz::Compress(container, Buffer((1u << 20) + 1)).bytes, {}, limits).failure->code == "model_limit", "registry expansion limit");
    }
    Check(Value(formats.convert("xz", "xz", Fixture("streams.xz")).report, "integrity_check") == "crc32,crc64,sha256"
        && Value(formats.convert("xz", "xz", Fixture("streams.xz")).report, "stream_padding_bytes") == "12", "stream report");
    Check(formats.convert("xz", "xz", Fixture("dictionary-1536m.xz")).failure->code == "memory_limit", "registry memory limit");
    auto wide = Fixture("end-marker.lzma");
    Put32(wide, 1, 0xffffffffu);
    Check(bool(formats.convert("lzma", "lzma", wide)), "4 GiB dictionary field through the registry");
}

// Oracle modes for xz_oracle.py.
int Unpack(const std::string& kind, const std::string& from, const std::string& to) {
    xz::Limits limits;
    limits.maximumSourceBytes = limits.maximumExpandedBytes = 1ull << 30;
    limits.maximumCodecMemoryBytes = limits.maximumExpandedBytes + (1u << 20);
    const auto read = xz::Decompress(kind == "xz" ? Container::xz : Container::lzma, Load(from), limits);
    if (!read) { std::printf("%s\n", std::string(xz::ErrorCode(read.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(read.bytes.data()), static_cast<std::streamsize>(read.bytes.size()));
    return 0;
}
int Pack(const std::string& kind, const std::string& preset, const std::string& from, const std::string& to) {
    const auto written = xz::Compress(kind == "xz" ? Container::xz : Container::lzma, Load(from), std::stoi(preset));
    if (!written) { std::printf("%s\n", std::string(xz::ErrorCode(written.error)).c_str()); return 1; }
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(written.bytes.data()), static_cast<std::streamsize>(written.bytes.size()));
    return 0;
}
int List(const std::string& kind, const std::string& path) {
    registry::Registry formats;
    arken_fmt_xz_register(formats);
    registry::Limits limits;
    limits.maximumSourceBytes = 256u << 20;
    for (const auto& decoder : formats.decoders()) {
        if (decoder.format != kind) continue;
        const auto decoded = decoder.run(Load(path), {}, limits);
        if (!decoded) { std::printf("%s: %s\n", decoded.failure->code.c_str(), decoded.failure->message.c_str()); return 1; }
        for (const auto& e : registry::ModelAs<models::Archive>(decoded.model).entries)
            std::printf("%s\t%zu\t%08x\t%s\n", e.kind == Kind::file ? "file" : e.kind == Kind::directory ? "directory" : "symlink", e.data.size(),
                e.kind == Kind::file ? Crc32(e.data) : 0u, e.path.c_str());
    }
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "";
        if (argc == 2 && mode == "--version") { std::printf("%s\n", std::string(xz::revision).c_str()); return 0; }
        if (argc == 2 && mode == "--plain") {
            const auto plain = Plain();
            std::fwrite(plain.data(), 1, plain.size(), stdout);
            return 0;
        }
        if (argc == 5 && mode == "--unpack") return Unpack(argv[2], argv[3], argv[4]);
        if (argc == 6 && mode == "--pack") return Pack(argv[2], argv[3], argv[4], argv[5]);
        if (argc == 4 && mode == "--list") return List(argv[2], argv[3]);
        RoundTrips(); Variants(); Rejections(); Bounds(); DictionaryChanges(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("xz format checks passed: %u\n", checks);
    return 0;
}
