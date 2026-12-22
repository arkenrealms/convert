// Independent oracle: FFmpeg (and mkvmerge when present) write Matroska and WebM fixtures at
// test time and FFmpeg decodes them; this capsule must agree sample for sample (lossless) or
// within an SNR floor (lossy), with exact frame counts. The same fixtures feed the truncation
// and seeded mutation sweeps. Without ffmpeg on the host the checks are skipped with a notice.
#include "writer.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
using mk::Buffer;
using mk::Check;
namespace matroska = arken::fmt::matroska;
using matroska::Error;
const std::string work = "matroska-interop/";

bool Run(const std::string& command) { return std::system(command.c_str()) == 0; }
void Need(const std::string& command) { Check(Run(command), "command failed: " + command); }
Buffer Load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    return mk::T(text);
}
std::string Text(const std::string& path) {
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}
const std::string ffmpeg = "ffmpeg -nostdin -v error -y ";

// Seconds of a tone mixture with distinct content per channel.
std::string Tone(unsigned rate, unsigned channels, double seconds) {
    static const char* layouts[] = {"", "mono", "stereo", "3.0", "quad", "5.0", "5.1", "6.1", "7.1"};
    std::string expression;
    for (unsigned c = 0; c < channels; ++c)
        expression += (c ? "|" : "") + std::string("0.3*sin(") + std::to_string(200 + 90 * c) + "*2*PI*t)+0.1*sin(" + std::to_string(900 + 130 * c) + "*2*PI*t)";
    return "-f lavfi -i \"aevalsrc=exprs='" + expression + "':channel_layout=" + layouts[channels] + ":sample_rate=" + std::to_string(rate)
        + ":duration=" + std::to_string(seconds) + "\" ";
}
std::vector<double> Reference(const std::string& file, unsigned track, const std::string& decoder) {
    Need(ffmpeg + decoder + " -i " + file + " -map 0:a:" + std::to_string(track - 1) + " -c:a pcm_s32le -f s32le " + work + "ref.raw");
    const auto raw = Load(work + "ref.raw");
    std::vector<double> out(raw.size() / 4);
    for (std::size_t i = 0; i < out.size(); ++i) {
        std::int32_t v = 0;
        std::memcpy(&v, raw.data() + i * 4, 4);
        out[i] = double(v) / 2147483648.0;
    }
    return out;
}
struct Case {
    std::string name, file;
    double floor = 0;                 // SNR floor in dB; 0: exact
    std::uint64_t expectedFrames = 0; // 0: whatever FFmpeg gives
    std::uint64_t ffmpegKeeps = 0;    // leading frames that FFmpeg does not trim
    unsigned track = 1;
    std::string decoder = "";
};
matroska::DecodeResult Compare(const Case& c) {
    const auto source = Load(c.file);
    auto r = matroska::Decode(source, {c.track});
    Check(bool(r), c.name + ": " + std::string(matroska::ErrorCode(r.error)));
    const auto& a = r.audio;
    const auto reference = Reference(c.file, c.track, c.decoder);
    Check(reference.size() == (a.frames + c.ffmpegKeeps) * a.channels, c.name + ": " + std::to_string(a.frames) + " frames, FFmpeg "
        + std::to_string(reference.size() / a.channels));
    if (c.expectedFrames) Check(a.frames == c.expectedFrames, c.name + ": " + std::to_string(a.frames) + " frames, source " + std::to_string(c.expectedFrames));
    double signal = 0, noise = 0;
    const double scale = std::ldexp(1.0, -int(a.bitsPerSample - 1));
    for (std::size_t i = 0; i < a.samples.size(); ++i) {
        const double x = reference[i + c.ffmpegKeeps * a.channels], y = double(a.samples[i]) * scale;
        signal += x * x;
        noise += (x - y) * (x - y);
    }
    const double snr = noise == 0 ? 999 : 10 * std::log10(signal / noise);
    if (c.floor == 0) Check(noise == 0, c.name + ": samples differ");
    else Check(snr >= c.floor, c.name + ": SNR " + std::to_string(snr));
    Need("ffprobe -v error -select_streams a:" + std::to_string(c.track - 1) + " -show_entries stream=sample_rate,channels -of default=nk=1:nw=1 " + c.file + " > " + work + "probe.txt");
    Check(Text(work + "probe.txt") == std::to_string(a.sampleRate) + "\n" + std::to_string(a.channels) + "\n", c.name + ": ffprobe disagrees");
    Check(matroska::Decode(source, {c.track}).audio.samples == a.samples, c.name + ": not deterministic");
    std::printf("  %-26s %u Hz %u ch %u bit %llu frames, SNR %.1f\n", c.name.c_str(), a.sampleRate, a.channels, a.bitsPerSample, static_cast<unsigned long long>(a.frames), snr);
    return r;
}

struct Fixture { std::string name; Buffer bytes; };
std::vector<Fixture> fixtures;

void Encoded() {
    const auto make = [](const std::string& name, const std::string& input, const std::string& arguments) {
        const auto file = work + name;
        Need(ffmpeg + input + arguments + " " + file);
        return file;
    };
    constexpr double seconds = 0.7;
    const auto frames = [](unsigned rate) { return std::uint64_t(std::llround(seconds * rate)); };
    // Opus: every sample of the source comes back, no more, no less.
    for (const char* extension : {"mkv", "webm", "mka"})
        for (const unsigned channels : {1u, 2u, 6u, 8u}) {
            if (channels != 2 && std::string(extension) != "mka") continue; // the layouts once, the containers each
            const auto name = "opus" + std::to_string(channels) + "." + extension;
            const auto r = Compare({name, make(name, Tone(48000, channels, seconds), "-c:a libopus -b:a 256k" + std::string(channels > 2 ? " -mapping_family 1" : "")), 55, frames(48000), 0, 1, "-c:a libopus"});
            Check(r.report.trimmedLeading == 312 && !r.report.preSkipDiffers, "pre-skip");
        }
    Compare({"opus-60ms", make("opus60.webm", Tone(48000, 1, seconds), "-c:a libopus -b:a 24k -frame_duration 60 -application voip"), 45, frames(48000), 0, 1, "-c:a libopus"});
    // One packet: FFmpeg forgets the pre-skip when the first packet also carries DiscardPadding.
    make("tiny.webm", Tone(48000, 2, 0.004), "-c:a libopus");
    const auto tiny = matroska::Decode(Load(work + "tiny.webm"));
    Check(bool(tiny) && tiny.audio.frames == 192, "one-packet Opus file");
    // FFmpeg can signal priming and end trim on new Vorbis encodes as well as remuxes.
    for (const unsigned channels : {1u, 2u, 6u, 8u}) {
        const auto name = "vorbis" + std::to_string(channels) + ".webm";
        const auto r = Compare({name, make(name, Tone(44100, channels, seconds), "-c:a libvorbis -q:a 6"), 60});
        Check(r.report.lossy && r.audio.channelMask.has_value() == (channels > 2), "vorbis facts");
    }
    make("v.ogg", Tone(44100, 2, seconds), "-c:a libvorbis -q:a 6");
    Need(ffmpeg + "-i " + work + "v.ogg -c copy " + work + "vcopy.mkv");
    Check(Compare({"vorbis-copy", work + "vcopy.mkv", 60}).report.trimmedTrailing > 0, "end trim"); // FFmpeg copies an end trim
    // FLAC and PCM: exact.
    for (const char* format : {"s16", "s32"})
        for (const unsigned channels : {1u, 2u, 6u}) {
            const auto name = std::string("flac-") + format + std::to_string(channels) + ".mka";
            const auto r = Compare({name, make(name, Tone(96000, channels, 0.2), std::string("-c:a flac -sample_fmt ") + format), 0, 19200});
            Check(!r.report.lossy && !r.report.flacLengthDiffers && r.audio.bitsPerSample == (format[1] == '1' ? 16u : 24u), "flac facts");
        }
    Need(ffmpeg + "-ss 0.1 -i " + work + "flac-s162.mka -c copy " + work + "flac-cut.mka");
    Compare({"flac-cut", work + "flac-cut.mka", 0});
    for (const char* codec : {"pcm_u8", "pcm_s16le", "pcm_s16be", "pcm_s24le", "pcm_s24be", "pcm_s32le", "pcm_s32be"})
        for (const unsigned channels : {2u, 6u}) {
            if (channels == 6 && std::string(codec) != "pcm_s24le") continue;
            const auto name = std::string(codec) + std::to_string(channels) + ".mkv";
            Compare({name, make(name, Tone(22050, channels, 0.2), std::string("-c:a ") + codec), 0, 4410});
        }
    // Older demuxers retain MPEG encoder delay. Newer ones emit a skip on packet one.
    struct Mpeg { const char* name; unsigned rate, channels; const char* arguments; std::uint64_t delay, expected; };
    for (const Mpeg& m : {Mpeg{"mp3-44k.mkv", 44100, 2, "-c:a libmp3lame -b:a 192k", 1105, 30870}, Mpeg{"mp3-48k-mono.mka", 48000, 1, "-c:a libmp3lame -q:a 2", 1105, 33600},
             Mpeg{"mp3-22k.mkv", 22050, 2, "-c:a libmp3lame -b:a 64k", 1105, 15435}, Mpeg{"mp3-11k.mka", 11025, 1, "-c:a libmp3lame -b:a 32k", 1105, 7718},
             Mpeg{"mp2-48k.mkv", 48000, 2, "-c:a mp2 -b:a 256k", 481, 0}, Mpeg{"mp2-44k-mono.mka", 44100, 1, "-c:a mp2 -b:a 96k", 481, 0},
             Mpeg{"mp2-24k.mka", 24000, 2, "-c:a mp2 -b:a 96k", 481, 0}}) {
        const auto file = make(m.name, Tone(m.rate, m.channels, seconds), m.arguments);
        Need("ffprobe -v error -select_streams a:0 -read_intervals '%+#1' -show_entries packet_side_data=skip_samples "
             "-of default=nw=1:nk=1 " + file + " > " + work + "skip.txt");
        const auto skip = Text(work + "skip.txt");
        Check(skip.empty() || skip == "0\n" || skip == std::to_string(m.delay) + "\n", "unexpected MPEG packet trim");
        const auto retained = skip.empty() || skip == "0\n" ? m.delay : 0;
        const auto r = Compare({m.name, file, 60, m.expected, retained});
        Check(r.report.trimmedLeading == m.delay && r.report.silencedFrames == 0, "MPEG delay");
    }
    // Structure variants: live output (unknown sizes), many small clusters, video and subtitles beside the audio.
    make("live.webm", Tone(48000, 2, seconds), "-c:a libopus -f webm -live 1 -cluster_time_limit 100");
    Compare({"live.webm", work + "live.webm", 55, 0, 0, 1, "-c:a libopus"});
    Need(ffmpeg + Tone(48000, 1, seconds) + "-c:a pcm_s16le -cluster_time_limit 50 -f matroska pipe:1 > " + work + "pipe.mkv");
    Compare({"pipe.mkv", work + "pipe.mkv", 0, frames(48000)});
    std::ofstream(work + "s.srt") << "1\n00:00:00,100 --> 00:00:00,300\nhello\n";
    Need(ffmpeg + "-f lavfi -i testsrc=size=64x48:rate=10:duration=0.7 " + Tone(48000, 2, seconds) + Tone(32000, 1, seconds) + "-i " + work
        + "s.srt -map 0:v -map 1:a -map 2:a -map 3:s -c:v mpeg4 -c:a:0 pcm_s24le -c:a:1 flac -c:s srt " + work + "av.mkv");
    const auto av = Compare({"av.mkv track 1", work + "av.mkv", 0, frames(48000)});
    Check(av.report.videoTracks == 1 && av.report.subtitleTracks == 1 && av.report.audioTracks == 2 && av.report.otherBlocks > 7, "ignored tracks");
    Compare({"av.mkv track 2", work + "av.mkv", 0, frames(32000), 0, 2});
    // Outside the profile: named, never guessed.
    for (const auto& [codec, id] : {std::pair{"aac", "A_AAC"}, std::pair{"ac3", "A_AC3"}, std::pair{"eac3", "A_EAC3"}, std::pair{"dca -strict -2", "A_DTS"}}) {
        const auto r = matroska::Decode(Load(make("bad.mkv", Tone(48000, 2, 0.2), std::string("-c:a ") + codec)));
        Check(r.error == Error::unsupported_codec && r.detail == id, std::string(id) + " not rejected by name");
    }
    Check(matroska::Decode(Load(make("bad.mkv", Tone(48000, 2, 0.2), "-c:a pcm_f32le"))).error == Error::unsupported_float, "float PCM");
    for (const char* name : {"opus2.webm", "opus6.mka", "vorbis2.webm", "vcopy.mkv", "flac-s162.mka", "pcm_s24be2.mkv", "mp3-44k.mkv", "mp2-24k.mka", "live.webm", "av.mkv"})
        fixtures.push_back({name, Load(work + name)});
}

// mkvmerge laces, compresses and sizes elements differently from FFmpeg.
void Mkvmerge() {
    if (!Run("mkvmerge --version > /dev/null 2>&1")) {
        std::printf("mkvmerge not found: remux checks skipped\n");
        return;
    }
    Need(ffmpeg + Tone(44100, 2, 0.7) + "-c:a pcm_s16le " + work + "m.wav");
    Need(ffmpeg + "-i " + work + "m.wav -c:a libmp3lame -b:a 128k " + work + "m.mp3");
    Need(ffmpeg + "-i " + work + "m.wav -c:a mp2 " + work + "m.mp2");
    Need(ffmpeg + "-i " + work + "m.wav " + work + "m.flac");
    Need(ffmpeg + "-i " + work + "m.wav -c:a libvorbis " + work + "m.ogg");
    Need(ffmpeg + Tone(48000, 2, 0.7) + "-c:a libopus " + work + "m.opus");
    struct Variant { const char* name; const char* arguments; };
    for (const auto& v : {Variant{"plain", ""}, Variant{"xiph", "--engage lacing_xiph"}, Variant{"ebml", "--engage lacing_ebml"}, Variant{"zlib", "--compression 0:zlib"}}) {
        for (const char* name : {"m.wav", "m.mp3", "m.mp2", "m.flac", "m.ogg", "m.opus"}) {
            const auto file = work + v.name + "-" + name + ".mka";
            Need("mkvmerge -q " + std::string(v.arguments) + " -o " + file + " " + work + name + " > /dev/null");
            const std::string kind = std::string(name).substr(2);
            const bool exact = kind == "wav" || kind == "flac";
            const auto r = Compare({std::string(v.name) + "-" + name, file, exact ? 0.0 : 55.0, exact ? 30870u : kind == "opus" ? 33600u : 0u, 0, 1, kind == "opus" ? "-c:a libopus" : ""});
            if (kind == "mp3" && std::string(v.name).size() == 4 && v.name[0] != 'z') Check(r.report.codecFrames > r.report.blocks, "mkvmerge did not lace");
            if (kind == "mp3" || kind == "mp2") fixtures.push_back({v.name + kind, Load(file)});
        }
    }
}

// Every damaged file is a typed failure or a valid result, never a crash or an inconsistent model.
void Damage() {
    unsigned accepted = 0, rejected = 0;
    matroska::Limits limits;
    limits.maximumTotalSamples = 4'000'000;
    const auto check = [&](const Buffer& bytes, const std::string& name) {
        const auto r = matroska::Decode(bytes, {}, limits);
        if (r) {
            ++accepted;
            const auto& a = r.audio;
            Check(a.frames > 0 && a.samples.size() == a.frames * a.channels && a.channels >= 1 && a.channels <= 8 && a.sampleRate > 0
                && a.samples.size() <= limits.maximumTotalSamples, name + ": inconsistent model");
            const std::int64_t high = (std::int64_t(1) << (a.bitsPerSample - 1)) - 1;
            for (const auto s : a.samples)
                if (s > high || s < -high - 1) Check(false, name + ": sample out of range");
        } else {
            ++rejected;
            Check(r.audio.samples.empty(), name + ": failure carries audio");
        }
        return bool(r);
    };
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto random = [&](std::uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    for (const auto& f : fixtures) {
        Check(bool(matroska::Decode(f.bytes, {}, limits)), f.name + ": fixture rejected");
        // Sized files: every cut is a failure. The live file has no sizes: cuts at a block boundary are valid.
        const bool sized = f.name != "live.webm";
        const auto step = std::max<std::size_t>(1, f.bytes.size() / 400);
        for (std::size_t cut = 0; cut < f.bytes.size(); cut += cut < 700 ? 1 : step) {
            const bool ok = check(Buffer(f.bytes.begin(), f.bytes.begin() + std::ptrdiff_t(cut)), f.name);
            if (sized) Check(!ok, f.name + ": accepted when cut to " + std::to_string(cut));
        }
        for (unsigned i = 0; i < 800; ++i) {
            auto bytes = f.bytes;
            // Two thirds of the damage goes to the headers, where the structure is.
            const auto window = i % 3 ? std::min<std::size_t>(bytes.size(), 800) : bytes.size();
            for (std::uint64_t n = 1 + random(4); n > 0; --n) {
                const auto at = std::size_t(random(window));
                switch (random(4)) {
                case 0: bytes[at] = std::byte(random(256)); break;
                case 1: bytes[at] ^= std::byte(1u << random(8)); break;
                case 2: bytes[at] = random(2) ? std::byte{0xFF} : std::byte{0}; break;
                default: {
                    const auto count = std::min<std::size_t>(1 + std::size_t(random(8)), bytes.size() - at);
                    if (random(2) && count < bytes.size()) bytes.erase(bytes.begin() + std::ptrdiff_t(at), bytes.begin() + std::ptrdiff_t(at + count));
                    else bytes.insert(bytes.begin() + std::ptrdiff_t(at), count, std::byte(random(256)));
                } break;
                }
                if (bytes.size() < window || bytes.empty()) break;
            }
            check(bytes, f.name + " mutation " + std::to_string(i));
        }
    }
    std::printf("  damaged inputs: %u rejected, %u decoded\n", rejected, accepted);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(matroska::revision).c_str());
            return 0;
        }
    if (!Run("ffmpeg -version > /dev/null 2>&1") || !Run("ffprobe -version > /dev/null 2>&1")) {
        std::printf("ffmpeg not found: Matroska interoperability checks skipped\n");
        return 0;
    }
    try {
        std::filesystem::remove_all(work);
        std::filesystem::create_directories(work);
        Encoded();
        Mkvmerge();
        Damage();
        std::filesystem::remove_all(work);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Matroska interoperability checks passed: %u\n", mk::checks);
    return 0;
}
