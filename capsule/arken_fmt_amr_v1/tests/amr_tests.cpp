#include "arken_fmt_amr_v1/amr.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace amr = arken::fmt::amr;
namespace registry = arken::file_conversion::v1::registry;
using amr::Band;
using amr::Error;
using Data = std::vector<std::byte>;
constexpr std::string_view narrowMagic = "#!AMR\n", wideMagic = "#!AMR-WB\n";
constexpr std::array<int, 16> narrowSizes{12, 13, 15, 17, 19, 20, 26, 31, 5, -1, -1, -1, -1, -1, -1, 0};
constexpr std::array<int, 16> wideSizes{17, 23, 32, 36, 40, 46, 50, 58, 60, 5, -1, -1, -1, -1, 0, 0};
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Data ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    Data out(text.size());
    std::transform(text.begin(), text.end(), out.begin(), [](char c) { return static_cast<std::byte>(c); });
    return out;
}
void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary);
    for (const auto b : bytes) out.put(static_cast<char>(b));
    if (!out.flush()) throw std::runtime_error("cannot write " + path.string());
}
Data Bytes(std::string_view magic, std::initializer_list<int> body = {}) {
    Data out;
    for (const char c : magic) out.push_back(static_cast<std::byte>(c));
    for (const int b : body) out.push_back(static_cast<std::byte>(b));
    return out;
}
void AddFrame(Data& out, Band band, int type, bool good, std::uint32_t seed) {
    out.push_back(static_cast<std::byte>((type << 3) | (good ? 4 : 0)));
    const int size = (band == Band::narrow ? narrowSizes : wideSizes)[static_cast<std::size_t>(type)];
    for (int i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(static_cast<std::byte>(seed >> 24));
    }
}
std::uint64_t Hash(const std::vector<std::int32_t>& samples) { // FNV-1a over 16-bit little-endian PCM
    std::uint64_t hash = 14695981039346656037ull;
    for (const auto sample : samples)
        for (const int shift : {0, 8}) {
            hash ^= (static_cast<std::uint32_t>(sample) >> shift) & 0xffu;
            hash *= 1099511628211ull;
        }
    return hash;
}
// Glottal-like pulses through two resonances, with a pause: 8 kHz mono, 16-bit.
arken::audio::v1::Audio Speech(std::size_t frames, double gain = 1) {
    arken::audio::v1::Audio audio;
    audio.sampleRate = 8000;
    audio.channels = 1;
    audio.bitsPerSample = 16;
    audio.frames = frames;
    std::uint32_t seed = 99;
    double y1 = 0, y2 = 0, z1 = 0, z2 = 0, phase = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        phase += (120 + 20 * std::sin(static_cast<double>(i) * 0.0012)) / 8000;
        double x = (static_cast<double>(seed >> 16) / 65536 - 0.5) * 40;
        if (phase >= 1) { phase -= 1; x += 2500; }
        if (i % 9000 > 7000) x *= 0.02;
        const double y = x + 1.75 * y1 - 0.90 * y2;
        y2 = y1; y1 = y;
        const double z = y + 0.60 * z1 - 0.80 * z2;
        z2 = z1; z1 = z;
        audio.samples.push_back(static_cast<std::int32_t>(std::clamp(std::round(z * gain), -32768.0, 32767.0)));
    }
    return audio;
}
// Signal-to-noise ratio in dB of `test` against `reference`, `delay` samples later.
double Snr(const std::vector<std::int32_t>& reference, const std::vector<std::int32_t>& test, std::size_t delay = 0) {
    double signal = 0, noise = 0;
    for (std::size_t i = 0; i < reference.size() && i + delay < test.size(); ++i) {
        const double a = reference[i], d = a - test[i + delay];
        signal += a * a;
        noise += d * d;
    }
    return noise == 0 ? 200 : 10 * std::log10((signal + 1e-9) / noise);
}
struct Fixture {
    const char* name;
    Band band;
    int mode;
    std::uint64_t frames, speech, sid, noData, pcm;
};
constexpr Fixture fixtures[] = {
    {"nb-4750.amr", Band::narrow, 0, 41, 41, 0, 0, 0x20df3a4ac35f8f8eull},
    {"nb-5150.amr", Band::narrow, 1, 41, 41, 0, 0, 0xf4c1a608397023cfull},
    {"nb-5900.amr", Band::narrow, 2, 41, 41, 0, 0, 0x9c213b93708daf50ull},
    {"nb-6700.amr", Band::narrow, 3, 41, 41, 0, 0, 0x53d326b56044baadull},
    {"nb-7400.amr", Band::narrow, 4, 41, 41, 0, 0, 0x0efbcc5ee7708f0dull},
    {"nb-7950.amr", Band::narrow, 5, 41, 41, 0, 0, 0xfea7ed0d6bd13ef0ull},
    {"nb-10200.amr", Band::narrow, 6, 41, 41, 0, 0, 0x94a13e4bb782a725ull},
    {"nb-12200.amr", Band::narrow, 7, 41, 41, 0, 0, 0xe3922d232821fcd6ull},
    {"nb-7400-dtx.amr", Band::narrow, 4, 81, 56, 4, 21, 0x7db264002f25ca14ull},
    {"wb-6600.awb", Band::wide, 0, 40, 40, 0, 0, 0x975833d20031a0d3ull},
    {"wb-8850.awb", Band::wide, 1, 40, 40, 0, 0, 0x92b8ed10798afe99ull},
    {"wb-12650.awb", Band::wide, 2, 40, 40, 0, 0, 0x3b2af43027916c10ull},
    {"wb-14250.awb", Band::wide, 3, 40, 40, 0, 0, 0x9f4ca37c2e62173bull},
    {"wb-15850.awb", Band::wide, 4, 40, 40, 0, 0, 0x166630af81335706ull},
    {"wb-18250.awb", Band::wide, 5, 40, 40, 0, 0, 0x1cd81ae026815939ull},
    {"wb-19850.awb", Band::wide, 6, 40, 40, 0, 0, 0x6324ef12e612cc01ull},
    {"wb-23050.awb", Band::wide, 7, 40, 40, 0, 0, 0x5417e0e0fa85b938ull},
    {"wb-23850.awb", Band::wide, 8, 40, 40, 0, 0, 0x714b8bc214a4c7f9ull},
    {"wb-6600-clipped.awb", Band::wide, 0, 40, 40, 0, 0, 0xdb4d3c2238416191ull},
    {"wb-23850-clipped.awb", Band::wide, 8, 40, 40, 0, 0, 0xf4942689082936f6ull},
    {"wb-12650-dtx.awb", Band::wide, 2, 80, 57, 4, 19, 0x2c256cb6183117f3ull},
};
std::filesystem::path FixturePath(const Fixture& fixture) {
    return std::filesystem::path(ARKEN_FMT_CAPSULE_DIR) / "tests" / "fixtures" / fixture.name;
}

// Files made by FFmpeg/libopencore_amrnb and VisualOn's AMR-WB encoder (tests/fixtures/generate.py).
// The clipped files depend on the recipe's saturation patches (NOTES.md).
void Fixtures(bool print) {
    for (const auto& fixture : fixtures) {
        const auto bytes = ReadFile(FixturePath(fixture));
        const auto decoded = amr::Decode(fixture.band, bytes);
        const std::string name = fixture.name;
        Check(bool(decoded), name + " rejected: " + std::string(amr::ErrorCode(decoded.error)));
        const auto& stats = decoded.stats;
        if (print) {
            std::printf("%s 0x%016llxull\n", fixture.name, static_cast<unsigned long long>(Hash(decoded.audio.samples)));
            continue;
        }
        Check(stats.frames == fixture.frames && stats.speechFrames[static_cast<std::size_t>(fixture.mode)] == fixture.speech
            && stats.sidFrames == fixture.sid && stats.noDataFrames == fixture.noData && stats.lostFrames == 0
            && stats.badQualityFrames == 0 && stats.paddingBitsSet == 0, name + ": wrong frame statistics");
        Check(decoded.audio.frames == fixture.frames * amr::FrameSamples(fixture.band)
            && decoded.audio.samples.size() == decoded.audio.frames && decoded.audio.channels == 1
            && decoded.audio.bitsPerSample == 16 && decoded.audio.sampleRate == amr::SampleRate(fixture.band), name + ": wrong audio shape");
        Check(Hash(decoded.audio.samples) == fixture.pcm, name + ": decoded PCM changed");
        Check(amr::Decode(fixture.band, bytes).audio.samples == decoded.audio.samples, name + ": decoding is not deterministic");
        const auto other = fixture.band == Band::narrow ? Band::wide : Band::narrow;
        Check(amr::Decode(other, bytes).error == Error::wrong_band, name + ": other codec accepted");
    }
}
void Truncation() {
    for (const auto& fixture : fixtures) {
        const auto bytes = ReadFile(FixturePath(fixture));
        const auto& sizes = fixture.band == Band::narrow ? narrowSizes : wideSizes;
        std::size_t boundary = (fixture.band == Band::narrow ? narrowMagic : wideMagic).size();
        const std::size_t start = boundary;
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            while (boundary < cut) boundary += 1u + static_cast<std::size_t>(sizes[(std::to_integer<std::size_t>(bytes[boundary]) >> 3) & 15]);
            if (cut == boundary && cut > start && cut % 5 != 0) continue; // whole frames: a shorter valid file
            const auto partial = amr::Decode(fixture.band, std::span(bytes).first(cut));
            if (cut == start) Check(partial.error == Error::no_frames, "header-only file accepted");
            else if (cut == boundary) Check(bool(partial), "whole-frame prefix rejected");
            else Check(partial.error == Error::truncated && partial.audio.samples.empty(), "truncated input accepted");
        }
    }
}
void FrameTypes() {
    for (const auto band : {Band::narrow, Band::wide}) {
        const auto magic = band == Band::narrow ? narrowMagic : wideMagic;
        const auto& sizes = band == Band::narrow ? narrowSizes : wideSizes;
        const int sid = band == Band::narrow ? 8 : 9;
        for (int type = 0; type < 16; ++type)
            for (const bool good : {true, false}) {
                // As the very first frame, and after speech.
                for (const int lead : {0, 3}) {
                    auto bytes = Bytes(magic);
                    for (int i = 0; i < lead; ++i) AddFrame(bytes, band, 2, true, 5u + static_cast<unsigned>(i));
                    AddFrame(bytes, band, type, good, 77);
                    AddFrame(bytes, band, 1, true, 78);
                    const auto decoded = amr::Decode(band, bytes);
                    if (sizes[static_cast<std::size_t>(type)] < 0) {
                        Check(decoded.error == Error::reserved_frame_type && decoded.audio.samples.empty(), "reserved frame type accepted");
                        continue;
                    }
                    const auto& stats = decoded.stats;
                    Check(bool(decoded) && decoded.audio.frames == static_cast<std::uint64_t>(lead + 2) * amr::FrameSamples(band), "frame type rejected");
                    Check(stats.sidFrames == (type == sid) && stats.noDataFrames == (type == 15) && stats.lostFrames == (type == 14)
                        && stats.badQualityFrames == (type <= sid && !good), "frame type miscounted");
                }
            }
        // NO_DATA only: silence or comfort noise, exact length, and nothing indeterminate.
        auto quiet = Bytes(magic);
        for (int i = 0; i < 50; ++i) AddFrame(quiet, band, 15, i % 2 == 0, 0);
        const auto silent = amr::Decode(band, quiet);
        Check(bool(silent) && silent.audio.frames == 50u * amr::FrameSamples(band) && silent.stats.badQualityFrames == 0, "NO_DATA stream failed");
        Check(amr::Decode(band, quiet).audio.samples == silent.audio.samples, "NO_DATA stream is not deterministic");
        // Reserved header bits are ignored (RFC 4867 section 5.3) but counted.
        auto clean = Bytes(magic);
        AddFrame(clean, band, 3, true, 9);
        auto padded = clean;
        padded[magic.size()] |= std::byte{0x83};
        const auto a = amr::Decode(band, clean), b = amr::Decode(band, padded);
        Check(bool(a) && bool(b) && a.audio.samples == b.audio.samples && b.stats.paddingBitsSet == 1, "reserved header bits mishandled");
    }
    // The quality bit matters: a frame marked bad is concealed, not decoded as speech.
    for (const auto& name : {"nb-12200.amr", "wb-12650.awb"}) {
        const auto band = name[0] == 'n' ? Band::narrow : Band::wide;
        auto bytes = ReadFile(std::filesystem::path(ARKEN_FMT_CAPSULE_DIR) / "tests" / "fixtures" / name);
        const auto good = amr::Decode(band, bytes);
        const std::size_t frame = band == Band::narrow ? 32 : 33, magic = band == Band::narrow ? 6 : 9;
        bytes[magic + 10 * frame] &= std::byte{0xfb};
        const auto bad = amr::Decode(band, bytes);
        const auto before = static_cast<std::ptrdiff_t>(10 * amr::FrameSamples(band));
        Check(bool(bad) && bad.stats.badQualityFrames == 1 && bad.audio.samples != good.audio.samples, "quality bit ignored");
        Check(std::equal(good.audio.samples.begin(), good.audio.samples.begin() + before, bad.audio.samples.begin()), "earlier frames changed");
        Check(Snr(good.audio.samples, bad.audio.samples) > 3, "concealment diverged");
    }
}
void Rejections() {
    const auto error = [](Band band, const Data& bytes) { return amr::Decode(band, bytes).error; };
    for (const auto band : {Band::narrow, Band::wide}) {
        Check(error(band, {}) == Error::truncated, "empty source");
        Check(error(band, Bytes("#!AMX\n")) == Error::wrong_magic, "wrong magic");
        Check(error(band, Bytes("#!AMR\r\n")) == Error::wrong_magic, "text-mode damage");
        Check(error(band, Bytes("#!SILK_V3")) == Error::wrong_magic, "SILK accepted");
        Check(error(band, Bytes("#!AMR_MC1.0\n", {0, 0, 0, 2, 0x3c})) == Error::multichannel, "AMR-NB multichannel");
        Check(error(band, Bytes("#!AMR-WB_MC1.0\n", {0, 0, 0, 2, 0x3c})) == Error::multichannel, "AMR-WB multichannel");
    }
    Check(error(Band::narrow, Bytes(narrowMagic)) == Error::no_frames, "no frames");
    Check(error(Band::narrow, Bytes(narrowMagic, {0x7c, 0x4c})) == Error::reserved_frame_type, "reserved type after a valid frame");

    // Limits at their boundary.
    auto bytes = Bytes(wideMagic, {0x7c, 0x7c, 0x7c});
    amr::Limits limits;
    limits.maximumSourceBytes = bytes.size();
    limits.maximumTotalSamples = 960;
    limits.maximumFrames = 3;
    Check(bool(amr::Decode(Band::wide, bytes, limits)), "limits at the boundary rejected");
    auto tight = limits;
    tight.maximumSourceBytes = bytes.size() - 1;
    Check(amr::Decode(Band::wide, bytes, tight).error == Error::source_limit, "source limit");
    tight = limits;
    tight.maximumTotalSamples = 959;
    Check(amr::Decode(Band::wide, bytes, tight).error == Error::sample_limit, "sample limit");
    tight = limits;
    tight.maximumFrames = 2;
    Check(amr::Decode(Band::wide, bytes, tight).error == Error::frame_limit, "frame limit");
    // One byte per frame is the worst expansion: rejected by the scan, before allocation.
    Data bomb = Bytes(narrowMagic);
    bomb.resize(8 * 1024 * 1024, std::byte{0x7c});
    Check(amr::Decode(Band::narrow, bomb).error == Error::sample_limit, "expansion bomb accepted");

    auto audio = Speech(320);
    limits = {};
    limits.maximumTotalSamples = 320;
    limits.maximumFrames = 2;
    limits.maximumOutputBytes = 6 + 2 * 32;
    Check(bool(amr::EncodeNarrowband(audio, 7, limits)), "encode limits at the boundary rejected");
    tight = limits;
    tight.maximumTotalSamples = 319;
    Check(amr::EncodeNarrowband(audio, 7, tight).error == Error::sample_limit, "encode sample limit");
    tight = limits;
    tight.maximumFrames = 1;
    Check(amr::EncodeNarrowband(audio, 7, tight).error == Error::frame_limit, "encode frame limit");
    tight = limits;
    tight.maximumOutputBytes = 69;
    Check(amr::EncodeNarrowband(audio, 7, tight).error == Error::output_limit, "encode output limit");
    tight.maximumOutputBytes = 5;
    Check(amr::EncodeNarrowband(audio, 7, tight).error == Error::output_limit, "encode header limit");
    Check(amr::EncodeNarrowband(audio, 8).error == Error::invalid_mode, "mode 8 accepted");
    auto bad = audio;
    bad.sampleRate = 16000;
    Check(amr::EncodeNarrowband(bad).error == Error::unsupported_sample_rate, "16 kHz accepted");
    bad = audio;
    bad.channels = 2;
    bad.frames = 160;
    Check(amr::EncodeNarrowband(bad).error == Error::unsupported_channels, "stereo accepted");
    bad = audio;
    bad.bitsPerSample = 24;
    Check(amr::EncodeNarrowband(bad).error == Error::unsupported_bit_depth, "24-bit accepted");
    bad = audio;
    bad.samples[7] = 32768;
    Check(amr::EncodeNarrowband(bad).error == Error::invalid_audio, "out-of-range sample accepted");
    bad = audio;
    bad.samples.pop_back();
    Check(amr::EncodeNarrowband(bad).error == Error::invalid_audio, "inconsistent audio accepted");
    bad.samples.clear();
    bad.frames = 0;
    Check(amr::EncodeNarrowband(bad).error == Error::no_frames, "empty audio accepted");
    for (std::uint32_t code = 0; code <= static_cast<std::uint32_t>(Error::codec_failed); ++code)
        Check(amr::ErrorCode(static_cast<Error>(code)) != "unknown", "error without a code");
}
void Encoding() {
    const auto audio = Speech(16000);
    double previous = 0;
    for (std::uint32_t mode = 0; mode < 8; ++mode) {
        const auto encoded = amr::EncodeNarrowband(audio, mode);
        const std::string name(amr::ModeName(Band::narrow, mode));
        Check(bool(encoded) && encoded.frames == 100 && encoded.paddedSamples == 0
            && encoded.bytes.size() == 6 + 100u * (1u + static_cast<unsigned>(narrowSizes[mode])), "wrong size at mode " + name);
        Check(amr::EncodeNarrowband(audio, mode).bytes == encoded.bytes, "encoding is not deterministic at mode " + name);
        const auto decoded = amr::Decode(Band::narrow, encoded.bytes);
        Check(bool(decoded) && decoded.audio.frames == 16000 && decoded.stats.speechFrames[mode] == 100, "own output rejected at mode " + name);
        double best = -100;
        std::size_t delay = 0;
        for (std::size_t d = 0; d <= 80; ++d)
            if (const double snr = Snr(audio.samples, decoded.audio.samples, d); snr > best) { best = snr; delay = d; }
        std::printf("  encode %s kbps: %.1f dB at delay %zu\n", name.c_str(), best, delay);
        Check(delay >= 39 && delay <= 42 && best > 6, "round trip too noisy at mode " + name);
        if (mode == 7) Check(best > previous, "12.2 kbps is not better than 4.75 kbps");
        if (mode == 0) previous = best;
    }
    for (const std::size_t samples : {1u, 159u, 160u, 161u}) {
        const auto encoded = amr::EncodeNarrowband(Speech(samples));
        Check(bool(encoded) && encoded.frames == (samples + 159) / 160 && encoded.paddedSamples == encoded.frames * 160 - samples, "partial frame mishandled");
    }
    // Extremes: full-scale square wave, clipped speech, digital silence, the smallest values.
    auto extreme = Speech(8000, 40);
    Check(bool(amr::EncodeNarrowband(extreme)), "clipped speech failed");
    for (const int kind : {0, 1, 2})
        for (std::uint32_t mode = 0; mode < 8; ++mode) {
            for (std::size_t i = 0; i < extreme.samples.size(); ++i)
                extreme.samples[i] = kind == 0 ? ((i / 20) % 2 ? 32767 : -32768) : kind == 1 ? 0 : (i % 2 ? 1 : -1);
            const auto encoded = amr::EncodeNarrowband(extreme, mode);
            Check(bool(encoded) && bool(amr::Decode(Band::narrow, encoded.bytes)), "extreme signal failed");
        }
}
void Mutations() {
    std::uint32_t seed = 2024;
    const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    unsigned accepted = 0, rejected = 0;
    for (const auto& fixture : fixtures) {
        const auto original = ReadFile(FixturePath(fixture));
        for (int round = 0; round < 60; ++round) {
            auto bytes = original;
            const auto edits = 1 + next() % 12;
            for (std::uint32_t i = 0; i < edits; ++i) {
                const auto at = next() % bytes.size();
                if (next() % 8 == 0) bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at));
                else bytes[at] = static_cast<std::byte>(next());
            }
            const auto decoded = amr::Decode(fixture.band, bytes);
            Check(bool(decoded) == !decoded.audio.samples.empty(), "mutation gave a partial result");
            if (decoded) ++accepted;
            else ++rejected;
        }
        // Payload noise with intact framing always decodes: every bit pattern is a legal frame.
        auto noise = original;
        const auto& sizes = fixture.band == Band::narrow ? narrowSizes : wideSizes;
        for (std::size_t at = fixture.band == Band::narrow ? 6 : 9; at < noise.size();) {
            const int size = sizes[(std::to_integer<std::size_t>(noise[at]) >> 3) & 15];
            if (next() % 10 == 0) noise[at] &= std::byte{0xfb};
            ++at;
            for (int i = 0; i < size; ++i) noise[at++] = static_cast<std::byte>(next());
        }
        Check(bool(amr::Decode(fixture.band, noise)), "random payload rejected");
    }
    // Long random streams of every admissible frame type and quality.
    for (const auto band : {Band::narrow, Band::wide})
        for (int round = 0; round < 8; ++round) {
            auto bytes = Bytes(band == Band::narrow ? narrowMagic : wideMagic);
            for (int i = 0; i < 250; ++i) {
                int type = static_cast<int>(next() % 16);
                while ((band == Band::narrow ? narrowSizes : wideSizes)[static_cast<std::size_t>(type)] < 0) type = static_cast<int>(next() % 16);
                AddFrame(bytes, band, type, next() % 4 != 0, next());
            }
            Check(bool(amr::Decode(band, bytes)), "random stream rejected");
        }
    std::printf("  mutations: %u accepted, %u rejected\n", accepted, rejected);
    Check(accepted > 50 && rejected > 50, "mutation sweep is not exercising both outcomes");
}
std::string Entry(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_amr_register(formats);
    // A minimal audio sink so that both decoders have a route.
    registry::FormatInfo sinkInfo;
    sinkInfo.id = "pcmtest"; sinkInfo.name = "Raw PCM"; sinkInfo.family = "audio";
    sinkInfo.extensions = {"pcmtest"}; sinkInfo.mediaType = "application/octet-stream";
    formats.addFormat(sinkInfo);
    registry::Encoder sink;
    sink.format = "pcmtest"; sink.model = "audio";
    sink.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const auto sample : registry::ModelAs<arken::audio::v1::Audio>(model).samples) {
            out.bytes.push_back(static_cast<std::byte>(sample & 255));
            out.bytes.push_back(static_cast<std::byte>((sample >> 8) & 255));
        }
        return out;
    };
    formats.addEncoder(sink);
    Check(formats.format("amr") && formats.format("awb") && formats.formatForFileName("Voice.AMR") == formats.format("amr")
        && formats.formatForFileName("hd.awb") == formats.format("awb"), "format lookup failed");
    Check(formats.format("amr")->mediaType == "audio/amr" && formats.format("awb")->mediaType == "audio/amr-wb", "media types");
    Check(formats.canConvert("amr", "amr") && formats.canConvert("awb", "amr") && !formats.canConvert("amr", "awb"), "routes");
    Check(formats.samples().size() == 2, "samples missing");
    for (const auto& sample : formats.samples()) {
        const bool narrow = sample.format == "amr";
        const auto& info = *formats.format(sample.format);
        Check(info.sniff(sample.bytes) && !formats.format(narrow ? "awb" : "amr")->sniff(sample.bytes), "sniff");
        const auto pcm = formats.convert(sample.format, "pcmtest", sample.bytes);
        Check(bool(pcm) && pcm.bytes.size() == 8u * 2u * (narrow ? 160u : 320u) && Entry(pcm.report, "comfort_noise_frames") != "0"
            && Entry(pcm.report, "no_data_frames") != "0" && Entry(pcm.report, "codec") == (narrow ? "AMR-NB" : "AMR-WB"), "sample did not decode");
        Check(formats.convert(sample.format, "pcmtest", sample.bytes).bytes == pcm.bytes, "conversion is not deterministic");
        const auto crossed = formats.convert(narrow ? "awb" : "amr", "pcmtest", sample.bytes);
        Check(bool(crossed) && crossed.bytes == pcm.bytes && Entry(crossed.report, "content_is_other_amr_codec") == "true", "misnamed file");
        const auto again = formats.convert(sample.format, "amr", sample.bytes);
        if (narrow) Check(bool(again) && again.lossy && again.mediaType == "audio/amr" && again.bytes.size() == 6 + 8 * 32
            && Entry(again.report, "mode_kbps") == "12.2", "re-encode failed");
        else Check(again.failure && again.failure->code == "unsupported_sample_rate"
            && again.failure->message.find("sample_rate") != std::string::npos && again.failure->message.find("channels") != std::string::npos,
            "wideband re-encode must name the options");
    }
    const auto& sample = formats.samples().front().bytes;
    for (std::uint32_t mode = 0; mode < 8; ++mode) {
        registry::Options options;
        options.set("mode", std::string(amr::ModeName(Band::narrow, mode)));
        const auto converted = formats.convert("amr", "amr", sample, options);
        Check(bool(converted) && converted.bytes.size() == 6 + 8u * (1u + static_cast<unsigned>(narrowSizes[mode])), "mode option ignored");
    }
    registry::Options options;
    options.set("mode", "12");
    Check(formats.convert("amr", "amr", sample, options).failure->code == "invalid_options", "bad mode accepted");
    options = {};
    options.set("quality", "5");
    Check(formats.convert("amr", "amr", sample, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 8 * 160 * 4 - 1;
    Check(formats.convert("amr", "amr", sample, {}, limits).failure->code == "sample_limit", "model limit ignored");
    limits = {};
    limits.maximumItems = 7;
    Check(formats.convert("amr", "amr", sample, {}, limits).failure->code == "frame_limit", "item limit ignored");
}

// Independent decoder: FFmpeg's own floating-point amrnb/amrwb. It has no comfort-noise
// support for AMR-NB, so the discontinuous fixtures are left to the corpus checks in NOTES.md.
void Oracle() {
    if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
        std::printf("  ffmpeg not found: oracle checks skipped\n");
        return;
    }
    std::string pattern = (std::filesystem::temp_directory_path() / "arken-amr-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw std::runtime_error("cannot create a temporary directory");
    const std::filesystem::path root = pattern;
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } cleanup{root};
    const auto compare = [&](Band band, const std::string& name, const Data& bytes, double threshold) {
        const auto source = root / (band == Band::narrow ? "in.amr" : "in.awb"), target = root / "out.s16";
        WriteFile(source, bytes);
        const std::string command = "ffmpeg -nostdin -v error -xerror -y -c:a " + std::string(band == Band::narrow ? "amrnb" : "amrwb")
            + " -i '" + source.string() + "' -f s16le '" + target.string() + "'";
        Check(std::system(command.c_str()) == 0, "ffmpeg rejected " + name);
        const auto raw = ReadFile(target);
        std::vector<std::int32_t> theirs(raw.size() / 2);
        for (std::size_t i = 0; i < theirs.size(); ++i)
            theirs[i] = static_cast<std::int16_t>(std::to_integer<unsigned>(raw[2 * i]) | (std::to_integer<unsigned>(raw[2 * i + 1]) << 8));
        const auto ours = amr::Decode(band, bytes);
        Check(bool(ours) && ours.audio.samples.size() == theirs.size(), "length differs from ffmpeg for " + name);
        const double snr = Snr(theirs, ours.audio.samples);
        std::printf("  ffmpeg %s: %.1f dB\n", name.c_str(), snr);
        Check(snr > threshold, "decoded audio differs from ffmpeg for " + name);
    };
    for (const auto& fixture : fixtures)
        if (fixture.sid == 0) compare(fixture.band, fixture.name, ReadFile(FixturePath(fixture)),
            std::string_view(fixture.name).find("clipped") == std::string_view::npos ? 15 : 7); // float and fixed point clip differently
    const auto audio = Speech(16000);
    for (std::uint32_t mode = 0; mode < 8; ++mode)
        compare(Band::narrow, "own " + std::string(amr::ModeName(Band::narrow, mode)), amr::EncodeNarrowband(audio, mode).bytes, 15);
}
int DecodeFile(const char* source, const char* target) { // developer aid for corpus comparisons
    const auto bytes = ReadFile(source);
    auto band = Band::narrow;
    auto decoded = amr::Decode(band, bytes);
    if (decoded.error == Error::wrong_band) decoded = amr::Decode(band = Band::wide, bytes);
    std::printf("%s frames=%llu sid=%llu nodata=%llu lost=%llu bad=%llu padding=%llu\n", std::string(amr::ErrorCode(decoded.error)).c_str(),
        static_cast<unsigned long long>(decoded.stats.frames), static_cast<unsigned long long>(decoded.stats.sidFrames),
        static_cast<unsigned long long>(decoded.stats.noDataFrames), static_cast<unsigned long long>(decoded.stats.lostFrames),
        static_cast<unsigned long long>(decoded.stats.badQualityFrames), static_cast<unsigned long long>(decoded.stats.paddingBitsSet));
    Data out;
    for (const auto sample : decoded.audio.samples) {
        out.push_back(static_cast<std::byte>(sample & 255));
        out.push_back(static_cast<std::byte>((sample >> 8) & 255));
    }
    WriteFile(target, out);
    return decoded ? 0 : 3;
}
void Stress(unsigned rounds) { // developer aid for sanitizer runs: long random streams and signals
    std::uint32_t seed = 4242;
    const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (unsigned round = 0; round < rounds; ++round) {
        const auto band = round % 2 == 0 ? Band::narrow : Band::wide;
        auto bytes = Bytes(band == Band::narrow ? narrowMagic : wideMagic);
        const auto odd = 1 + next() % 30, fixed = next() % 8;
        for (int i = 0; i < 200; ++i) {
            int type = static_cast<int>(next() % odd == 0 ? next() % 16 : fixed);
            if ((band == Band::narrow ? narrowSizes : wideSizes)[static_cast<std::size_t>(type)] < 0) type = 15;
            AddFrame(bytes, band, type, next() % 16 != 0, next());
        }
        Check(bool(amr::Decode(band, bytes)), "stress stream rejected");
        auto audio = Speech(8000, 0.01 * static_cast<double>(1u << (next() % 14)));
        for (std::size_t i = 0; i < audio.samples.size(); ++i)
            if (next() % 512 < odd) audio.samples[i] = static_cast<std::int32_t>(next() % 65536) - 32768;
        const auto encoded = amr::EncodeNarrowband(audio, round % 8);
        Check(bool(encoded) && bool(amr::Decode(Band::narrow, encoded.bytes)), "stress signal failed");
    }
}
}
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) {
            std::printf("%s\n", std::string(amr::revision).c_str());
            return 0;
        }
        if (argc == 2 && !std::strcmp(argv[1], "--print-hashes")) {
            Fixtures(true);
            return 0;
        }
        if (argc == 4 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv[2], argv[3]);
        if (argc == 3 && !std::strcmp(argv[1], "--stress")) {
            Stress(static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)));
            return 0;
        }
        Fixtures(false);
        Truncation();
        FrameTypes();
        Rejections();
        Encoding();
        Mutations();
        Registry();
        Oracle();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("AMR format checks passed: %u\n", checks);
    return 0;
}
