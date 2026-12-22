#include "arken_fmt_avcontainers_v1/avcontainers.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>

// Self-contained checks over files built here: exact values, every rejection of the profile,
// truncation at every prefix, seeded mutations, limits and the registry route.
namespace {
namespace av = arken::fmt::avcontainers;
namespace registry = arken::file_conversion::v1::registry;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
using Data = std::vector<std::uint8_t>;
using Decode = av::Result (*)(std::span<const std::byte>, const av::Options&, const av::Limits&) noexcept;
Data Text(std::string_view text) { return Data(text.begin(), text.end()); }
void Append(Data& out, const Data& more) { out.insert(out.end(), more.begin(), more.end()); }
void Le(Data& out, std::uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) out.push_back(std::uint8_t(v >> (8 * i))); }
void Be(Data& out, std::uint32_t v, int bytes) { for (int i = bytes - 1; i >= 0; --i) out.push_back(std::uint8_t(v >> (8 * i))); }
av::Result Run(Decode decode, const Data& data, bool tolerate = false, std::uint32_t track = 1, const av::Limits& limits = {}) {
    // An exact heap copy lets AddressSanitizer see any read past the end.
    std::vector<std::byte> bytes(data.size());
    std::transform(data.begin(), data.end(), bytes.begin(), [](std::uint8_t b) { return std::byte{b}; });
    av::Options options;
    options.track = track;
    options.tolerateDamage = tolerate;
    return decode(bytes, options, limits);
}
std::string Field(const av::Result& result, std::string_view name) {
    for (const auto& [key, value] : result.report)
        if (key == name) return value;
    return {};
}
void Rejects(Decode decode, const Data& data, std::string_view code, const std::string& what, std::string_view text = {}, bool tolerate = false, std::uint32_t track = 1, const av::Limits& limits = {}) {
    const auto result = Run(decode, data, tolerate, track, limits);
    Check(result.code == code && result.audio.samples.empty() && !result.message.empty() && result.message.find(text) != std::string::npos,
        what + ": expected " + std::string(code) + ", got '" + result.code + "' " + result.message);
}
Data Accepts(const av::Result& result, const std::string& what) {
    Check(bool(result), what + ": " + result.code + " " + result.message);
    Check(result.audio.samples.size() == result.audio.frames * result.audio.channels && result.audio.frames, what + ": inconsistent audio");
    return {};
}

// --- AVI -------------------------------------------------------------------------------
Data Chunk(std::string_view id, const Data& body, bool pad = true) {
    Data out = Text(id);
    Le(out, std::uint32_t(body.size()), 4);
    Append(out, body);
    if (pad && (body.size() & 1)) out.push_back(0);
    return out;
}
Data List(std::string_view type, const std::vector<Data>& parts, std::string_view id = "LIST") {
    Data body = Text(type);
    for (const auto& part : parts) Append(body, part);
    return Chunk(id, body);
}
Data Wave(std::uint32_t tag, std::uint32_t channels, std::uint32_t rate, std::uint32_t align, std::uint32_t bits, const Data& extra = {}) {
    Data out;
    Le(out, tag, 2); Le(out, channels, 2); Le(out, rate, 4); Le(out, rate * align, 4); Le(out, align, 2); Le(out, bits, 2);
    Le(out, std::uint32_t(extra.size()), 2);
    Append(out, extra);
    return out;
}
Data Extensible(std::uint32_t tag, std::uint32_t valid, std::uint32_t mask) {
    Data extra;
    Le(extra, valid, 2); Le(extra, mask, 4); Le(extra, tag, 4);
    for (const int b : {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}) extra.push_back(std::uint8_t(b));
    return extra;
}
Data StreamList(std::string_view type, const Data& format) {
    Data header = Text(type);
    header.resize(56, 0);
    return List("strl", {Chunk("strh", header), Chunk("strf", format)});
}
Data VideoStream() {
    Data format(40, 0);
    format[4] = 16; format[8] = 16;
    std::copy_n("XVID", 4, format.begin() + 16);
    return StreamList("vids", format);
}
Data Avi(const std::vector<Data>& streams, const Data& moviBody, const Data& tail = {}) {
    std::vector<Data> header{Chunk("avih", Data(56, 0))};
    header.insert(header.end(), streams.begin(), streams.end());
    return List("AVI ", {List("hdrl", header), List("movi", {moviBody}), tail}, "RIFF");
}
Data Ramp(std::size_t bytes, std::uint8_t start = 0) {
    Data out(bytes);
    for (std::size_t i = 0; i < bytes; ++i) out[i] = std::uint8_t(start + i * 7);
    return out;
}
Data Join(std::initializer_list<Data> parts) {
    Data out;
    for (const auto& part : parts) Append(out, part);
    return out;
}
Data MpegFrame(int layer, std::uint8_t mode = 0xc0) { // silent, 48 kHz MPEG-1, lowest bitrate
    const std::uint8_t second = layer == 1 ? 0xff : layer == 2 ? 0xfd : 0xfb;
    Data frame(layer == 1 ? 32 : 96, 0);
    frame[0] = 0xff; frame[1] = second; frame[2] = 0x14; frame[3] = mode;
    return frame;
}
void AviFiles() {
    const auto one = Ramp(8), two = Ramp(12, 90);
    const auto wave = StreamList("auds", Wave(1, 2, 22050, 4, 16));
    // Video first, audio in a 'rec ' group, unknown chunks, an odd chunk with and without padding.
    const Data body = Join({Chunk("00dc", Ramp(5)), Chunk("01wb", one), List("rec ", {Chunk("00dc", Ramp(3), false), Chunk("01wb", two)}), Chunk("JUNK", Ramp(6))});
    const auto file = Avi({VideoStream(), wave}, body);
    auto result = Run(av::DecodeAvi, file);
    Accepts(result, "avi pcm16");
    Check(result.audio.frames == 5 && result.audio.channels == 2 && result.audio.sampleRate == 22050 && result.audio.samples[0] == 0x0700
        && Field(result, "video_streams_ignored") == "1" && Field(result, "avi_index") == "absent", "avi pcm16 values");
    for (std::size_t cut = 0; cut < file.size(); ++cut) {
        const Data part(file.begin(), file.begin() + std::ptrdiff_t(cut));
        const auto strict = Run(av::DecodeAvi, part);
        // A file whose last bytes are unused and whose header overstates by at most 8 is accepted.
        Check(!strict || cut + 8 >= file.size(), "avi cut at " + std::to_string(cut) + " accepted");
        const auto tolerant = Run(av::DecodeAvi, part, true);
        Check(tolerant || !tolerant.message.empty(), "avi tolerant cut");
    }
    // OpenDML: a second RIFF segment continues the track.
    Data extended = file;
    Append(extended, List("AVIX", {List("movi", {Chunk("01wb", one)})}, "RIFF"));
    result = Run(av::DecodeAvi, extended);
    Accepts(result, "avix");
    Check(result.audio.frames == 7 && Field(result, "riff_segments") == "2", "avix frames");
    // The index bridges a damaged gap; without it the gap is damage.
    const Data gap = Join({Chunk("01wb", one), Data(10, 0xee), Chunk("01wb", two)});
    Data index;
    for (const auto& [offset, size] : {std::pair<std::uint32_t, std::uint32_t>{4, 8}, {4 + 16 + 10, 12}}) {
        Append(index, Text("01wb"));
        Le(index, 0x10, 4); Le(index, offset, 4); Le(index, size, 4);
    }
    result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, gap, Chunk("idx1", index)));
    Accepts(result, "index bridges a gap");
    Check(result.audio.frames == 5 && Field(result, "avi_index") == "repaired", "index bridges a gap: values");
    Rejects(av::DecodeAvi, Avi({VideoStream(), wave}, gap), "corrupt_stream", "gap without index", "tolerate_damage");
    result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, gap), true);
    Check(result && result.audio.frames == 5 && Field(result, "damaged_places") == "1" && Field(result, "skipped_container_bytes") == "10", "gap tolerated");
    // A partial index must not hide chunks that only the scan finds beside the damage.
    const Data beyond = Join({gap, Chunk("01wb", two)});
    Rejects(av::DecodeAvi, Avi({VideoStream(), wave}, beyond, Chunk("idx1", index)), "corrupt_stream", "partial index with damage");
    result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, beyond, Chunk("idx1", index)), true);
    Check(result && result.audio.frames == 8 && Field(result, "avi_index") == "incomplete" && Field(result, "damaged_places") == "1", "partial index with damage tolerated");
    // Missing padding before a header whose size byte is itself a letter or digit.
    for (const std::size_t size : {0x30u, 0x40u, 0x44u, 0x64u}) {
        result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, Join({Chunk("00dc", Ramp(5), false), Chunk("01wb", Ramp(size)), Chunk("01wb", one)})));
        Check(result && result.audio.frames == size / 4 + 2, "missing padding before a chunk of " + std::to_string(size) + " bytes: " + result.message);
    }
    // An index that names the same chunk twice, or points outside, is ignored.
    auto twice = index;
    std::copy_n(twice.begin(), 16, twice.begin() + 16);
    result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, Join({Chunk("01wb", one), Chunk("01wb", two)}), Chunk("idx1", twice)));
    Check(result && result.audio.frames == 5 && Field(result, "avi_index") == "ignored", "repeated index entry");
    // Unfinalised recording: zero sizes.
    auto open = Avi({wave}, Chunk("00wb", one));
    std::fill_n(open.begin() + 4, 4, std::uint8_t(0));
    constexpr std::string_view tag = "movi";
    const auto movi = std::search(open.begin(), open.end(), tag.begin(), tag.end());
    std::fill_n(movi - 4, 4, std::uint8_t(0));
    Rejects(av::DecodeAvi, open, "truncated", "open recording");
    result = Run(av::DecodeAvi, open, true);
    Check(result && result.audio.frames == 2, "open recording tolerated");

    // Sample formats.
    const auto pcm = [&](const Data& format, const Data& bytes) { return Run(av::DecodeAvi, Avi({StreamList("auds", format)}, Chunk("00wb", bytes))); };
    result = pcm(Wave(1, 1, 8000, 1, 8), {0, 128, 255});
    Check(result && result.audio.bitsPerSample == 8 && result.audio.samples == std::vector<std::int32_t>{-128, 0, 127}, "8-bit");
    result = pcm(Wave(1, 1, 8000, 3, 24), {0, 0, 0x80, 0xff, 0xff, 0x7f});
    Check(result && result.audio.samples == std::vector<std::int32_t>{-8388608, 8388607}, "24-bit");
    result = pcm(Wave(1, 1, 8000, 4, 32), {0, 0, 0, 0x80, 1, 0, 0, 0});
    Check(result && result.audio.samples == std::vector<std::int32_t>{-2147483647 - 1, 1}, "32-bit");
    result = pcm(Wave(0xfffe, 2, 48000, 8, 32, Extensible(1, 24, 3)), {0, 1, 0, 0x80, 0, 0, 0, 0});
    Check(result && result.audio.bitsPerSample == 24 && result.audio.channelMask == 3u && result.audio.samples == std::vector<std::int32_t>{-8388607, 0}, "24 bits in 32");
    result = pcm(Wave(0xfffe, 2, 48000, 8, 32, Extensible(1, 24, 3)), {1, 1, 0, 0x80, 0, 0, 0, 0});
    Check(result && result.audio.bitsPerSample == 32, "used padding keeps the container depth");
    result = pcm(Wave(0xfffe, 2, 48000, 4, 16, Extensible(1, 16, 0)), Ramp(8));
    Check(result && result.audio.channelMask == 0u, "a declared zero mask is kept");
    result = pcm(Wave(6, 1, 8000, 1, 8), {0xd5, 0x55, 0xaa, 0x2a});
    Check(result && result.audio.samples == std::vector<std::int32_t>{8, -8, 32256, -32256}, "A-law");
    result = pcm(Wave(7, 1, 8000, 1, 8), {0xff, 0x7f, 0x80, 0x00});
    Check(result && result.audio.samples == std::vector<std::int32_t>{0, 0, 32124, -32124}, "mu-law");
    result = pcm(Wave(0x11, 1, 8000, 8, 4, {9, 0}), {100, 0, 0, 0, 0x08, 0, 0, 0x70});
    Check(result && result.audio.frames == 9 && result.audio.samples[0] == 100 && result.audio.samples[1] == 100 && result.audio.samples[8] == 111, "IMA ADPCM");
    result = pcm(Wave(2, 1, 8000, 8, 4), {0, 16, 0, 5, 0, 7, 0, 0x1f});
    Check(result && result.audio.samples == std::vector<std::int32_t>{7, 5, 21, 5}, "Microsoft ADPCM");
    result = pcm(Wave(1, 2, 8000, 4, 16), Ramp(6));
    Check(result && result.audio.frames == 1 && Field(result, "trailing_partial_bytes") == "2", "partial frame counted");
    for (const int layer : {1, 2, 3}) {
        result = pcm(Wave(layer == 3 ? 0x55 : 0x50, 1, 48000, 1, 0), Join({Ramp(30), MpegFrame(layer), MpegFrame(layer), MpegFrame(layer)}));
        Check(result && result.audio.frames == (layer == 1 ? 1152u : 3456u) && result.audio.bitsPerSample == 16 && Field(result, "leading_partial_bytes") == "30", "MPEG layer " + std::to_string(layer) + result.message);
    }
    // Rejections.
    const auto rejects = [&](const Data& format, const Data& bytes, std::string_view code, std::string_view text) {
        Rejects(av::DecodeAvi, Avi({StreamList("auds", format)}, Chunk("00wb", bytes)), code, std::string(text), text);
    };
    rejects(Wave(0x2000, 2, 48000, 1, 0), Ramp(8), "unsupported_codec", "AC-3 (tag 0x2000)");
    rejects(Wave(0x2001, 2, 48000, 1, 0), Ramp(8), "unsupported_codec", "DTS (tag 0x2001)");
    rejects(Wave(0xff, 2, 48000, 1, 0), Ramp(8), "unsupported_codec", "AAC (tag 0x00FF)");
    rejects(Wave(0x161, 2, 48000, 1, 0), Ramp(8), "unsupported_codec", "0x0161");
    rejects(Wave(3, 1, 48000, 4, 32), Ramp(8), "unsupported_codec", "IEEE float");
    rejects(Wave(0x1234, 1, 48000, 4, 32), Ramp(8), "unsupported_codec", "0x1234");
    rejects(Wave(1, 9, 48000, 18, 16), Ramp(36), "channel_limit", "");
    rejects(Wave(1, 0, 48000, 2, 16), Ramp(8), "channel_limit", "");
    rejects(Wave(1, 1, 0, 2, 16), Ramp(8), "sample_rate_limit", "");
    rejects(Wave(1, 1, 8000, 2, 16), {}, "no_audio_data", "");
    rejects(Wave(0x11, 2, 8000, 4, 4), Ramp(8), "invalid_header", "block size");
    rejects(Wave(0x11, 1, 8000, 8, 4), {0, 0, 89, 0, 0, 0, 0, 0}, "corrupt_stream", "ADPCM");
    rejects(Wave(0x55, 1, 48000, 1, 0), Ramp(500), "corrupt_stream", "no valid MPEG");
    rejects(Wave(0x55, 1, 48000, 1, 0), Join({MpegFrame(3), MpegFrame(3), MpegFrame(2), MpegFrame(2), MpegFrame(2)}), "unsupported_variant", "changes");
    rejects(Wave(0x55, 1, 48000, 1, 0), Join({MpegFrame(3), MpegFrame(3), Ramp(20), MpegFrame(3), MpegFrame(3)}), "corrupt_stream", "between two frames");
    auto freeFormat = MpegFrame(3);
    freeFormat[2] = 0x04;
    rejects(Wave(0x55, 1, 48000, 1, 0), Join({freeFormat, freeFormat}), "unsupported_variant", "free-format");
    Rejects(av::DecodeAvi, Avi({VideoStream()}, Chunk("00dc", one)), "no_audio_stream", "video only");
    Rejects(av::DecodeAvi, Avi({StreamList("iavs", {})}, Chunk("00__", one)), "unsupported_codec", "DV type 1", "DV");
    Rejects(av::DecodeAvi, file, "track_not_found", "track 2", "1 audio track", false, 2);
    Rejects(av::DecodeAvi, Join({Text("RIFF"), {16, 0, 0, 0}, Text("WAVEfmt ")}), "wrong_magic", "WAVE");
    Rejects(av::DecodeAvi, Avi({}, Chunk("00wb", one)), "invalid_header", "no streams");
    Rejects(av::DecodeAvi, Avi(std::vector<Data>(101, wave), Chunk("00wb", one)), "stream_limit", "101 streams");
    // Limits at their boundaries.
    av::Limits limits;
    limits.maximumTotalSamples = 10;
    Check(bool(Run(av::DecodeAvi, file, false, 1, limits)), "sample limit too strict");
    limits.maximumTotalSamples = 9;
    Rejects(av::DecodeAvi, file, "sample_limit", "sample limit", {}, false, 1, limits);
    limits = {};
    limits.maximumSourceBytes = file.size();
    Check(bool(Run(av::DecodeAvi, file, false, 1, limits)), "source limit too strict");
    --limits.maximumSourceBytes;
    Rejects(av::DecodeAvi, file, "source_limit", "source limit", {}, false, 1, limits);
    limits = {};
    limits.maximumItems = 2;
    Check(bool(Run(av::DecodeAvi, file, false, 1, limits)), "item limit too strict");
    limits.maximumItems = 1;
    Rejects(av::DecodeAvi, file, "item_limit", "item limit", {}, false, 1, limits);
    limits = {};
    limits.maximumResyncBytes = 10;
    result = Run(av::DecodeAvi, Avi({VideoStream(), wave}, gap), true, 1, limits); // the next chunk is just out of reach
    Check(result && result.audio.frames == 2, "resynchronisation is not bounded");
}

// --- FLV -------------------------------------------------------------------------------
Data Tag(int type, const Data& body) {
    Data out{std::uint8_t(type)};
    Be(out, std::uint32_t(body.size()), 3); Be(out, 0, 4); Be(out, 0, 3);
    Append(out, body);
    Be(out, std::uint32_t(body.size() + 11), 4);
    return out;
}
Data Flv(const std::vector<Data>& tags) {
    Data out = Text("FLV\x01\x05");
    Be(out, 9, 4); Be(out, 0, 4);
    for (const auto& tag : tags) Append(out, tag);
    return out;
}
Data Sound(int flags, const Data& body) { return Tag(8, Join({{std::uint8_t(flags)}, body})); }
void FlvFiles() {
    const auto file = Flv({Tag(18, Ramp(9)), Tag(9, {0x12, 1, 2}), Sound(0x3f, Ramp(8)), Tag(9, {0x22, 1}), Sound(0x3f, Ramp(4))});
    auto result = Run(av::DecodeFlv, file);
    Check(result && result.audio.frames == 3 && result.audio.sampleRate == 44100 && Field(result, "video_tags_ignored") == "2"
        && Field(result, "script_tags_ignored") == "1" && Field(result, "ignored_video") == "Sorenson H.263", "flv pcm " + result.message);
    for (std::size_t cut = 0; cut < file.size(); ++cut) {
        const Data part(file.begin(), file.begin() + std::ptrdiff_t(cut));
        const auto strict = Run(av::DecodeFlv, part);
        Check(!strict || strict.audio.frames < 3, "flv cut at " + std::to_string(cut)); // a cut between tags is a shorter file
        (void)Run(av::DecodeFlv, part, true);
    }
    result = Run(av::DecodeFlv, Flv({Sound(0x20, Join({MpegFrame(3), Ramp(0)})), Sound(0xe2, MpegFrame(3))}));
    Check(result && result.audio.frames == 2304 && result.audio.sampleRate == 48000, "flv mp3 in formats 2 and 14");
    result = Run(av::DecodeFlv, Flv({Sound(0x02, {0x34, 0x12})}));
    Check(result && result.audio.samples == std::vector<std::int32_t>{0x1234} && result.audio.sampleRate == 5512, "flv format 0");
    result = Run(av::DecodeFlv, Flv({Sound(0x3a, Ramp(4)), Join({Data(7, 0xee), Sound(0x3a, Ramp(4))})}), true);
    Check(result && result.audio.frames == 4 && Field(result, "damaged_places") == "1", "flv resynchronisation");
    // Many gaps give one total, not one report entry each.
    const auto gapped = Join({Data(7, 0xee), Sound(0x3a, Ramp(4))});
    result = Run(av::DecodeFlv, Flv({Sound(0x3a, Ramp(4)), gapped, gapped, gapped}), true);
    Check(result && Field(result, "skipped_container_bytes") == "21" && Field(result, "damaged_places") == "3", "flv gaps are totalled");
    for (const auto& [flags, text] : {std::pair<int, const char*>{0xaf, "AAC (sound format 10)"}, {0x6a, "Nellymoser (sound format 6)"}, {0x4a, "sound format 4"}, {0x5a, "sound format 5"}, {0xb2, "Speex"}, {0xc0, "sound format 12"}})
        Rejects(av::DecodeFlv, Flv({Sound(flags, Ramp(8))}), "unsupported_codec", text, text);
    Rejects(av::DecodeFlv, Flv({Sound(0x90, Text("Opus1234"))}), "unsupported_codec", "enhanced", "Opus");
    Rejects(av::DecodeFlv, Flv({Sound(0x3a, Ramp(4)), Sound(0x3b, Ramp(4))}), "unsupported_variant", "flv format change");
    Rejects(av::DecodeFlv, Flv({Tag(0x28, Ramp(4))}), "encrypted", "encrypted flv");
    Rejects(av::DecodeFlv, Flv({Tag(9, {0x17})}), "no_audio_stream", "flv video only");
    Rejects(av::DecodeFlv, Text("FLX\x01\x05\0\0\0\x09"), "wrong_magic", "flv magic");
    auto version = file;
    version[3] = 2;
    Rejects(av::DecodeFlv, version, "unsupported_variant", "flv version");
}

// --- MPEG transport and program streams --------------------------------------------------
std::uint32_t Crc(const Data& data) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : data)
        for (int bit = 7; bit >= 0; --bit) crc = (crc << 1) ^ ((((crc >> 31) ^ (std::uint32_t(b) >> bit)) & 1u) ? 0x04c11db7u : 0u);
    return crc;
}
struct TsWriter {
    Data out;
    std::vector<unsigned> counters = std::vector<unsigned>(8192, 0);
    std::size_t prefix = 0, suffix = 0;
    void packet(std::uint32_t pid, bool start, const Data& payload, unsigned scrambling = 0) {
        out.insert(out.end(), prefix, 0x11);
        out.push_back(0x47);
        Be(out, (start ? 0x4000u : 0u) | pid, 2);
        const std::size_t room = 184 - payload.size();
        out.push_back(std::uint8_t((scrambling << 6) | (room ? 0x30u : 0x10u) | (counters[pid]++ & 15u)));
        if (room) {
            out.push_back(std::uint8_t(room - 1));
            if (room > 1) out.push_back(0);
            if (room > 2) out.insert(out.end(), room - 2, 0xff);
        }
        Append(out, payload);
        out.insert(out.end(), suffix, 0x22);
    }
    void split(std::uint32_t pid, const Data& data, unsigned scrambling = 0) {
        for (std::size_t at = 0; at < data.size(); at += 184)
            packet(pid, at == 0, Data(data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(std::min(data.size(), at + 184))), scrambling);
    }
    void section(std::uint32_t pid, Data body) {
        body[1] = 0xb0;
        body[2] = std::uint8_t(body.size() - 3 + 4);
        const auto crc = Crc(body);
        Be(body, crc, 4);
        split(pid, Join({{0}, body}));
    }
    void tables(const std::vector<std::pair<int, std::uint32_t>>& streams, const Data& info = {}, const Data& programInfo = {}) {
        section(0, {0, 0, 0, 0, 1, 0xc1, 0, 0, 0, 0, 0xe0, 0x10, 0, 1, 0xe1, 0x00});
        Data pmt{2, 0, 0, 0, 1, 0xc1, 0, 0, 0xe2, 0x00, 0xf0, std::uint8_t(programInfo.size())};
        Append(pmt, programInfo);
        for (const auto& [type, pid] : streams) {
            pmt.push_back(std::uint8_t(type));
            Be(pmt, 0xe000u | pid, 2); Be(pmt, 0xf000u | std::uint32_t(info.size()), 2);
            Append(pmt, info);
        }
        section(0x100, pmt);
    }
};
Data PesPacket(std::uint8_t id, const Data& payload) {
    Data out{0, 0, 1, id};
    Be(out, std::uint32_t(payload.size() + 8), 2);
    Append(out, {0x80, 0x80, 5, 0x21, 0, 1, 0, 1});
    Append(out, payload);
    return out;
}
Data TsFile(std::size_t prefix, std::size_t suffix) {
    TsWriter w;
    w.prefix = prefix;
    w.suffix = suffix;
    w.tables({{0x02, 0x200}, {0x0f, 0x203}, {0x03, 0x201}}, Join({{0x0a, 4}, Text("eng"), {0}}));
    for (int i = 0; i < 3; ++i) {
        w.split(0x200, PesPacket(0xe0, Ramp(300)));
        w.split(0x201, PesPacket(0xc0, Join({MpegFrame(2), MpegFrame(2), MpegFrame(2)})));
    }
    return w.out;
}
void TransportStreams() {
    for (const auto& [prefix, suffix] : {std::pair<std::size_t, std::size_t>{0, 0}, {4, 0}, {0, 16}}) {
        const auto file = TsFile(prefix, suffix);
        const auto result = Run(av::DecodeMpegTs, file, false, 2);
        Accepts(result, "ts with prefix " + std::to_string(prefix));
        Check(result.audio.frames == 9 * 1152 && Field(result, "packet_bytes") == std::to_string(188 + prefix + suffix) && Field(result, "audio_tracks") == "2"
            && Field(result, "audio_codec").find("eng") != std::string::npos, "ts facts");
        const std::size_t size = 188 + prefix + suffix;
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto part = Run(av::DecodeMpegTs, Data(file.begin(), file.begin() + std::ptrdiff_t(cut)), false, 2);
            Check(!part || cut % size == 0 || (suffix && cut % size >= 188), // the parity bytes hold no audio
                 "ts cut at " + std::to_string(cut) + " accepted");
            if (part) Check(part.audio.frames % (3 * 1152) == 0 && (part.audio.frames < 9 * 1152 || (suffix && cut + suffix >= file.size())), "ts packet-boundary cut gives partial PES audio");
        }
        registry::Registry formats;
        arken_fmt_avcontainers_register(formats);
        Check(formats.format("mpegts")->sniff(std::as_bytes(std::span(file))), "sniff of " + std::to_string(size) + "-byte packets");
        // Start of a capture in the middle of a packet.
        const auto late = Run(av::DecodeMpegTs, Data(file.begin() + 100, file.end()), false, 2);
        Check(!late && late.code == "no_program_map", "ts without its only PAT: " + late.code);
    }
    const auto file = TsFile(0, 0);
    Rejects(av::DecodeMpegTs, file, "unsupported_codec", "ts aac", "stream type 0x0F");
    const auto audioPacket = [&](std::size_t nth) {
        for (std::size_t p = 0; p < file.size(); p += 188)
            if (file[p + 2] == 0x01 && (file[p + 1] & 0x1f) == 2 && !nth--) return p;
        throw std::runtime_error("no such packet");
    };
    // A lost packet, a repeated packet, a transport error, scrambling and lost synchronisation.
    auto lost = file;
    const auto second = std::ptrdiff_t(audioPacket(2));
    lost.erase(lost.begin() + second, lost.begin() + second + 188);
    Rejects(av::DecodeMpegTs, lost, "corrupt_stream", "lost packet", "continuity", false, 2);
    auto result = Run(av::DecodeMpegTs, lost, true, 2);
    Check(result && Field(result, "continuity_breaks") == "1" && result.audio.frames < 9 * 1152, "lost packet tolerated");
    auto repeated = file;
    const Data copy(file.begin() + second, file.begin() + second + 188);
    repeated.insert(repeated.begin() + second, copy.begin(), copy.end());
    result = Run(av::DecodeMpegTs, repeated, false, 2);
    Check(result && result.audio.frames == 9 * 1152 && Field(result, "repeated_packets_ignored") == "1", "repeated packet");
    auto marked = file;
    marked[std::size_t(second) + 1] |= 0x80;
    Rejects(av::DecodeMpegTs, marked, "corrupt_stream", "transport error", {}, false, 2);
    auto scrambled = file;
    scrambled[std::size_t(second) + 3] |= 0x80;
    Rejects(av::DecodeMpegTs, scrambled, "encrypted", "scrambled", {}, false, 2);
    auto shifted = file;
    shifted.insert(shifted.begin() + second, 50, 0x00);
    Rejects(av::DecodeMpegTs, shifted, "corrupt_stream", "shifted", "synchronisation", false, 2);
    result = Run(av::DecodeMpegTs, shifted, true, 2);
    Check(result && result.audio.frames == 9 * 1152 && Field(result, "skipped_container_bytes") == "50", "shifted tolerated");
    auto badCrc = file;
    badCrc[187] ^= 1; // the PAT checksum
    Rejects(av::DecodeMpegTs, badCrc, "no_program_map", "damaged PAT", {}, false, 2);
    // Descriptors name private audio; an undeclared PES stream id 0xC0 is MPEG audio.
    TsWriter dvb;
    dvb.tables({{0x06, 0x201}}, {0x6a, 1, 0});
    dvb.split(0x201, PesPacket(0xbd, Ramp(100)));
    Rejects(av::DecodeMpegTs, dvb.out, "unsupported_codec", "DVB AC-3", "AC-3 (stream type 0x06");
    TsWriter undeclared;
    undeclared.tables({{0x06, 0x201}});
    undeclared.split(0x201, PesPacket(0xc0, Join({MpegFrame(2), MpegFrame(2)})));
    result = Run(av::DecodeMpegTs, undeclared.out);
    Check(result && result.audio.frames == 2304 && Field(result, "audio_found_in_private_data") == "1", "undeclared MPEG audio");
    TsWriter lpcm;
    lpcm.tables({{0x80, 0x201}}, {}, Join({{5, 4}, Text("HDMV")}));
    lpcm.split(0x201, PesPacket(0xbd, {0, 8, 0x31, 0x40, 0x12, 0x34, 0x80, 0x00, 0xff, 0xff, 0x7f, 0xff}));
    result = Run(av::DecodeMpegTs, lpcm.out);
    Check(result && result.audio.samples == std::vector<std::int32_t>{0x1234, -32768, -1, 32767}, "Blu-ray LPCM " + result.message);
    Rejects(av::DecodeMpegTs, Ramp(2000), "wrong_magic", "not a transport stream");
    TsWriter videoOnly;
    videoOnly.tables({{0x1b, 0x200}, {0x80, 0x204}});
    videoOnly.split(0x200, PesPacket(0xe0, Ramp(300)));
    Rejects(av::DecodeMpegTs, videoOnly.out, "no_audio_stream", "video only");
}
Data Pack(bool mpeg2) {
    if (mpeg2) return {0, 0, 1, 0xba, 0x44, 0, 4, 0, 4, 1, 0x01, 0x89, 0xc3, 0xfa, 0xff, 0xff};
    return {0, 0, 1, 0xba, 0x21, 0, 1, 0, 1, 0x80, 1, 1};
}
Data Mpeg1Packet(std::uint8_t id, const Data& payload) {
    Data out{0, 0, 1, id};
    Be(out, std::uint32_t(payload.size() + 9), 2);
    Append(out, {0xff, 0xff, 0x60, 0x20, 0x21, 0, 1, 0, 1});
    Append(out, payload);
    return out;
}
const Data endCode{0, 0, 1, 0xb9};
void ProgramStreams() {
    const Data frames = Join({MpegFrame(2), MpegFrame(2)});
    const Data half(frames.begin(), frames.begin() + 50), rest(frames.begin() + 50, frames.end());
    for (const bool mpeg2 : {false, true}) {
        const auto packet = mpeg2 ? PesPacket : Mpeg1Packet;
        const auto file = Join({Pack(mpeg2), Data{0, 0, 1, 0xbb, 0, 6, 0x80, 0, 1, 0, 0, 0}, packet(0xe0, Ramp(40)), packet(0xc0, half), Data(20, 0),
            Pack(mpeg2), Data{0, 0, 1, 0xbe, 0, 3, 0xff, 0xff, 0xff}, packet(0xc0, rest), packet(0xc1, frames), endCode});
        for (const std::uint32_t track : {1u, 2u}) {
            const auto result = Run(av::DecodeMpegPs, file, false, track);
            Check(result && result.audio.frames == 2304 && Field(result, "audio_tracks") == "2" && Field(result, "system_layer") == (mpeg2 ? "MPEG-2" : "MPEG-1"), "program stream " + result.message);
        }
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto part = Run(av::DecodeMpegPs, Data(file.begin(), file.begin() + std::ptrdiff_t(cut)));
            Check(!part || cut + 4 + 3 >= file.size() || part.audio.frames <= 2304, "ps cut");
        }
        auto damaged = file;
        damaged.insert(damaged.begin() + std::ptrdiff_t(Pack(mpeg2).size()), 9, 0x55);
        Rejects(av::DecodeMpegPs, damaged, "corrupt_stream", "ps garbage");
        const auto kept = Run(av::DecodeMpegPs, damaged, true);
        Check(kept && kept.audio.frames == 2304, "ps garbage tolerated");
    }
    for (const std::size_t zeros : {1u, 2u, 3u, 9u}) {
        const auto padded = Run(av::DecodeMpegPs, Join({Pack(true), PesPacket(0xc0, frames), Data(zeros, 0), Pack(true), PesPacket(0xc0, frames), endCode}));
        Check(padded && padded.audio.frames == 4608, "ps with " + std::to_string(zeros) + " zero bytes between packets");
    }
    const auto lpcm = [](std::uint8_t format, const Data& samples) {
        return Join({Pack(true), PesPacket(0xbd, Join({{0xa0, 1, 0, 4, 0, format, 0x80}, samples})), endCode});
    };
    auto result = Run(av::DecodeMpegPs, lpcm(0x01, {0x12, 0x34, 0x80, 0x00}));
    Check(result && result.audio.samples == std::vector<std::int32_t>{0x1234, -32768} && result.audio.sampleRate == 48000, "DVD LPCM 16");
    result = Run(av::DecodeMpegPs, lpcm(0x90, {0x12, 0x34, 0x80, 0x00, 0x56, 0x01}));
    Check(result && result.audio.bitsPerSample == 24 && result.audio.sampleRate == 96000 && result.audio.samples == std::vector<std::int32_t>{0x123456, -8388607}, "DVD LPCM 24");
    result = Run(av::DecodeMpegPs, lpcm(0x40, {0x12, 0x34, 0x80, 0x00, 0x51}));
    Check(result && result.audio.bitsPerSample == 20 && result.audio.samples == std::vector<std::int32_t>{0x12345, -524287}, "DVD LPCM 20");
    Rejects(av::DecodeMpegPs, lpcm(0xc0, Ramp(8)), "unsupported_variant", "reserved LPCM");
    for (const auto& [id, text] : {std::pair<int, const char*>{0x80, "AC-3 (private substream 0x80)"}, {0x88, "DTS"}, {0xb0, "TrueHD"}, {0xc0, "E-AC-3"}})
        Rejects(av::DecodeMpegPs, Join({Pack(true), PesPacket(0xbd, Join({{std::uint8_t(id), 1, 0, 1}, Ramp(20)})), endCode}), "unsupported_codec", text, text);
    auto scrambled = PesPacket(0xc0, frames);
    scrambled[6] |= 0x10;
    Rejects(av::DecodeMpegPs, Join({Pack(true), scrambled, endCode}), "encrypted", "scrambled ps");
    Rejects(av::DecodeMpegPs, Join({{0, 0, 1, 0xb3}, Ramp(50)}), "no_audio_stream", "video elementary stream");
    Rejects(av::DecodeMpegPs, Join({Pack(true), PesPacket(0xe0, Ramp(20)), endCode}), "no_audio_stream", "ps video only");
    Rejects(av::DecodeMpegPs, Join({Text("RIFF"), Data(4, 0), Text("CDXA"), Data(30, 0)}), "unsupported_variant", "CDXA");
    Rejects(av::DecodeMpegPs, Text("GIF89a......"), "wrong_magic", "ps magic");
}
void Mutations() {
    const auto adpcm = [](std::uint32_t tag) { return Avi({StreamList("auds", Wave(tag, 2, 8000, 32, 4))}, Join({Chunk("00wb", Data(64, 3)), Chunk("00wb", Data(50, 1))})); };
    const std::vector<std::pair<Decode, Data>> files = {
        {av::DecodeAvi, Avi({VideoStream(), StreamList("auds", Wave(0x55, 1, 48000, 1, 0))}, Join({Chunk("01wb", MpegFrame(3)), Chunk("00dc", Ramp(9)), Chunk("01wb", Join({MpegFrame(3), MpegFrame(3)}))}))},
        {av::DecodeAvi, adpcm(0x11)}, {av::DecodeAvi, adpcm(2)},
        {av::DecodeAvi, Avi({StreamList("auds", Wave(0xfffe, 2, 48000, 8, 32, Extensible(1, 24, 3)))}, Chunk("00wb", Ramp(64)))},
        {av::DecodeFlv, Flv({Tag(9, {0x12, 1, 2}), Sound(0x13, Data(40, 0x55)), Sound(0x13, Ramp(33)), Sound(0x13, Ramp(9))})},
        {av::DecodeFlv, Flv({Sound(0x22, Join({MpegFrame(2), MpegFrame(2)})), Sound(0x22, MpegFrame(2))})},
        {av::DecodeMpegTs, TsFile(0, 0)}, {av::DecodeMpegTs, TsFile(4, 0)},
        {av::DecodeMpegPs, Join({Pack(true), PesPacket(0xbd, Join({{0xa0, 1, 0, 4, 0, 0x81, 0x80}, Ramp(60)})), Pack(true), PesPacket(0xbd, Join({{0xa0, 1, 0, 4, 0, 0x81, 0x80}, Ramp(60)})), endCode})},
        {av::DecodeMpegPs, Join({Pack(false), Mpeg1Packet(0xc0, Join({MpegFrame(1), MpegFrame(1)})), Mpeg1Packet(0xc0, MpegFrame(1)), endCode})}};
    std::uint32_t seed = 20240601;
    const auto random = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    unsigned accepted = 0;
    for (const auto& [decode, original] : files)
        for (int round = 0; round < 3000; ++round) {
            auto data = original;
            for (std::uint32_t i = 0; i <= random() % 4; ++i) data[random() % data.size()] = random() & 1 ? std::uint8_t(random()) : std::uint8_t(random() & 1 ? 0xff : 0);
            if (random() % 8 == 0) data.resize(random() % data.size());
            const auto result = Run(decode, data, (round & 1) != 0, 1 + random() % 2);
            Check(result ? result.audio.frames && result.audio.samples.size() == result.audio.frames * result.audio.channels
                    && result.audio.channels <= 8 && result.audio.bitsPerSample >= 4 && result.audio.bitsPerSample <= 32
                : !result.message.empty() && result.audio.samples.empty(), "mutation gave an inconsistent result");
            if (result) {
                ++accepted;
                const std::int64_t high = (std::int64_t(1) << (result.audio.bitsPerSample - 1)) - 1;
                for (const auto s : result.audio.samples)
                    if (s > high || s < -high - 1) throw std::runtime_error("mutation gave an out-of-range sample");
            }
        }
    Check(accepted > 1000, "mutations never reached the decoders");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_avcontainers_register(formats);
    registry::Encoder encoder; // any audio encoder: raw frames, enough to see the model
    encoder.format = "avi"; encoder.model = "audio";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const auto s : registry::ModelAs<arken::audio::v1::Audio>(model).samples) out.bytes.push_back(std::byte(s & 0xff));
        return out;
    };
    formats.addEncoder(encoder);
    Check(formats.formats().size() == 4 && formats.samples().size() == 4, "registration count");
    for (const auto& [name, id] : {std::pair<const char*, const char*>{"A.AVI", "avi"}, {"b.flv", "flv"}, {"c.ts", "mpegts"}, {"d.m2ts", "mpegts"}, {"e.MTS", "mpegts"}, {"f.mpg", "mpegps"}, {"g.mpeg", "mpegps"}, {"VTS_01_1.VOB", "mpegps"}})
        Check(formats.formatForFileName(name) == formats.format(id), std::string("extension of ") + name);
    const std::vector<std::size_t> frames = {64, 64, 2304, 64};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& sample = formats.samples()[i];
        for (const auto& info : formats.formats()) Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniff of " + sample.format);
        const auto converted = formats.convert(sample.format, "avi", sample.bytes);
        Check(bool(converted) && converted.bytes.size() == frames[i], sample.format + " sample: " + (converted ? std::to_string(converted.bytes.size()) : converted.failure->message));
        Check(formats.convert(sample.format, "avi", sample.bytes).bytes == converted.bytes, "not deterministic");
        for (const auto& [name, value, ok] : {std::tuple<const char*, const char*, bool>{"track", "1", true}, {"track", "0", false}, {"track", "x", false}, {"tolerate_damage", "true", true}, {"tolerate_damage", "yes", false}, {"quality", "1", false}}) {
            registry::Options options;
            options.set(name, value);
            const auto attempt = formats.convert(sample.format, "avi", sample.bytes, options);
            Check(ok ? bool(attempt) : attempt.failure && attempt.failure->code == "invalid_options", std::string("option ") + name + "=" + value);
        }
        registry::Options options;
        options.set("track", "2");
        Check(formats.convert(sample.format, "avi", sample.bytes, options).failure->code == "track_not_found", "track 2");
        registry::Limits limits;
        limits.maximumModelBytes = 16;
        Check(formats.convert(sample.format, "avi", sample.bytes, {}, limits).failure->code == "sample_limit", "model limit");
        for (std::size_t cut = 1; cut < sample.bytes.size(); cut += 3)
            (void)formats.convert(sample.format, "avi", registry::Bytes(sample.bytes).first(cut));
    }
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(av::revision).c_str()); return 0; }
    unsigned failures = 0;
    for (const auto& [name, run] : {std::pair<const char*, void (*)()>{"avi", AviFiles}, {"flv", FlvFiles}, {"ts", TransportStreams}, {"ps", ProgramStreams}, {"mutations", Mutations}, {"registry", Registry}}) {
        try { run(); }
        catch (const std::exception& error) { ++failures; std::fprintf(stderr, "FAILED %s: %s\n", name, error.what()); }
    }
    if (failures) return 1;
    std::printf("AV container format checks passed: %u\n", checks);
    return 0;
}
