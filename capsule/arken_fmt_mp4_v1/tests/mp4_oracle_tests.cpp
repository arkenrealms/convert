// Compares the capsule with ffmpeg/ffprobe on files generated in the working directory, and,
// with --corpus <file...>, on files made by other software. Without ffmpeg it reports a skip.
#include "arken_fmt_mp4_v1/mp4.hpp"
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace mp4 = arken::fmt::mp4;
namespace registry = arken::file_conversion::v1::registry;
using mp4::Tag;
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
int Shell(const std::string& command) { return std::system(command.c_str()); }
std::string Capture(const std::string& command) {
    std::string out;
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) throw std::runtime_error("popen failed");
    char buffer[65536];
    for (std::size_t n; (n = fread(buffer, 1, sizeof buffer, pipe)) > 0;) out.append(buffer, n);
    pclose(pipe);
    return out;
}
using Row = std::map<std::string, std::string>;
struct Probe { std::vector<Row> packets, streams; };
Probe Ffprobe(const std::string& path) {
    const auto text = Capture("ffprobe -v error -ignore_editlist 1 -show_entries packet=stream_index,pos,size,duration,dts,flags:"
        "stream=index,id,codec_type,codec_tag,sample_rate,channels,time_base -of compact=p=1:nk=0 " + Quote(path) + " 2>/dev/null");
    Probe probe;
    for (std::size_t at = 0; at < text.size();) {
        auto end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const auto line = text.substr(at, end - at);
        at = end + 1;
        Row row;
        std::size_t p = line.find('|');
        if (p == std::string::npos) continue;
        const auto kind = line.substr(0, p);
        while (p < line.size()) {
            auto q = line.find('|', p + 1);
            if (q == std::string::npos) q = line.size();
            const auto field = line.substr(p + 1, q - p - 1);
            const auto eq = field.find('=');
            if (eq != std::string::npos) row.emplace(field.substr(0, eq), field.substr(eq + 1));
            p = q;
        }
        if (kind == "packet") probe.packets.push_back(std::move(row));
        else if (kind == "stream" && row.contains("codec_type")) probe.streams.push_back(std::move(row));
    }
    return probe;
}
std::int64_t Number(const Row& row, const char* key, std::int64_t missing = -1) {
    const auto it = row.find(key);
    if (it == row.end() || it->second == "N/A") return missing;
    return std::strtoll(it->second.c_str(), nullptr, 0);
}
// Compares every stream ffprobe lists with our sample tables; returns compared packets.
std::size_t CompareTables(const std::string& path, bool strictFlags = true) {
    const auto source = Read(path);
    const auto parsed = mp4::Parse(source);
    Check(bool(parsed), path + ": parse failed: " + std::string(mp4::ErrorCode(parsed.error)));
    const auto probe = Ffprobe(path);
    Check(!probe.streams.empty(), path + ": ffprobe found no streams");
    std::size_t compared = 0;
    for (const auto& stream : probe.streams) {
        const auto id = Number(stream, "id");
        const mp4::Track* track = nullptr;
        for (const auto& t : parsed.movie.tracks) if (t.id == id) { track = &t; break; }
        if (!track) continue; // attached pictures and other synthetic streams
        const auto where = path + " track " + std::to_string(id) + " (" + mp4::TagText(track->entries.empty() ? 0 : track->entry()->codec) + "): ";
        Check(track->tableError == mp4::Error::none, where + std::string(mp4::ErrorCode(track->tableError)));
        const auto type = stream.at("codec_type");
        Check((type == "audio") == (track->kind == mp4::TrackKind::audio), where + "kind differs");
        if (type == "audio" && !track->entry()->encrypted && track->entry()->codecConfig.empty()) {
            Check(Number(stream, "channels") == track->entry()->channels || !mp4::IsPcm(*track->entry()), where + "channels differ");
            Check(Number(stream, "sample_rate") == track->entry()->sampleRate || !mp4::IsPcm(*track->entry()), where + "sample rate differs");
        }
        const bool pcm = track->kind == mp4::TrackKind::audio && mp4::IsPcm(*track->entry());
        const auto index = Number(stream, "index");
        std::uint64_t sample = 0;
        std::int64_t shift = 0;
        if (pcm) { // ffprobe groups frames into packets: compare byte coverage
            std::vector<std::pair<std::uint64_t, std::uint64_t>> ours, theirs;
            const auto add = [](auto& list, std::uint64_t offset, std::uint64_t size) {
                if (!list.empty() && list.back().first + list.back().second == offset) list.back().second += size;
                else list.emplace_back(offset, size);
            };
            for (const auto& run : track->runs) add(ours, run.offset, std::uint64_t(run.size) * run.count);
            for (const auto& packet : probe.packets)
                if (Number(packet, "stream_index") == index) { add(theirs, static_cast<std::uint64_t>(Number(packet, "pos")), static_cast<std::uint64_t>(Number(packet, "size"))); ++compared; }
            Check(ours == theirs, where + "PCM byte ranges differ");
            continue;
        }
        for (const auto& packet : probe.packets) {
            if (Number(packet, "stream_index") != index) continue;
            // ffmpeg never delivers empty samples.
            auto ours = mp4::SampleAt(*track, sample);
            while (ours && ours->size == 0) ours = mp4::SampleAt(*track, ++sample);
            const auto at = where + "sample " + std::to_string(sample) + ": ";
            Check(ours.has_value(), at + "missing");
            Check(static_cast<std::int64_t>(ours->offset) == Number(packet, "pos"), at + "offset " + std::to_string(ours->offset) + " != " + packet.at("pos"));
            Check(ours->size == Number(packet, "size"), at + "size " + std::to_string(ours->size) + " != " + packet.at("size"));
            const auto dts = Number(packet, "dts", INT64_MIN);
            if (dts != INT64_MIN) {
                if (sample == 0) shift = dts - static_cast<std::int64_t>(ours->decodeTime);
                Check(static_cast<std::int64_t>(ours->decodeTime) + shift == dts, at + "decode time " + std::to_string(ours->decodeTime) + " != " + std::to_string(dts));
            }
            if (strictFlags) Check(ours->sync == (packet.at("flags")[0] == 'K'), at + "sync flag differs");
            const auto bytes = mp4::SampleBytes(source, *track, sample);
            Check(bytes && bytes->size() == ours->size, at + "bytes unavailable");
            ++sample; ++compared;
        }
        while (const auto rest = mp4::SampleAt(*track, sample)) { Check(rest->size == 0, where + "extra samples"); ++sample; }
    }
    return compared;
}
std::vector<std::int32_t> FfmpegPcm(const std::string& path, std::uint32_t bits, const std::string& map = "0:a:0") {
    const auto container = bits <= 16 ? 16u : 32u;
    Check(Shell("ffmpeg -v error -y -i " + Quote(path) + " -map " + map + " -c:a pcm_s" + std::to_string(container) + "le -f s" + std::to_string(container) + "le oracle.raw") == 0, "ffmpeg decode failed");
    const auto raw = Read("oracle.raw");
    std::vector<std::int32_t> samples;
    for (std::size_t p = 0; p + container / 8 <= raw.size(); p += container / 8) {
        std::uint32_t v = 0;
        for (std::uint32_t i = container / 8; i-- > 0;) v = (v << 8) | std::to_integer<std::uint32_t>(raw[p + i]);
        const auto wide = static_cast<std::int32_t>(v << (32 - container)) >> (32 - container);
        samples.push_back(wide >> (container - bits));
    }
    return samples;
}
arken::audio::v1::Audio Decode(const std::string& path, const char* codec, std::uint32_t bits) {
    const auto source = Read(path);
    const auto parsed = mp4::Parse(source);
    Check(bool(parsed), path + ": parse failed");
    const auto* track = mp4::AudioTrack(parsed.movie);
    Check(track && track->entry() && track->entry()->codec == Tag({codec[0], codec[1], codec[2], codec[3], 0}), path + ": unexpected codec "
        + (track ? mp4::TagText(track->entry()->codec) : "none"));
    auto decoded = mp4::DecodePcm(source, parsed.movie, *track);
    Check(bool(decoded), path + ": decode failed: " + std::string(mp4::ErrorCode(decoded.error)));
    Check(decoded.audio.bitsPerSample == bits, path + ": bit depth");
    Check(decoded.audio.samples == FfmpegPcm(path, bits), path + ": samples differ from ffmpeg ("
        + std::to_string(decoded.audio.samples.size()) + ")");
    return std::move(decoded.audio);
}
void Make(const std::string& arguments, const std::string& output) {
    Check(Shell("ffmpeg -v error -y " + arguments + " " + output) == 0, "ffmpeg could not create " + output);
}
const std::string noise = "-f lavfi -i \"anoisesrc=r=48000:a=0.7:d=0.7:seed=7\" -f lavfi -i \"sine=f=440:r=48000:d=0.7\" ";
const std::string stereo = noise + "-filter_complex \"[0:a][1:a]amerge=inputs=2[a]\" -map \"[a]\" ";

void Pcm() {
    struct Case { const char* encoder; const char* file; const char* codec; std::uint32_t bits; };
    for (const Case& c : {Case{"pcm_s8", "s8.mov", "sowt", 8}, {"pcm_u8", "u8.mov", "raw ", 8}, {"pcm_s16le", "s16le.mov", "sowt", 16},
             {"pcm_s16be", "s16be.mov", "twos", 16}, {"pcm_s24le", "s24le.mov", "in24", 24}, {"pcm_s24be", "s24be.mov", "in24", 24},
             {"pcm_s32le", "s32le.mov", "in32", 32}, {"pcm_s32be", "s32be.mov", "in32", 32}, {"pcm_mulaw", "ulaw.mov", "ulaw", 16},
             {"pcm_alaw", "alaw.mov", "alaw", 16}, {"pcm_s16le", "s16le.mp4", "ipcm", 16},
             {"pcm_s16be", "s16be.mp4", "ipcm", 16}, {"pcm_s32be", "s32be.mp4", "ipcm", 32}}) {
        Make(stereo + "-c:a " + c.encoder, c.file);
        CompareTables(c.file);
        const auto audio = Decode(c.file, c.codec, c.bits);
        Check(audio.frames == 33600 && audio.channels == 2 && audio.sampleRate == 48000, std::string(c.file) + ": shape");
    }
    // Rates above 65535 Hz use sound description version 2 (lpcm).
    for (const std::string encoder : {"pcm_s16le", "pcm_s16be", "pcm_s24le", "pcm_s24be", "pcm_s32le", "pcm_s32be"}) {
        const auto bits = static_cast<std::uint32_t>(std::stoul(encoder.substr(5, 2)));
        const auto file = "v2_" + encoder + ".mov";
        Make(stereo + "-ar 96000 -c:a " + encoder, file);
        const auto source = Read(file);
        const auto parsed = mp4::Parse(source);
        Check(parsed && mp4::AudioTrack(parsed.movie)->entry()->entryVersion == 2, file + ": not a version 2 entry");
        Check(Decode(file, "lpcm", bits).sampleRate == 96000, file + ": rate");
        CompareTables(file);
    }
    // ffmpeg 6.1 misdeclares (and misreads) its own 24-bit ipcm files: compare with the MOV twin.
    Make("-i s24le.mov -c copy", "s24le.mp4");
    const auto twin = Read("s24le.mp4");
    const auto twinParsed = mp4::Parse(twin);
    const auto twinPcm = mp4::DecodePcm(twin, twinParsed.movie, *mp4::AudioTrack(twinParsed.movie));
    Check(twinPcm && twinPcm.audio.bitsPerSample == 24 && twinPcm.audio.samples == FfmpegPcm("s24le.mov", 24), "24-bit ipcm differs");
    Make(stereo + "-ar 96000 -c:a pcm_s32le", "r96.mp4");
    Check(Decode("r96.mp4", "ipcm", 32).sampleRate == 96000, "ipcm 96 kHz rate");
    for (const char* layout : {"mono", "3.0", "quad", "5.0", "5.1", "7.1"}) {
        Make(std::string("-f lavfi -i \"anoisesrc=r=44100:d=0.2:seed=3\" -af aformat=channel_layouts=") + layout + " -c:a pcm_s16le", "layout.mov");
        // MOV muxers can choose the version 2 PCM entry for multichannel audio.
        // Check both the advertised sample type and the exact tag in this file.
        const auto profile = Capture("ffprobe -v error -select_streams a:0 -show_entries stream=codec_name,codec_tag_string -of csv=p=0 layout.mov");
        Check(profile == "pcm_s16le,sowt\n" || profile == "pcm_s16le,lpcm\n", "unexpected MOV layout sample format: " + profile);
        const auto audio = Decode("layout.mov", profile == "pcm_s16le,lpcm\n" ? "lpcm" : "sowt", 16);
        Check(audio.channels == 1 || audio.channelMask.has_value(), std::string(layout) + ": mask missing");
        Make("-i layout.mov -c copy", "layout.mp4");
        const auto iso = Decode("layout.mp4", "ipcm", 16);
        // A numbered ISO layout (definedLayout) is not mapped: writers disagree about its order.
        Check((!iso.channelMask || iso.channelMask == audio.channelMask) && iso.samples == audio.samples, std::string(layout) + ": chnl differs from chan");
    }
    // A video track next to the audio, 3gp-like and M4V brands, tracks selected by kind.
    Make("-f lavfi -i testsrc=s=64x48:r=25:d=1 " + std::string("-f lavfi -i \"anoisesrc=r=32000:d=1:seed=5\" ") + "-c:v mpeg4 -c:a pcm_s16be -shortest", "av.mov");
    Check(CompareTables("av.mov") > 25, "av.mov: too few packets");
    Decode("av.mov", "twos", 16);
    // Input seeking with stream copy writes an edit list.
    Make("-ss 0.31 -i s16le.mov -c copy", "cut.mov");
    Decode("cut.mov", "sowt", 16);
    // Fragmented QuickTime PCM.
    Make(stereo + "-c:a pcm_s16le -movflags frag_keyframe+empty_moov+default_base_moof -frag_duration 100000", "frag.mov");
    Check(Decode("frag.mov", "sowt", 16).frames == 33600, "fragmented PCM length");
    for (const char* f : {"pcm_f32le", "pcm_f64be"}) {
        Make(stereo + "-c:a " + f, "float.mov");
        const auto source = Read("float.mov");
        const auto parsed = mp4::Parse(source);
        Check(mp4::DecodePcm(source, parsed.movie, *mp4::AudioTrack(parsed.movie)).error == mp4::Error::unsupported_float, "float not rejected");
    }
    Make(stereo + "-c:a pcm_f32le", "float.mp4");
    const auto source = Read("float.mp4");
    const auto parsed = mp4::Parse(source);
    Check(mp4::DecodePcm(source, parsed.movie, *mp4::AudioTrack(parsed.movie)).error == mp4::Error::unsupported_float, "fpcm not rejected");
}

void Tables() {
    const std::string video = "-f lavfi -i testsrc=s=160x120:r=30:d=2 ", tone = "-f lavfi -i \"anoisesrc=r=44100:d=2:seed=9\" ";
    struct Case { std::string arguments, file; };
    for (const Case& c : {Case{tone + "-c:a aac", "aac.m4a"}, {tone + "-c:a alac", "alac.m4a"}, {tone + "-c:a alac", "alac.mov"},
             {tone + "-c:a aac -f mov", "aac.mov"}, {tone + "-c:a aac", "aac.3gp"}, {tone + "-c:a libopus", "opus.mp4"},
             {tone + "-c:a flac -strict -2", "flac.mp4"}, {tone + "-c:a libmp3lame", "mp3.mp4"}, {tone + "-c:a libmp3lame", "mp3.mov"},
             {tone + "-c:a ac3", "ac3.mp4"}, {tone + "-c:a adpcm_ima_qt", "ima4.mov"},
             {video + tone + "-c:v libx264 -bf 3 -g 12 -c:a aac -movflags faststart", "h264.mp4"},
             {video + tone + "-c:v libx264 -bf 3 -g 12 -c:a aac -movflags negative_cts_offsets", "h264neg.mov"},
             {video + tone + "-c:v mpeg4 -c:a aac", "mpeg4.3g2"}, {video + tone + "-c:v libx264 -bf 2 -g 10 -c:a aac", "h264.m4v"},
             {video + tone + "-c:v libx264 -bf 2 -g 10 -c:a aac -movflags frag_keyframe+empty_moov", "frag1.mp4"},
             {video + tone + "-c:v libx264 -bf 2 -g 10 -c:a aac -movflags frag_keyframe+empty_moov+default_base_moof+separate_moof", "frag2.mp4"},
             {video + tone + "-c:v libx264 -bf 2 -g 10 -c:a aac -movflags frag_keyframe", "frag3.mp4"},
             {video + tone + "-c:v libx264 -g 10 -c:a aac -movflags cmaf+frag_keyframe+empty_moov", "cmaf.mp4"},
             {tone + "-c:a alac -movflags empty_moov -frag_duration 300000", "fragalac.m4a"}}) {
        Make(c.arguments, c.file);
        Check(CompareTables(c.file) > 10, c.file + ": too few packets");
        const auto source = Read(c.file);
        const auto parsed = mp4::Parse(source);
        const auto* track = mp4::AudioTrack(parsed.movie);
        const auto* entry = track->entry();
        const auto codec = entry->codec;
        if (codec == Tag("mp4a") && c.file.starts_with("mp3")) Check(entry->objectType == 0x6b || entry->objectType == 0x69, c.file + ": object type");
        else if (codec == Tag("mp4a")) Check(entry->codecConfig.size() >= 2 && entry->objectType == 0x40, c.file + ": AudioSpecificConfig");
        if (codec == Tag("alac")) Check(entry->codecConfig.size() == 24 && (entry->codecConfig[5] == std::byte{16} || entry->codecConfig[5] == std::byte{24}), c.file + ": ALAC cookie");
        if (codec == Tag("Opus")) Check(entry->codecConfig.size() == 11, c.file + ": dOps");
        if (codec == Tag("fLaC")) Check(entry->codecConfig.size() == 38, c.file + ": dfLa");
        if (codec == Tag("ima4")) Check(mp4::SampleAt(*track, 0)->size == 34, c.file + ": ima4 packet");
        const auto pcm = mp4::DecodePcm(source, parsed.movie, *track);
        Check(pcm.error == mp4::Error::unsupported_codec, c.file + ": compressed codec not rejected");
        const auto trim = mp4::AudioTrimming(parsed.movie, *track, 44100);
        if (c.file == "aac.m4a") Check(trim.start == 1024 && trim.frames == 88200, "aac.m4a trimming " + std::to_string(trim.start) + "/" + std::to_string(trim.frames.value_or(0)));
    }
}

// Remuxes ffmpeg-made streams with MuxM4a: ffprobe must see the same packets and ffmpeg must
// decode the same samples, including the gapless trimming.
void Muxer() {
    const std::string tone = "-f lavfi -i \"anoisesrc=r=44100:d=1.3:seed=9\" ";
    struct Case { const char* encoder; const char* file; std::uint32_t box; };
    for (const Case& c : {Case{"aac", "mux_aac.m4a", Tag("esds")}, {"alac", "mux_alac.m4a", Tag("alac")}, {"flac -strict -2", "mux_flac.mp4", Tag("dfLa")},
             {"libopus", "mux_opus.mp4", Tag("dOps")}}) {
        Make(tone + "-ac 2 -c:a " + c.encoder, c.file);
        const auto source = Read(c.file);
        const auto parsed = mp4::Parse(source);
        const auto* track = mp4::AudioTrack(parsed.movie);
        const auto& entry = *track->entry();
        mp4::MuxTrack target;
        target.sampleEntry = entry.codec; target.configType = c.box;
        target.config = c.box == Tag("esds") ? mp4::MakeEsds(entry.codecConfig, 128000, 128000) : entry.box(c.box)->payload;
        target.channels = entry.channels; target.sampleRate = entry.sampleRate; target.timescale = track->timescale;
        const auto trim = mp4::AudioTrimming(parsed.movie, *track, track->timescale);
        const auto kept = trim.frames.value_or(track->mediaDuration - trim.start);
        target.encoderDelay = static_cast<std::uint32_t>(trim.start);
        target.padding = static_cast<std::uint32_t>(track->mediaDuration - trim.start - kept);
        std::vector<mp4::Packet> packets;
        for (std::uint64_t i = 0; i < track->sampleCount; ++i)
            packets.push_back({*mp4::SampleBytes(source, *track, i), mp4::SampleAt(*track, i)->duration});
        const auto muxed = mp4::MuxM4a(target, packets);
        Check(bool(muxed), std::string(c.file) + ": mux failed");
        Write("remux.m4a", muxed.bytes);
        Check(CompareTables("remux.m4a") == packets.size(), "remux.m4a: packet count");
        const auto again = mp4::Parse(muxed.bytes);
        const auto* copy = mp4::AudioTrack(again.movie);
        Check(copy->sampleCount == packets.size() && copy->entry()->codecConfig == entry.codecConfig && copy->mediaDuration == track->mediaDuration, "remux: demux differs");
        const auto trimmed = mp4::AudioTrimming(again.movie, *copy, copy->timescale);
        Check(trimmed.start == target.encoderDelay && trimmed.frames.value_or(copy->mediaDuration) == kept, "remux: trimming differs");
        Check(FfmpegPcm("remux.m4a", 32) == FfmpegPcm(c.file, 32), std::string(c.file) + ": ffmpeg decodes the remuxed file differently");
        Check(Capture("ffmpeg -v warning -i remux.m4a -f null - 2>&1").empty(), "ffmpeg warns about remux.m4a");
    }
}

int Corpus(int count, char** files) {
    std::map<std::string, unsigned> outcomes;
    std::size_t packets = 0;
    for (int i = 0; i < count; ++i) {
        std::string outcome;
        const auto source = Read(files[i]);
        const auto parsed = mp4::Parse(source);
        if (!parsed) outcome = "rejected " + std::string(mp4::ErrorCode(parsed.error));
        else {
            try {
                packets += CompareTables(files[i], false);
                outcome = "equal to ffprobe";
            } catch (const std::exception& error) { outcome = "DIFFERENT"; std::printf("  %s\n", error.what()); }
            if (const auto* track = mp4::AudioTrack(parsed.movie); track && track->entry()) {
                const auto pcm = mp4::DecodePcm(source, parsed.movie, *track);
                std::printf("  audio %s -> %s\n", mp4::TagText(track->entry()->codec).c_str(), pcm ? "decoded" : std::string(mp4::ErrorCode(pcm.error)).c_str());
                if (pcm) {
                    const auto oracle = FfmpegPcm(files[i], pcm.audio.bitsPerSample);
                    std::printf("  %zu samples (trimmed %llu + %llu), ffmpeg %zu: %s\n", pcm.audio.samples.size(),
                        static_cast<unsigned long long>(pcm.report.leadingFramesTrimmed), static_cast<unsigned long long>(pcm.report.trailingFramesTrimmed),
                        oracle.size(), oracle == pcm.audio.samples ? "identical" : "DIFFERENT");
                }
            }
        }
        ++outcomes[outcome];
        std::printf("%s: %s\n", files[i], outcome.c_str());
    }
    for (const auto& [outcome, n] : outcomes) std::printf("== %u %s\n", n, outcome.c_str());
    std::printf("== %zu packets compared\n", packets);
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(mp4::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--corpus")) return Corpus(argc - i - 1, argv + i + 1);
    }
    if (Shell("ffmpeg -version >/dev/null 2>&1 && ffprobe -version >/dev/null 2>&1") != 0) {
        std::printf("SKIPPED: ffmpeg and ffprobe are not installed; oracle comparison not run\n");
        return 0;
    }
    try {
        std::filesystem::create_directories("mp4-oracle");
        std::filesystem::current_path("mp4-oracle");
        Pcm(); Tables(); Muxer();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("MP4 oracle checks passed: %u\n", checks);
    return 0;
}
