#include "arken_fmt_au_v1/au.hpp"
#include <cstdio>
#include <cstring>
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
    bad = bytes; bad[15] = std::byte{1}; // mu-law
    Check(au::Decode(bad).error == au::Error::unsupported_encoding, "mu-law not rejected");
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
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(au::revision).c_str()); return 0; }
    try { RoundTrips(); Rejections(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("AU format checks passed: %u\n", checks);
    return 0;
}
