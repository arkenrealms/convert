#include "arken_fmt_pcm_v1/pcm.hpp"
#include "arken_fmt_pcm_v1/samples.hpp"
#include "vectors.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace pcm = arken::fmt::pcm;
namespace registry = arken::file_conversion::v1::registry;
using File = std::vector<std::byte>;
using Audio = pcm::Audio;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// Little helper that assembles files field by field.
struct Out {
    File bytes;
    Out& tag(const char* id) {
        for (int i = 0; i < 4; ++i) bytes.push_back(std::byte(std::uint8_t(id[i])));
        return *this;
    }
    Out& le(std::uint64_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i) bytes.push_back(std::byte((v >> (8 * i)) & 0xFF));
        return *this;
    }
    Out& be(std::uint64_t v, unsigned n) {
        for (unsigned i = n; i-- > 0;) bytes.push_back(std::byte((v >> (8 * i)) & 0xFF));
        return *this;
    }
    Out& put(std::uint64_t v, unsigned n, bool big) { return big ? be(v, n) : le(v, n); }
    Out& add(const File& more) {
        bytes.insert(bytes.end(), more.begin(), more.end());
        return *this;
    }
};
template <class T, std::size_t N> File ToFile(const T (&values)[N]) {
    File file;
    for (const auto v : values) file.push_back(std::byte(v));
    return file;
}
void Patch(File& file, std::size_t at, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) file[at + i] = std::byte((value >> (8 * i)) & 0xFF);
}
// RIFF or RIFX with a plain 16-byte fmt chunk (18 + extra when extra is given).
File Wav(unsigned tag, unsigned channels, unsigned bits, unsigned align, const File& data, const File& extra = {}, bool big = false) {
    Out fmt;
    fmt.put(tag, 2, big).put(channels, 2, big).put(48000, 4, big).put(48000 * align, 4, big).put(align, 2, big).put(bits, 2, big);
    if (!extra.empty()) fmt.put(extra.size(), 2, big).add(extra);
    Out file;
    const auto total = 4 + 8 + fmt.bytes.size() + 8 + data.size() + (data.size() & 1);
    file.tag(big ? "RIFX" : "RIFF").put(total, 4, big).tag("WAVE").tag("fmt ").put(fmt.bytes.size(), 4, big).add(fmt.bytes);
    file.tag("data").put(data.size(), 4, big).add(data);
    if (data.size() & 1) file.le(0, 1);
    return file.bytes;
}
File Extensible(unsigned subtype, unsigned channels, unsigned bits, unsigned valid, unsigned mask, const File& data, bool ambisonic = false) {
    Out extra;
    extra.le(valid, 2).le(mask, 4).le(subtype, 4);
    if (ambisonic) extra.be(0x2107D3118644C8C1ull, 8).be(0xCA000000u, 4);
    else extra.be(0x0000100080000000ull | 0xAA, 8).be(0x00389B71u, 4);
    return Wav(0xFFFE, channels, bits, channels * bits / 8, data, extra.bytes);
}
File Aifc(const char* type, unsigned channels, unsigned bits, std::uint32_t frames, const File& data, std::uint64_t mantissa = 0xBB80000000000000ull,
          unsigned exponent = 16398) {
    Out file;
    file.tag("FORM").be(4 + 12 + 8 + 24 + 16 + data.size() + (data.size() & 1), 4).tag("AIFC").tag("FVER").be(4, 4).be(0xA2805140u, 4);
    file.tag("COMM").be(24, 4).be(channels, 2).be(frames, 4).be(bits, 2).be(exponent, 2).be(mantissa, 8).tag(type).be(0, 2);
    file.tag("SSND").be(8 + data.size(), 4).be(0, 8).add(data);
    if (data.size() & 1) file.le(0, 1);
    return file.bytes;
}
File Caf(const char* type, unsigned flags, unsigned packetBytes, unsigned packetFrames, unsigned channels, unsigned bits, const File& data,
         const File& chan = {}, std::uint64_t dataSize = 0, double rate = 48000.0) {
    Out file;
    file.tag("caff").be(1, 2).be(0, 2).tag("desc").be(32, 8).be(std::bit_cast<std::uint64_t>(rate), 8).tag(type).be(flags, 4);
    file.be(packetBytes, 4).be(packetFrames, 4).be(channels, 4).be(bits, 4);
    if (!chan.empty()) file.tag("chan").be(chan.size(), 8).add(chan);
    file.tag("data").be(dataSize ? dataSize : 4 + data.size(), 8).be(0, 4).add(data);
    return file.bytes;
}
File Floats(std::initializer_list<double> values, unsigned width, bool big) {
    Out out;
    for (const double v : values) {
        if (width == 4) out.put(std::bit_cast<std::uint32_t>(float(v)), 4, big);
        else out.put(std::bit_cast<std::uint64_t>(v), 8, big);
    }
    return out.bytes;
}
std::string Entry(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
std::string Code(const pcm::DecodeResult& result) { return result.failure ? result.failure->code : "ok"; }
void Rejects(const pcm::DecodeResult& result, const std::string& code, const std::string& what) {
    Check(Code(result) == code && result.audio.samples.empty(), what + ": expected " + code + ", got " + Code(result));
}
bool Same(const Audio& a, const Audio& b) {
    return a.sampleRate == b.sampleRate && a.channels == b.channels && a.bitsPerSample == b.bitsPerSample && a.channelMask == b.channelMask
        && a.frames == b.frames && a.samples == b.samples;
}
Audio Make(std::uint32_t bits, std::uint32_t channels, std::uint32_t frames, std::optional<std::uint32_t> mask = std::nullopt) {
    Audio audio;
    audio.sampleRate = 44100; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames; audio.channelMask = mask;
    const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = -low - 1;
    std::uint32_t seed = 99;
    for (std::uint32_t i = 0; i < frames * channels; ++i) {
        seed = seed * 1664525u + 1013904223u;
        std::int64_t value = low + std::int64_t(seed % std::uint64_t(high - low + 1));
        if (i == 0) value = low;
        if (i == 1) value = high;
        if (i == 2) value = -1;
        audio.samples.push_back(std::int32_t(value));
    }
    return audio;
}

void Arithmetic() {
    // G.711 anchor values and structure.
    Check(pcm::MulawToLinear(0x00) == -32124 && pcm::MulawToLinear(0x80) == 32124 && pcm::MulawToLinear(0xFF) == 0
        && pcm::MulawToLinear(0x7F) == 0 && pcm::MulawToLinear(0xEF) == 132, "mu-law table");
    Check(pcm::AlawToLinear(0xD5) == 8 && pcm::AlawToLinear(0x55) == -8 && pcm::AlawToLinear(0xAA) == 32256
        && pcm::AlawToLinear(0x2A) == -32256, "A-law table");
    for (unsigned code = 0; code < 128; ++code) {
        Check(pcm::MulawToLinear(std::uint8_t(code)) == -pcm::MulawToLinear(std::uint8_t(code | 0x80)), "mu-law symmetry");
        Check(pcm::AlawToLinear(std::uint8_t(code)) == -pcm::AlawToLinear(std::uint8_t(code | 0x80)), "A-law symmetry");
    }
    pcm::FloatCounts counts;
    Check(pcm::FloatToInteger(1.0, 24, counts) == 8388607 && pcm::FloatToInteger(-1.0, 24, counts) == -8388608 && counts.clipped == 0, "full scale");
    Check(pcm::FloatToInteger(0.5, 16, counts) == 16384 && pcm::FloatToInteger(1.5 / 32768, 16, counts) == 2
        && pcm::FloatToInteger(-0.75 / 32768, 16, counts) == -1 && pcm::FloatToInteger(0.25 / 32768, 16, counts) == 0, "nearest rounding");
    Check(pcm::FloatToInteger(1.0, 32, counts) == std::numeric_limits<std::int32_t>::max()
        && pcm::FloatToInteger(-1.0, 32, counts) == std::numeric_limits<std::int32_t>::min() && counts.clipped == 0, "32-bit full scale");
    const double inf = std::numeric_limits<double>::infinity();
    Check(pcm::FloatToInteger(inf, 24, counts) == 8388607 && pcm::FloatToInteger(-inf, 24, counts) == -8388608
        && pcm::FloatToInteger(1e300, 16, counts) == 32767 && pcm::FloatToInteger(-1.01, 16, counts) == -32768 && counts.clipped == 4, "clipping");
    Check(pcm::FloatToInteger(std::numeric_limits<double>::quiet_NaN(), 24, counts) == 0 && counts.nan == 1 && counts.clipped == 4, "NaN");
}

void FloatSources() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const std::initializer_list<double> values{0.0, 1.0, -1.0, 0.5, 2.0, -3.0, nan, 0.25};
    const std::vector<std::int32_t> expected{0, 8388607, -8388608, 4194304, 8388607, -8388608, 0, 2097152};
    const auto verify = [&](const pcm::DecodeResult& decoded, const std::string& what) {
        Check(bool(decoded), what + ": " + Code(decoded));
        Check(decoded.audio.samples == expected && decoded.audio.bitsPerSample == 24 && decoded.audio.frames == 4 && decoded.audio.channels == 2
            && decoded.audio.sampleRate == 48000, what + ": wrong samples");
        Check(Entry(decoded.report, "float_source") == "true" && Entry(decoded.report, "clipped_samples") == "2"
            && Entry(decoded.report, "nan_samples") == "1", what + ": wrong report");
    };
    for (const unsigned width : {4u, 8u}) {
        const auto little = Floats(values, width, false), big = Floats(values, width, true);
        const unsigned bits = width * 8;
        verify(pcm::DecodeWavVariant(Wav(3, 2, bits, 2 * width, little)), "float wav");
        verify(pcm::DecodeWavVariant(Wav(3, 2, bits, 2 * width, big, {}, true)), "float rifx");
        const auto masked = pcm::DecodeWavVariant(Extensible(3, 2, bits, bits, 3, little));
        verify(masked, "extensible float wav");
        Check(masked.audio.channelMask == 3u, "extensible mask lost");
        const auto field = pcm::DecodeWavVariant(Extensible(3, 2, bits, bits, 0, little, true));
        verify(field, "ambisonic float wav");
        Check(Entry(field.report, "ambisonic_b_format") == "true", "ambisonic not reported");
        verify(pcm::DecodeAiffVariant(Aifc(width == 4 ? "fl32" : "fl64", 2, bits, 4, big)), "float aiff");
        verify(pcm::DecodeAiffVariant(Aifc(width == 4 ? "FL32" : "FL64", 2, bits, 4, big)), "float aiff upper case");
        verify(pcm::DecodeCaf(Caf("lpcm", 1, 2 * width, 1, 2, bits, big)), "float caf big-endian");
        verify(pcm::DecodeCaf(Caf("lpcm", 3, 2 * width, 1, 2, bits, little)), "float caf little-endian");
        pcm::RawLayout raw;
        raw.sampleRate = 48000; raw.channels = 2;
        raw.encoding = width == 4 ? pcm::RawEncoding::float32 : pcm::RawEncoding::float64;
        verify(pcm::DecodeRaw(little, raw), "float raw");
    }
    pcm::DecodeOptions options;
    options.floatBitDepth = 16;
    const auto wav = Wav(3, 1, 32, 4, Floats({0.5, -0.5}, 4, false));
    auto decoded = pcm::DecodeWavVariant(wav, options);
    Check(bool(decoded) && decoded.audio.bitsPerSample == 16 && decoded.audio.samples == std::vector<std::int32_t>{16384, -16384}, "16-bit float option");
    options.floatBitDepth = 32;
    decoded = pcm::DecodeWavVariant(wav, options);
    Check(bool(decoded) && decoded.audio.bitsPerSample == 32 && decoded.audio.samples == std::vector<std::int32_t>{1 << 30, -(1 << 30)}, "32-bit float option");
    options.floatBitDepth = 20;
    Rejects(pcm::DecodeWavVariant(wav, options), "invalid_options", "20-bit float option");
}

void Companded() {
    File codes;
    std::vector<std::int32_t> mulaw, alaw;
    for (unsigned i = 0; i < 256; ++i) {
        codes.push_back(std::byte(i));
        mulaw.push_back(pcm::MulawToLinear(std::uint8_t(i)));
        alaw.push_back(pcm::AlawToLinear(std::uint8_t(i)));
    }
    for (const bool mu : {true, false}) {
        const auto& expected = mu ? mulaw : alaw;
        const auto verify = [&](const pcm::DecodeResult& decoded, const std::string& what) {
            Check(bool(decoded) && decoded.audio.samples == expected && decoded.audio.bitsPerSample == 16 && decoded.audio.channels == 2
                && Entry(decoded.report, "source_encoding") == (mu ? "mulaw" : "alaw"), what + ": " + Code(decoded));
        };
        verify(pcm::DecodeWavVariant(Wav(mu ? 7 : 6, 2, 8, 2, codes)), "G.711 wav");
        verify(pcm::DecodeWavVariant(Extensible(mu ? 7 : 6, 2, 8, 8, 3, codes)), "G.711 extensible wav");
        verify(pcm::DecodeAiffVariant(Aifc(mu ? "ulaw" : "alaw", 2, 16, 128, codes)), "G.711 aiff");
        verify(pcm::DecodeAiffVariant(Aifc(mu ? "ULAW" : "ALAW", 2, 8, 128, codes)), "G.711 aiff upper case");
        verify(pcm::DecodeCaf(Caf(mu ? "ulaw" : "alaw", 0, 2, 1, 2, 8, codes)), "G.711 caf");
        pcm::RawLayout raw;
        raw.sampleRate = 8000; raw.channels = 2;
        raw.encoding = mu ? pcm::RawEncoding::mulaw : pcm::RawEncoding::alaw;
        verify(pcm::DecodeRaw(codes, raw), "G.711 raw");
    }
}

template <std::size_t N> bool Prefix(const Audio& audio, const std::int16_t (&expected)[N]) {
    if (audio.samples.size() > N) return false;
    for (std::size_t i = 0; i < audio.samples.size(); ++i)
        if (audio.samples[i] != expected[i]) return false;
    return true;
}
void Adpcm() {
    // Exact FFmpeg output. FFmpeg returns the padded final block; the fact chunk trims it here.
    const auto ms = ToFile(vectors::msStereoFile), ima = ToFile(vectors::imaStereoFile), qt = ToFile(vectors::ima4MonoFile);
    auto decoded = pcm::DecodeWavVariant(ms);
    Check(bool(decoded) && decoded.audio.channels == 2 && decoded.audio.bitsPerSample == 16 && decoded.audio.frames >= 100
        && Prefix(decoded.audio, vectors::msStereoPcm) && Entry(decoded.report, "source_encoding") == "ms_adpcm", "MS ADPCM vector: " + Code(decoded));
    decoded = pcm::DecodeWavVariant(ima);
    Check(bool(decoded) && decoded.audio.channels == 2 && decoded.audio.frames >= 100 && Prefix(decoded.audio, vectors::imaStereoPcm)
        && Entry(decoded.report, "source_encoding") == "ima_adpcm", "IMA ADPCM vector: " + Code(decoded));
    decoded = pcm::DecodeAiffVariant(qt);
    Check(bool(decoded) && decoded.audio.channels == 1 && decoded.audio.frames == 128 && Prefix(decoded.audio, vectors::ima4MonoPcm)
        && Entry(decoded.report, "source_encoding") == "ima4", "ima4 vector: " + Code(decoded));

    // Hand-built MS block: predictor 0, delta 16, samples 100/50, then nibbles +1 and -1.
    Out block;
    block.le(0, 1).le(16, 2).le(100, 2).le(50, 2).le(0x1F, 1);
    decoded = pcm::DecodeWavVariant(Wav(2, 1, 4, 8, block.bytes));
    Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{50, 100, 116, 100}, "MS ADPCM arithmetic");
    auto bad = block.bytes;
    bad[0] = std::byte{7};
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 8, bad)), "corrupt_stream", "MS ADPCM predictor index");
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 6, block.bytes)), "invalid_header", "MS ADPCM tiny block");
    Rejects(pcm::DecodeWavVariant(Wav(2, 3, 4, 30, block.bytes)), "channel_limit", "MS ADPCM with three channels");
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 16, File(18))), "partial_frame", "MS ADPCM cut header");
    // Appended coefficient pair 7 = (0, 0): only the nibble term remains. Altered standard pairs are refused.
    Out table;
    table.le(4, 2).le(8, 2);
    for (const auto& [a, b] : {std::pair{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}, {0, 0}})
        table.le(std::uint16_t(a), 2).le(std::uint16_t(b), 2);
    decoded = pcm::DecodeWavVariant(Wav(2, 1, 4, 8, bad, table.bytes));
    Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{50, 100, 16, -16}, "custom ADPCM coefficients");
    auto altered = table.bytes;
    altered[4] = std::byte{1};
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 8, bad, altered)), "invalid_header", "altered ADPCM table");
    altered = table.bytes;
    altered[2] = std::byte{9};
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 8, bad, altered)), "invalid_header", "overlong ADPCM table");

    // IMA: step 7 at index 0. Nibble 7 adds (15 * 7) >> 3 = 13 and moves the index to 8 (step 16).
    Out one;
    one.le(1000, 2).le(0, 2).le(0x87, 1).le(0, 3);
    decoded = pcm::DecodeWavVariant(Wav(0x11, 1, 4, 8, one.bytes));
    Check(bool(decoded) && decoded.audio.frames == 9 && decoded.audio.samples[0] == 1000 && decoded.audio.samples[1] == 1013
        && decoded.audio.samples[2] == 1011, "IMA ADPCM arithmetic");
    auto step = one.bytes;
    step[2] = std::byte{89};
    Rejects(pcm::DecodeWavVariant(Wav(0x11, 1, 4, 8, step)), "corrupt_stream", "IMA step index");
    Rejects(pcm::DecodeWavVariant(Wav(0x11, 1, 4, 7, one.bytes)), "invalid_header", "IMA block alignment");
    Rejects(pcm::DecodeWavVariant(Wav(0x11, 1, 3, 8, one.bytes)), "unsupported_bit_depth", "3-bit IMA ADPCM");
    Out six; // six channels
    for (int c = 0; c < 6; ++c) six.le(std::uint64_t(c * 10), 2).le(0, 2);
    six.le(0, 8).le(0, 8).le(0, 8);
    decoded = pcm::DecodeWavVariant(Wav(0x11, 6, 4, 48, six.bytes));
    Check(bool(decoded) && decoded.audio.frames == 9 && decoded.audio.samples[5] == 50 && decoded.audio.samples[1] == 10, "six-channel IMA ADPCM");
    // Partial final block and fact trimming.
    Out two;
    two.add(one.bytes).add(one.bytes).le(77, 2).le(0, 2);
    decoded = pcm::DecodeWavVariant(Wav(0x11, 1, 4, 8, two.bytes));
    Check(bool(decoded) && decoded.audio.frames == 19 && decoded.audio.samples.back() == 77 && Entry(decoded.report, "partial_final_block") == "true", "partial IMA block");
    for (const auto& [fact, frames] : {std::pair{std::uint32_t(12), 12u}, {std::uint32_t(3), 18u}, {std::uint32_t(500), 18u}}) {
        Out data;
        data.add(one.bytes).add(one.bytes);
        auto file = Wav(0x11, 1, 4, 8, data.bytes);
        Out chunk;
        chunk.tag("fact").le(4, 4).le(fact, 4);
        file.insert(file.end(), chunk.bytes.begin(), chunk.bytes.end());
        Patch(file, 4, file.size() - 8, 4);
        decoded = pcm::DecodeWavVariant(file);
        Check(bool(decoded) && decoded.audio.frames == frames && decoded.audio.samples.size() == frames, "fact trimming");
        Check(!Entry(decoded.report, frames == 12 ? "padding_frames_trimmed" : "declared_frames_ignored").empty(), "fact report");
    }
}

using DecodeFunction = pcm::DecodeResult (*)(pcm::Bytes, const pcm::DecodeOptions&, const pcm::Limits&);
using EncodeFunction = pcm::EncodeResult (*)(const Audio&, const pcm::Limits&);
struct Codec {
    const char* name;
    DecodeFunction decode;
    EncodeFunction encode;
};
const Codec codecs[] = {{"w64", pcm::DecodeW64, pcm::EncodeW64}, {"rf64", pcm::DecodeRf64, pcm::EncodeRf64}, {"caf", pcm::DecodeCaf, pcm::EncodeCaf}};

void RoundTrips() {
    for (const auto& codec : codecs) {
        for (const std::uint32_t bits : {4u, 8u, 12u, 16u, 20u, 24u, 31u, 32u})
            for (const std::uint32_t channels : {1u, 2u, 3u, 8u})
                for (const std::uint32_t frames : {0u, 1u, 37u}) {
                    const std::string what = std::string(codec.name) + " " + std::to_string(bits) + "-bit x" + std::to_string(channels);
                    const auto audio = Make(bits, channels, frames);
                    const auto encoded = codec.encode(audio, {});
                    Check(bool(encoded) && encoded.bytes == codec.encode(audio, {}).bytes, what + ": encode");
                    const auto decoded = codec.decode(encoded.bytes, {}, {});
                    Check(bool(decoded), what + ": decode " + Code(decoded));
                    auto expected = audio;
                    if (std::string_view(codec.name) == "caf") {
                        const auto shift = (8 - bits % 8) % 8;
                        for (auto& s : expected.samples) s = std::int32_t(std::uint32_t(s) << shift);
                        expected.bitsPerSample += shift;
                        Check(Entry(encoded.report, "stored_bits_per_sample").empty() == (shift == 0), what + ": report");
                    } else if (bits % 8) {
                        expected.channelMask = 0; // the extensible header always carries a mask field
                    }
                    if (frames == 0) expected.bitsPerSample = decoded.audio.bitsPerSample;
                    Check(Same(decoded.audio, expected), what + ": round trip changed audio");
                }
        const auto masked = Make(16, 6, 5, 0x3F);
        const auto encoded = codec.encode(masked, {});
        const auto decoded = codec.decode(encoded.bytes, {}, {});
        Check(bool(decoded) && Same(decoded.audio, masked), std::string(codec.name) + ": mask lost");
        // Output limit at its boundary, and inconsistent models.
        pcm::Limits limits;
        limits.maximumOutputBytes = encoded.bytes.size();
        Check(bool(codec.encode(masked, limits)), "exact output limit refused");
        --limits.maximumOutputBytes;
        Check(codec.encode(masked, limits).failure->code == "output_limit", "output limit ignored");
        limits = {};
        limits.maximumTotalSamples = 30;
        Check(bool(codec.encode(masked, limits)) && bool(codec.decode(encoded.bytes, {}, limits)), "exact sample limit refused");
        --limits.maximumTotalSamples;
        Check(codec.encode(masked, limits).failure->code == "sample_limit", "encode sample limit ignored");
        Rejects(codec.decode(encoded.bytes, {}, limits), "sample_limit", "decode sample limit");
        limits = {};
        limits.maximumSourceBytes = encoded.bytes.size() - 1;
        Rejects(codec.decode(encoded.bytes, {}, limits), "source_limit", "source limit");
        auto bad = Make(16, 1, 4);
        bad.samples[0] = 40000;
        Check(codec.encode(bad, {}).failure->code == "invalid_audio", "out-of-range sample accepted");
        bad = Make(16, 1, 4); bad.frames = 5;
        Check(codec.encode(bad, {}).failure->code == "invalid_audio", "inconsistent frame count accepted");
        bad = Make(16, 1, 4); bad.bitsPerSample = 33;
        Check(codec.encode(bad, {}).failure->code == "unsupported_bit_depth", "33-bit audio accepted");
        bad = Make(16, 1, 4); bad.channels = 0;
        Check(codec.encode(bad, {}).failure->code == "channel_limit", "zero channels accepted");
        // Every prefix of a finalised file is a typed failure (CAF's sizes are absolute as well).
        const auto small = codec.encode(Make(16, 2, 9, 3), {}).bytes;
        for (std::size_t cut = 0; cut < small.size(); ++cut) {
            const auto partial = codec.decode(pcm::Bytes(small).first(cut), {}, {});
            Check(!partial && partial.audio.samples.empty(), std::string(codec.name) + ": truncated input accepted at " + std::to_string(cut));
        }
    }
    auto unusual = Make(16, 2, 3, 0x80000001u);
    const auto caf = pcm::EncodeCaf(unusual);
    Check(bool(caf) && Entry(caf.report, "channel_mask_dropped") == "true", "unrepresentable CAF mask not reported");

    for (const std::uint32_t bits : {8u, 16u, 24u, 32u})
        for (const bool big : {false, true})
            for (const bool isSigned : {false, true}) {
                const auto audio = Make(bits, 2, 33);
                const auto encoded = pcm::EncodeRaw(audio, big, isSigned);
                Check(bool(encoded) && encoded.bytes.size() == 66 * bits / 8, "raw size");
                pcm::RawLayout layout;
                layout.sampleRate = 44100; layout.channels = 2; layout.bitDepth = bits; layout.bigEndian = big; layout.isSigned = isSigned;
                const auto decoded = pcm::DecodeRaw(encoded.bytes, layout);
                Check(bool(decoded) && Same(decoded.audio, audio), "raw round trip");
                if (bits > 8) Rejects(pcm::DecodeRaw(pcm::Bytes(encoded.bytes).first(encoded.bytes.size() - 1), layout), "partial_frame", "raw partial frame");
            }
    pcm::RawLayout layout;
    layout.sampleRate = 8000; layout.channels = 1; layout.bitDepth = 12;
    Rejects(pcm::DecodeRaw(File(4), layout), "unsupported_bit_depth", "12-bit raw");
    layout.bitDepth = 16; layout.channels = 9;
    Rejects(pcm::DecodeRaw(File(18), layout), "channel_limit", "nine raw channels");
}

void WaveContainers() {
    const File four(8);
    Rejects(pcm::DecodeWavVariant(Wav(1, 1, 16, 2, four)), "handled_by_builtin", "integer WAV");
    Rejects(pcm::DecodeWavVariant(Extensible(1, 1, 16, 16, 0, four)), "handled_by_builtin", "integer extensible WAV");
    Rejects(pcm::DecodeWavVariant(Wav(0x55, 1, 0, 1, four)), "unsupported_codec", "MP3 in WAV");
    Check(pcm::DecodeWavVariant(Wav(0x55, 1, 0, 1, four)).failure->message.find("MP3") != std::string::npos, "codec is not named");
    Rejects(pcm::DecodeWavVariant(Extensible(2, 1, 16, 16, 0, four)), "unsupported_codec", "extensible ADPCM");
    Rejects(pcm::DecodeWavVariant(Wav(3, 1, 16, 2, four)), "unsupported_bit_depth", "16-bit float WAV");
    Rejects(pcm::DecodeWavVariant(Wav(3, 1, 32, 8, four)), "invalid_header", "float WAV block size");
    Rejects(pcm::DecodeWavVariant(Wav(7, 1, 16, 2, four)), "unsupported_bit_depth", "16-bit mu-law");
    Rejects(pcm::DecodeWavVariant(Wav(3, 0, 32, 0, four)), "channel_limit", "zero channels");
    Rejects(pcm::DecodeWavVariant(Wav(3, 9, 32, 36, File(36))), "channel_limit", "nine channels");
    Rejects(pcm::DecodeWavVariant(Wav(3, 2, 32, 8, File(12))), "partial_frame", "float WAV partial frame");
    Rejects(pcm::DecodeWavVariant(Wav(2, 1, 4, 8, File(8), {}, true)), "unsupported_codec", "ADPCM in RIFX");
    Rejects(pcm::DecodeWavVariant(File(64)), "wrong_magic", "zero bytes");
    const auto wav = Wav(3, 1, 32, 4, Floats({0.5, 0.25}, 4, false));
    for (std::size_t cut = 0; cut < wav.size(); ++cut) Rejects(pcm::DecodeWavVariant(pcm::Bytes(wav).first(cut)), "truncated", "cut WAV");
    auto bad = wav;
    Patch(bad, 24, 0, 4);
    Rejects(pcm::DecodeWavVariant(bad), "sample_rate_limit", "zero sample rate");
    bad = wav;
    Patch(bad, 4, 0, 4);
    Rejects(pcm::DecodeWavVariant(bad), "unfinalized_header", "zero RIFF size");
    bad = wav;
    bad.insert(bad.end(), 5, std::byte{1});
    auto decoded = pcm::DecodeWavVariant(bad);
    Check(bool(decoded) && decoded.audio.frames == 2 && Entry(decoded.report, "trailing_bytes_dropped") == "5", "trailing bytes not counted");
    bad = wav;
    Patch(bad, 4, bad.size() - 16, 4);
    decoded = pcm::DecodeWavVariant(bad);
    Check(bool(decoded) && decoded.audio.frames == 2 && Entry(decoded.report, "container_size_corrected") == "true", "understated RIFF size");
    // Data before fmt, duplicates and dropped chunks.
    Out reversed;
    reversed.tag("RIFF").le(4 + 8, 4).tag("WAVE").tag("data").le(0, 4);
    Rejects(pcm::DecodeWavVariant(reversed.bytes), "invalid_layout", "data before fmt");
    bad = wav;
    bad.insert(bad.end(), wav.begin() + 12, wav.end());
    Patch(bad, 4, bad.size() - 8, 4);
    Rejects(pcm::DecodeWavVariant(bad), "invalid_layout", "duplicate chunks");
    Out listed;
    listed.add(wav).tag("LIST").le(3, 4).le(0, 4).tag("cue ").le(0, 4);
    Patch(listed.bytes, 4, listed.bytes.size() - 8, 4);
    decoded = pcm::DecodeWavVariant(listed.bytes);
    Check(bool(decoded) && Entry(decoded.report, "chunks_dropped") == "2", "dropped chunks not counted");
    pcm::Limits limits;
    limits.maximumChunks = 4;
    Check(bool(pcm::DecodeWavVariant(listed.bytes, {}, limits)), "chunk limit boundary");
    limits.maximumChunks = 3;
    Rejects(pcm::DecodeWavVariant(listed.bytes, {}, limits), "metadata_limit", "chunk limit");
    // Streamed headers: FFmpeg (0xFFFFFFFF) and SoX (0x7FFFF000-ish), any sample type.
    for (const auto& [riff, size] : {std::pair{0xFFFFFFFFu, 0xFFFFFFFFu}, {0x7FFFF024u, 0x7FFFF000u}}) {
        auto stream = Wav(1, 1, 16, 2, File{std::byte{1}, std::byte{0}, std::byte{2}, std::byte{0}});
        Patch(stream, 4, riff, 4);
        Patch(stream, 40, size, 4);
        decoded = pcm::DecodeWavVariant(stream);
        Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{1, 2} && Entry(decoded.report, "unknown_length_header") == "true", "streamed WAV");
        stream.pop_back();
        Rejects(pcm::DecodeWavVariant(stream), "truncated", "streamed WAV cut in a sample");
    }
    // Significant bits: nonzero padding keeps the container; 20-in-24 drops it.
    const auto widen = [&](std::uint32_t valid, std::uint32_t value) {
        auto file = pcm::EncodeRf64(Make(20, 1, 1)).bytes;
        Patch(file, 74, valid, 2);
        Patch(file, file.size() - 4, value, 3);
        return pcm::DecodeRf64(file);
    };
    decoded = widen(20, 0x123450);
    Check(bool(decoded) && decoded.audio.bitsPerSample == 20 && decoded.audio.samples[0] == 0x12345, "20-bit samples");
    decoded = widen(20, 0x123456);
    Check(bool(decoded) && decoded.audio.bitsPerSample == 24 && decoded.audio.samples[0] == 0x123456
        && Entry(decoded.report, "declared_significant_bits_ignored") == "20", "bits below the declared depth were lost");
    Rejects(widen(25, 0), "invalid_header", "valid bits above the container");

    // RF64: BW64 magic, plain 32-bit data size, missing or bad ds64, table sizes.
    auto rf64 = pcm::EncodeRf64(Make(16, 1, 4)).bytes;
    Check(pcm::SniffRf64(rf64) && !pcm::SniffW64(rf64) && bool(pcm::DecodeWavVariant(rf64)), "RF64 under a .wav name");
    auto bw64 = rf64;
    bw64[0] = std::byte{'B'};
    bw64[1] = std::byte{'W'};
    Check(bool(pcm::DecodeRf64(bw64)), "BW64 refused");
    bad = rf64;
    bad[12] = std::byte{'x'};
    Rejects(pcm::DecodeRf64(bad), "invalid_layout", "RF64 without ds64");
    bad = rf64;
    Patch(bad, 28, 9, 8);
    Rejects(pcm::DecodeRf64(bad), "truncated", "RF64 data size beyond the file");
    bad = rf64;
    Patch(bad, 28, ~std::uint64_t(0), 8);
    Rejects(pcm::DecodeRf64(bad), "truncated", "absurd RF64 data size");
    bad = rf64;
    Patch(bad, 20, ~std::uint64_t(0), 8);
    Rejects(pcm::DecodeRf64(bad), "invalid_header", "absurd RF64 file size");
    bad = rf64;
    Patch(bad, 44, 0xFFFFFFFFu, 4);
    Rejects(pcm::DecodeRf64(bad), "invalid_header", "absurd ds64 table");
    Rejects(pcm::DecodeRf64(wav), "wrong_magic", "RIFF as RF64");

    // Wave64: unknown sizes, zero chunk size (would loop forever), overflow sizes.
    auto w64 = pcm::EncodeW64(Make(16, 1, 4)).bytes;
    Check(pcm::SniffW64(w64) && w64.size() % 8 == 0, "W64 framing");
    bad = w64;
    Patch(bad, 16, 0x7FFFFFFFFFFFFFFFull, 8);
    Patch(bad, 40 + 24 + 16 + 16, 0x7FFFFFFFFFFFFFFFull, 8);
    decoded = pcm::DecodeW64(bad);
    Check(bool(decoded) && decoded.audio.frames == 4 && Entry(decoded.report, "unknown_length_header") == "true", "streamed W64");
    for (const std::uint64_t size : {std::uint64_t(0), std::uint64_t(23)}) {
        bad = w64;
        Patch(bad, 40 + 16, size, 8);
        Rejects(pcm::DecodeW64(bad), "invalid_header", "tiny W64 chunk size");
    }
    bad = w64;
    Patch(bad, 40 + 16, ~std::uint64_t(0) - 3, 8);
    Rejects(pcm::DecodeW64(bad), "truncated", "absurd W64 chunk size");
}

// Recorders write their header first and patch the sizes at the end. When that never
// happened the audio is still there, so an empty result would lose it.
void Unfinalized() {
    const auto four = Floats({0.5, -0.5, 0.25, 1.0}, 4, false);
    auto wav = Wav(3, 1, 32, 4, four);
    Patch(wav, 4, 36, 4);
    Patch(wav, 40, 0, 4);
    Rejects(pcm::DecodeWavVariant(wav), "unfinalized_header", "zero data size");
    Check(bool(pcm::DecodeWavVariant(Wav(3, 1, 32, 4, {}))), "empty float WAV rejected");
    Rejects(pcm::DecodeAiffVariant(Aifc("fl32", 1, 32, 0, four)), "unfinalized_header", "zero frame count");
    Check(bool(pcm::DecodeAiffVariant(Aifc("fl32", 1, 32, 0, {}))), "empty float AIFF rejected");
}
void AiffAndCaf() {
    // Integer AIFF belongs to the built-in decoder unless its rate is fractional.
    Out words;
    words.be(1, 2).be(0xFFFF, 2);
    Rejects(pcm::DecodeAiffVariant(Aifc("NONE", 1, 16, 2, words.bytes)), "handled_by_builtin", "integer AIFF-C");
    // 22254.54545...: the classic Mac rate, exponent 16397.
    auto decoded = pcm::DecodeAiffVariant(Aifc("NONE", 1, 16, 2, words.bytes, 0xADDD1745D1745D17ull, 16397));
    Check(bool(decoded) && decoded.audio.sampleRate == 22255 && decoded.audio.samples == std::vector<std::int32_t>{1, -1}
        && Entry(decoded.report, "sample_rate_rounded") == "true", "fractional AIFF rate: " + Code(decoded));
    decoded = pcm::DecodeAiffVariant(Aifc("in24", 1, 24, 1, File{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}}));
    Check(bool(decoded) && decoded.audio.samples[0] == 0x123456 && decoded.audio.bitsPerSample == 24, "in24");
    decoded = pcm::DecodeAiffVariant(Aifc("42ni", 1, 24, 1, File{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}}));
    Check(bool(decoded) && decoded.audio.samples[0] == 0x563412, "42ni");
    decoded = pcm::DecodeAiffVariant(Aifc("23ni", 1, 32, 1, File{std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0x80}}));
    Check(bool(decoded) && decoded.audio.samples[0] == std::int32_t(0x80000001u), "23ni");
    Rejects(pcm::DecodeAiffVariant(Aifc("MAC3", 1, 8, 2, words.bytes)), "unsupported_codec", "MACE");
    Rejects(pcm::DecodeAiffVariant(Aifc("fl32", 1, 32, 2, words.bytes)), "truncated", "short AIFF sound data");
    Rejects(pcm::DecodeAiffVariant(Aifc("fl32", 1, 32, 1, words.bytes, 0, 0)), "sample_rate_limit", "zero AIFF rate");
    Rejects(pcm::DecodeAiffVariant(Aifc("fl32", 1, 32, 1, words.bytes, ~std::uint64_t(0), 0x7FFF)), "sample_rate_limit", "infinite AIFF rate");
    Rejects(pcm::DecodeAiffVariant(Aifc("fl32", 0, 32, 1, words.bytes)), "channel_limit", "zero AIFF channels");
    decoded = pcm::DecodeAiffVariant(Aifc("ulaw", 1, 8, 3, words.bytes));
    Check(bool(decoded) && decoded.audio.frames == 3 && Entry(decoded.report, "unused_sound_bytes_dropped") == "1", "surplus AIFF sound data");
    const auto aifc = Aifc("fl32", 1, 32, 2, Floats({0.5, 1.0}, 4, true));
    for (std::size_t cut = 0; cut < aifc.size(); ++cut) Rejects(pcm::DecodeAiffVariant(pcm::Bytes(aifc).first(cut)), "truncated", "cut AIFF-C");
    // ima4 with COMM counting sample frames instead of packets.
    decoded = pcm::DecodeAiffVariant(Aifc("ima4", 1, 16, 100, File(68)));
    Check(bool(decoded) && decoded.audio.frames == 100 && Entry(decoded.report, "padding_frames_trimmed") == "28", "ima4 frame count");
    Rejects(pcm::DecodeAiffVariant(Aifc("ima4", 1, 16, 2, File(67))), "partial_frame", "ima4 partial packet");
    Rejects(pcm::DecodeAiffVariant(Aifc("ima4", 1, 16, 1, File(68))), "invalid_header", "ima4 packet count");
    // libsndfile's stereo files declare packets / channels.
    decoded = pcm::DecodeAiffVariant(Aifc("ima4", 2, 16, 2, File(272)));
    Check(bool(decoded) && decoded.audio.frames == 256 && Entry(decoded.report, "declared_frames_ignored") == "2", "libsndfile stereo ima4");
    Rejects(pcm::DecodeAiffVariant(Aifc("ima4", 2, 16, 1, File(272))), "invalid_header", "stereo ima4 packet count");

    decoded = pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes));
    Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{1, -1} && pcm::SniffCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes)), "big-endian CAF");
    decoded = pcm::DecodeCaf(Caf("lpcm", 2, 2, 1, 1, 16, words.bytes));
    Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{256, -1}, "little-endian CAF");
    decoded = pcm::DecodeCaf(Caf("lpcm", 0, 1, 1, 1, 8, words.bytes));
    Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>{0, 1, -1, -1}, "8-bit CAF is signed");
    decoded = pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, ~std::uint64_t(0)));
    Check(bool(decoded) && decoded.audio.frames == 2 && Entry(decoded.report, "unknown_length_header") == "true", "CAF data to end of file");
    decoded = pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, 0, 22254.5454));
    Check(bool(decoded) && decoded.audio.sampleRate == 22255 && Entry(decoded.report, "sample_rate_rounded") == "true", "fractional CAF rate");
    for (const char* codec : {"alac", "aac ", ".mp3", "opus", "zzzz"})
        Rejects(pcm::DecodeCaf(Caf(codec, 0, 0, 1024, 2, 0, words.bytes)), "unsupported_codec", codec);
    Rejects(pcm::DecodeCaf(Caf("lpcm", 4, 2, 1, 1, 16, words.bytes)), "unsupported_variant", "unknown CAF flags");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 3, 1, 1, 16, words.bytes)), "invalid_header", "CAF packet size");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 0, 1, 1, 16, words.bytes)), "invalid_header", "zero CAF packet size");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 1, 2, 1, 1, 16, words.bytes)), "unsupported_bit_depth", "16-bit float CAF");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 8, 1, 1, 64, words.bytes)), "unsupported_bit_depth", "64-bit integer CAF");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, 0, 0.0)), "sample_rate_limit", "zero CAF rate");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, 0, std::numeric_limits<double>::quiet_NaN())), "sample_rate_limit", "NaN CAF rate");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, ~std::uint64_t(0) - 1)), "invalid_header", "negative CAF size");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 2, 1, 1, 16, words.bytes, {}, ~std::uint64_t(0) >> 1)), "truncated", "absurd CAF size");
    Rejects(pcm::DecodeCaf(Caf("lpcm", 0, 0x80000000u, 1, 0x80000000u, 8, words.bytes)), "channel_limit", "absurd CAF channels");
    auto late = Caf("lpcm", 0, 2, 1, 1, 16, words.bytes);
    late[8] = std::byte{'x'};
    Rejects(pcm::DecodeCaf(late), "invalid_layout", "CAF without a leading desc");
    // Channel layouts: bitmap, descriptions, a predefined tag, and one that is not WAVE order.
    const File stereo(4);
    const auto mask = [&](const File& chan) { return pcm::DecodeCaf(Caf("lpcm", 0, 4, 1, 2, 16, stereo, chan)); };
    decoded = mask(Out{}.be(0x10000, 4).be(0x30, 4).be(0, 4).bytes);
    Check(bool(decoded) && decoded.audio.channelMask == 0x30u, "CAF bitmap layout");
    const auto describe = [&](unsigned a, unsigned b) {
        Out chan;
        chan.be(0, 8).be(2, 4).be(a, 4).be(0, 8).be(0, 8).be(b, 4).be(0, 8).be(0, 8);
        return mask(chan.bytes);
    };
    decoded = describe(1, 3);
    Check(bool(decoded) && decoded.audio.channelMask == 5u, "CAF described layout");
    decoded = describe(3, 1);
    Check(bool(decoded) && !decoded.audio.channelMask && Entry(decoded.report, "channel_layout_dropped") == "true", "reordered CAF layout");
    decoded = mask(Out{}.be((101u << 16) | 2, 4).be(0, 8).bytes);
    Check(bool(decoded) && !decoded.audio.channelMask && Entry(decoded.report, "channel_layout_dropped").empty(), "stereo CAF layout");
    decoded = mask(Out{}.be((121u << 16) | 6, 4).be(0, 8).bytes);
    Check(bool(decoded) && Entry(decoded.report, "channel_layout_dropped") == "true", "CAF layout for another channel count");
}

// Seeded mutations and truncations: always a typed failure or a consistent model.
void Mutations() {
    struct Seed {
        File file;
        DecodeFunction decode;
    };
    const auto pcmFile = pcm::EncodeRf64(Make(24, 2, 20, 3)).bytes;
    const std::vector<Seed> seeds{
        {pcm::EncodeW64(Make(16, 2, 20, 3)).bytes, pcm::DecodeW64},
        {pcmFile, pcm::DecodeRf64},
        {pcm::EncodeCaf(Make(16, 6, 9, 0x3F)).bytes, pcm::DecodeCaf},
        {Caf("ima4", 0, 68, 64, 2, 0, File(136)), pcm::DecodeCaf},
        {ToFile(vectors::msStereoFile), pcm::DecodeWavVariant},
        {ToFile(vectors::imaStereoFile), pcm::DecodeWavVariant},
        {ToFile(vectors::ima4MonoFile), pcm::DecodeAiffVariant},
        {Extensible(3, 2, 64, 64, 3, Floats({0, 1, 2, 3}, 8, false)), pcm::DecodeWavVariant},
        {Aifc("fl64", 2, 64, 2, Floats({0, 1, 2, 3}, 8, true)), pcm::DecodeAiffVariant}};
    pcm::Limits limits;
    limits.maximumTotalSamples = 4096;
    std::uint32_t state = 2463534242u;
    const auto next = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    constexpr std::uint8_t interesting[] = {0x00, 0x01, 0x7F, 0x80, 0xFF, 0xFE, 0x10, 0x20};
    for (const auto& seed : seeds) {
        Check(bool(seed.decode(seed.file, {}, limits)), "mutation seed is invalid: " + Code(seed.decode(seed.file, {}, limits)));
        for (std::size_t cut = 0; cut < seed.file.size(); ++cut) {
            const auto partial = seed.decode(pcm::Bytes(seed.file).first(cut), {}, limits);
            Check(!partial && partial.audio.samples.empty(), "truncated seed accepted");
        }
        for (int round = 0; round < 6000; ++round) {
            auto file = seed.file;
            const std::size_t reach = (round & 1) ? std::min<std::size_t>(file.size(), 128) : file.size();
            for (std::uint32_t edits = 1 + next() % 4; edits > 0; --edits)
                file[next() % reach] = (next() & 1) ? std::byte(interesting[next() % 8]) : std::byte(next() & 0xFF);
            if (next() % 8 == 0) file.resize(next() % (file.size() + 1));
            const auto decoded = seed.decode(file, {}, limits);
            const auto& audio = decoded.audio;
            if (!decoded) Check(audio.samples.empty() && !decoded.failure->message.empty(), "failure with a partial model");
            else {
                Check(audio.samples.size() == audio.frames * audio.channels && audio.samples.size() <= 4096 && audio.channels >= 1 && audio.channels <= 8,
                      "inconsistent mutated model");
                Check(bool(pcm::EncodeW64(audio)), "mutated model is not encodable");
            }
        }
    }
}

registry::Registry Formats() {
    registry::Registry formats;
    // The host registers its built-in wav and aiff formats; stand-ins are enough here.
    for (const char* id : {"wav", "aiff"}) {
        registry::FormatInfo info;
        info.id = id; info.name = id; info.family = "audio"; info.extensions = {id}; info.mediaType = "audio/x-test";
        formats.addFormat(std::move(info));
    }
    arken_fmt_pcm_register(formats);
    return formats;
}
void Registry() {
    const auto formats = Formats();
    Check(formats.formats().size() == 6 && formats.formatForFileName("a.PCM") == formats.format("raw") && formats.formatForFileName("a.caf")->id == "caf", "formats");
    Check(formats.samples().size() == 5, "samples");
    for (const auto& sample : formats.samples()) {
        const auto* info = formats.format(sample.format);
        Check(info != nullptr && (!info->sniff || info->sniff(sample.bytes)), sample.format + ": sniff rejected its sample");
        for (const char* to : {"w64", "rf64", "caf", "raw"}) {
            const auto converted = formats.convert(sample.format, to, sample.bytes);
            Check(bool(converted), sample.format + " to " + to + ": " + (converted.failure ? converted.failure->code : ""));
            Check(converted.route == "decode:audio:encode" && Entry(converted.report, "frames") == "4", "route");
            if (sample.format == to) Check(converted.bytes == sample.bytes, sample.format + ": sample did not round trip");
        }
    }
    const File source(12, std::byte{0x40});
    registry::Options options;
    Check(!formats.format("raw")->sniff, "raw must not be sniffed");
    const auto run = [&] {
        const auto converted = formats.convert("raw", "w64", source, options);
        return converted ? std::string("ok") : converted.failure->code;
    };
    const auto set = [&](std::initializer_list<std::pair<const char*, const char*>> entries) {
        options = {};
        for (const auto& [name, value] : entries) options.set(name, value);
    };
    Check(run() == "missing_options", "raw without options");
    set({{"sample_rate", "8000"}, {"channels", "2"}, {"bit_depth", "16"}, {"signed", "true"}});
    Check(run() == "missing_options", "raw without endian");
    options.set("endian", "big");
    Check(run() == "ok", "raw with every option");
    for (const auto& [name, value] : {std::pair{"sample_rate", "0"}, {"channels", "9"}, {"bit_depth", "12"}, {"signed", "yes"}, {"endian", "middle"},
                                      {"encoding", "mp3"}, {"float_bit_depth", "8"}, {"nonsense", "1"}}) {
        const auto saved = options;
        options.set(name, value);
        Check(run() == "invalid_options", std::string("raw accepted a bad ") + name);
        options = saved;
    }
    set({{"sample_rate", "8000"}, {"channels", "1"}, {"encoding", "mulaw"}});
    Check(run() == "ok", "raw mu-law");
    options.set("endian", "big");
    Check(run() == "invalid_options", "raw mu-law with endian");
    set({{"sample_rate", "8000"}, {"channels", "1"}, {"encoding", "float32"}, {"endian", "little"}, {"float_bit_depth", "16"}});
    Check(run() == "ok", "raw float");
    options.set("bit_depth", "32");
    Check(run() == "invalid_options", "raw float with bit_depth");
    set({{"sample_rate", "8000"}, {"channels", "1"}, {"bit_depth", "16"}, {"signed", "true"}, {"endian", "little"}, {"output_endian", "big"}, {"output_signed", "false"}});
    auto converted = formats.convert("raw", "raw", File{std::byte{0x34}, std::byte{0x12}}, options);
    Check(bool(converted) && converted.bytes == File{std::byte{0x92}, std::byte{0x34}} && Entry(converted.report, "raw_endian") == "big", "raw to raw");
    options = {};
    options.set("float_bit_depth", "32");
    for (const auto& sample : formats.samples()) {
        converted = formats.convert(sample.format, "caf", sample.bytes, options);
        const bool isFloat = sample.name == "float32-mono";
        Check(bool(converted) && Entry(converted.report, "float_bit_depth_unused").empty() == isFloat
            && Entry(converted.report, "bits_per_sample") == (isFloat ? "32" : "16"), "float_bit_depth option");
    }
    options.set("float_bit_depth", "12");
    Check(formats.convert("wav", "caf", formats.samples()[3].bytes, options).failure->code == "invalid_options", "bad float_bit_depth");
    registry::Limits limits;
    limits.maximumModelBytes = 16;
    Check(bool(formats.convert("w64", "caf", formats.samples()[0].bytes, {}, limits)), "exact model limit refused");
    limits.maximumModelBytes = 15;
    Check(formats.convert("w64", "caf", formats.samples()[0].bytes, {}, limits).failure->code == "sample_limit", "model limit ignored");
}

// Oracle hook used by ffmpeg_oracle.py: --convert FROM TO INPUT OUTPUT [option=value...]
int Convert(int argc, char** argv) {
    std::ifstream input(argv[4], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    File source;
    for (const char c : text) source.push_back(std::byte(std::uint8_t(c)));
    registry::Options options;
    for (int i = 6; i < argc; ++i) {
        const std::string option = argv[i];
        const auto split = option.find('=');
        if (split != std::string::npos) options.set(option.substr(0, split), option.substr(split + 1));
    }
    const auto converted = Formats().convert(argv[2], argv[3], source, options);
    if (!converted) {
        std::printf("failure=%s\nmessage=%s\n", converted.failure->code.c_str(), converted.failure->message.c_str());
        return converted.failure->code == "empty_output" ? 4 : 3;
    }
    std::ofstream(argv[5], std::ios::binary).write(reinterpret_cast<const char*>(converted.bytes.data()), std::streamsize(converted.bytes.size()));
    for (const auto& [name, value] : converted.report) std::printf("%s=%s\n", name.c_str(), value.c_str());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(pcm::revision).c_str());
            return 0;
        }
    if (argc >= 6 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    try {
        Arithmetic();
        FloatSources();
        Companded();
        Adpcm();
        RoundTrips();
        WaveContainers();
        Unfinalized();
        AiffAndCaf();
        Mutations();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("PCM container checks passed: %u\n", checks);
    return 0;
}
