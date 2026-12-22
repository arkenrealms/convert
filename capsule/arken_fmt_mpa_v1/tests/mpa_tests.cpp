#include "arken_fmt_mpa_v1/mpa.hpp"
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
#include <unistd.h>

// Runs every check with no arguments. FFmpeg, when it is installed, encodes Layer II fixtures
// and is the independent decoder. Extra modes for manual corpus work:
//   --corpus <dir>            decode every file under dir, compare accepted ones with FFmpeg and with
//                             a 16-bit reference decode in <name>.pcm when there is one
//   --emit <layer> <file>     write a generated stream
namespace {
namespace fs = std::filesystem;
namespace mpa = arken::fmt::mpa;
namespace registry = arken::file_conversion::v1::registry;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
struct Random {
    std::uint64_t state;
    std::uint32_t next(std::uint32_t bound) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>((state >> 33) % bound);
    }
};
std::string Name(mpa::Error error) { return std::string(mpa::ErrorCode(error)); }
void Rejects(const Buffer& bytes, mpa::Error expected, const std::string& what, const mpa::Settings& settings = {}, const mpa::Limits& limits = {}) {
    const auto decoded = mpa::Decode(bytes, settings, limits);
    Check(decoded.error == expected, what + ": expected " + Name(expected) + ", got " + Name(decoded.error));
    Check(decoded.audio.samples.empty(), what + ": a failure carries samples");
}
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer all;
    for (const auto& part : parts) all.insert(all.end(), part.begin(), part.end());
    return all;
}
Buffer Text(std::string_view text) {
    Buffer bytes;
    for (const char c : text) bytes.push_back(static_cast<std::byte>(c));
    return bytes;
}

// ---- Frame generator: random but legal Layer I and Layer II frames ----
struct FrameSpec {
    std::uint32_t layer = 2, version = 1, rateIndex = 0, bitrateIndex = 8, padding = 0, mode = 0, extension = 0, emphasis = 0;
    bool crc = false;
    bool silent = false;
    bool ancillary = false;
};
constexpr std::uint32_t rateTable[3] = {44100, 48000, 32000};
constexpr std::uint32_t bitrateTable[2][2][15] = {
    {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448}, {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384}},
    {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
class BitWriter {
public:
    void put(std::uint32_t value, std::uint32_t count) {
        while (count--) bits_.push_back((value >> count) & 1);
    }
    [[nodiscard]] std::size_t size() const { return bits_.size(); }
    [[nodiscard]] bool bit(std::size_t i) const { return bits_[i]; }
    void set(std::size_t at, std::uint32_t value, std::uint32_t count) {
        while (count--) bits_[at++] = (value >> count) & 1;
    }
    void pad(std::size_t bits) { bits_.resize(bits); }
    [[nodiscard]] Buffer bytes() const {
        Buffer out(bits_.size() / 8);
        for (std::size_t i = 0; i < out.size() * 8; ++i)
            if (bits_[i]) out[i / 8] |= std::byte(0x80 >> (i % 8));
        return out;
    }
private:
    std::vector<bool> bits_;
};
// Quantizer classes: 1-16 = plain samples of that many bits, 103/105/109 = grouped levels.
using Classes = std::vector<int>;
Classes Layer2Classes(const FrameSpec& s, std::uint32_t band, std::uint32_t& width, std::uint32_t& bands) {
    static const Classes high{0, 103, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, middle{0, 103, 105, 3, 109, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16},
        upper{0, 103, 105, 3, 109, 4, 5, 16}, top{0, 103, 105, 16}, low{0, 103, 105, 109, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
        half{0, 103, 105, 3, 109, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    if (s.version == 2) {
        bands = 30;
        width = band < 4 ? 4 : band < 11 ? 3 : 2;
        return band < 4 ? half : low;
    }
    const std::uint32_t kbps = bitrateTable[0][1][s.bitrateIndex] / (s.mode == 3 ? 1 : 2);
    if (kbps < 56) {
        bands = s.rateIndex == 2 ? 12 : 8;
        width = band < 2 ? 4 : 3;
        return low;
    }
    bands = kbps >= 96 && s.rateIndex != 1 ? 30 : 27;
    width = band < 11 ? 4 : band < 23 ? 3 : 2;
    return band < 3 ? high : band < 11 ? middle : band < 23 ? upper : top;
}
std::uint32_t TripletBits(int c) { return c == 0 ? 0 : c == 103 ? 5 : c == 105 ? 7 : c == 109 ? 10 : static_cast<std::uint32_t>(c) * 3; }
std::uint32_t FrameBytes(const FrameSpec& s) {
    const std::uint32_t kbps = bitrateTable[s.version - 1][s.layer - 1][s.bitrateIndex], rate = rateTable[s.rateIndex] / s.version;
    return s.layer == 1 ? (12000 * kbps / rate + s.padding) * 4 : 144000 * kbps / rate + s.padding;
}
Buffer MakeFrame(const FrameSpec& s, Random& random) {
    BitWriter w;
    w.put(0xFFF, 12);
    w.put(s.version == 1, 1);
    w.put(s.layer == 1 ? 3 : 2, 2);
    w.put(!s.crc, 1);
    w.put(s.bitrateIndex, 4);
    w.put(s.rateIndex, 2);
    w.put(s.padding, 1);
    w.put(0, 1);
    w.put(s.mode, 2);
    w.put(s.extension, 2);
    w.put(0, 2);
    w.put(s.emphasis, 2);
    if (s.crc) w.put(0, 16);
    const std::uint32_t channels = s.mode == 3 ? 1 : 2, total = FrameBytes(s) * 8;
    std::uint32_t bands = 32, width = 4;
    if (s.layer == 2) (void)Layer2Classes(s, 0, width, bands);
    const std::uint32_t bound = s.mode == 1 ? std::min(bands, s.extension * 4 + 4) : bands;
    // Fixed cost first, then raise allocations at random while the frame has room.
    std::uint32_t code[2][32] = {}, scfsi[2][32] = {}, scf[2][32][3] = {};
    std::uint32_t cost = static_cast<std::uint32_t>(w.size()) + (s.ancillary ? 16 : 0);
    const auto classes = [&](std::uint32_t band) {
        static const Classes layer1{0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        if (s.layer == 1) {
            width = 4;
            return layer1;
        }
        return Layer2Classes(s, band, width, bands);
    };
    for (std::uint32_t band = 0; band < bands; ++band) {
        (void)classes(band);
        cost += width * (band < bound ? channels : 1);
    }
    Check(cost <= total || s.silent, "generator: the fixed part does not fit");
    for (std::uint32_t attempt = 0; attempt < 400 && !s.silent; ++attempt) {
        const auto band = random.next(bands), channel = band < bound ? random.next(channels) : 0;
        const auto list = classes(band);
        const std::uint32_t pick = 1 + random.next(std::min(static_cast<std::uint32_t>(list.size()), 1u << width) - 1);
        const std::uint32_t sharing = band < bound ? 1 : channels;
        if (code[channel][band]) continue;
        const std::uint32_t selection = random.next(4);
        const std::uint32_t audio = s.layer == 1 ? static_cast<std::uint32_t>(list[pick]) * 12 + 6 * sharing : TripletBits(list[pick]) * 12 + 20 * sharing;
        if (cost + audio > total) continue;
        cost += audio;
        for (std::uint32_t c = channel; c < channel + sharing; ++c) {
            code[c][band] = pick;
            scfsi[c][band] = (selection + c) % 4;
            for (auto& value : scf[c][band]) value = 9 + random.next(40);
        }
    }
    for (std::uint32_t band = 0; band < bands; ++band) {
        (void)classes(band);
        for (std::uint32_t c = 0; c < (band < bound ? channels : 1); ++c) w.put(code[c][band], width);
    }
    if (s.layer == 2)
        for (std::uint32_t band = 0; band < bands; ++band)
            for (std::uint32_t c = 0; c < channels; ++c)
                if (code[c][band]) w.put(scfsi[c][band], 2);
    const std::size_t protectedEnd = w.size();
    for (std::uint32_t band = 0; band < bands; ++band)
        for (std::uint32_t c = 0; c < channels; ++c)
            if (code[c][band]) {
                static constexpr std::uint32_t counts[4] = {3, 2, 1, 2};
                const std::uint32_t count = s.layer == 1 ? 1 : counts[scfsi[c][band]];
                for (std::uint32_t i = 0; i < count; ++i) w.put(scf[c][band][i], 6);
            }
    for (std::uint32_t granule = 0; granule < 12; ++granule)
        for (std::uint32_t band = 0; band < bands; ++band)
            for (std::uint32_t c = 0; c < (band < bound ? channels : 1); ++c) {
                if (!code[c][band]) continue;
                const int kind = classes(band)[code[c][band]];
                if (kind > 100) {
                    const auto levels = static_cast<std::uint32_t>(kind - 100);
                    w.put(random.next(levels * levels * levels), TripletBits(kind));
                } else {
                    for (int i = 0; i < (s.layer == 1 ? 1 : 3); ++i) w.put(random.next((1u << kind) - 1), static_cast<std::uint32_t>(kind));
                }
            }
    Check(w.size() <= total, "generator: the frame overflowed");
    w.pad(total);
    if (s.ancillary) w.set(total - 8, 0xA5, 8);
    if (s.crc) {
        std::uint32_t crc = 0xFFFF;
        for (std::size_t i = 16; i < protectedEnd; ++i) {
            if (i >= 32 && i < 48) continue;
            crc = (crc << 1) ^ ((((crc >> 15) & 1) != std::uint32_t(w.bit(i))) ? 0x8005u : 0u);
        }
        w.set(32, crc & 0xFFFF, 16);
    }
    return w.bytes();
}
Buffer Stream(const FrameSpec& spec, unsigned frames, std::uint64_t seed) {
    Random random{seed};
    Buffer all;
    for (unsigned i = 0; i < frames; ++i) {
        const auto frame = MakeFrame(spec, random);
        all.insert(all.end(), frame.begin(), frame.end());
    }
    return all;
}

// ---- FFmpeg oracle ----
Buffer ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return Text(text);
}
void WriteFile(const fs::path& path, const Buffer& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("could not write a fixture");
}
struct TemporaryDirectory {
    fs::path path;
    TemporaryDirectory() {
        std::string pattern = (fs::temp_directory_path() / "arken-fmt-mpa-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("no temporary directory");
        path = pattern;
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
};
bool Shell(const std::string& command) { return std::system((command + " >/dev/null 2>&1 </dev/null").c_str()) == 0; }
bool HasFfmpeg() {
    static const bool present = Shell("ffmpeg -version");
    return present;
}
struct Comparison {
    std::size_t oracleSamples = 0;
    double snr = 0; // dB; 200 when identical
    int worst = 0;
};
Comparison Compare(const Buffer& raw, std::span<const std::int32_t> samples) {
    Comparison result;
    result.oracleSamples = raw.size() / 2;
    double signal = 0, noise = 0;
    for (std::size_t i = 0; i < std::min(result.oracleSamples, samples.size()); ++i) {
        const int expected = static_cast<std::int16_t>(std::to_integer<unsigned>(raw[2 * i]) | (std::to_integer<unsigned>(raw[2 * i + 1]) << 8));
        const int difference = samples[i] - expected;
        signal += double(expected) * expected;
        noise += double(difference) * difference;
        result.worst = std::max(result.worst, std::abs(difference));
    }
    result.snr = noise == 0 ? 200 : 10 * std::log10((signal + 1) / noise);
    return result;
}
Buffer FfmpegDecode(const Buffer& stream, std::uint32_t layer, const fs::path& directory) {
    WriteFile(directory / "in.bin", stream);
    fs::remove(directory / "out.raw");
    Check(Shell("ffmpeg -nostdin -y -v error -f mp3 -c:a mp" + std::to_string(layer) + "float -i '" + (directory / "in.bin").string()
              + "' -f s16le -c:a pcm_s16le '" + (directory / "out.raw").string() + "'"), "FFmpeg could not decode the stream");
    return ReadFile(directory / "out.raw");
}

// ---- Checks ----
double worstSnr = 1000;
int worstDifference = 0;
unsigned oracleStreams = 0;
void CheckAgainstFfmpeg(const Buffer& stream, const std::string& what, const fs::path& directory) {
    const auto decoded = mpa::Decode(stream);
    Check(bool(decoded), what + ": rejected with " + Name(decoded.error));
    const auto& audio = decoded.audio;
    Check(audio.bitsPerSample == 16 && audio.samples.size() == audio.frames * audio.channels && !audio.channelMask
        && audio.frames == decoded.report.mpegFrames * (decoded.report.layer == 1 ? 384 : 1152), what + ": inconsistent audio");
    const auto comparison = Compare(FfmpegDecode(stream, decoded.report.layer, directory), audio.samples);
    Check(comparison.oracleSamples == audio.samples.size(), what + ": FFmpeg decoded " + std::to_string(comparison.oracleSamples) + " samples, not "
        + std::to_string(audio.samples.size()));
    // Two correct decoders differ by rounding only. Quiet streams have little signal to divide
    // by, so a difference of at most two steps is accepted as well.
    Check(comparison.snr >= 70 || comparison.worst <= 2, what + ": SNR against FFmpeg is " + std::to_string(comparison.snr) + " dB, worst difference "
        + std::to_string(comparison.worst));
    worstSnr = std::min(worstSnr, comparison.snr);
    worstDifference = std::max(worstDifference, comparison.worst);
    ++oracleStreams;
}
// Every layer, version, rate, bitrate, mode, extension, padding and CRC setting.
void GeneratedStreams() {
    TemporaryDirectory directory;
    for (std::uint32_t layer = 1; layer <= 2; ++layer)
        for (std::uint32_t version = 1; version <= 2; ++version)
            for (std::uint32_t rate = 0; rate < 3; ++rate)
                for (const bool mono : {false, true}) {
                    Random random{layer * 1000 + version * 100 + rate * 10 + mono};
                    Buffer stream;
                    unsigned frames = 0, crcs = 0, duals = 0, ancillaries = 0;
                    for (std::uint32_t bitrate = 1; bitrate < 15; ++bitrate)
                        for (std::uint32_t variant = 0; variant < 12; ++variant) {
                            FrameSpec s;
                            s.layer = layer; s.version = version; s.rateIndex = rate; s.bitrateIndex = bitrate;
                            s.mode = mono ? 3 : variant / 4; // FFmpeg's probe wants two equal headers in a row
                            s.extension = variant % 4;
                            s.padding = variant & 1;
                            s.crc = (variant & 2) != 0;
                            s.ancillary = variant == 5 && FrameBytes(s) > 100;
                            // The smallest two-channel frames cannot hold a full allocation table.
                            if (FrameBytes(s) * 8 < 32 + 16 + 256 + 16) s.crc = false;
                            if (layer == 1 && !mono && FrameBytes(s) * 8 < 32 + 256) continue;
                            const auto frame = MakeFrame(s, random);
                            Check(frame.size() == FrameBytes(s), "generator: frame size");
                            stream.insert(stream.end(), frame.begin(), frame.end());
                            ++frames; crcs += s.crc; duals += s.mode == 2; ancillaries += s.ancillary;
                        }
                    const std::string what = "generated layer " + std::to_string(layer) + " version " + std::to_string(version) + " rate "
                        + std::to_string(rateTable[rate] / version) + (mono ? " mono" : " stereo");
                    const auto decoded = mpa::Decode(stream);
                    Check(bool(decoded), what + ": rejected with " + Name(decoded.error) + " at " + std::to_string(decoded.byteOffset));
                    const auto& r = decoded.report;
                    Check(r.layer == layer && r.version == version && r.mpegFrames == frames && r.protectedFrames == crcs && r.dualChannelFrames == duals
                        && r.ancillaryFrames == ancillaries && !r.crcMismatches && !r.leadingBytes && !r.tagBytes, what + ": wrong report");
                    Check(decoded.audio.sampleRate == rateTable[rate] / version && decoded.audio.channels == (mono ? 1u : 2u)
                        && decoded.audio.frames == std::uint64_t{frames} * (layer == 1 ? 384 : 1152), what + ": wrong audio header");
                    Check(std::any_of(decoded.audio.samples.begin(), decoded.audio.samples.end(), [](std::int32_t v) { return std::abs(v) > 100; }), what + ": silent");
                    Check(mpa::Decode(stream).audio.samples == decoded.audio.samples, what + ": not deterministic");
                    Check(mpa::Sniff(stream, layer) && !mpa::Sniff(stream, 3 - layer), what + ": sniff");
                    if (HasFfmpeg()) CheckAgainstFfmpeg(stream, what, directory.path);
                }
}
void EncodedByFfmpeg() {
    if (!HasFfmpeg()) return;
    TemporaryDirectory directory;
    const auto file = (directory.path / "fixture.mp2").string();
    struct Case { int rate; std::vector<int> mono, stereo; };
    for (const auto& c : {Case{48000, {32, 64, 192}, {64, 160, 224, 384}}, Case{44100, {48, 80, 128}, {96, 192, 256, 384}}, Case{32000, {32, 56, 160}, {64, 128, 320}},
             Case{24000, {8, 64}, {32, 160}}, Case{22050, {16, 56}, {48, 128}}, Case{16000, {8, 48}, {24, 96}}})
        for (const int channels : {1, 2})
            for (const int kbps : channels == 1 ? c.mono : c.stereo) {
                const auto what = "FFmpeg MP2 " + std::to_string(c.rate) + " Hz, " + std::to_string(channels) + " ch, " + std::to_string(kbps) + " kbps";
                const std::string left = "0.4*sin(2*PI*440*t)+0.2*sin(2*PI*(200+900*t)*t)+0.05*random(0)", right = "0.5*sin(2*PI*1000*t)*sin(2*PI*3*t)";
                Check(Shell("ffmpeg -nostdin -y -v error -f lavfi -i 'aevalsrc=" + left + (channels == 2 ? "|" + right : "") + ":s=" + std::to_string(c.rate)
                          + ":d=1.37' -c:a mp2 -b:a " + std::to_string(kbps) + "k -f mp2 '" + file + "'"), what + ": encoding failed");
                const auto stream = ReadFile(file);
                const auto decoded = mpa::Decode(stream);
                Check(bool(decoded), what + ": rejected with " + Name(decoded.error));
                Check(decoded.audio.sampleRate == static_cast<std::uint32_t>(c.rate) && decoded.audio.channels == static_cast<std::uint32_t>(channels)
                    && decoded.report.minimumBitrateKbps == static_cast<std::uint32_t>(kbps) && decoded.report.maximumBitrateKbps == static_cast<std::uint32_t>(kbps)
                    && decoded.report.layer == 2 && mpa::Sniff(stream, 2), what + ": wrong properties");
                const auto expected = static_cast<std::uint64_t>(std::llround(c.rate * 1.37));
                Check(decoded.audio.frames >= expected && decoded.audio.frames < expected + 3 * 1152, what + ": wrong length");
                CheckAgainstFfmpeg(stream, what, directory.path);
            }
    // FFmpeg-written ID3v2 in front of the same stream.
    const auto plain = ReadFile(file);
    if (Shell("ffmpeg -nostdin -y -v error -f lavfi -i sine=d=0.2 -metadata title=Tone -c:a libmp3lame -f mp3 '" + file + "'")) {
        const auto tagged = ReadFile(file);
        Check(tagged.size() > 10 && tagged[0] == std::byte{'I'}, "FFmpeg wrote no ID3v2 tag");
        Rejects(tagged, mpa::Error::unsupported_layer, "an MP3 file with an ID3v2 tag");
        const std::size_t size = 10 + (std::to_integer<std::size_t>(tagged[8]) << 7) + std::to_integer<std::size_t>(tagged[9]);
        const auto combined = Join({Buffer(tagged.begin(), tagged.begin() + static_cast<std::ptrdiff_t>(size)), plain});
        const auto decoded = mpa::Decode(combined);
        Check(bool(decoded) && decoded.report.id3v2Tags == 1 && decoded.report.tagBytes == size && decoded.audio.samples == mpa::Decode(plain).audio.samples,
            "an ID3v2 tag written by FFmpeg changed the audio");
    }
}
void SilenceIsExact() {
    for (std::uint32_t layer = 1; layer <= 2; ++layer) {
        FrameSpec s;
        s.layer = layer;
        s.silent = true;
        const auto decoded = mpa::Decode(Stream(s, 5, 1));
        Check(bool(decoded) && decoded.audio.samples == std::vector<std::int32_t>(5 * 2 * (layer == 1 ? 384 : 1152), 0), "silence is not exact");
    }
}
Buffer Id3v2(std::size_t body, bool footer = false) {
    auto tag = Text("ID3");
    const std::byte size[4] = {std::byte((body >> 21) & 127), std::byte((body >> 14) & 127), std::byte((body >> 7) & 127), std::byte(body & 127)};
    tag.insert(tag.end(), {std::byte{4}, std::byte{0}, std::byte(footer ? 0x10 : 0)});
    tag.insert(tag.end(), size, size + 4);
    tag.resize(10 + body, std::byte{0xFF});
    if (footer) {
        auto end = Text("3DI");
        end.insert(end.end(), {std::byte{4}, std::byte{0}, std::byte{0x10}});
        end.insert(end.end(), size, size + 4);
        tag.insert(tag.end(), end.begin(), end.end());
    }
    return tag;
}
Buffer Id3v1() {
    auto tag = Text("TAGTitle");
    tag.resize(128, std::byte{' '});
    return tag;
}
Buffer Ape(bool header) {
    const auto block = [](bool isHeader, bool hasHeader) {
        auto b = Text("APETAGEX");
        const std::uint32_t flags = (hasHeader ? 0x80000000u : 0u) | (isHeader ? 0x20000000u : 0u);
        for (const std::uint32_t value : {2000u, 32u + 14u, 1u, flags, 0u, 0u})
            for (int shift = 0; shift < 32; shift += 8) b.push_back(std::byte((value >> shift) & 255));
        return b;
    };
    const auto item = Join({Buffer{std::byte{3}, std::byte{0}, std::byte{0}, std::byte{0}}, Buffer(4), Text("Ab"), Buffer(1), Text("xyz")});
    return Join({header ? block(true, true) : Buffer{}, item, block(false, header)});
}
void Tags() {
    for (std::uint32_t layer = 1; layer <= 2; ++layer) {
        FrameSpec s;
        s.layer = layer;
        const auto stream = Stream(s, 6, 7);
        const auto plain = mpa::Decode(stream);
        Check(bool(plain), "tag fixture rejected");
        const auto same = [&](const Buffer& bytes, std::uint32_t id3v2, std::uint32_t id3v1, std::uint32_t ape, const std::string& what) {
            const auto decoded = mpa::Decode(bytes);
            Check(bool(decoded), what + ": rejected with " + Name(decoded.error));
            const auto& r = decoded.report;
            Check(decoded.audio.samples == plain.audio.samples && r.id3v2Tags == id3v2 && r.id3v1Tags == id3v1 && r.apeTags == ape
                && r.tagBytes == bytes.size() - stream.size() && !r.leadingBytes, what + ": wrong audio or report");
        };
        Check(Ape(true).size() == 32 + 14 + 32, "APE fixture size");
        same(Join({Id3v2(500), stream}), 1, 0, 0, "ID3v2");
        same(Join({Id3v2(50), Id3v2(20, true), stream}), 2, 0, 0, "two ID3v2 tags");
        same(Join({stream, Id3v1()}), 0, 1, 0, "ID3v1");
        same(Join({stream, Ape(true)}), 0, 0, 1, "APEv2");
        same(Join({stream, Ape(false)}), 0, 0, 1, "APE without header");
        same(Join({Ape(true), stream}), 0, 0, 1, "leading APEv2");
        same(Join({stream, Id3v2(90, true)}), 1, 0, 0, "appended ID3v2.4");
        same(Join({Id3v2(500), stream, Ape(true), Id3v1()}), 1, 1, 1, "all tags");
        Check(mpa::Sniff(Join({Id3v2(500), stream}), layer), "sniff does not see through ID3v2");
        Rejects(Id3v2(500), mpa::Error::no_frames, "a tag without audio");
        const auto tagged = Join({Id3v2(500), stream});
        for (std::size_t cut = 3; cut < 510; cut += 13)
            Rejects(Buffer(tagged.begin(), tagged.begin() + static_cast<std::ptrdiff_t>(cut)), mpa::Error::truncated, "cut ID3v2");
        auto bad = tagged;
        bad[7] = std::byte{0x80};
        Rejects(bad, mpa::Error::invalid_tag, "invalid ID3v2 size");
        bad = Join({stream, Ape(false)});
        bad[bad.size() - 18] = std::byte{0x7F}; // size far beyond the file
        Rejects(bad, mpa::Error::invalid_tag, "invalid APE size");
        mpa::Limits limits;
        limits.maximumTags = 2;
        Rejects(Join({Id3v2(5), Id3v2(5), stream, Id3v1()}), mpa::Error::tag_limit, "three tags with a limit of two", {}, limits);
        Check(bool(mpa::Decode(Join({Id3v2(5), stream, Id3v1()}), {}, limits)), "tag limit boundary");
    }
}
void Rejections() {
    using mpa::Error;
    Rejects({}, Error::no_frames, "empty input");
    Rejects(Text("This is not audio at all, only a line of text."), Error::no_frames, "text");
    Rejects(Text("RIFF....WAVEfmt "), Error::unsupported_container, "RIFF");
    Rejects(Buffer(200000), Error::no_frames, "zeros");
    for (std::uint32_t layer = 1; layer <= 2; ++layer) {
        FrameSpec s;
        s.layer = layer;
        s.crc = true;
        const auto stream = Stream(s, 8, 3);
        const std::size_t size = FrameBytes(s);
        const auto header = [&](std::size_t frame, std::size_t byte, unsigned clear, unsigned set) {
            auto copy = stream;
            auto& target = copy[frame * size + byte];
            target = (target & std::byte(~clear & 255)) | std::byte(set);
            return copy;
        };
        Rejects(header(0, 2, 0xF0, 0), Error::free_format, "free format");
        Rejects(header(3, 2, 0xF0, 0), Error::free_format, "free format later");
        Rejects(header(0, 1, 0x06, 0x02), Error::unsupported_layer, "Layer III");
        Rejects(header(0, 1, 0x18, 0), Error::unsupported_version, "MPEG-2.5");
        Rejects(header(3, 0, 0xFF, 0), Error::lost_sync, "lost sync");
        Rejects(header(3, 1, 0x06, 0x02), Error::layer_change, "Layer III frame inside");
        Rejects(header(3, 2, 0x0C, 0x08), Error::sample_rate_change, "sample rate change");
        FrameSpec other = s;
        other.layer = 3 - layer;
        Rejects(Join({stream, Stream(other, 2, 1)}), Error::layer_change, "layer change");
        other = s;
        other.version = 2;
        Rejects(Join({stream, Stream(other, 2, 1)}), Error::sample_rate_change, "version change");
        other = s;
        other.mode = 3;
        Rejects(Join({stream, Stream(other, 2, 1)}), Error::channel_change, "channel change");
        Rejects(Join({stream, Text("trailing data")}), Error::lost_sync, "trailing data");

        // CRC: any protected bit matters; audio bits are not covered.
        Rejects(header(2, 4, 0, 0) == stream ? header(2, 5, 0xFF, std::to_integer<unsigned>(stream[2 * size + 5]) ^ 1) : stream, Error::crc_mismatch, "wrong CRC");
        mpa::Settings lenient;
        lenient.verifyCrc = false;
        const auto decoded = mpa::Decode(header(2, 5, 0xFF, std::to_integer<unsigned>(stream[2 * size + 5]) ^ 1), lenient);
        Check(bool(decoded) && decoded.report.crcMismatches == 1 && decoded.audio.samples == mpa::Decode(stream).audio.samples, "a wrong CRC is not only counted");

        // Every subband at the largest allocation needs far more bits than the frame holds.
        FrameSpec small;
        small.layer = layer;
        small.bitrateIndex = 1;
        small.mode = 3;
        auto over = Stream(small, 3, 1);
        for (std::size_t i = 4; i < 20; ++i) over[i] = layer == 1 ? std::byte{0xEE} : std::byte{0xFF};
        Rejects(over, Error::corrupt_frame, "over-allocated frame");
        if (layer == 1) {
            over = Stream(small, 3, 1);
            over[4] = std::byte{0xF0};
            Rejects(over, Error::corrupt_frame, "forbidden Layer I allocation");
        }

        // Search for the first frame.
        for (const std::size_t lead : {std::size_t{1}, std::size_t{417}, std::size_t{65536}}) {
            const auto found = mpa::Decode(Join({Buffer(lead, std::byte{0x55}), stream}));
            Check(bool(found) && found.report.leadingBytes == lead && found.report.mpegFrames == 8, "leading bytes are not searched");
        }
        Rejects(Join({Buffer(65537, std::byte{0x55}), stream}), Error::no_frames, "too many leading bytes");
        const auto cutStart = mpa::Decode(std::span(stream).subspan(5));
        Check(bool(cutStart) && cutStart.report.leadingBytes == size - 5 && cutStart.report.mpegFrames == 7, "a capture that starts inside a frame");
        const auto padded = mpa::Decode(Join({stream, Buffer(77)}));
        Check(bool(padded) && padded.report.trailingZeroBytes == 77 && padded.report.mpegFrames == 8, "zero padding");

        // Limits at their boundary.
        const std::uint64_t samples = 8ull * (layer == 1 ? 384 : 1152) * 2;
        mpa::Limits limits;
        limits.maximumTotalSamples = samples; limits.maximumFrames = 8; limits.maximumSourceBytes = stream.size();
        Check(bool(mpa::Decode(stream, {}, limits)), "limits at the boundary");
        limits.maximumTotalSamples = samples - 1;
        Rejects(stream, Error::sample_limit, "sample limit", {}, limits);
        limits.maximumTotalSamples = samples; limits.maximumFrames = 7;
        Rejects(stream, Error::frame_limit, "frame limit", {}, limits);
        limits.maximumFrames = 8; limits.maximumSourceBytes = stream.size() - 1;
        Rejects(stream, Error::source_limit, "source limit", {}, limits);

        // Emphasis is reported, not applied.
        other = s;
        other.emphasis = 1;
        const auto emphasised = mpa::Decode(Stream(other, 4, 3));
        Check(bool(emphasised) && emphasised.report.emphasisFrames == 4, "emphasis is not counted");
    }
    // A UTF-16 byte order mark looks like a protected Layer I header.
    Buffer utf16{std::byte{0xFF}, std::byte{0xFE}};
    for (const char c : std::string_view("a plain text file saved as UTF-16 by a text editor on some other system")) {
        utf16.push_back(static_cast<std::byte>(c));
        utf16.push_back(std::byte{0});
    }
    Check(!mpa::Sniff(utf16, 1) && !mpa::Sniff(utf16, 2) && !mpa::Decode(utf16), "UTF-16 text taken for audio");
    Check(!mpa::Sniff({}, 2) && !mpa::Sniff(Text("ID3"), 2), "sniff accepts almost nothing");
    for (std::uint32_t code = 0; code <= static_cast<std::uint32_t>(Error::codec_failed); ++code)
        Check(!mpa::ErrorCode(static_cast<Error>(code)).empty() && mpa::ErrorCode(static_cast<Error>(code)) != "unknown", "an error has no code");
}
void Truncation() {
    for (std::uint32_t layer = 1; layer <= 2; ++layer) {
        FrameSpec s;
        s.layer = layer;
        s.bitrateIndex = 3;
        const auto stream = Stream(s, 5, 11);
        const std::size_t size = FrameBytes(s);
        const auto whole = mpa::Decode(stream);
        mpa::Settings lenient;
        lenient.allowTruncatedTail = true;
        for (std::size_t cut = 0; cut < stream.size(); ++cut) {
            const auto part = std::span(stream).first(cut);
            const auto strict = mpa::Decode(part), dropped = mpa::Decode(part, lenient);
            // A cut exactly between frames leaves a complete, shorter stream.
            const bool boundary = cut && cut % size == 0;
            Check(bool(strict) == boundary && (boundary || strict.audio.samples.empty()), "prefix of " + std::to_string(cut) + " bytes");
            Check(bool(dropped) == (cut >= size), "lenient prefix of " + std::to_string(cut) + " bytes");
            if (dropped)
                Check(dropped.report.mpegFrames == cut / size && dropped.report.truncatedTailBytes == cut % size
                    && std::equal(dropped.audio.samples.begin(), dropped.audio.samples.end(), whole.audio.samples.begin()), "lenient prefix changed the audio");
        }
    }
}
void Mutations() {
    Random random{99};
    unsigned accepted = 0, rejected = 0;
    for (std::uint32_t layer = 1; layer <= 2; ++layer)
        for (unsigned round = 0; round < 6000; ++round) {
            FrameSpec s;
            s.layer = layer;
            s.version = 1 + (round & 1);
            s.mode = round % 4;
            s.extension = (round / 4) % 4;
            s.bitrateIndex = 3 + round % 5;
            s.crc = (round & 8) != 0;
            auto bytes = Join({(round & 16) ? Id3v2(20) : Buffer{}, Stream(s, 4, round), (round & 32) ? Ape(true) : Buffer{}, (round & 64) ? Id3v1() : Buffer{}});
            for (unsigned edit = 0; edit <= random.next(8); ++edit) {
                const auto at = random.next(static_cast<std::uint32_t>(bytes.size()));
                if (random.next(4) == 0) bytes.erase(bytes.begin() + at);
                else bytes[random.next(2) ? at : at % 40] = std::byte(random.next(256));
            }
            mpa::Settings settings;
            settings.verifyCrc = (round & 128) != 0;
            settings.allowTruncatedTail = (round & 256) != 0;
            const auto decoded = mpa::Decode(bytes, settings);
            (void)mpa::Sniff(bytes, layer);
            if (decoded) {
                ++accepted;
                const auto& a = decoded.audio;
                Check(a.frames && a.samples.size() == a.frames * a.channels && std::all_of(a.samples.begin(), a.samples.end(),
                    [](std::int32_t v) { return v >= -32768 && v <= 32767; }), "a mutated stream gave inconsistent audio");
            } else {
                ++rejected;
                Check(decoded.audio.samples.empty() && decoded.error != mpa::Error::codec_failed, "a mutated stream reached the codec's own failure");
            }
        }
    Check(accepted > 100 && rejected > 100, "the mutation sweep is one-sided");
    std::printf("mutations: %u accepted, %u rejected\n", accepted, rejected);
}
// Audio model -> little-endian 16-bit samples, so the registry has a complete route.
void AddRawEncoder(registry::Registry& formats) {
    registry::FormatInfo info;
    info.id = "raw"; info.name = "Raw"; info.family = "audio"; info.extensions = {"raw"}; info.mediaType = "application/octet-stream";
    formats.addFormat(info);
    registry::Encoder encoder;
    encoder.format = "raw"; encoder.model = "audio";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        for (const auto sample : registry::ModelAs<arken::audio::v1::Audio>(model).samples)
            for (int shift = 0; shift < 16; shift += 8) result.bytes.push_back(std::byte((static_cast<std::uint32_t>(sample) >> shift) & 255));
        return result;
    };
    formats.addEncoder(std::move(encoder));
}
std::string Entry(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "(absent)";
}
void Registry() {
    registry::Registry formats;
    arken_fmt_mpa_register(formats);
    AddRawEncoder(formats);
    Check(formats.formatForFileName("A.MP2") == formats.format("mp2") && formats.formatForFileName("a.mpa") == formats.format("mp2")
        && formats.formatForFileName("a.mp1") == formats.format("mp1") && formats.format("mp1"), "format lookup failed");
    Check(formats.encoders().size() == 1 && !formats.canConvert("raw", "mp2") && !formats.canConvert("mp2", "mp1"), "an MP2 or MP1 encoder is advertised");
    Check(formats.samples().size() == 3, "sample count");
    TemporaryDirectory directory;
    for (const auto& sample : formats.samples()) {
        const std::uint32_t layer = sample.format == "mp1" ? 1 : 2;
        const auto converted = formats.convert(sample.format, "raw", sample.bytes);
        Check(bool(converted), sample.name + ": " + (converted.failure ? converted.failure->code : ""));
        Check(converted.route == "decode:audio:encode" && converted.bytes.size() > 1000, sample.name + ": route");
        Check(Entry(converted.report, "layer") == std::to_string(layer) && Entry(converted.report, "lossy_source") == "true"
            && Entry(converted.report, "ancillary_data_frames_dropped") == "0", sample.name + ": report");
        Check(formats.convert(sample.format, "raw", sample.bytes).bytes == converted.bytes, sample.name + ": not deterministic");
        Check(formats.format(sample.format)->sniff(sample.bytes) && !formats.format(layer == 1 ? "mp2" : "mp1")->sniff(sample.bytes), sample.name + ": sniff");
        if (HasFfmpeg()) CheckAgainstFfmpeg(sample.bytes, sample.name, directory.path);
        for (const char* option : {"verify_crc", "allow_truncated_tail"}) {
            for (const char* value : {"true", "false"}) {
                registry::Options options;
                options.set(option, value);
                Check(formats.convert(sample.format, "raw", sample.bytes, options).bytes == converted.bytes, sample.name + ": option changed an intact file");
            }
            registry::Options options;
            options.set(option, "maybe");
            Check(formats.convert(sample.format, "raw", sample.bytes, options).failure->code == "invalid_options", "malformed option accepted");
        }
    }
    const auto& bytes = formats.samples().front().bytes;
    registry::Options options;
    options.set("quality", "5");
    Check(formats.convert("mp2", "raw", bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 3 * 1152 * 4;
    Check(bool(formats.convert("mp2", "raw", bytes, {}, limits)), "registry model limit boundary");
    limits.maximumModelBytes -= 4;
    Check(formats.convert("mp2", "raw", bytes, {}, limits).failure->code == "sample_limit", "registry model limit ignored");
    limits = {};
    limits.maximumItems = 2;
    Check(formats.convert("mp2", "raw", bytes, {}, limits).failure->code == "frame_limit", "registry item limit ignored");
    limits = {};
    limits.maximumSourceBytes = 8;
    Check(formats.convert("mp2", "raw", bytes, {}, limits).failure->code == "source_limit", "registry source limit ignored");
}

int Corpus(const fs::path& root) {
    TemporaryDirectory directory;
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.is_regular_file() && !entry.is_symlink() && entry.path().extension() != ".pcm") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    int bad = 0;
    for (const auto& path : files) {
        const auto bytes = ReadFile(path);
        mpa::Settings settings;
        auto decoded = mpa::Decode(bytes, settings);
        std::string note;
        if (decoded.error == mpa::Error::crc_mismatch) {
            settings.verifyCrc = false;
            decoded = mpa::Decode(bytes, settings);
            note = "[crc_mismatch; verify_crc=false] ";
        } else if (decoded.error == mpa::Error::truncated) {
            settings.allowTruncatedTail = true;
            decoded = mpa::Decode(bytes, settings);
            note = "[truncated; allow_truncated_tail=true] ";
        }
        std::printf("%s: %s", path.lexically_relative(root).c_str(), note.c_str());
        if (!decoded) {
            std::printf("%s at %llu\n", Name(decoded.error).c_str(), static_cast<unsigned long long>(decoded.byteOffset));
            continue;
        }
        const auto& r = decoded.report;
        std::printf("L%u v%u %u Hz %u ch %u-%u kbps, %llu frames, crc %llu/%llu bad, ancillary %llu, tags %u/%u/%u, lead %llu, zeros %llu, tail %llu", r.layer,
            r.version, decoded.audio.sampleRate, decoded.audio.channels, r.minimumBitrateKbps, r.maximumBitrateKbps, static_cast<unsigned long long>(r.mpegFrames),
            static_cast<unsigned long long>(r.crcMismatches), static_cast<unsigned long long>(r.protectedFrames), static_cast<unsigned long long>(r.ancillaryFrames),
            r.id3v2Tags, r.id3v1Tags, r.apeTags, static_cast<unsigned long long>(r.leadingBytes), static_cast<unsigned long long>(r.trailingZeroBytes),
            static_cast<unsigned long long>(r.truncatedTailBytes));
        const auto show = [&](const char* name, const Buffer& raw, std::span<const std::int32_t> samples) {
            // FFmpeg starts at the first pair of frames with equal modes: compare from there.
            const std::size_t frame = (r.layer == 1 ? 384u : 1152u) * decoded.audio.channels, count = raw.size() / 2;
            std::size_t skipped = 0;
            if (count < samples.size() && (samples.size() - count) % frame == 0) skipped = samples.size() - count;
            // Skipped frames leave its filter bank empty, so the next frame differs as well.
            const std::size_t warm = skipped ? std::min(frame, count) : 0;
            const auto c = Compare(Buffer(raw.begin() + static_cast<std::ptrdiff_t>(warm * 2), raw.end()), samples.subspan(skipped + warm));
            const bool same = count + skipped == samples.size() && (c.snr >= 70 || c.worst <= 2);
            bad += !same;
            std::printf("; %s %s %zu/%zu samples, %.1f dB, worst %d", name, same ? "agrees" : "DIFFERS", count, samples.size(), c.snr, c.worst);
        };
        try {
            if (r.mpegFrames < 4) { // too short for FFmpeg's probe: play the file four times
                const auto four = Join({bytes, bytes, bytes, bytes});
                settings.allowTruncatedTail = false;
                const auto repeated = mpa::Decode(four, settings);
                Check(bool(repeated), "tagged and too short for FFmpeg's probe");
                show("FFmpeg (x4)", FfmpegDecode(four, r.layer, directory.path), repeated.audio.samples);
            } else {
                show("FFmpeg", FfmpegDecode(bytes, r.layer, directory.path), decoded.audio.samples);
            }
            auto reference = path;
            reference.replace_extension(".pcm");
            if (fs::exists(reference)) { // the ISO decoder pads its output file
                auto raw = ReadFile(reference);
                if (raw.size() > decoded.audio.samples.size() * 2) raw.resize(decoded.audio.samples.size() * 2);
                show("reference", raw, decoded.audio.samples);
            }
        } catch (const std::exception& error) {
            std::printf("; %s", error.what());
        }
        std::printf("\n");
    }
    return bad ? 1 : 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(mpa::revision).c_str());
            return 0;
        }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--corpus")) return Corpus(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--emit")) {
            FrameSpec s;
            s.layer = std::strcmp(argv[2], "1") ? 2 : 1;
            s.rateIndex = 1; s.bitrateIndex = 3; s.crc = true;
            WriteFile(argv[3], Stream(s, 4, 2026));
            return 0;
        }
        SilenceIsExact();
        GeneratedStreams();
        EncodedByFfmpeg();
        Tags();
        Rejections();
        Truncation();
        Mutations();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    if (HasFfmpeg()) std::printf("FFmpeg oracle: %u streams, lowest SNR %.1f dB, worst difference %d\n", oracleStreams, worstSnr, worstDifference);
    else std::printf("FFmpeg is not installed: the independent decoder comparison was skipped\n");
    std::printf("MPEG audio Layer I/II checks passed: %u\n", checks);
    return 0;
}
