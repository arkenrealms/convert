#include "arken_fmt_wavpack_v1/wavpack.hpp"
#include "../src/md5.hpp"
#include "../src/samples.hpp"
#include "fixtures.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace wavpack = arken::fmt::wavpack;
namespace registry = arken::file_conversion::v1::registry;
using wavpack::Error;
using Bytes = std::vector<std::byte>;
using arken::audio::v1::Audio;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
void CheckError(const Bytes& bytes, Error expected, const std::string& what, const wavpack::Limits& limits = {}) {
    const auto decoded = wavpack::Decode(bytes, limits);
    Check(decoded.error == expected, what + ": got " + std::string(wavpack::ErrorCode(decoded.error)));
    Check(expected == Error::none || (decoded.audio.samples.empty() && !decoded.audio.frames), what + ": partial audio");
}
struct Random {
    std::uint32_t state;
    std::uint32_t operator()() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
};
enum class Kind { tone, noise, silence };
Audio Make(std::uint32_t bits, std::uint32_t channels, std::uint32_t frames, Kind kind = Kind::tone, std::uint32_t rate = 44100) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames;
    const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = -low - 1;
    Random random{12345 + bits * 64 + channels};
    for (std::uint32_t f = 0; f < frames; ++f)
        for (std::uint32_t c = 0; c < channels; ++c) {
            std::int64_t value = 0;
            if (kind == Kind::noise) value = low + static_cast<std::int64_t>(random() % static_cast<std::uint64_t>(high - low + 1));
            if (kind == Kind::tone) value = static_cast<std::int64_t>(std::sin(f * (0.02 + 0.007 * c)) * static_cast<double>(high) * 0.6);
            if (kind != Kind::silence && f == 0) value = low;
            if (kind != Kind::silence && f == 1) value = high;
            audio.samples.push_back(static_cast<std::int32_t>(value));
        }
    return audio;
}
std::uint32_t Get32(const Bytes& b, std::size_t p) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(b.at(p + i)) << (8 * i);
    return v;
}
void Put32(Bytes& b, std::size_t p, std::uint32_t v) { for (unsigned i = 0; i < 4; ++i) b.at(p + i) = std::byte((v >> (8 * i)) & 0xff); }
struct Block { std::size_t at, size; };
std::vector<Block> Blocks(const Bytes& b) {
    std::vector<Block> out;
    for (std::size_t p = 0; p + 32 <= b.size() && std::memcmp(b.data() + p, "wvpk", 4) == 0; p += out.back().size) out.push_back({p, Get32(b, p + 4) + std::size_t{8}});
    return out;
}
// Lossless blocks end with a four-byte checksum item; recompute it after an edit.
void Repair(Bytes& b, const Block& block) {
    std::uint32_t sum = 0xffffffffu;
    const std::size_t end = block.at + block.size - 6;
    for (std::size_t p = block.at; p < end; p += 2) sum = sum * 3 + (std::to_integer<std::uint32_t>(b.at(p)) | (std::to_integer<std::uint32_t>(b.at(p + 1)) << 8));
    Put32(b, end + 2, sum);
}
Bytes Insert(const Bytes& source, std::size_t index, std::initializer_list<unsigned> item) {
    Bytes b = source, extra;
    for (const auto v : item) extra.push_back(std::byte(v));
    auto block = Blocks(b).at(index);
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(block.at + block.size - 6), extra.begin(), extra.end());
    block.size += extra.size();
    Put32(b, block.at + 4, static_cast<std::uint32_t>(block.size - 8));
    Repair(b, block);
    return b;
}
template <class Edit> Bytes Edited(const Bytes& source, std::size_t index, Edit edit) {
    Bytes b = source;
    const auto block = Blocks(b).at(index);
    edit(b, block.at);
    Repair(b, block);
    return b;
}
Bytes Flags(const Bytes& source, std::size_t index, std::uint32_t clear, std::uint32_t set) {
    return Edited(source, index, [&](Bytes& b, std::size_t at) { Put32(b, at + 24, (Get32(b, at + 24) & ~clear) | set); });
}
Bytes Join(std::initializer_list<Bytes> parts) { Bytes out; for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end()); return out; }
Bytes Text(std::string_view text) { const auto b = std::as_bytes(std::span(text)); return {b.begin(), b.end()}; }
Bytes Copy(std::span<const std::uint8_t> data) { const auto b = std::as_bytes(data); return {b.begin(), b.end()}; }
Bytes Encoded(const Audio& audio) {
    auto encoded = wavpack::Encode(audio);
    Check(bool(encoded), "encode failed: " + std::string(wavpack::ErrorCode(encoded.error)));
    return std::move(encoded.bytes);
}

void Hash() {
    const auto md5 = [](std::string_view text, std::size_t step) {
        wavpack::detail::Md5Hash hash;
        const auto* data = reinterpret_cast<const std::uint8_t*>(text.data());
        for (std::size_t p = 0; p < text.size(); p += step) hash.update({data + p, std::min(step, text.size() - p)});
        std::string hex;
        for (const auto b : hash.finish()) { char two[3]; std::snprintf(two, sizeof two, "%02x", b); hex += two; }
        return hex;
    };
    Check(md5("", 1) == "d41d8cd98f00b204e9800998ecf8427e", "MD5 of nothing");
    Check(md5("abc", 1) == "900150983cd24fb0d6963f7d28e17f72", "MD5 of abc");
    const std::string digits = "12345678901234567890123456789012345678901234567890123456789012345678901234567890";
    for (const std::size_t step : {1u, 7u, 63u, 64u, 80u}) Check(md5(digits, step) == "57edf4a22be3c955ac49da2e2107b67a", "MD5 of digits");
    Check(md5("abcdefghijklmnopqrstuvwxyz", 5) == "c3fcd3d76192e4007dfb496cca67e13b", "MD5 of the alphabet");
}
void RoundTrips() {
    for (const std::uint32_t bits : {4u, 5u, 8u, 11u, 12u, 16u, 17u, 20u, 24u, 25u, 31u, 32u})
        for (const std::uint32_t channels : {1u, 2u, 3u, 6u, 8u, 17u, 32u})
            for (const auto kind : {Kind::tone, Kind::noise, Kind::silence}) {
                const std::uint32_t frames = channels > 8 ? 300 : bits == 16 || bits == 24 ? 30000 : 1000;
                const auto audio = Make(bits, channels, frames, kind, bits * 1000 + channels);
                const auto bytes = Encoded(audio);
                Check(bytes == Encoded(audio), "encoding is not deterministic");
                const auto decoded = wavpack::Decode(bytes);
                Check(bool(decoded), "decode failed: " + std::string(wavpack::ErrorCode(decoded.error)));
                Check(decoded.audio.samples == audio.samples && decoded.audio.frames == frames && decoded.audio.channels == channels
                    && decoded.audio.bitsPerSample == bits && decoded.audio.sampleRate == audio.sampleRate && !decoded.audio.channelMask, "round trip changed audio");
                Check(decoded.report.md5 == wavpack::Md5::verified && !decoded.report.lossy && !decoded.report.unknownLength
                    && !decoded.report.trailingBytes && !decoded.report.tagBytes, "round trip report");
            }
    for (const std::uint32_t frames : {1u, 2u, 3u, 15u, 131072u, 262145u}) {
        const auto audio = Make(16, 2, frames);
        Check(wavpack::Decode(Encoded(audio)).audio.samples == audio.samples, "frame count round trip");
    }
    for (const std::uint32_t rate : {1u, 7999u, 8000u, 192000u, 768000u, 16777216u, 0x7fffffffu}) {
        const auto audio = Make(16, 1, 500, Kind::tone, rate);
        Check(wavpack::Decode(Encoded(audio)).audio.sampleRate == rate, "sample rate round trip");
    }
    // Speaker masks, including one with the reserved top bit.
    struct Case { std::uint32_t channels, mask; };
    for (const auto [channels, mask] : {Case{1, 1}, Case{1, 0}, Case{2, 0}, Case{2, 0x30}, Case{4, 0x33}, Case{6, 0x3f}, Case{6, 0x60f}, Case{8, 0x63f},
             Case{6, 3}, Case{12, 0x80000001u}, Case{20, 0x3ffffu}}) {
        auto audio = Make(16, channels, 200);
        audio.channelMask = mask;
        const auto encoded = wavpack::Encode(audio);
        const auto decoded = wavpack::Decode(encoded.bytes);
        Check(bool(decoded) && !encoded.channelMaskDropped && decoded.audio.channelMask == mask && decoded.audio.samples == audio.samples, "channel mask round trip");
    }
    for (const auto [channels, mask] : {Case{1, 3}, Case{2, 7}, Case{3, 0}, Case{1, 4}, Case{2, 3}}) {
        auto audio = Make(16, channels, 200);
        audio.channelMask = mask;
        const auto encoded = wavpack::Encode(audio);
        const auto decoded = wavpack::Decode(encoded.bytes);
        Check(bool(decoded) && encoded.channelMaskDropped && !decoded.audio.channelMask && decoded.audio.samples == audio.samples, "unstorable mask not reported");
    }
}
void Hybrid() {
    const auto source = Copy(wavpack::detail::kHybridMono);
    const auto decoded = wavpack::Decode(source);
    Check(bool(decoded) && decoded.report.lossy && decoded.report.md5 == wavpack::Md5::absent && decoded.audio.bitsPerSample == 16
        && decoded.audio.frames == 256 && decoded.audio.channels == 1 && decoded.audio.sampleRate == 8000, "hybrid sample");
    // The source is trunc(12000 sin(0.2 i)); four bits per sample keep it within a few percent.
    std::int32_t worst = 0;
    bool exact = true;
    for (std::size_t i = 0; i < 256; ++i) {
        const auto difference = std::abs(decoded.audio.samples[i] - static_cast<std::int32_t>(12000 * std::sin(static_cast<double>(i) * .2)));
        worst = std::max(worst, difference);
        exact = exact && !difference;
    }
    Check(!exact && worst < 1500, "hybrid sample is not an approximation of its source: " + std::to_string(worst));
}
void Rejections() {
    const auto good = Encoded(Make(16, 2, 60000));
    const auto count = Blocks(good).size();
    Check(count >= 4, "expected several audio blocks and a signature block");
    CheckError({}, Error::truncated, "empty input");
    CheckError(Text("RIFFxxxxWAVEfmt "), Error::wrong_magic, "WAV");
    CheckError(Text("RIFFxxxxWAVEfmt ................data....wvpk\x20\0\0\0"), Error::unsupported_version, "legacy WavPack");
    CheckError(Text("fLaC............................"), Error::wrong_magic, "FLAC");
    CheckError(Copy(fixtures::kFloat), Error::unsupported_float, "float");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { b[at + 8] = std::byte{1}; }), Error::unsupported_version, "stream version 0x401");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { b[at + 8] = std::byte{0x11}; }), Error::unsupported_version, "stream version 0x411");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { b[at + 9] = std::byte{0}; b[at + 8] = std::byte{3}; }), Error::unsupported_version, "stream version 3");
    CheckError(Flags(good, 0, 0, 0x80000000u), Error::unsupported_dsd, "DSD flag");
    CheckError(Flags(good, 1, 0, 0x80), Error::unsupported_float, "float flag in a later block");
    CheckError(Insert(good, 0, {0x0e, 1, 0, 0}), Error::unsupported_dsd, "DSD data");
    CheckError(Insert(good, 0, {0x0f, 1, 0, 0}), Error::unsupported_metadata, "unknown required metadata");
    CheckError(Insert(good, 0, {0x26, 1, 0, 0}), Error::corrupt_block, "short MD5");
    CheckError(Insert(good, 0, {0x0a, 0}), Error::corrupt_stream, "empty audio bitstream");
    CheckError(Flags(good, 0, 0x7c0000, 0x6000 | (0x1fu << 13)), Error::invalid_header, "shift wider than the sample");
    CheckError(Flags(good, 1, 3, 2), Error::invalid_layout, "sample width changes");
    CheckError(Flags(good, 1, 0x800, 0), Error::invalid_layout, "missing initial block");
    CheckError(Flags(good, 1, 0x1000, 0), Error::invalid_layout, "missing final block");
    CheckError(Flags(good, 1, 0, 0x40000004u), Error::corrupt_block, "mono and false stereo together");
    CheckError(Flags(good, 1, 0, 4), Error::invalid_layout, "channel count changes");
    CheckError(Edited(good, 1, [](Bytes& b, std::size_t at) { Put32(b, at + 16, Get32(b, at + 16) + 1); }), Error::invalid_layout, "gap between blocks");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { Put32(b, at + 16, 5); }), Error::truncated, "missing start");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { Put32(b, at + 12, 59999); }), Error::invalid_layout, "more audio than declared");
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { Put32(b, at + 12, 60001); }), Error::truncated, "less audio than declared");
    CheckError(Edited(good, 1, [](Bytes& b, std::size_t at) { Put32(b, at + 28, 0); }), Error::corrupt_stream, "audio CRC");
    CheckError(Edited(good, 1, [](Bytes& b, std::size_t at) { Put32(b, at + 20, 0x30000); }), Error::corrupt_block, "block sample bound");
    // The stored signature: wrong, or missing although the configuration announces it.
    const auto blocks = Blocks(good);
    const auto& last = blocks.back();
    Check(Get32(good, last.at + 20) == 0, "the signature block holds no audio");
    CheckError(Edited(good, count - 1, [](Bytes& b, std::size_t at) { b[at + 34] ^= std::byte{1}; }), Error::checksum_mismatch, "wrong MD5");
    CheckError(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(last.at)), Error::truncated, "missing MD5");
    CheckError(Bytes(good.begin() + static_cast<std::ptrdiff_t>(last.at), good.end()), Error::no_audio, "metadata only");
    // Block removed from the middle, and a file appended to itself.
    Bytes cut = good;
    cut.erase(cut.begin() + static_cast<std::ptrdiff_t>(blocks[1].at), cut.begin() + static_cast<std::ptrdiff_t>(blocks[2].at));
    CheckError(cut, Error::invalid_layout, "missing middle block");
    CheckError(Join({good, good}), Error::invalid_layout, "concatenated files");
    Bytes bad = good;
    bad[blocks[1].at] = std::byte{'x'};
    CheckError(bad, Error::corrupt_block, "damaged block magic");
    bad = good; Put32(bad, 4, 0x200000);
    CheckError(bad, Error::corrupt_block, "oversized block");
    bad = good; Put32(bad, 4, 23);
    CheckError(bad, Error::corrupt_block, "undersized block");
    for (std::size_t p = 32; p < good.size(); p += 97) { // every byte is under a block checksum
        bad = good; bad[p] ^= std::byte{0x10};
        const auto decoded = wavpack::Decode(bad);
        Check(!decoded && decoded.audio.samples.empty(), "damaged byte accepted");
    }
    // A correction stream without a main stream.
    auto correction = good;
    const auto first = Blocks(correction)[0];
    for (std::size_t p = first.at + 32; p + 2 <= first.at + first.size;) {
        const auto raw = std::to_integer<unsigned>(correction[p]);
        std::size_t size = std::to_integer<std::size_t>(correction[p + 1]) * 2, head = 2;
        if (raw & 0x80) { size += (std::to_integer<std::size_t>(correction[p + 2]) << 9) + (std::to_integer<std::size_t>(correction[p + 3]) << 17); head = 4; }
        if ((raw & 0x3f) == 0x0a) correction[p] = std::byte((raw & 0xc0) | 0x0b);
        p += head + size;
    }
    Repair(correction, first);
    CheckError(correction, Error::unsupported_correction_file, "correction file");
    // Encoder side.
    const auto encodeError = [](Audio audio, Error expected, const std::string& what, const wavpack::Limits& limits = {}) {
        const auto encoded = wavpack::Encode(audio, limits);
        Check(encoded.error == expected && encoded.bytes.empty(), what + ": got " + std::string(wavpack::ErrorCode(encoded.error)));
    };
    auto audio = Make(16, 1, 4);
    audio.bitsPerSample = 3; encodeError(audio, Error::unsupported_bit_depth, "3-bit");
    audio.bitsPerSample = 33; encodeError(audio, Error::unsupported_bit_depth, "33-bit");
    audio.bitsPerSample = 15; encodeError(audio, Error::invalid_audio, "out-of-range sample");
    audio = Make(16, 1, 4); audio.frames = 5; encodeError(audio, Error::invalid_audio, "frame count mismatch");
    audio = Make(16, 1, 4); audio.sampleRate = 0; encodeError(audio, Error::sample_rate_limit, "zero rate");
    audio.sampleRate = 0x80000000u; encodeError(audio, Error::sample_rate_limit, "rate above 31 bits");
    audio = Make(16, 1, 4); audio.channels = 0; encodeError(audio, Error::channel_limit, "zero channels");
    encodeError(Make(16, 33, 2), Error::channel_limit, "33 channels");
    encodeError(Make(16, 1, 0), Error::empty_audio, "no frames");
    wavpack::Limits limits;
    const auto size = Encoded(Make(16, 2, 60000)).size();
    limits.maximumOutputBytes = size;
    Check(bool(wavpack::Encode(Make(16, 2, 60000), limits)), "output at the limit");
    limits.maximumOutputBytes = size - 1; encodeError(Make(16, 2, 60000), Error::output_limit, "output limit", limits);
    limits.maximumOutputBytes = 10; encodeError(Make(16, 2, 60000), Error::output_limit, "small output limit", limits);
    limits = {}; limits.maximumTotalSamples = 7; encodeError(Make(16, 2, 4), Error::sample_limit, "encoder sample limit", limits);
}
void Accepted() {
    const auto audio = Make(16, 2, 60000);
    const auto good = Encoded(audio);
    // Undeclared length: every block says "unknown"; then "zero", as some streaming writers leave it.
    for (const std::uint32_t total : {0xffffffffu, 0u}) {
        Bytes b = good;
        for (const auto& block : Blocks(b)) { Put32(b, block.at + 12, total); Repair(b, block); }
        const auto decoded = wavpack::Decode(b);
        Check(bool(decoded) && decoded.report.unknownLength && decoded.audio.samples == audio.samples, "undeclared length");
        b[Blocks(b)[2].at] = std::byte{0};
        CheckError(b, Error::corrupt_block, "damaged file of undeclared length");
        b = good;
        for (const auto& block : Blocks(b)) { Put32(b, block.at + 12, total); Repair(b, block); }
        b.push_back(std::byte{0});
        CheckError(b, Error::corrupt_block, "trailing data after undeclared length");
    }
    auto decoded = wavpack::Decode(Insert(Insert(good, 0, {0x3e, 1, 7, 7}), 1, {0x21, 1, 1, 2}));
    Check(bool(decoded) && decoded.report.unknownMetadata == 1 && decoded.report.wrapperBytes == 80 + 2 && decoded.audio.samples == audio.samples, "optional metadata");
    // A single block with the checksum bit clear and the checksum itself retyped is a valid WavPack 4 block.
    Bytes old = good;
    for (const auto& block : Blocks(old)) {
        old[block.at + block.size - 6] = std::byte{0x3e};
        Put32(old, block.at + 24, Get32(old, block.at + 24) & ~0x10000000u);
    }
    decoded = wavpack::Decode(old);
    Check(bool(decoded) && decoded.audio.samples == audio.samples && decoded.report.md5 == wavpack::Md5::verified, "blocks without checksums");
    // Tags.
    const auto ape = [](bool header, std::size_t payload) {
        const auto edge = [&](bool isHeader) {
            Bytes b = Text("APETAGEX");
            b.resize(32);
            Put32(b, 8, 2000); Put32(b, 12, static_cast<std::uint32_t>(payload + 32)); Put32(b, 16, 1);
            Put32(b, 20, (header ? 0x80000000u : 0u) | (isHeader ? 0x20000000u : 0u));
            return b;
        };
        return Join({header ? edge(true) : Bytes{}, Bytes(payload, std::byte{'a'}), edge(false)});
    };
    const auto id3v1 = Join({Text("TAG"), Bytes(125)});
    const auto id3v2 = Join({Text(std::string_view("ID3\x04\0\0\0\0\x01\x02", 10)), Bytes(130)});
    struct Case { Bytes bytes; std::uint32_t v1, v2, ape; std::uint64_t tagBytes, trailing; };
    for (const auto& c : {Case{Join({good, ape(true, 50)}), 0, 0, 1, 114, 0}, Case{Join({good, ape(false, 50)}), 0, 0, 1, 82, 0}, Case{Join({good, id3v1}), 1, 0, 0, 128, 0},
             Case{Join({good, ape(true, 9), id3v1}), 1, 0, 1, 201, 0}, Case{Join({id3v2, good}), 0, 1, 0, 140, 0}, Case{Join({ape(true, 20), good}), 0, 0, 1, 84, 0},
             Case{Join({id3v2, id3v2, good, id3v2, ape(false, 1), id3v1}), 1, 3, 1, 581, 0}, Case{Join({good, Bytes(77)}), 0, 0, 0, 0, 77},
             Case{Join({good, Text("junk"), id3v1}), 1, 0, 0, 128, 4}}) {
        const auto d = wavpack::Decode(c.bytes);
        Check(bool(d) && d.audio.samples == audio.samples, "tagged file: " + std::string(wavpack::ErrorCode(d.error)));
        Check(d.report.id3v1Tags == c.v1 && d.report.id3v2Tags == c.v2 && d.report.apeTags == c.ape && d.report.tagBytes == c.tagBytes
            && d.report.trailingBytes == c.trailing, "tag report");
    }
    CheckError(Join({good, Text("wvp")}), Error::truncated, "cut trailing block");
    CheckError(Bytes(id3v2.begin(), id3v2.end() - 1), Error::truncated, "cut ID3v2 tag");
    CheckError(id3v2, Error::truncated, "ID3v2 tag alone");
    Bytes many = good;
    for (int i = 0; i < 16; ++i) many = Join({id3v2, many});
    CheckError(many, Error::none, "sixteen tags");
    CheckError(Join({id3v2, many}), Error::metadata_limit, "seventeen tags");
    wavpack::Limits limits; limits.maximumTagBytes = 140;
    CheckError(Join({id3v2, good}), Error::none, "tag at the size limit", limits);
    limits.maximumTagBytes = 139;
    CheckError(Join({id3v2, good}), Error::metadata_limit, "tag over the size limit", limits);
    // Metadata-only blocks before the audio.
    const auto signature = Blocks(good).back();
    const Bytes meta(good.begin() + static_cast<std::ptrdiff_t>(signature.at), good.end());
    Bytes led = good;
    for (int i = 0; i < 16; ++i) led = Join({meta, led});
    CheckError(led, Error::none, "sixteen leading metadata blocks");
    CheckError(Join({meta, led}), Error::metadata_limit, "seventeen leading metadata blocks");
}
void LimitsAreExact() {
    const auto good = Encoded(Make(16, 3, 100));
    wavpack::Limits limits;
    limits.maximumTotalSamples = 300; CheckError(good, Error::none, "samples at the limit", limits);
    limits.maximumTotalSamples = 299; CheckError(good, Error::sample_limit, "samples over the limit", limits);
    limits = {}; limits.maximumChannels = 3; CheckError(good, Error::none, "channels at the limit", limits);
    limits.maximumChannels = 2; CheckError(good, Error::channel_limit, "channels over the limit", limits);
    limits.maximumChannels = 1; CheckError(Encoded(Make(16, 2, 9)), Error::channel_limit, "stereo over the limit", limits);
    limits = {}; limits.maximumSourceBytes = good.size(); CheckError(good, Error::none, "source at the limit", limits);
    limits.maximumSourceBytes = good.size() - 1; CheckError(good, Error::source_limit, "source over the limit", limits);
    // Undeclared length is bounded while blocks are counted; a huge declared one before any allocation.
    auto endless = Encoded(Make(16, 1, 30000, Kind::silence));
    for (const auto& block : Blocks(endless)) { Put32(endless, block.at + 12, 0xffffffffu); Repair(endless, block); }
    limits = {}; limits.maximumTotalSamples = 29999; CheckError(endless, Error::sample_limit, "undeclared length over the limit", limits);
    CheckError(Edited(good, 0, [](Bytes& b, std::size_t at) { b[at + 11] = std::byte{0xff}; }), Error::sample_limit, "40-bit declared length");
}
void Damage() {
    std::vector<Bytes> sources{Copy(wavpack::detail::kLosslessStereo), Copy(wavpack::detail::kHybridMono), Encoded(Make(24, 6, 400)),
        Encoded(Make(32, 2, 700, Kind::noise)), Encoded(Make(12, 1, 1500)), Encoded(Make(16, 2, 30000))};
    for (const auto& source : sources) {
        const std::size_t step = source.size() < 6000 ? 1 : 61;
        for (std::size_t cut = 0; cut < source.size(); cut += step) {
            const auto partial = wavpack::Decode(std::span(source).first(cut));
            Check(!partial && partial.audio.samples.empty(), "truncated input accepted at " + std::to_string(cut));
        }
    }
    Random random{0x5eed1234};
    unsigned accepted = 0, rejected = 0;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const auto& source = sources[s];
        const auto blocks = Blocks(source);
        for (unsigned round = 0; round < (s < 5 ? 1500u : 150u); ++round) {
            Bytes b = source;
            for (unsigned edits = 1 + random() % 3; edits; --edits) {
                const std::size_t span = random() % 2 ? std::min<std::size_t>(b.size(), 400) : b.size();
                b[random() % span] = std::byte(random() & 0xff);
            }
            // Two rounds in three get valid checksums again, so the damage reaches the decoder.
            // Hybrid blocks carry a two-byte checksum; there the flag is cleared and the item retyped.
            if (round % 3)
                for (const auto& block : blocks) {
                    if (s == 1) { b[block.size - 4] = std::byte{0x3e}; b[27] &= std::byte{0xef}; }
                    else { Put32(b, block.at + 4, static_cast<std::uint32_t>(block.size - 8)); Repair(b, block); }
                }
            const auto decoded = wavpack::Decode(b);
            Check(decoded ? decoded.audio.samples.size() == decoded.audio.frames * decoded.audio.channels : decoded.audio.samples.empty(), "inconsistent result");
            ++(decoded ? accepted : rejected);
        }
    }
    Check(rejected > accepted && accepted > 0, "mutation sweep did not exercise both outcomes");
    std::printf("mutations: %u accepted, %u rejected\n", accepted, rejected);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_wavpack_register(formats);
    Check(formats.format("wavpack") && formats.formatForFileName("Song.WV") == formats.format("wavpack"), "format lookup failed");
    Check(formats.canConvert("wavpack", "wavpack") && formats.samples().size() == 2, "route or samples missing");
    for (const auto& sample : formats.samples()) {
        Check(formats.format("wavpack")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert(sample.format, "wavpack", sample.bytes);
        Check(bool(converted) && converted.mediaType == "audio/x-wavpack" && !converted.lossy, "sample did not convert");
        const auto before = wavpack::Decode(sample.bytes), after = wavpack::Decode(converted.bytes);
        Check(before.audio.samples == after.audio.samples && !after.report.lossy, "registry route changed audio");
        const bool hybrid = sample.name.starts_with("hybrid");
        Check(before.report.lossy == hybrid, "sample kind");
        if (!hybrid) Check(converted.bytes == sample.bytes, "our own sample is not reproduced byte for byte");
        const auto reported = [&](std::string_view name, std::string_view value) {
            return std::any_of(converted.report.begin(), converted.report.end(), [&](const auto& e) { return e.first == name && e.second == value; });
        };
        Check(reported("lossy_source", hybrid ? "true" : "false") && reported("md5", hybrid ? "absent" : "verified")
            && reported("wrapper_bytes_dropped", hybrid ? "44" : "80") && reported("tags_skipped", "0"), "report entries missing");
    }
    const auto& bytes = formats.samples().front().bytes;
    registry::Options options; options.set("quality", "5");
    Check(formats.convert("wavpack", "wavpack", bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits; limits.maximumSourceBytes = 8;
    Check(formats.convert("wavpack", "wavpack", bytes, {}, limits).failure->code == "source_limit", "registry source limit ignored");
    limits = {}; limits.maximumModelBytes = 128 * 4 - 1;
    Check(formats.convert("wavpack", "wavpack", bytes, {}, limits).failure->code == "sample_limit", "registry model limit ignored");
    Check(formats.convert("wavpack", "wavpack", Copy(fixtures::kFloat)).failure->code == "unsupported_float", "float failure lost");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(wavpack::revision).c_str()); return 0; }
    try { Hash(); RoundTrips(); Hybrid(); Rejections(); Accepted(); LimitsAreExact(); Damage(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("WavPack format checks passed: %u\n", checks);
    return 0;
}
