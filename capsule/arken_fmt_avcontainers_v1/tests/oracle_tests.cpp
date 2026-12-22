#include "arken_fmt_avcontainers_v1/avcontainers.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

// Independent oracle: FFmpeg muxes every container and codec of the profile into the build
// directory at test time and decodes the same files itself. Also a small command-line reader
// for corpus work: --decode <format> <file> [output.s32le] [track] [tolerate].
namespace {
namespace av = arken::fmt::avcontainers;
namespace fs = std::filesystem;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::vector<std::byte> Read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    if (!raw.empty()) std::memcpy(bytes.data(), raw.data(), raw.size());
    return bytes;
}
av::Result Decode(const std::string& format, std::span<const std::byte> bytes, const av::Options& options = {}) {
    if (format == "avi") return av::DecodeAvi(bytes, options);
    if (format == "flv") return av::DecodeFlv(bytes, options);
    if (format == "mpegts") return av::DecodeMpegTs(bytes, options);
    return av::DecodeMpegPs(bytes, options);
}
std::string Field(const av::Result& result, std::string_view name) {
    for (const auto& [key, value] : result.report)
        if (key == name) return value;
    return {};
}
std::vector<std::int32_t> Wide(const arken::audio::v1::Audio& audio) {
    std::vector<std::int32_t> out;
    out.reserve(audio.samples.size());
    for (const auto s : audio.samples) out.push_back(static_cast<std::int32_t>(static_cast<std::uint32_t>(s) << (32 - audio.bitsPerSample)));
    return out;
}
bool Shell(const std::string& command) { return std::system((command + " >oracle.log 2>&1").c_str()) == 0; }
std::string Capture(const std::string& command) {
    if (std::system((command + " >oracle.out 2>oracle.log").c_str())) throw std::runtime_error("command failed: " + command);
    const auto bytes = Read("oracle.out");
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}
std::vector<std::int32_t> Reference(const std::string& file, int track) {
    Check(Shell("ffmpeg -nostdin -y -v error -i " + file + " -map 0:a:" + std::to_string(track - 1) + " -f s32le -c:a pcm_s32le reference.raw"), "ffmpeg cannot decode " + file);
    const auto raw = Read("reference.raw");
    std::vector<std::int32_t> out(raw.size() / 4);
    if (!out.empty()) std::memcpy(out.data(), raw.data(), out.size() * 4);
    return out;
}
// Best signal-to-noise ratio over a few candidate frame offsets.
double Snr(const std::vector<std::int32_t>& a, const std::vector<std::int32_t>& b, std::size_t channels) {
    double best = -1000;
    for (const std::ptrdiff_t lag : {0, 1105, 1152, 576, -1105, -1152, -576}) {
        double signal = 0, noise = 0;
        const auto shift = lag * std::ptrdiff_t(channels);
        for (std::ptrdiff_t i = std::max<std::ptrdiff_t>(0, -shift); i < std::ptrdiff_t(b.size()) && i + shift < std::ptrdiff_t(a.size()); ++i) {
            const double x = b[std::size_t(i)], d = double(a[std::size_t(i + shift)]) - x;
            signal += x * x;
            noise += d * d;
        }
        if (signal > 0) best = std::max(best, noise > 0 ? 10 * std::log10(signal / noise) : 999.0);
    }
    return best;
}
struct Case { const char* name; const char* format; const char* arguments; double snr; int track; const char* failure; }; // snr 0: exact
// Input 0: test video 160x120, input 1: stereo tone at 44.1 kHz, input 2: another tone at 48 kHz.
constexpr const char* inputs = "ffmpeg -nostdin -y -v error -f lavfi -i testsrc=s=160x120:r=25:d=1.5 -f lavfi -i "
    "\"aevalsrc=0.4*sin(2*PI*440*t)+0.3*sin(2*PI*1234*t)|0.5*sin(2*PI*330*t):s=44100:d=1.5\" -f lavfi -i "
    "\"aevalsrc=0.4*sin(2*PI*700*t)|0.3*sin(2*PI*900*t):s=48000:d=1.5\" -f lavfi -i "
    "\"aevalsrc=0.5*sin(400*t)|0.5*sin(800*t)|0.5*sin(1200*t)|0.5*sin(1600*t)|0.5*sin(2000*t)|0.5*sin(2400*t)|0.5*sin(2800*t)|0.5*sin(3200*t):c=7.1:s=48000:d=0.5\" ";
constexpr Case cases[] = {
    {"pcm_u8.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_u8", 0, 1, nullptr},
    {"pcm_s16.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_s16le", 0, 1, nullptr},
    {"pcm_s24.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_s24le", 0, 1, nullptr},
    {"pcm_s32.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_s32le", 0, 1, nullptr},
    {"pcm_51.avi", "avi", "-map 0:v -map 3:a -ac 6 -c:v mjpeg -c:a pcm_s16le", 0, 1, nullptr},
    {"alaw.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_alaw", 0, 1, nullptr},
    {"mulaw.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_mulaw", 0, 1, nullptr},
    {"ms_adpcm.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a adpcm_ms", 0, 1, nullptr},
    {"ima_adpcm.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a adpcm_ima_wav", 45, 1, nullptr},
    {"ima_adpcm_mono.avi", "avi", "-map 0:v -map 1:a -ac 1 -c:v mpeg4 -c:a adpcm_ima_wav", 45, 1, nullptr},
    {"mp3_cbr.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a libmp3lame -b:a 128k", 60, 1, nullptr},
    {"mp3_vbr.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a libmp3lame -q:a 2", 60, 1, nullptr},
    {"mp3_mono22.avi", "avi", "-map 0:v -map 1:a -ac 1 -ar 22050 -c:v mpeg4 -c:a libmp3lame", 60, 1, nullptr},
    {"mp2.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a mp2 -b:a 192k", 60, 1, nullptr},
    {"two_tracks.avi", "avi", "-map 0:v -map 1:a -map 2:a -c:v mpeg4 -c:a:0 libmp3lame -c:a:1 pcm_s16le", 0, 2, nullptr},
    {"ac3.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a ac3", 0, 1, "0x2000"},
    {"dts.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -strict -2 -c:a dca", 0, 1, "0x2001"},
    {"aac.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a aac", 0, 1, "0x00FF"},
    {"wma.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a wmav2", 0, 1, "0x0161"},
    {"float.avi", "avi", "-map 0:v -map 1:a -c:v mpeg4 -c:a pcm_f32le", 0, 1, "0x0003"},
    {"pcm_s16.flv", "flv", "-map 0:v -map 1:a -c:v flv -c:a pcm_s16le", 0, 1, nullptr},
    {"pcm_u8.flv", "flv", "-map 0:v -map 1:a -ar 22050 -ac 1 -c:v flv -c:a pcm_u8", 0, 1, nullptr},
    {"mp3.flv", "flv", "-map 0:v -map 1:a -c:v flv -c:a libmp3lame", 60, 1, nullptr},
    {"mp3_11k.flv", "flv", "-map 0:v -map 1:a -ar 11025 -ac 1 -c:v flv -c:a libmp3lame", 60, 1, nullptr},
    {"swf_adpcm.flv", "flv", "-map 0:v -map 1:a -c:v flv -c:a adpcm_swf", 0, 1, nullptr},
    {"swf_adpcm_mono.flv", "flv", "-map 0:v -map 1:a -ar 11025 -ac 1 -c:v flv -c:a adpcm_swf", 0, 1, nullptr},
    {"alaw.flv", "flv", "-map 0:v -map 1:a -ar 8000 -ac 1 -c:v flv -c:a pcm_alaw", 0, 1, nullptr},
    {"mulaw.flv", "flv", "-map 0:v -map 1:a -ar 8000 -ac 1 -c:v flv -c:a pcm_mulaw", 0, 1, nullptr},
    {"aac.flv", "flv", "-map 0:v -map 1:a -c:v flv -c:a aac", 0, 1, "sound format 10"},
    {"nelly.flv", "flv", "-map 0:v -map 1:a -ar 22050 -ac 1 -c:v flv -c:a nellymoser", 0, 1, "Nellymoser"},
    {"speex.flv", "flv", "-map 0:v -map 1:a -ar 16000 -ac 1 -c:v flv -c:a libspeex", 0, 1, "sound format 11"},
    {"mp2.ts", "mpegts", "-map 0:v -map 1:a -c:v mpeg2video -c:a mp2", 60, 1, nullptr},
    {"mp3.ts", "mpegts", "-map 0:v -map 1:a -c:v libx264 -c:a libmp3lame", 60, 1, nullptr},
    {"mp2_lsf.ts", "mpegts", "-map 0:v -map 1:a -ar 24000 -c:v mpeg2video -c:a mp2", 60, 1, nullptr},
    {"mp2.m2ts", "mpegts", "-map 0:v -map 1:a -c:v mpeg2video -c:a mp2 -mpegts_m2ts_mode 1", 60, 1, nullptr},
    {"lpcm16.m2ts", "mpegts", "-map 0:v -map 2:a -c:v mpeg2video -c:a pcm_bluray -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"lpcm24.m2ts", "mpegts", "-map 0:v -map 2:a -c:v mpeg2video -c:a pcm_bluray -sample_fmt s32 -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"lpcm_mono.m2ts", "mpegts", "-map 0:v -map 2:a -ac 1 -c:v mpeg2video -c:a pcm_bluray -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"lpcm51.m2ts", "mpegts", "-map 0:v -map 3:a -ch_layout \"5.1(side)\" -c:v mpeg2video -c:a pcm_bluray -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"lpcm70.m2ts", "mpegts", "-map 0:v -map 3:a -ch_layout 7.0 -c:v mpeg2video -c:a pcm_bluray -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"lpcm71.m2ts", "mpegts", "-map 0:v -map 3:a -c:v mpeg2video -c:a pcm_bluray -mpegts_m2ts_mode 1", 0, 1, nullptr},
    {"two_tracks.ts", "mpegts", "-map 0:v -map 1:a -map 2:a -c:v mpeg2video -c:a:0 aac -c:a:1 mp2", 60, 2, nullptr},
    {"aac.ts", "mpegts", "-map 0:v -map 1:a -c:v mpeg2video -c:a aac", 0, 1, "0x0F"},
    {"ac3.ts", "mpegts", "-map 0:v -map 1:a -c:v mpeg2video -c:a ac3", 0, 1, "0x81"},
    {"ac3_dvb.ts", "mpegts", "-map 0:v -map 1:a -c:v mpeg2video -c:a ac3 -mpegts_flags system_b", 0, 1, "0x06"},
    {"mp2_mpeg1.mpg", "mpegps", "-map 0:v -map 1:a -c:v mpeg1video -c:a mp2 -f mpeg", 60, 1, nullptr},
    {"mp2_vcd.mpg", "mpegps", "-map 0:v -map 1:a -r 25 -c:v mpeg1video -c:a mp2 -f vcd", 60, 1, nullptr},
    {"mp3.mpg", "mpegps", "-map 0:v -map 1:a -c:v mpeg2video -c:a libmp3lame -f vob", 60, 1, nullptr},
    {"mp2.vob", "mpegps", "-map 0:v -map 2:a -c:v mpeg2video -c:a mp2 -f vob", 60, 1, nullptr},
    {"mp2_svcd.mpg", "mpegps", "-map 0:v -map 1:a -c:v mpeg2video -c:a mp2 -f svcd", 60, 1, nullptr},
    {"lpcm16.vob", "mpegps", "-map 0:v -map 2:a -c:v mpeg2video -c:a pcm_dvd -f vob", 0, 1, nullptr},
    {"lpcm24.vob", "mpegps", "-map 0:v -map 2:a -c:v mpeg2video -c:a pcm_dvd -sample_fmt s32 -f vob", 0, 1, nullptr},
    {"lpcm_mono.vob", "mpegps", "-map 0:v -map 2:a -ac 1 -c:v mpeg2video -c:a pcm_dvd -f vob", 0, 1, nullptr},
    {"two_tracks.vob", "mpegps", "-map 0:v -map 2:a -map 2:a -c:v mpeg2video -c:a:0 ac3 -c:a:1 mp2 -f vob", 60, 2, nullptr},
    {"ac3.vob", "mpegps", "-map 0:v -map 1:a -c:v mpeg2video -c:a ac3 -f vob", 0, 1, "0x80"},
};
void Run(const Case& test) {
    const std::string file = test.name;
    Check(Shell(std::string(inputs) + test.arguments + " " + file), "ffmpeg cannot write " + file);
    const auto bytes = Read(file);
    av::Options options;
    options.track = static_cast<std::uint32_t>(test.track);
    const auto result = Decode(test.format, bytes, options);
    if (test.failure) {
        Check(result.code == "unsupported_codec" && result.message.find(test.failure) != std::string::npos,
            file + ": expected unsupported_codec naming " + test.failure + ", got " + result.code + " " + result.message);
        return;
    }
    Check(bool(result), file + ": " + result.code + " " + result.message);
    Check(Field(result, "damaged_places").empty(), file + ": damage reported in a sound file");
    Check(Field(result, "video_streams_ignored") == "1", file + ": the video stream is not reported");
    // Stream facts from ffprobe.
    const auto facts = Capture("ffprobe -v error -select_streams a:" + std::to_string(test.track - 1) + " -show_entries stream=sample_rate,channels -of csv=p=0 " + file);
    const auto expected = std::to_string(result.audio.sampleRate) + "," + std::to_string(result.audio.channels);
    Check(facts.compare(0, expected.size(), expected) == 0, file + ": ffprobe says " + facts + " instead of " + expected);
    const auto reference = Reference(file, test.track);
    const auto ours = Wide(result.audio);
    const auto channels = std::size_t(result.audio.channels);
    if (test.snr == 0) {
        Check(ours.size() == reference.size(), file + ": " + std::to_string(ours.size()) + " samples, ffmpeg has " + std::to_string(reference.size()));
        Check(ours == reference, file + ": samples differ from ffmpeg, SNR " + std::to_string(Snr(ours, reference, channels)));
        std::printf("%-22s exact  %zu frames\n", test.name, ours.size() / channels);
    } else {
        const auto difference = std::abs(double(ours.size()) - double(reference.size())) / double(channels);
        const auto snr = Snr(ours, reference, channels);
        std::printf("%-22s %.1f dB  %zu frames, ffmpeg %zu\n", test.name, snr, ours.size() / channels, reference.size() / channels);
        Check(difference <= 2 * 1152, file + ": length differs from ffmpeg by " + std::to_string(difference) + " frames");
        Check(snr >= test.snr, file + ": SNR " + std::to_string(snr));
    }
    Check(Wide(Decode(test.format, bytes, options).audio) == ours, file + ": decoding is not deterministic");
    // Cuts of real container files: never a crash, and a strict failure or sound audio.
    for (std::size_t i = 1; i < 40; ++i) {
        const auto part = std::span(bytes).first(bytes.size() * i / 40);
        const auto cut = Decode(test.format, part, options);
        Check(cut ? cut.audio.samples.size() < ours.size() + 2304 : !cut.message.empty(), file + ": cut");
        if (std::string_view(test.format) == "avi" || std::string_view(test.format) == "flv") Check(!cut || cut.audio.samples.size() < ours.size(), file + ": cut accepted");
        auto tolerant = options;
        tolerant.tolerateDamage = true;
        const auto kept = Decode(test.format, part, tolerant);
        if (i >= 20) Check(bool(kept) && !kept.audio.samples.empty(), file + ": tolerant decode of a half file failed: " + kept.code + " " + kept.message);
    }
    // Seeded mutations of real container files, strict and tolerant.
    std::uint32_t seed = 7919;
    const auto random = [&] { return seed = seed * 1664525u + 1013904223u; };
    for (int round = 0; round < 24; ++round) {
        auto broken = bytes;
        for (int i = 0; i < 1 + round; ++i) broken[(std::size_t(random()) << 4 ^ random() >> 8) % (round & 1 ? std::min<std::size_t>(broken.size(), 4096) : broken.size())] = std::byte(random() >> 24);
        auto mode = options;
        mode.tolerateDamage = (round & 2) != 0;
        const auto outcome = Decode(test.format, broken, mode);
        Check(outcome ? outcome.audio.samples.size() == outcome.audio.frames * outcome.audio.channels && outcome.audio.frames > 0 : !outcome.message.empty(), file + ": mutation");
    }
}
// OpenDML: a small RIFF limit is not available in ffmpeg, so the stream is cut by hand elsewhere;
// here the index is damaged and the linear scan must give the same audio.
void AviIndexFallback() {
    auto bytes = Read("mp3_vbr.avi");
    const auto sound = av::DecodeAvi(bytes);
    Check(Field(sound, "avi_index") == "valid", "ffmpeg index not accepted: " + Field(sound, "avi_index"));
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto index = text.rfind("idx1");
    Check(index != std::string_view::npos, "no idx1");
    for (std::size_t p = index + 8; p + 16 <= bytes.size(); p += 16) bytes[p + 9] ^= std::byte{0x40};
    const auto scanned = av::DecodeAvi(bytes);
    Check(scanned && Field(scanned, "avi_index") == "ignored" && scanned.audio.samples == sound.audio.samples, "linear scan differs from the index");
}
int DecodeFile(int argc, char** argv) {
    av::Options options;
    if (argc > 5) options.track = static_cast<std::uint32_t>(std::atoi(argv[5]));
    options.tolerateDamage = argc > 6;
    const auto result = Decode(argv[2], Read(argv[3]), options);
    if (!result) {
        std::printf("FAILED %s %s\n", result.code.c_str(), result.message.c_str());
        return 1;
    }
    std::printf("OK");
    for (const auto& [name, value] : result.report) std::printf(" %s=%s;", name.c_str(), value.c_str());
    std::printf("\n");
    if (argc > 4 && std::strcmp(argv[4], "-")) {
        const auto wide = Wide(result.audio);
        std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char*>(wide.data()), std::streamsize(wide.size() * 4));
    }
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(av::revision).c_str()); return 0; }
    try {
        if (argc > 3 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argc, argv);
        fs::create_directories("avcontainers-oracle");
        fs::current_path("avcontainers-oracle");
        if (!Shell("ffmpeg -version") || !Shell("ffprobe -version")) { std::printf("SKIPPED: ffmpeg is not installed\n"); return 0; }
        unsigned failures = 0;
        for (const auto& test : cases) {
            try { Run(test); }
            catch (const std::exception& error) { ++failures; std::fprintf(stderr, "FAILED: %s\n", error.what()); }
        }
        AviIndexFallback();
        if (failures) return 1;
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("AV container oracle checks passed: %u\n", checks);
    return 0;
}
