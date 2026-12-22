// Compares the capsule with ffmpeg in both directions on generated files, and, with
// --corpus <file...>, on files made by other software. Without ffmpeg it reports a skip.
#include "arken_fmt_alac_v1/alac.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

namespace {
namespace mp4 = arken::fmt::mp4;
namespace alac = arken::fmt::alac;
using arken::audio::v1::Audio;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::vector<std::byte> Read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* p = reinterpret_cast<const std::byte*>(raw.data());
    return {p, p + raw.size()};
}
void Write(const std::string& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
std::string Quote(const std::string& s) {
    std::string q = "'";
    for (const char c : s) { if (c == '\'') q += "'\\''"; else q += c; }
    return q + "'";
}
int Shell(const std::string& command) { return std::system((command + " 2>/dev/null").c_str()); }
// 32-bit little-endian, left-aligned: what ffmpeg's s32le holds for every depth above 16.
std::vector<std::byte> Raw(const Audio& audio) {
    std::vector<std::byte> out;
    out.reserve(audio.samples.size() * 4);
    for (const auto s : audio.samples) {
        const auto v = static_cast<std::uint32_t>(s) << (32 - audio.bitsPerSample);
        for (int shift = 0; shift < 32; shift += 8) out.push_back(std::byte((v >> shift) & 0xff));
    }
    return out;
}
Audio Make(std::uint32_t bits, std::uint32_t channels, std::uint32_t frames, std::uint32_t rate, std::uint32_t kind) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames;
    constexpr std::uint32_t masks[9] = {0, 0, 0, 0x7, 0x107, 0x37, 0x3f, 0x13f, 0xff};
    if (channels > 2) audio.channelMask = masks[channels];
    std::uint64_t seed = bits * 1000 + channels * 10 + kind + 1;
    const std::int64_t high = (std::int64_t(1) << (bits - 1)) - 1;
    for (std::uint32_t f = 0; f < frames; ++f)
        for (std::uint32_t c = 0; c < channels; ++c) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const auto r = static_cast<std::int64_t>(seed >> 33);
            std::int64_t value = 0;
            const std::int64_t t = std::int64_t(f * (c + 2) % 300) - 150;
            if (kind == 0) value = high * (11000 - t * t) / 12000 + r % (high / 1000 + 1);   // tone and noise
            else if (kind == 1) value = r % (2 * high + 2) - high - 1;                         // full-scale noise
            else if (kind == 2) value = f % 3000 < 2500 ? 0 : (t * t) % 50;                    // near silence
            else value = (f / 50 + c) % 2 ? high : -high - 1;                                  // square wave
            audio.samples.push_back(static_cast<std::int32_t>(value));
        }
    return audio;
}
const char* Name(std::uint32_t channels) {
    constexpr const char* names[9] = {"", "mono", "stereo", "3.0", "4.0", "5.0", "5.1", "6.1(back)", "7.1(wide)"};
    return names[channels];
}

void Generated(const std::string& dir) {
    const std::string raw = dir + "/raw.bin", file = dir + "/a.m4a", mov = dir + "/a.mov", mp4File = dir + "/a.mp4", back = dir + "/back.bin";
    std::size_t ours = 0, theirs = 0;
    for (const std::uint32_t bits : {16u, 20u, 24u, 32u})
        for (std::uint32_t channels = 1; channels <= 8; ++channels)
            for (std::uint32_t kind = 0; kind < 4; ++kind) {
                constexpr std::uint32_t rates[] = {44100, 8000, 96000, 192000, 48000, 11025};
                const auto rate = rates[(channels + kind + bits / 4) % 6];
                const auto audio = Make(bits, channels, 9000 + channels * 37 + kind, rate, kind);
                const auto where = std::to_string(bits) + "-bit " + Name(channels) + " " + std::to_string(rate) + " Hz signal " + std::to_string(kind);
                const auto expected = Raw(audio);
                // Our encoder, ffmpeg's decoder.
                const auto encoded = alac::Encode(audio);
                Check(bool(encoded), "encode: " + where);
                Write(file, encoded.bytes);
                std::filesystem::remove(back);
                Check(Shell("ffmpeg -v error -xerror -y -i " + Quote(file) + " -f s32le " + Quote(back)) == 0, "ffmpeg refused our file: " + where);
                Check(Read(back) == expected, "ffmpeg decodes our file differently: " + where);
                ++ours;
                // ffmpeg's encoder (16 and 24 bits), our decoder. It has no 32-bit or 20-bit mode.
                if (bits != 16 && bits != 24) continue;
                Write(raw, expected);
                std::string layout = Name(channels);
                if (channels == 5) layout = "5.0"; // the names without "(side)" are the back layouts
                if (channels == 8) layout = "FL+FR+FC+LFE+BL+BR+FLC+FRC";
                if (channels == 7) layout = "FL+FR+FC+LFE+BL+BR+BC";
                for (const auto& target : {file, mov, mp4File}) {
                    const auto command = "ffmpeg -v error -y -f s32le -ar " + std::to_string(rate) + " -ch_layout " + layout + " -i " + Quote(raw)
                        + " -c:a alac -sample_fmt " + (bits == 16 ? "s16p" : "s32p") + " " + Quote(target);
                    Check(Shell(command) == 0, "ffmpeg could not encode: " + where);
                    const auto decoded = alac::Decode(Read(target));
                    Check(bool(decoded), "we refuse ffmpeg's file: " + where + ": " + std::string(alac::ErrorCode(decoded.error)));
                    Check(decoded.audio.samples == audio.samples && decoded.audio.sampleRate == rate && decoded.audio.bitsPerSample == bits
                        && decoded.audio.channelMask == audio.channelMask, "we decode ffmpeg's file differently: " + where);
                    ++theirs;
                }
            }
    // Compression level 0: every packet uncompressed and a Rice limit of 0 in the configuration.
    for (const std::uint32_t bits : {16u, 24u})
        for (const std::uint32_t channels : {1u, 2u, 6u}) {
            const auto audio = Make(bits, channels, 9000, 48000, 0);
            Write(raw, Raw(audio));
            Check(Shell("ffmpeg -v error -y -f s32le -ar 48000 -ch_layout " + std::string(Name(channels)) + " -i " + Quote(raw)
                + " -c:a alac -compression_level 0 -sample_fmt " + (bits == 16 ? "s16p" : "s32p") + " " + Quote(file)) == 0, "ffmpeg could not encode at level 0");
            const auto decoded = alac::Decode(Read(file));
            Check(decoded && decoded.audio.samples == audio.samples, "ffmpeg level 0 file: " + std::string(alac::ErrorCode(decoded.error)));
            ++theirs;
        }
    // Packets no encoder here writes: 16- and 20-bit pairs with a shifted-off low byte and mixing.
    for (const std::uint32_t bits : {16u, 20u}) {
        std::vector<std::byte> packet;
        unsigned used = 0;
        const auto put = [&](std::uint32_t value, unsigned size) {
            while (size-- > 0) {
                if (used == 0) packet.push_back(std::byte{0});
                packet.back() |= std::byte(((value >> size) & 1) << (7 - used));
                used = (used + 1) % 8;
            }
        };
        constexpr std::uint32_t frames = 64;
        put(1, 3); put(0, 16); put(10, 4); put(frames, 32); // pair, partial, one byte shifted
        put(2, 8); put(1, 8);                               // mixing
        for (int c = 0; c < 2; ++c) { put(9, 8); put(4 << 5, 8); } // no prediction
        for (std::uint32_t i = 0; i < 2 * frames; ++i) put(i * 37 & 0xff, 8);
        for (std::uint32_t i = 0; i < 2 * frames; ++i) { put(0x1ff, 9); put(i % 60 + 70, bits - 8 + 1); } // escape-coded residuals
        put(7, 3);
        mp4::MuxTrack track;
        track.sampleEntry = track.configType = mp4::Tag("alac");
        track.bitsPerSample = bits; track.sampleRate = track.timescale = 8000;
        for (const std::uint32_t word : {0u, 4096u, (bits << 16) | (40u << 8) | 10u, (14u << 24) | (2u << 16) | 255u, 0u, 0u, 8000u})
            for (int shift = 24; shift >= 0; shift -= 8) track.config.push_back(std::byte((word >> shift) & 0xff));
        const mp4::Packet one{packet, frames};
        Write(file, mp4::MuxM4a(track, std::span(&one, 1)).bytes);
        const auto shifted = alac::Decode(Read(file));
        Check(bool(shifted) && Shell("ffmpeg -v error -xerror -y -i " + Quote(file) + " -f s32le " + Quote(back)) == 0, "shifted packet refused");
        Check(shifted.audio.frames == frames && Raw(shifted.audio) == Read(back), "shifted packet decoded differently");
    }
    // Fragmented file and a cut that needs an edit list.
    const auto audio = Make(16, 2, 100000, 44100, 0);
    Write(file, alac::Encode(audio).bytes);
    Check(Shell("ffmpeg -v error -y -i " + Quote(file) + " -c copy -movflags frag_keyframe+empty_moov -frag_duration 300000 " + Quote(mp4File)) == 0, "fragment");
    auto decoded = alac::Decode(Read(mp4File));
    Check(decoded && decoded.audio.samples == audio.samples, "fragmented file");
    Check(Shell("ffmpeg -v error -y -ss 0.5 -i " + Quote(file) + " -c copy " + Quote(mp4File)) == 0 && Shell("ffmpeg -v error -y -i " + Quote(mp4File) + " -f s32le " + Quote(back)) == 0, "cut");
    decoded = alac::Decode(Read(mp4File));
    Check(decoded && Raw(decoded.audio) == Read(back), "cut file");
    std::printf("ffmpeg decoded %zu of our files and we decoded %zu of its files bit-exactly\n", ours, theirs);
}

int Corpus(const std::string& dir, int count, char** paths) {
    std::size_t equal = 0, different = 0, rejected = 0;
    const std::string back = dir + "/back.bin";
    for (int i = 0; i < count; ++i) {
        const auto bytes = Read(paths[i]);
        const auto decoded = alac::Decode(bytes);
        std::filesystem::remove(back);
        const auto track = decoded ? decoded.report.audioTrack - 1 : 0;
        const auto status = Shell("ffmpeg -v error -y -i " + Quote(paths[i]) + " -map 0:a:" + std::to_string(track) + " -f s32le " + Quote(back));
        const auto theirs = Read(back);
        if (!decoded) {
            ++rejected;
            const auto code = decoded.error == alac::Error::container ? mp4::ErrorCode(decoded.containerError) : alac::ErrorCode(decoded.error);
            std::printf("rejected %s (%s) ffmpeg status %d, %zu bytes: %s\n", std::string(code).c_str(), decoded.codec.c_str(), status, theirs.size(), paths[i]);
        } else if (Raw(decoded.audio) == theirs) {
            ++equal;
            const auto again = alac::Encode(decoded.audio);
            const auto second = alac::Decode(again.bytes);
            std::printf("equal %u-bit %u ch %u Hz %llu frames, input %zu, re-encoded %zu%s: %s\n", decoded.audio.bitsPerSample, decoded.audio.channels, decoded.audio.sampleRate,
                static_cast<unsigned long long>(decoded.audio.frames), bytes.size(), again.bytes.size(), second && second.audio.samples == decoded.audio.samples ? "" : " ROUND TRIP BROKEN", paths[i]);
        } else {
            ++different;
            std::printf("DIFFERENT ours %zu, ffmpeg %zu bytes, status %d: %s\n", decoded.audio.samples.size() * 4, theirs.size(), status, paths[i]);
        }
    }
    std::printf("corpus: %zu equal, %zu different, %zu rejected\n", equal, different, rejected);
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(alac::revision).c_str()); return 0; }
    if (Shell("ffmpeg -version >/dev/null") != 0) { std::printf("SKIPPED: ffmpeg is not installed\n"); return 0; }
    const auto dir = (std::filesystem::temp_directory_path() / ("arken-alac-oracle-" + std::to_string(getpid()))).string();
    std::filesystem::create_directories(dir);
    int status = 0;
    try {
        if (argc > 2 && !std::strcmp(argv[1], "--corpus")) status = Corpus(dir, argc - 2, argv + 2);
        else { Generated(dir); std::printf("Apple Lossless oracle checks passed: %u\n", checks); }
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); status = 1; }
    std::filesystem::remove_all(dir);
    return status;
}
