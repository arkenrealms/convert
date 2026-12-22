// Compares the capsule with ffmpeg in both directions on files generated in the working directory
// and, with --corpus <file...>, on files made by other software. Without ffmpeg it reports a skip.
// HE-AAC, LD and ELD streams for the decoder come from the FDK library's own encoder and are
// checked against ffmpeg's independent native decoder.
#include "arken_fmt_aac_v1/aac.hpp"
#include "arken_fmt_mp4_v1/mp4.hpp"
#include <aacenc_lib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>

namespace {
namespace aac = arken::fmt::aac;
namespace mp4 = arken::fmt::mp4;
using arken::audio::v1::Audio;
using Data = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Data Read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* p = reinterpret_cast<const std::byte*>(raw.data());
    return {p, p + raw.size()};
}
void Write(const std::string& path, const Data& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
std::string Quote(const std::string& s) {
    std::string q = "'";
    for (const char c : s) { if (c == '\'') q += "'\\''"; else q += c; }
    return q + "'";
}
std::string Capture(const std::string& command) {
    std::string out;
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) throw std::runtime_error("popen failed");
    char buffer[65536];
    for (std::size_t n; (n = fread(buffer, 1, sizeof buffer, pipe)) > 0;) out.append(buffer, n);
    pclose(pipe);
    return out;
}
void Shell(const std::string& command) { Check(std::system((command + " </dev/null").c_str()) == 0, command); }
// 16-bit samples ffmpeg decodes from the first audio track.
std::vector<std::int32_t> Ffmpeg(const std::string& path, const std::string& input = {}) {
    const auto raw = Capture("ffmpeg -nostdin -v error " + input + " -i " + Quote(path) + " -map 0:a:0 -f s16le -c:a pcm_s16le - 2>/dev/null");
    std::vector<std::int32_t> samples(raw.size() / 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        std::int16_t v;
        std::memcpy(&v, raw.data() + 2 * i, 2);
        samples[i] = v;
    }
    return samples;
}
double Snr(const std::vector<std::int32_t>& a, const std::vector<std::int32_t>& b, std::size_t skipA = 0, std::size_t skipB = 0) {
    double signal = 0, noise = 0;
    for (std::size_t i = 0; i + skipA < a.size() && i + skipB < b.size(); ++i) {
        const double x = a[i + skipA], y = b[i + skipB];
        signal += x * x;
        noise += (x - y) * (x - y);
    }
    return signal == 0 && noise == 0 ? 200 : 10 * std::log10((signal + 1e-9) / (noise + 1e-9));
}
Audio Music(std::uint32_t rate, std::uint32_t channels, std::uint64_t frames) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = 16; audio.frames = frames;
    for (std::uint64_t i = 0; i < frames; ++i)
        for (std::uint32_t c = 0; c < channels; ++c) {
            const double t = static_cast<double>(i) / rate;
            const double envelope = 0.6 + 0.4 * std::sin(6.283185307179586 * 2.3 * t);
            double value = 0;
            for (const double f : {220.0, 554.4, 1318.5, 2637.0}) value += std::sin(6.283185307179586 * f * (1 + 0.1 * c) * t) / 5;
            audio.samples.push_back(static_cast<std::int32_t>(std::lround(24000 * envelope * value)));
        }
    return audio;
}

void OursToFfmpeg() {
    for (const std::uint32_t rate : {8000u, 11025u, 16000u, 22050u, 32000u, 44100u, 48000u, 88200u, 96000u})
        for (const std::uint32_t channels : {1u, 2u})
            for (const bool vbr : {false, true}) {
                const auto source = Music(rate, channels, rate + 777);
                aac::EncodeOptions options;
                if (vbr) options.vbr = 4;
                const auto what = std::to_string(rate) + "/" + std::to_string(channels) + (vbr ? " vbr" : "");
                const auto file = aac::Encode(source, aac::Target::m4a, options);
                Check(bool(file), what + file.message);
                Write("ours.m4a", file.bytes);
                const auto decoded = Ffmpeg("ours.m4a");
                // ffmpeg honours the start of the edit list and keeps the end padding of the last packet.
                Check(decoded.size() == (source.frames + file.report.padding) * channels, what + ": ffmpeg length " + std::to_string(decoded.size()));
                const auto snr = Snr(source.samples, decoded);
                Check(snr > 30, what + ": ffmpeg SNR " + std::to_string(snr));
                const auto probe = Capture("ffprobe -v error -show_entries stream=codec_name,profile,sample_rate,channels,duration_ts:format=duration -of default=nk=1:nw=1 ours.m4a");
                Check(probe.starts_with("aac\nLC\n" + std::to_string(rate) + "\n" + std::to_string(channels) + "\n"), what + ": ffprobe " + probe);
                const auto seconds = std::strtod(probe.substr(probe.rfind('\n', probe.size() - 2) + 1).c_str(), nullptr);
                Check(std::abs(seconds - static_cast<double>(source.frames) / rate) < 0.001, what + ": duration " + probe);
                const auto ours = aac::DecodeMp4(file.bytes);
                Check(ours.audio.frames == source.frames && Snr(ours.audio.samples, decoded) > 55, what + ": decoders agree");

                const auto stream = aac::Encode(source, aac::Target::adts, options);
                Write("ours.aac", stream.bytes);
                const auto adts = Ffmpeg("ours.aac");
                Check(adts.size() == stream.report.packets * 1024 * channels, what + ": ADTS length");
                Check(Snr(source.samples, adts, 0, stream.report.encoderDelay * channels) > 30, what + ": ADTS SNR");
            }
}
void FfmpegToOurs() {
    const std::pair<const char*, std::uint32_t> layouts[] = {{"mono", 1}, {"stereo", 2}, {"3.0", 3}, {"4.0", 4}, {"5.0", 5}, {"5.1", 6}, {"7.1", 8}};
    const std::map<std::uint32_t, std::uint32_t> masks = {{3, 0x7}, {4, 0x107}, {5, 0x37}, {6, 0x3f}, {8, 0x63f}};
    for (const auto& [layout, channels] : layouts)
        for (const int rate : {22050, 48000}) {
            std::string expression;
            for (std::uint32_t c = 0; c < channels; ++c)
                expression += (c ? "|" : "") + std::string("0.3*sin(2*PI*") + std::to_string(c == 3 && channels >= 6 ? 60 : 300 + 170 * c) + "*t)";
            const auto what = std::string(layout) + " at " + std::to_string(rate);
            Shell("ffmpeg -nostdin -v error -y -f lavfi -i " + Quote("aevalsrc=exprs=" + expression + ":c=" + layout + ":s=" + std::to_string(rate) + ":d=0.7")
                + " -c:a pcm_s16le in.wav -c:a aac -aac_pns 0 -b:a " + std::to_string(80 * channels) + "k ff.m4a -c:a aac -aac_pns 0 -b:a " + std::to_string(80 * channels) + "k ff.aac");
            Shell("ffmpeg -nostdin -v error -y -i ff.m4a -c copy ff.mov -c copy ff.mp4 -c copy -movflags frag_keyframe+empty_moov+default_base_moof frag.mp4");
            const auto source = Ffmpeg("in.wav");
            const auto frames = source.size() / channels;
            for (const char* name : {"ff.m4a", "ff.mov", "ff.mp4", "frag.mp4"}) {
                const auto r = aac::DecodeMp4(Read(name));
                Check(bool(r), what + " " + name + ": " + r.message);
                const auto theirs = Ffmpeg(name);
                const auto paddedFrames = theirs.size() / channels;
                // The exact source length, or in a fragmented file at most ffmpeg's rounding to whole packets.
                Check(r.audio.channels == channels && r.audio.frames >= frames && r.audio.frames <= paddedFrames, what + " " + name + ": length "
                    + std::to_string(r.audio.frames) + " of " + std::to_string(frames) + ", ffmpeg " + std::to_string(paddedFrames));
                if (!r.report.encoderDelayUnknown) Check(r.audio.frames == frames, what + " " + name + ": exact length");
                Check(Snr(theirs, r.audio.samples) > 55, what + " " + name + ": SNR against ffmpeg " + std::to_string(Snr(theirs, r.audio.samples)));
                // ffmpeg writes no edit list into this kind of fragmented file, so its delay of 1024 frames stays.
                const bool fragmented = std::string_view(name) == "frag.mp4";
                Check(r.report.encoderDelayUnknown == fragmented, what + " " + name + ": delay known");
                Check(Snr(source, r.audio.samples, 0, fragmented ? 1024 * channels : 0) > 15, what + " " + name + ": SNR against the source " + std::to_string(Snr(source, r.audio.samples)));
                Check(channels <= 2 ? !r.audio.channelMask : r.audio.channelMask == masks.at(channels), what + " " + name + ": mask");
            }
            const auto r = aac::DecodeAdts(Read("ff.aac"));
            const auto theirs = Ffmpeg("ff.aac");
            Check(bool(r) && r.audio.samples.size() == theirs.size() && Snr(theirs, r.audio.samples) > 55, what + ": ADTS " + r.message);
        }
}
// Encodes with the library directly, for object types our encoder does not write.
struct Coded { Data stream, config; std::vector<Data> packets; std::uint32_t frame = 0; };
Coded Fdk(const Audio& audio, AUDIO_OBJECT_TYPE type, std::uint32_t bitrate, TRANSPORT_TYPE transport, UINT signaling) {
    HANDLE_AACENCODER raw = nullptr;
    Check(aacEncOpen(&raw, 0, audio.channels) == AACENC_OK, "open");
    struct Closer { void operator()(AACENCODER* h) const { aacEncClose(&h); } };
    const std::unique_ptr<AACENCODER, Closer> handle(raw);
    for (const auto& [name, value] : {std::pair<AACENC_PARAM, UINT>{AACENC_AOT, UINT(type)}, {AACENC_SAMPLERATE, audio.sampleRate}, {AACENC_CHANNELMODE, audio.channels},
             {AACENC_CHANNELORDER, 1}, {AACENC_BITRATE, bitrate}, {AACENC_TRANSMUX, UINT(transport)}, {AACENC_SIGNALING_MODE, signaling}, {AACENC_SBR_MODE, 0}}) // SBR_MODE concerns ELD only
        Check(aacEncoder_SetParam(handle.get(), name, value) == AACENC_OK, "parameter");
    Check(aacEncEncode(handle.get(), nullptr, nullptr, nullptr, nullptr) == AACENC_OK, "configure");
    AACENC_InfoStruct info = {};
    aacEncInfo(handle.get(), &info);
    Coded out;
    out.frame = info.frameLength;
    for (UINT i = 0; i < info.confSize; ++i) out.config.push_back(static_cast<std::byte>(info.confBuf[i]));
    std::vector<INT_PCM> input(audio.samples.begin(), audio.samples.end());
    std::vector<UCHAR> packet(info.maxOutBufBytes);
    for (std::size_t at = 0;;) {
        void* in = input.data() + at;
        void* to = packet.data();
        const auto left = std::min<std::size_t>(input.size() - at, std::size_t(info.frameLength) * audio.channels);
        INT inId = IN_AUDIO_DATA, outId = OUT_BITSTREAM_DATA, inSize = INT(left * 2), outSize = INT(packet.size()), inElement = 2, outElement = 1;
        const AACENC_BufDesc from{1, &in, &inId, &inSize, &inElement}, into{1, &to, &outId, &outSize, &outElement};
        const AACENC_InArgs arguments{left ? INT(left) : -1, 0};
        AACENC_OutArgs done = {};
        const auto status = aacEncEncode(handle.get(), &from, &into, &arguments, &done);
        if (status == AACENC_ENCODE_EOF) break;
        Check(status == AACENC_OK, "encode");
        at += static_cast<std::size_t>(done.numInSamples);
        if (!done.numOutBytes) continue;
        const auto* p = reinterpret_cast<const std::byte*>(packet.data());
        out.packets.emplace_back(p, p + done.numOutBytes);
        out.stream.insert(out.stream.end(), p, p + done.numOutBytes);
    }
    return out;
}
void OtherObjectTypes() {
    struct Case { const char* name; AUDIO_OBJECT_TYPE type; std::uint32_t channels, bitrate; const char* profile; std::uint32_t outputDelay; double snr; };
    // ffmpeg's native SBR decoder keeps its 962 frames of filter bank delay; ours is removed.
    const Case cases[] = {{"HE-AAC mono", AOT_SBR, 1, 32000, "HE-AAC", 962, 25}, {"HE-AAC stereo", AOT_SBR, 2, 64000, "HE-AAC", 962, 25},
        {"HE-AAC v2", AOT_PS, 2, 32000, "HE-AAC v2", 962, 25}, {"AAC-LD", AOT_ER_AAC_LD, 2, 128000, "AAC-LD", 0, 50},
        {"AAC-ELD", AOT_ER_AAC_ELD, 2, 192000, "AAC-ELD", 0, 50}};
    for (const auto& c : cases)
        for (const bool adts : {true, false}) {
            if (adts && c.type != AOT_SBR && c.type != AOT_PS) continue; // ADTS cannot carry the low delay types
            const auto what = std::string(c.name) + (adts ? " ADTS" : " M4A");
            const auto source = Music(44100, c.channels, 50000);
            const auto coded = Fdk(source, c.type, c.bitrate, adts ? TT_MP4_ADTS : TT_MP4_RAW, adts ? 0 : 2);
            aac::DecodeResult r;
            std::string name = "other.aac";
            if (adts) {
                Write(name, coded.stream);
                r = aac::DecodeAdts(coded.stream);
            } else {
                std::vector<mp4::Packet> packets;
                for (const auto& p : coded.packets) packets.push_back({p, coded.frame});
                mp4::MuxTrack track;
                track.config = mp4::MakeEsds(coded.config, 0, 0);
                track.channels = c.channels;
                track.sampleRate = track.timescale = 44100;
                const auto file = mp4::MuxM4a(track, packets).bytes;
                name = "other.m4a";
                Write(name, file);
                r = aac::DecodeMp4(file);
            }
            Check(bool(r) && r.report.profile == c.profile && r.audio.channels == c.channels && r.audio.sampleRate == 44100, what + ": " + r.message + r.report.profile);
            auto theirs = Ffmpeg(name);
            if (c.channels == 1 && theirs.size() == 2 * r.audio.samples.size()) {
                // Unless the configuration says so, ffmpeg cannot rule out parametric stereo and doubles the mono signal.
                bool equal = theirs.size() % 2 == 0;
                for (std::size_t i = 0; equal && 2 * i < theirs.size(); ++i) {
                    equal = theirs[2 * i] == theirs[2 * i + 1];
                    theirs[i] = theirs[2 * i];
                }
                Check(equal, what + ": doubled mono");
                theirs.resize(theirs.size() / 2);
            }
            Check(theirs.size() == r.audio.samples.size(), what + ": frames " + std::to_string(r.audio.samples.size()) + ", ffmpeg " + std::to_string(theirs.size()));
            const auto snr = Snr(r.audio.samples, theirs, 0, c.outputDelay * c.channels);
            Check(snr > c.snr, what + ": SNR " + std::to_string(snr));
        }
}
// Prints one line per file: result, lengths of both decoders and their agreement.
int Corpus(int count, char** files) {
    std::map<std::string, unsigned> totals;
    for (int i = 0; i < count; ++i) {
        const auto source = Read(files[i]);
        const auto r = aac::SniffAdts(source) ? aac::DecodeAdts(source) : aac::DecodeMp4(source);
        ++totals[r ? "decoded " + r.report.profile : r.code];
        std::printf("%s\t%s\t%s\t", files[i], r ? "ok" : r.code.c_str(), r.report.profile.c_str());
        if (r) {
            const auto theirs = Ffmpeg(files[i]);
            const std::size_t delay = r.report.profile.starts_with("HE-AAC") ? 962 : 0;
            std::printf("%uch %uHz %llu frames, ffmpeg %zu, SNR %.1f\n", r.audio.channels, r.audio.sampleRate, static_cast<unsigned long long>(r.audio.frames),
                theirs.size() / r.audio.channels, theirs.empty() ? 0.0 : Snr(r.audio.samples, theirs, 0, delay * r.audio.channels));
        } else std::printf("%s\n", r.message.c_str());
        std::fflush(stdout);
    }
    for (const auto& [name, n] : totals) std::printf("%5u  %s\n", n, name.c_str());
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--version") { std::printf("%.*s\n", static_cast<int>(aac::revision.size()), aac::revision.data()); return 0; }
    if (argc > 2 && std::string_view(argv[1]) == "--corpus") return Corpus(argc - 2, argv + 2);
    if (std::system("ffmpeg -version >/dev/null 2>&1 && ffprobe -version >/dev/null 2>&1") != 0) { std::puts("SKIPPED: ffmpeg is not installed"); return 0; }
    try {
        const auto directory = std::filesystem::current_path() / "aac-oracle";
        std::filesystem::create_directories(directory);
        std::filesystem::current_path(directory);
        OursToFfmpeg();
        FfmpegToOurs();
        OtherObjectTypes();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("%u checks passed\n", checks);
    return 0;
}
