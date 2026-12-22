// Independent oracle: FFmpeg's swresample. Generated tones and noise by default;
// --corpus <directory> runs the same comparison over real files.
#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include "arken_fmt_au_v1/au.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace {
namespace fx = arken::fmt::audiofx;
namespace au = arken::fmt::au;
namespace files = std::filesystem;
using arken::audio::v1::Audio;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }

struct Workspace {
    files::path root;
    Workspace() {
        auto pattern = (files::temp_directory_path() / "arken-audiofx-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("no temporary directory");
        root = pattern;
    }
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    ~Workspace() { std::error_code ignored; files::remove_all(root, ignored); }
};
bool Execute(const std::vector<std::string>& arguments) { // no shell: corpus names are untrusted
    std::vector<char*> raw;
    for (const auto& argument : arguments) raw.push_back(const_cast<char*>(argument.c_str()));
    raw.push_back(nullptr);
    std::fflush(nullptr);
    const auto child = fork();
    if (child < 0) return false;
    if (child == 0) { execvp(raw[0], raw.data()); _exit(127); }
    int status = 0;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
bool Ffmpeg(const files::path& in, const files::path& out, std::vector<std::string> middle) {
    std::vector<std::string> arguments = {"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", in.string()};
    arguments.insert(arguments.end(), middle.begin(), middle.end());
    arguments.push_back(out.string());
    return Execute(arguments);
}
Audio Read(const files::path& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    auto decoded = au::Decode(std::as_bytes(std::span(text)));
    Check(bool(decoded), "oracle output is not AU");
    return std::move(decoded.audio);
}
void Write(const files::path& path, const Audio& audio) {
    const auto encoded = au::Encode(audio);
    Check(bool(encoded), "AU encode");
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(encoded.bytes.data()), static_cast<std::streamsize>(encoded.bytes.size()));
}
// swresample at high quality. Its cutoff (given relative to the output rate) is placed at the
// middle of our transition band, so both filters are flat to 0.4535 of the lower rate; they
// still differ in shape inside the transition band.
const std::string swr = ":filter_size=512:phase_shift=12:linear_interp=1:internal_sample_fmt=dblp:filter_type=kaiser:kaiser_beta=12";
// Signal-to-difference ratio in dB away from both ends (the resamplers treat edges differently).
double Snr(const Audio& ours, const Audio& theirs, std::size_t margin) {
    Check(ours.channels == theirs.channels && ours.sampleRate == theirs.sampleRate, "oracle format");
    const std::size_t frames = static_cast<std::size_t>(std::min(ours.frames, theirs.frames));
    const double a = std::ldexp(1.0, 1 - int(ours.bitsPerSample)), b = std::ldexp(1.0, 1 - int(theirs.bitsPerSample));
    double signal = 0, noise = 0;
    for (std::size_t i = margin * ours.channels; i + margin * ours.channels < frames * ours.channels; ++i) {
        const double x = theirs.samples[i] * b, d = ours.samples[i] * a - x;
        signal += x * x;
        noise += d * d;
    }
    if (noise == 0) return 200;
    return signal == 0 ? -200 : 10 * std::log10(signal / noise);
}
double CompareRate(const Workspace& work, const files::path& in, const Audio& audio, std::uint32_t to) {
    fx::Settings settings;
    settings.sampleRate = to;
    settings.bitDepth = 32;
    const auto ours = fx::Process(audio, settings);
    Check(bool(ours), "processing failed");
    const auto out = work.root / "theirs.au";
    const std::string cutoff = ":cutoff=" + std::to_string(0.9535 * std::min(to, audio.sampleRate) / to);
    Check(Ffmpeg(in, out, {"-af", "aresample=" + std::to_string(to) + swr + cutoff, "-c:a", "pcm_s32be"}), "ffmpeg resampling failed");
    const auto theirs = Read(out);
    Check(std::llabs(static_cast<long long>(theirs.frames) - static_cast<long long>(ours.audio.frames)) <= 1 + to / std::min(to, audio.sampleRate), "oracle frame count");
    return Snr(ours.audio, theirs, 600ull * to / std::min(to, audio.sampleRate));
}
std::uint64_t Next(std::uint64_t& state) {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
double Uniform(std::uint64_t& state) { return double(Next(state) >> 11) * 0x1p-53; }
enum class Signal { tone, multitone, white };
Audio Synthesize(Signal kind, std::uint32_t rate, std::uint32_t lower) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = 2; audio.bitsPerSample = 32;
    audio.frames = std::max<std::uint64_t>(rate / 2, 4000ull * rate / lower);
    audio.samples.resize(static_cast<std::size_t>(audio.frames * 2));
    std::uint64_t seed = 99;
    for (std::size_t c = 0; c < 2; ++c) {
        std::vector<double> frequency, phase;
        const int tones = kind == Signal::tone ? 1 : kind == Signal::multitone ? 150 : 0;
        for (int t = 0; t < tones; ++t) { // the multitone is band-limited noise inside both passbands
            frequency.push_back(kind == Signal::tone ? (c ? 0.31 : 0.0227) * lower / rate : Uniform(seed) * 0.44 * lower / rate);
            phase.push_back(Uniform(seed));
        }
        for (std::size_t f = 0; f < audio.frames; ++f) {
            double value = kind == Signal::white ? Uniform(seed) - 0.5 : 0;
            for (std::size_t t = 0; t < frequency.size(); ++t)
                value += std::sin(2 * std::numbers::pi * std::fmod(frequency[t] * double(f) + phase[t], 1.0)) * (tones == 1 ? 0.7 : 0.015);
            audio.samples[f * 2 + c] = static_cast<std::int32_t>(std::lround(std::clamp(value, -0.999, 0.999) * 2147483647.0));
        }
    }
    return audio;
}
void Resampling(const Workspace& work) {
    const auto in = work.root / "in.au";
    for (const auto& [from, to] : {std::pair{44100u, 48000u}, {48000u, 44100u}, {44100u, 16000u}, {8000u, 48000u}, {96000u, 44100u}, {22050u, 32000u}, {44100u, 47999u}, {48000u, 192000u}}) {
        double snr[3];
        for (const auto kind : {Signal::tone, Signal::multitone, Signal::white}) {
            const auto audio = Synthesize(kind, from, std::min(from, to));
            Write(in, audio);
            snr[static_cast<int>(kind)] = CompareRate(work, in, audio, to);
        }
        std::printf("oracle %u -> %u: SNR tone %.1f dB, band-limited noise %.1f dB, white noise %.1f dB\n", from, to, snr[0], snr[1], snr[2]);
        Check(snr[0] >= 120 && snr[1] >= 120, "resampler disagrees with swresample");
        Check(snr[2] >= 25, "white noise disagrees with swresample"); // the transition bands differ in shape
    }
}
void ChannelsAndDepth(const Workspace& work) {
    const auto in = work.root / "in.au", out = work.root / "out.au";
    std::uint64_t seed = 4;
    for (const std::uint32_t channels : {1u, 2u, 6u, 8u}) {
        Audio audio;
        audio.sampleRate = 48000; audio.channels = channels; audio.bitsPerSample = 24; audio.frames = 5000;
        for (std::uint64_t i = 0; i < audio.frames * channels; ++i) audio.samples.push_back(static_cast<std::int32_t>(Next(seed) >> 40) - 8388608);
        Write(in, audio);
        const std::uint32_t target = channels == 2 ? 1 : 2;
        const char* layout = channels == 1 ? "mono" : channels == 2 ? "stereo" : channels == 6 ? "5.1(side)" : "7.1";
        // The matrix is spelled out for mono to stereo (swresample applies -3 dB there); for the
        // downmixes swresample's own BS.775 matrix with its own normalization is the reference.
        const std::string filter = channels == 1 ? "pan=stereo|c0=c0|c1=c0"
            : "aresample=internal_sample_fmt=dblp:ochl=" + std::string(target == 1 ? "mono" : "stereo") + ":rematrix_maxval=1";
        Check(Ffmpeg(in, out, {"-af", std::string("channelmap=channel_layout=") + layout + "," + filter, "-c:a", "pcm_s32be"}), "ffmpeg mixing failed");
        fx::Settings settings;
        settings.channels = target;
        settings.bitDepth = 32;
        const auto ours = fx::Process(audio, settings);
        Check(bool(ours) && ours.outcome.clippedSamples == 0, "mixing failed");
        const double snr = Snr(ours.audio, Read(out), 0);
        std::printf("oracle %s -> %u channels: SNR %.1f dB\n", layout, target, snr);
        Check(snr >= 120, "channel matrix disagrees with swresample");
        // Rounding to 16 bits differs from swresample only in how ties fall.
        Check(Ffmpeg(in, out, {"-c:a", "pcm_s16be"}), "ffmpeg depth conversion failed");
        settings = {};
        settings.bitDepth = 16;
        const auto narrow = fx::Process(audio, settings);
        const auto theirs = Read(out);
        Check(bool(narrow) && theirs.samples.size() == narrow.audio.samples.size(), "depth conversion size");
        for (std::size_t i = 0; i < theirs.samples.size(); ++i) Check(std::abs(theirs.samples[i] - narrow.audio.samples[i]) <= 1, "depth conversion value");
    }
}
void Corpus(const Workspace& work, const files::path& directory) {
    std::vector<files::path> paths;
    for (const auto& entry : files::recursive_directory_iterator(directory)) {
        const auto extension = entry.path().extension().string();
        if (entry.is_regular_file() && !entry.is_symlink())
            for (const char* known : {".wav", ".mp3", ".ogg", ".flac", ".aif", ".aiff", ".aifc", ".au", ".m4a", ".mp4", ".opus"})
                if (extension == known) paths.push_back(entry.path());
    }
    std::sort(paths.begin(), paths.end());
    unsigned compared = 0, skipped = 0;
    std::vector<double> ratios, limited;
    for (const auto& path : paths) {
        const auto in = work.root / "in.au";
        if (!Ffmpeg(path, in, {"-vn", "-t", "20", "-c:a", "pcm_s24be"})) { ++skipped; continue; }
        const auto audio = Read(in);
        std::printf("%s: %u Hz, %u channels, %llu frames;", path.filename().string().c_str(), audio.sampleRate, audio.channels, static_cast<unsigned long long>(audio.frames));
        for (const std::uint32_t to : {8000u, 16000u, 44100u, 48000u, 96000u}) {
            if (to == audio.sampleRate || audio.frames * std::min(to, audio.sampleRate) / audio.sampleRate < 3000) continue;
            const double snr = CompareRate(work, in, audio, to);
            if (snr == -200) continue; // digital silence
            ratios.push_back(snr);
            // Again with the content above 0.44 of the lower rate removed by a detour through a
            // lower rate: no energy is left where the two transition bands differ.
            const auto narrow = work.root / "narrow.au";
            const auto detour = static_cast<std::uint32_t>(0.88 * std::min(to, audio.sampleRate));
            const auto step = [&](std::uint32_t rate, double cutoff) { return "aresample=" + std::to_string(rate) + swr + ":cutoff=" + std::to_string(cutoff); };
            Check(Ffmpeg(in, narrow, {"-af", "volume=0.5:precision=double," + step(detour, 0.95) + "," + step(audio.sampleRate, 0.95 * detour / audio.sampleRate),
                "-c:a", "pcm_s32be"}), "ffmpeg band limiting failed");
            const double inside = CompareRate(work, narrow, Read(narrow), to);
            limited.push_back(inside);
            std::printf(" %u: %.1f / %.1f dB", to, snr, inside);
        }
        std::printf("\n");
        ++compared;
    }
    std::sort(ratios.begin(), ratios.end());
    Check(!ratios.empty(), "empty corpus");
    std::sort(limited.begin(), limited.end());
    std::printf("corpus: %zu files, %u compared, %u unreadable by FFmpeg, %zu conversions, SNR min %.1f median %.1f dB, band-limited min %.1f median %.1f dB\n",
        paths.size(), compared, skipped, ratios.size(), ratios.front(), ratios[ratios.size() / 2], limited.front(), limited[limited.size() / 2]);
    Check(ratios.front() >= 25, "a corpus file disagrees with swresample");
    Check(limited.front() >= 80, "a band-limited corpus file disagrees with swresample");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(fx::revision).c_str()); return 0; }
    try {
        const Workspace work;
        if (!Execute({"ffmpeg", "-nostdin", "-v", "quiet", "-f", "lavfi", "-i", "anullsrc=r=8000:cl=mono", "-t", "0.1", "-y", (work.root / "probe.au").string()})) {
            std::printf("SKIPPED: ffmpeg is not available on this host\n");
            return 0;
        }
        if (argc == 3 && !std::strcmp(argv[1], "--corpus")) Corpus(work, argv[2]);
        else { Resampling(work); ChannelsAndDepth(work); }
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Audio filter oracle checks passed: %u\n", checks);
    return 0;
}
