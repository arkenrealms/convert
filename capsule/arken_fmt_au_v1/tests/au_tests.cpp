#include "arken_fmt_au_v1/au.hpp"
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace au = arken::fmt::au;
namespace registry = arken::file_conversion::v1::registry;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
arken::audio::v1::Audio Make(std::uint32_t bits, std::uint32_t channels, std::uint32_t frames) {
    arken::audio::v1::Audio audio;
    audio.sampleRate = 44100; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames;
    const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = (std::int64_t(1) << (bits - 1)) - 1;
    std::uint32_t seed = 12345;
    for (std::uint32_t i = 0; i < frames * channels; ++i) {
        seed = seed * 1664525u + 1013904223u;
        std::int64_t value = low + static_cast<std::int64_t>(seed % static_cast<std::uint64_t>(high - low + 1));
        if (i == 0) value = low;
        if (i == 1) value = high;
        if (i == 2) value = 0;
        if (i == 3) value = -1;
        audio.samples.push_back(static_cast<std::int32_t>(value));
    }
    return audio;
}
void RoundTrips() {
    for (const std::uint32_t bits : {8u, 16u, 24u, 32u})
        for (const std::uint32_t channels : {1u, 2u, 6u}) {
            const auto audio = Make(bits, channels, 257);
            const auto encoded = au::Encode(audio);
            Check(bool(encoded), "encode failed");
            Check(encoded.bytes.size() == 24 + audio.samples.size() * (bits / 8), "unexpected size");
            const auto decoded = au::Decode(encoded.bytes);
            Check(bool(decoded) && decoded.audio.samples == audio.samples && decoded.audio.sampleRate == 44100
                && decoded.audio.channels == channels && decoded.audio.bitsPerSample == bits && decoded.audio.frames == 257, "round trip changed audio");
            Check(au::Encode(decoded.audio).bytes == encoded.bytes, "encoding is not deterministic");
            for (std::size_t cut = 0; cut < encoded.bytes.size(); cut += 7) {
                const auto partial = au::Decode(std::span(encoded.bytes).first(cut));
                Check(!partial && partial.audio.samples.empty(), "truncated input accepted");
            }
        }
}
void Rejections() {
    auto bytes = au::Encode(Make(16, 2, 16)).bytes;
    auto bad = bytes; bad[0] = std::byte{'R'};
    Check(au::Decode(bad).error == au::Error::wrong_magic, "wrong magic accepted");
    bad = bytes; bad[15] = std::byte{23}; // G.721 ADPCM
    Check(au::Decode(bad).error == au::Error::unsupported_encoding, "G.721 not rejected");
    for (const unsigned encoding : {0u, 8u, 9u, 24u, 25u, 26u, 28u, 255u}) {
        bad[15] = std::byte(encoding);
        Check(au::Decode(bad).error == au::Error::unsupported_encoding, "unsupported encoding accepted");
    }
    bad = bytes; bad[23] = std::byte{0};
    Check(au::Decode(bad).error == au::Error::channel_limit, "zero channels accepted");
    bad = bytes; bad[7] = std::byte{8};
    Check(au::Decode(bad).error == au::Error::invalid_header, "short data offset accepted");
    au::Limits limits; limits.maximumTotalSamples = 31;
    Check(au::Decode(bytes, limits).error == au::Error::sample_limit, "sample limit ignored");
    limits = {}; limits.maximumSourceBytes = bytes.size() - 1;
    Check(au::Decode(bytes, limits).error == au::Error::source_limit, "source limit ignored");
    auto audio = Make(16, 1, 4); audio.bitsPerSample = 12;
    Check(au::Encode(audio).error == au::Error::unsupported_bit_depth, "12-bit output accepted");
    audio = Make(16, 1, 4); audio.samples[0] = 40000;
    Check(au::Encode(audio).error == au::Error::invalid_audio, "out-of-range sample accepted");
    // Unknown data size (0xffffffff) reads to the end of the file; annotation is skipped.
    bad = bytes; bad[8] = bad[9] = bad[10] = bad[11] = std::byte{0xff};
    Check(bool(au::Decode(bad)), "unknown data size rejected");
}
std::vector<std::byte> File(std::uint32_t encoding, std::uint32_t channels, const std::vector<std::uint8_t>& data) {
    std::vector<std::byte> file;
    for (const std::uint32_t word : {0x2e736e64u, 28u, std::uint32_t(data.size()), encoding, 8000u, channels, 0u})
        for (int shift = 24; shift >= 0; shift -= 8) file.push_back(std::byte((word >> shift) & 0xff));
    for (const auto b : data) file.push_back(std::byte{b});
    return file;
}
void Companded() {
    // ITU-T G.711 anchors: code -> 16-bit value.
    const auto mulaw = au::Decode(File(1, 1, {0x00, 0x80, 0xff, 0x7f, 0xef, 0x0f}));
    Check(bool(mulaw) && mulaw.audio.samples == std::vector<std::int32_t>{-32124, 32124, 0, 0, 132, -16764} && mulaw.audio.bitsPerSample == 16
        && mulaw.encoding == 1 && mulaw.annotationBytes == 4, "mu-law values");
    const auto alaw = au::Decode(File(27, 2, {0xd5, 0x55, 0xaa, 0x2a}));
    Check(bool(alaw) && alaw.audio.samples == std::vector<std::int32_t>{8, -8, 32256, -32256} && alaw.audio.frames == 2, "A-law values");
    Check(au::Decode(File(27, 2, {1, 2, 3})).error == au::Error::invalid_header, "partial A-law frame accepted");
}
void Floats() {
    const double values[] = {0.0, 1.0, -1.0, 0.5, 2.0, -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), -0.25};
    for (const std::uint32_t encoding : {6u, 7u}) {
        std::vector<std::uint8_t> data;
        for (const double value : values) {
            const std::uint64_t raw = encoding == 6 ? std::bit_cast<std::uint32_t>(static_cast<float>(value)) : std::bit_cast<std::uint64_t>(value);
            for (int shift = encoding == 6 ? 24 : 56; shift >= 0; shift -= 8) data.push_back(static_cast<std::uint8_t>(raw >> shift));
        }
        const auto file = File(encoding, 2, data);
        for (const std::uint32_t bits : {16u, 24u, 32u}) {
            au::Limits limits; limits.floatBitDepth = bits;
            const auto decoded = au::Decode(file, limits);
            const std::int64_t scale = std::int64_t(1) << (bits - 1);
            const std::int64_t expected[] = {0, scale - 1, -scale, scale / 2, scale - 1, -scale, 0, -scale / 4};
            Check(bool(decoded) && decoded.audio.bitsPerSample == bits && decoded.audio.frames == 4 && decoded.floatSource
                && decoded.clippedSamples == 2 && decoded.nanSamples == 1, "float decode");
            for (std::size_t i = 0; i < 8; ++i) Check(decoded.audio.samples[i] == expected[i], "float value");
            Check(bool(au::Encode(decoded.audio)), "float result is not encodable");
        }
        for (std::size_t cut = 0; cut < file.size(); ++cut) Check(!au::Decode(std::span(file).first(cut)), "truncated float input accepted");
    }
    au::Limits limits; limits.floatBitDepth = 20;
    Check(au::Decode(File(6, 1, {0, 0, 0, 0}), limits).error == au::Error::invalid_option, "20-bit float depth accepted");
}
void Mutations() {
    au::Limits limits; limits.maximumTotalSamples = 4096;
    std::uint32_t seed = 2463534242u;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    for (const std::uint32_t encoding : {1u, 3u, 6u, 7u, 27u}) {
        const auto file = File(encoding, 2, std::vector<std::uint8_t>(96, 0x35));
        Check(bool(au::Decode(file, limits)), "mutation seed is invalid");
        for (int round = 0; round < 5000; ++round) {
            auto mutated = file;
            for (std::uint32_t edits = 1 + next() % 4; edits > 0; --edits) mutated[next() % ((round & 1) ? 28 : mutated.size())] = std::byte(next() & 0xff);
            const auto decoded = au::Decode(mutated, limits);
            Check(decoded ? decoded.audio.samples.size() == decoded.audio.frames * decoded.audio.channels && bool(au::Encode(decoded.audio))
                          : decoded.audio.samples.empty(), "inconsistent mutated model");
        }
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_au_register(formats);
    Check(formats.format("au") && formats.formatForFileName("Voice.SND") == formats.format("au"), "format lookup failed");
    Check(formats.canConvert("au", "au"), "route missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "au", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "audio/basic", "sample did not round trip");
        Check(formats.format("au")->sniff(sample.bytes), "sniff rejected its own sample");
    }
    registry::Options options; options.set("quality", "5");
    Check(formats.convert("au", "au", formats.samples().front().bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits; limits.maximumSourceBytes = 8;
    Check(formats.convert("au", "au", formats.samples().front().bytes, {}, limits).failure->code == "source_limit", "registry source limit ignored");
    const auto real = File(6, 1, {0x3f, 0x00, 0x00, 0x00});
    options = {}; options.set("float_bit_depth", "16");
    const auto converted = formats.convert("au", "au", real, options);
    Check(bool(converted) && converted.bytes.size() == 26 && converted.bytes[24] == std::byte{0x40}, "float_bit_depth ignored");
    bool reported = false;
    for (const auto& [name, value] : converted.report) reported = reported || (name == "float_source" && value == "true");
    Check(reported, "float source not reported");
    // Bytes after the declared data are counted; a never-patched zero size is not an empty file.
    const auto entry = [](const registry::Report& report, std::string_view wanted) {
        for (const auto& [name, value] : report) if (name == wanted) return value;
        return std::string();
    };
    auto extended = File(3, 1, {0x12, 0x34, 0x56, 0x78, 0x01, 0x02, 0x03});
    extended[11] = std::byte{4};
    auto counted = formats.convert("au", "au", extended);
    Check(bool(counted) && counted.bytes.size() == 28 && entry(counted.report, "trailing_bytes_dropped") == "3", "trailing bytes not reported");
    extended[11] = std::byte{0};
    Check(formats.convert("au", "au", extended).failure->code == "unfinalized_header", "zero data size lost the audio silently");
    Check(bool(formats.convert("au", "au", File(3, 1, {}))), "empty AU rejected");
    extended.pop_back();
    extended[8] = extended[9] = extended[10] = extended[11] = std::byte{0xff};
    counted = formats.convert("au", "au", extended);
    Check(bool(counted) && counted.bytes.size() == 30 && entry(counted.report, "unknown_length_header") == "true", "unknown length not reported");
    options.set("float_bit_depth", "12");
    Check(formats.convert("au", "au", real, options).failure->code == "invalid_options", "bad float_bit_depth accepted");
}
// Oracle hook used by ffmpeg_oracle.py: --decode INPUT OUTPUT FLOAT_BITS writes the samples as little-endian int32.
int DecodeFile(char** argv) {
    std::ifstream input(argv[2], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    au::Limits limits; limits.floatBitDepth = std::string(argv[4]) == "16" ? 16 : std::string(argv[4]) == "32" ? 32 : 24;
    const auto decoded = au::Decode(std::as_bytes(std::span(text)), limits);
    std::printf("%s %u\n", std::string(au::ErrorCode(decoded.error)).c_str(), decoded.audio.bitsPerSample);
    std::string out;
    for (const auto sample : decoded.audio.samples)
        for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>((static_cast<std::uint32_t>(sample) >> shift) & 0xff));
    std::ofstream(argv[3], std::ios::binary).write(out.data(), static_cast<std::streamsize>(out.size()));
    return decoded ? 0 : 3;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(au::revision).c_str()); return 0; }
    if (argc == 5 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv);
    try { RoundTrips(); Rejections(); Companded(); Floats(); Mutations(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("AU format checks passed: %u\n", checks);
    return 0;
}
