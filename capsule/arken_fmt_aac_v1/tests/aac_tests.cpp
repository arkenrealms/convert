// Self-contained checks: round trips, every rejection, limits, truncation, mutation, registry.
#include "arken_fmt_aac_v1/aac.hpp"
#include "arken_fmt_mp4_v1/mp4.hpp"
#include <cmath>
#include <cstdio>
#include <random>
#include <stdexcept>

namespace {
namespace aac = arken::fmt::aac;
namespace mp4 = arken::fmt::mp4;
namespace registry = arken::file_conversion::v1::registry;
using arken::audio::v1::Audio;
using Data = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Audio Tone(std::uint32_t rate, std::uint32_t channels, std::uint64_t frames, std::uint32_t bits = 16) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames;
    const double scale = std::ldexp(1.0, static_cast<int>(bits) - 1);
    for (std::uint64_t i = 0; i < frames; ++i)
        for (std::uint32_t c = 0; c < channels; ++c)
            audio.samples.push_back(static_cast<std::int32_t>(std::floor(scale * 0.4 * std::sin(6.283185307179586 * (0.01 + 0.007 * c) * static_cast<double>(i)))));
    return audio;
}
// Signal to noise ratio of `decoded` from frame `offset` against `source`, at 16 bits.
double Snr(const Audio& source, const Audio& decoded, std::uint64_t offset = 0) {
    double signal = 0, noise = 0;
    const double scale = std::ldexp(1.0, 16 - static_cast<int>(source.bitsPerSample));
    for (std::size_t i = 0; i < source.samples.size(); ++i) {
        const double s = source.samples[i] * scale, d = decoded.samples.at(static_cast<std::size_t>(offset * source.channels) + i);
        signal += s * s;
        noise += (s - d) * (s - d);
    }
    return 10 * std::log10(signal / (noise + 1e-9));
}
bool Consistent(const aac::DecodeResult& r) {
    if (!r) return !r.code.empty() && !r.message.empty() && r.audio.samples.empty();
    return r.audio.frames > 0 && r.audio.channels >= 1 && r.audio.channels <= 8 && r.audio.bitsPerSample == 16
        && r.audio.samples.size() == r.audio.frames * r.audio.channels;
}
void ExpectCode(const aac::DecodeResult& r, std::string_view code, const std::string& what) {
    Check(!r && r.code == code && Consistent(r), what + ": expected " + std::string(code) + ", got '" + r.code + "' " + r.message);
}
Data Text(std::string_view text) {
    Data out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
Data operator+(Data a, const Data& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
std::vector<Data> AdtsFrames(const Data& stream) {
    std::vector<Data> frames;
    for (std::size_t at = 0; at < stream.size();) {
        const auto n = ((std::to_integer<std::size_t>(stream.at(at + 3)) & 3) << 11) | (std::to_integer<std::size_t>(stream.at(at + 4)) << 3)
            | (std::to_integer<std::size_t>(stream.at(at + 5)) >> 5);
        frames.emplace_back(stream.begin() + static_cast<std::ptrdiff_t>(at), stream.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
    }
    return frames;
}
// M4A around the payload of ADTS frames with a chosen configuration.
Data Mux(const Data& stream, const Data& config, std::uint32_t delay = 0, std::uint32_t padding = 0, std::uint32_t entry = mp4::Tag("mp4a"), std::uint8_t object = 0x40) {
    const auto frames = AdtsFrames(stream);
    std::vector<mp4::Packet> packets;
    for (const auto& frame : frames) packets.push_back({mp4::Bytes(frame).subspan(7), 1024});
    mp4::MuxTrack track;
    track.sampleEntry = entry;
    track.config = mp4::MakeEsds(config, 0, 0, 0, object);
    track.channels = 1;
    track.sampleRate = track.timescale = 8000;
    track.encoderDelay = delay;
    track.padding = padding;
    return mp4::MuxM4a(track, packets).bytes;
}

void RoundTrips() {
    for (const std::uint32_t rate : {8000u, 11025u, 12000u, 16000u, 22050u, 24000u, 32000u, 44100u, 48000u, 64000u, 88200u, 96000u})
        for (const std::uint32_t channels : {1u, 2u}) {
            const auto what = std::to_string(rate) + "/" + std::to_string(channels);
            const auto source = Tone(rate, channels, 5000 + rate / 100);
            const auto file = aac::Encode(source, aac::Target::m4a);
            Check(bool(file), what + ": " + file.message);
            const auto back = aac::DecodeMp4(file.bytes);
            Check(bool(back) && back.audio.sampleRate == rate && back.audio.channels == channels && !back.audio.channelMask, what + ": M4A decode " + back.message);
            Check(back.audio.frames == source.frames, what + ": M4A length");
            Check(Snr(source, back.audio) > 30, what + ": M4A SNR " + std::to_string(Snr(source, back.audio)));
            Check(back.report.leadingFramesTrimmed == file.report.encoderDelay && back.report.trailingFramesTrimmed == file.report.padding, what + ": trims");
            Check(!back.report.encoderDelayUnknown && back.report.profile == "AAC-LC", what + ": report");
            const auto stream = aac::Encode(source, aac::Target::adts);
            Check(bool(stream) && aac::SniffAdts(stream.bytes) && !aac::SniffAdts(file.bytes), what + ": ADTS encode and sniff");
            const auto raw = aac::DecodeAdts(stream.bytes);
            Check(bool(raw) && raw.audio.frames == stream.report.packets * 1024 && raw.report.encoderDelayUnknown, what + ": ADTS decode " + raw.message);
            Check(Snr(source, raw.audio, stream.report.encoderDelay) > 30, what + ": ADTS SNR");
            Check(aac::Encode(source, aac::Target::m4a).bytes == file.bytes && aac::DecodeMp4(file.bytes).audio.samples == back.audio.samples, what + ": determinism");
        }
    // Exact lengths around the frame size, including one frame.
    for (const std::uint64_t frames : {1ull, 2ull, 1023ull, 1024ull, 1025ull, 2047ull, 2048ull, 2049ull, 10240ull}) {
        const auto file = aac::Encode(Tone(44100, 2, frames), aac::Target::m4a);
        Check(bool(file), "short file");
        Check(aac::DecodeMp4(file.bytes).audio.frames == frames, "length " + std::to_string(frames));
    }
    // Source depths.
    for (const std::uint32_t bits : {8u, 12u, 16u, 20u, 24u, 32u}) {
        const auto source = Tone(48000, 2, 9000, bits);
        const auto file = aac::Encode(source, aac::Target::m4a, {192, {}});
        Check(bool(file) && file.report.roundedTo16Bit == (bits > 16), "depth " + std::to_string(bits));
        Check(Snr(source, aac::DecodeMp4(file.bytes).audio) > 30, "depth SNR " + std::to_string(bits));
    }
    // Quality controls.
    const auto source = Tone(44100, 2, 44100);
    std::size_t last = 0;
    for (const std::uint32_t rate : {32u, 64u, 128u, 256u, 512u}) {
        const auto file = aac::Encode(source, aac::Target::adts, {rate, {}});
        Check(bool(file) && file.bytes.size() > last, "bitrate " + std::to_string(rate) + " " + file.message);
        if (rate <= 256) Check(std::abs(double(file.report.bitrate) - rate * 1000.0) < rate * 150.0, "bitrate kept " + std::to_string(file.report.bitrate));
        last = file.bytes.size();
    }
    for (std::uint32_t vbr = 1; vbr <= 5; ++vbr)
        for (const std::uint32_t rate : {8000u, 16000u, 44100u, 96000u})
            for (const std::uint32_t channels : {1u, 2u}) {
                const auto tone = Tone(rate, channels, 8000);
                const auto file = aac::Encode(tone, aac::Target::m4a, {{}, vbr});
                Check(bool(file) && aac::DecodeMp4(file.bytes).audio.frames == 8000, "vbr " + std::to_string(vbr) + " at " + std::to_string(rate) + ": " + file.message);
            }
}

void EncoderRejections() {
    const auto expect = [](const Audio& audio, const aac::EncodeOptions& options, std::string_view code, const aac::Limits& limits = {}) {
        for (const auto target : {aac::Target::adts, aac::Target::m4a}) {
            const auto r = aac::Encode(audio, target, options, limits);
            Check(!r && r.code == code && !r.message.empty() && r.bytes.empty(), "encoder: expected " + std::string(code) + ", got '" + r.code + "'");
        }
    };
    const auto good = Tone(8000, 1, 3000);
    for (const std::uint32_t rate : {0u, 1u, 7350u, 7999u, 44099u, 176400u, 192000u}) {
        auto audio = good;
        audio.sampleRate = rate;
        expect(audio, {}, "sample_rate_unsupported");
    }
    auto odd = good;
    odd.sampleRate = 44000;
    Check(aac::Encode(odd, aac::Target::m4a).message.find("sample_rate") != std::string::npos, "the failure names the option");
    expect(Tone(48000, 3, 100), {}, "channel_limit");
    auto broken = good;
    broken.samples.pop_back();
    expect(broken, {}, "invalid_audio");
    broken = good;
    broken.samples[7] = 32768;
    expect(broken, {}, "invalid_audio");
    broken = good;
    broken.frames = 0; broken.samples.clear();
    expect(broken, {}, "invalid_audio");
    broken = good;
    broken.bitsPerSample = 33;
    expect(broken, {}, "invalid_audio");
    expect(good, {64, 3}, "invalid_options");
    expect(good, {{}, 0}, "invalid_options");
    expect(good, {{}, 6}, "invalid_options");
    expect(good, {7, {}}, "invalid_options");
    expect(good, {1153, {}}, "invalid_options");
    expect(good, {49, {}}, "bitrate_unavailable"); // 6 bits * 8000 Hz = 48 kbit/s
    Check(bool(aac::Encode(good, aac::Target::adts, {48, {}})), "bitrate at the limit");
    expect(Tone(96000, 2, 3000), {8, {}}, "bitrate_unavailable");
    aac::Limits limits;
    limits.maximumItems = 5;
    expect(good, {}, "sample_limit", limits);
    limits = {};
    const auto size = aac::Encode(good, aac::Target::m4a).bytes.size();
    limits.maximumOutputBytes = size;
    Check(bool(aac::Encode(good, aac::Target::m4a, {}, limits)), "output limit reached");
    limits.maximumOutputBytes = size - 1;
    Check(aac::Encode(good, aac::Target::m4a, {}, limits).code == "output_limit", "output limit exceeded");
}

void Adts() {
    const auto stream = aac::Encode(Tone(8000, 1, 6000), aac::Target::adts, {24, {}}).bytes;
    const auto plain = aac::DecodeAdts(stream);
    Check(bool(plain), "plain stream");
    const auto same = [&](const Data& file, std::uint32_t tags, const std::string& what) {
        const auto r = aac::DecodeAdts(file);
        Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.tagsDropped == tags, what + ": " + r.message);
    };
    const Data id3 = Text("ID3") + Data{std::byte{4}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{2}} + Data(130, std::byte{0xff});
    Data id3v1 = Text("TAG") + Data(125, std::byte{' '});
    Data ape = Text("APETAGEX") + Data(24);
    ape[8] = std::byte{0xd0}; ape[9] = std::byte{7}; ape[12] = std::byte{32}; // empty tag: footer only
    same(id3 + stream, 1, "ID3v2");
    Check(aac::SniffAdts(id3 + stream), "sniff behind ID3v2");
    same(id3 + id3 + stream, 2, "two ID3v2");
    same(stream + id3v1, 1, "ID3v1");
    same(stream + ape, 1, "APE");
    same(stream + ape + id3v1, 2, "APE and ID3v1");
    same(stream + Data(300), 0, "zero padding");
    auto frames = AdtsFrames(stream);
    Check(frames.size() > 6, "enough frames");
    Data middle;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (i == 3) middle = middle + id3;
        middle = middle + frames[i];
    }
    same(middle, 1, "ID3v2 between frames");

    ExpectCode(aac::DecodeAdts({}), "wrong_magic", "empty");
    ExpectCode(aac::DecodeAdts(Text("ADIF") + Data(60)), "unsupported_adif", "ADIF");
    ExpectCode(aac::DecodeAdts(Data{std::byte{0x56}, std::byte{0xe0}} + Data(60)), "unsupported_latm", "LATM");
    ExpectCode(aac::DecodeAdts(Text("RIFFxxxxWAVE")), "wrong_magic", "other file");
    ExpectCode(aac::DecodeAdts(Data{std::byte{0xff}, std::byte{0xfb}} + Data(60)), "wrong_magic", "MP3");
    ExpectCode(aac::DecodeAdts(Data{std::byte{'I'}, std::byte{'D'}, std::byte{'3'}, std::byte{4}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}}), "truncated", "ID3v2 cut");
    auto bad = stream;
    bad[2] = (bad[2] & std::byte{0xc3}) | std::byte{13 << 2};
    ExpectCode(aac::DecodeAdts(bad), "invalid_header", "reserved rate");
    ExpectCode(aac::DecodeAdts(frames[0] + Data(20, std::byte{7}) + frames[1]), "lost_sync", "junk");
    const auto other = aac::Encode(Tone(16000, 1, 3000), aac::Target::adts, {24, {}}).bytes;
    ExpectCode(aac::DecodeAdts(stream + other), "format_change", "rate change");
    ExpectCode(aac::DecodeAdts(stream + aac::Encode(Tone(8000, 2, 3000), aac::Target::adts, {24, {}}).bytes), "format_change", "channel change");

    // skip_damaged.
    const aac::DecodeOptions skip{true, 1};
    auto r = aac::DecodeAdts(Data(20, std::byte{0xff}) + stream, skip);
    Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.skippedBytes == 20, "leading junk skipped");
    auto cut = stream;
    cut.resize(cut.size() - 3);
    ExpectCode(aac::DecodeAdts(cut), "truncated", "cut");
    r = aac::DecodeAdts(cut, skip);
    Check(bool(r) && r.audio.frames == plain.audio.frames - 1024 && r.report.skippedBytes == frames.back().size() - 3, "cut frame skipped");
    // A tag header whose size runs past the end is junk, not a reason to give up.
    const Data endless = Text("ID3") + Data{std::byte{4}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}} + Data(20, std::byte{1});
    ExpectCode(aac::DecodeAdts(stream + endless), "truncated", "endless ID3v2");
    for (const auto& file : {stream + endless, endless + stream}) {
        r = aac::DecodeAdts(file, skip);
        Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.skippedBytes == endless.size() && r.report.tagsDropped == 0, "endless ID3v2 skipped: " + r.message);
    }
    auto hurt = frames;
    for (std::size_t i = 7; i < hurt[4].size(); ++i) hurt[4][i] = std::byte{0xa5};
    Data damaged;
    for (const auto& frame : hurt) damaged = damaged + frame;
    ExpectCode(aac::DecodeAdts(damaged), "corrupt_stream", "damaged frame");
    Check(aac::DecodeAdts(damaged).message.find("frame 5 ") != std::string::npos, "the failure names the frame");
    r = aac::DecodeAdts(damaged, skip);
    Check(bool(r) && r.audio.frames == plain.audio.frames && r.report.damagedPackets == 1, "damaged frame concealed");

    // Labelled Main, SSR and LTP but plain LC.
    for (const unsigned profile : {0u, 2u, 3u}) {
        auto labelled = frames;
        Data file;
        for (auto& frame : labelled) {
            frame[2] = (frame[2] & std::byte{0x3f}) | static_cast<std::byte>(profile << 6);
            file = file + frame;
        }
        r = aac::DecodeAdts(file);
        Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.relabelledProfile, "label " + std::to_string(profile));
    }
    // Limits at the boundary.
    aac::Limits limits;
    limits.maximumTotalSamples = plain.audio.frames;
    Check(bool(aac::DecodeAdts(stream, {}, limits)), "sample limit reached");
    --limits.maximumTotalSamples;
    ExpectCode(aac::DecodeAdts(stream, {}, limits), "sample_limit", "sample limit exceeded");
    limits = {};
    limits.maximumItems = frames.size();
    Check(bool(aac::DecodeAdts(stream, {}, limits)), "item limit reached");
    --limits.maximumItems;
    ExpectCode(aac::DecodeAdts(stream, {}, limits), "sample_limit", "item limit exceeded");
    limits = {};
    limits.maximumSourceBytes = stream.size() - 1;
    ExpectCode(aac::DecodeAdts(stream, {}, limits), "source_limit", "source limit");

    // Every prefix: only a cut between two frames is a valid (shorter) stream.
    std::size_t boundary = 0, next = 0;
    for (std::size_t n = 1; n < stream.size(); ++n) {
        while (next < frames.size() && boundary < n) boundary += frames[next++].size();
        const auto part = aac::DecodeAdts(aac::Bytes(stream).first(n));
        Check(bool(part) == (boundary == n) && Consistent(part), "prefix " + std::to_string(n) + " " + part.code);
    }
}

void Mp4() {
    const auto source = Tone(8000, 1, 6000);
    const auto encoded = aac::Encode(source, aac::Target::adts, {24, {}});
    const auto& stream = encoded.bytes;
    const Data lc{std::byte{0x15}, std::byte{0x88}}; // AAC-LC, 8000 Hz, mono
    const auto plain = aac::DecodeAdts(stream);
    auto r = aac::DecodeMp4(Mux(stream, lc));
    Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.encoderDelayUnknown, "no edit list: " + r.message);
    r = aac::DecodeMp4(Mux(stream, lc, encoded.report.encoderDelay, encoded.report.padding));
    Check(bool(r) && r.audio.frames == 6000 && Snr(source, r.audio) > 25, "edit list");
    r = aac::DecodeMp4(Mux(stream, lc, 0, 0, mp4::Tag("mp4a"), 0x67));
    Check(bool(r) && r.audio.samples == plain.audio.samples, "MPEG-2 AAC object type");
    r = aac::DecodeMp4(Mux(stream, {std::byte{0x0d}, std::byte{0x88}}));
    Check(bool(r) && r.audio.samples == plain.audio.samples && r.report.relabelledProfile, "labelled Main: " + r.message);

    ExpectCode(aac::DecodeMp4(Mux(stream, lc, 0, 0, mp4::Tag("mp4a"), 0x6b)), "unsupported_codec", "MP3 in MP4");
    ExpectCode(aac::DecodeMp4(Mux(stream, lc, 0, 0, mp4::Tag("mp4a"), 0xa9)), "unsupported_codec", "DTS in MP4");
    const auto alac = aac::DecodeMp4(Mux(stream, lc, 0, 0, mp4::Tag("alac")));
    ExpectCode(alac, "unsupported_codec", "ALAC");
    Check(alac.message.find("alac") != std::string::npos, "the failure names the codec");
    ExpectCode(aac::DecodeMp4(Mux(stream, lc, 0, 0, mp4::Tag("enca"))), "encrypted", "encrypted");
    ExpectCode(aac::DecodeMp4(Mux(stream, {})), "missing_configuration", "no configuration");
    ExpectCode(aac::DecodeMp4(Mux(stream, {std::byte{0x15}})), "invalid_configuration", "cut configuration");
    ExpectCode(aac::DecodeMp4(Mux(stream, {std::byte{0x16}, std::byte{0x88}})), "invalid_configuration", "reserved rate");
    ExpectCode(aac::DecodeMp4(Mux(stream, {std::byte{0xf8}, std::byte{0x9b}, std::byte{0x10}})), "unsupported_profile", "ALS");
    ExpectCode(aac::DecodeMp4(Mux(stream, {std::byte{0xf9}, std::byte{0x56}, std::byte{0x20}})), "unsupported_profile", "xHE-AAC");
    ExpectCode(aac::DecodeMp4(Mux(stream, {std::byte{0x35}, std::byte{0x88}})), "unsupported_profile", "scalable");
    ExpectCode(aac::DecodeMp4(Mux(stream, lc), {false, 2}), "no_audio_track", "second track");
    ExpectCode(aac::DecodeMp4(stream), "wrong_magic", "ADTS as MP4");
    ExpectCode(aac::DecodeMp4({}), "truncated", "empty");

    const auto file = aac::Encode(source, aac::Target::m4a, {24, {}}).bytes;
    for (std::size_t n = 0; n < file.size(); ++n) {
        const auto part = aac::DecodeMp4(aac::Bytes(file).first(n));
        Check(!part && Consistent(part), "M4A prefix " + std::to_string(n));
    }
    aac::Limits limits;
    limits.maximumTotalSamples = encoded.report.packets * 1024;
    Check(bool(aac::DecodeMp4(file, {}, limits)), "M4A sample limit reached");
    --limits.maximumTotalSamples;
    ExpectCode(aac::DecodeMp4(file, {}, limits), "sample_limit", "M4A sample limit");
}

Data Word(std::uint32_t v) { return {std::byte(v >> 24), std::byte(v >> 16), std::byte(v >> 8), std::byte(v)}; }
Data Box(const char* type, const Data& body) { return Word(static_cast<std::uint32_t>(body.size() + 8)) + Text(type) + body; }
Data Full(const char* type, const Data& body) { return Box(type, Word(0) + body); }
// A hand-made file: AAC-LC, 8000 Hz, mono; `sizes` holds one common size or one size per sample.
// With `overlap` every sample is the start of the media data. Edits are {duration, media time}, movie timescale 1000.
Data Movie(const Data& media, const std::vector<std::uint32_t>& sizes, std::uint32_t samples, bool overlap,
           const std::vector<std::pair<std::uint32_t, std::uint32_t>>& edits, bool fragmented) {
    const auto entry = Data(6) + Data{std::byte{0}, std::byte{1}} + Data(8) + Word(0x10010) + Word(0) + Word(8000u << 16)
        + Box("esds", mp4::MakeEsds(Data{std::byte{0x15}, std::byte{0x88}}, 0, 0));
    Data list = Word(static_cast<std::uint32_t>(edits.size()));
    for (const auto& [duration, time] : edits) list = list + Word(duration) + Word(time) + Word(0x10000);
    const auto moov = [&](std::uint32_t start) {
        Data size = sizes.size() == 1 ? Word(sizes[0]) + Word(samples) : Word(0) + Word(samples), offset = Word(samples);
        for (std::uint32_t i = 0; i < samples; ++i) {
            const auto o = Word(start), n = Word(sizes.size() == 1 ? sizes[0] : sizes[i]);
            offset.insert(offset.end(), o.begin(), o.end());
            if (sizes.size() != 1) size.insert(size.end(), n.begin(), n.end());
            if (!overlap) start += sizes.size() == 1 ? sizes[0] : sizes[i];
        }
        const auto table = Box("stbl", Full("stsd", Word(1) + Box("mp4a", entry)) + Full("stts", Word(1) + Word(samples) + Word(1024))
            + Full("stsc", Word(1) + Word(1) + Word(1) + Word(1)) + Full("stsz", size) + Full("stco", offset));
        const auto minf = Box("minf", Full("smhd", Word(0)) + Box("dinf", Full("dref", Word(1) + Box("url ", Word(1)))) + table);
        const auto mdia = Box("mdia", Full("mdhd", Word(0) + Word(0) + Word(8000) + Word(0) + Word(0)) + Full("hdlr", Word(0) + Text("soun") + Data(13)) + minf);
        return Box("moov", Full("mvhd", Word(0) + Word(0) + Word(1000) + Word(0) + Data(80))
            + Box("trak", Box("tkhd", Word(7) + Word(0) + Word(0) + Word(1) + Data(68)) + (edits.empty() ? Data{} : Box("edts", Full("elst", list))) + mdia)
            + (fragmented ? Box("mvex", Full("trex", Word(1) + Word(1) + Data(12))) : Data{}));
    };
    const auto brand = Box("ftyp", Text("isom") + Word(0) + Text("isom"));
    return brand + moov(static_cast<std::uint32_t>(brand.size() + moov(0).size() + 8)) + Box("mdat", media);
}
void HandMade() {
    const auto stream = aac::Encode(Tone(8000, 1, 6000), aac::Target::adts, {24, {}}).bytes;
    const auto plain = aac::DecodeAdts(stream);
    Data media;
    std::vector<std::uint32_t> sizes;
    for (const auto& frame : AdtsFrames(stream)) {
        media.insert(media.end(), frame.begin() + 7, frame.end());
        sizes.push_back(static_cast<std::uint32_t>(frame.size() - 7));
    }
    const auto count = static_cast<std::uint32_t>(sizes.size());
    auto r = aac::DecodeMp4(Movie(media, sizes, count, false, {}, false));
    Check(bool(r) && r.audio.samples == plain.audio.samples, "hand-made file: " + r.message);
    // Two edits; in a fragmented file a duration of zero means "to the end".
    r = aac::DecodeMp4(Movie(media, sizes, count, false, {{100, 0}, {200, 2048}}, false));
    Check(bool(r) && r.audio.frames == 2400 && r.report.editsApplied == 2, "two edits: " + r.message);
    r = aac::DecodeMp4(Movie(media, sizes, count, false, {{100, 0}, {0, 2048}}, true));
    Check(bool(r) && r.audio.frames == 800 + plain.audio.frames - 2048 && r.report.editsApplied == 2, "open last edit: " + r.message);
    // Half a million samples that are all the same MiB: refused without reading it each time.
    const auto bomb = Movie(Data(1u << 20, std::byte{0xa5}), {1u << 20}, 500'000, true, {}, false);
    ExpectCode(aac::DecodeMp4(bomb), "corrupt_stream", "overlapping samples");
    ExpectCode(aac::DecodeMp4(bomb, {true, 1}), "no_samples", "overlapping samples, skipping");
}

void Mutations() {
    std::mt19937 random(20260101);
    const auto run = [&](const Data& file, bool container, unsigned rounds) {
        unsigned accepted = 0;
        for (unsigned i = 0; i < rounds; ++i) {
            auto copy = file;
            for (unsigned k = 1 + random() % 6; k; --k) {
                const auto at = random() % copy.size();
                switch (random() % 4) {
                case 0: copy[at] = static_cast<std::byte>(random()); break;
                case 1: copy[at] ^= static_cast<std::byte>(1u << (random() % 8)); break;
                case 2: copy.erase(copy.begin() + static_cast<std::ptrdiff_t>(at)); break;
                default: copy.insert(copy.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::byte>(random())); break;
                }
            }
            aac::Limits limits;
            limits.maximumTotalSamples = 1u << 20;
            const auto r = container ? aac::DecodeMp4(copy, {(i & 1) != 0, 1}, limits) : aac::DecodeAdts(copy, {(i & 1) != 0, 1}, limits);
            Check(Consistent(r), "mutation " + std::to_string(i));
            accepted += bool(r);
        }
        std::printf("mutations: %u of %u accepted\n", accepted, rounds);
    };
    for (const std::uint32_t channels : {1u, 2u}) {
        const auto source = Tone(22050, channels, 5000);
        run(aac::Encode(source, aac::Target::adts, {32, {}}).bytes, false, 4000);
        run(aac::Encode(source, aac::Target::m4a, {32, {}}).bytes, true, 4000);
    }
}

void Registry() {
    registry::Registry target;
    arken_fmt_aac_register(target);
    arken_fmt_mp4_register(target);
    Check(target.format("aac") && target.format("m4a") && target.format("mp4") && target.format("mov") && target.format("threegp"), "formats");
    Check(target.formatForFileName("A.AAC")->id == "aac" && target.formatForFileName("a.adts")->id == "aac", "extensions");
    unsigned own = 0;
    for (const auto& sample : target.samples()) {
        if (sample.name != "aac-lc-mono") continue;
        ++own;
        Check(target.format(sample.format)->sniff(sample.bytes), sample.format + ": sniff");
        for (const char* to : {"aac", "m4a"}) {
            const auto r = target.convert(sample.format, to, sample.bytes);
            Check(bool(r) && r.lossy && r.route == "decode:audio:encode", sample.format + " to " + to);
            Check(target.convert(sample.format, to, sample.bytes).bytes == r.bytes, "deterministic");
            Check(aac::SniffAdts(r.bytes) == (std::string_view(to) == "aac"), "output kind");
        }
        for (const auto& [name, value] : {std::pair{"skip_damaged", "true"}, {"bitrate_kbps", "32"}, {"vbr", "2"}}) {
            registry::Options options;
            options.set(name, value);
            Check(bool(target.convert(sample.format, "m4a", sample.bytes, options)), std::string("option ") + name);
        }
        for (const auto& [name, value] : {std::pair{"skip_damaged", "x"}, {"bitrate_kbps", "7"}, {"vbr", "6"}, {"unknown", "1"}}) {
            registry::Options options;
            options.set(name, value);
            const auto r = target.convert(sample.format, "m4a", sample.bytes, options);
            Check(!r && r.failure->code == "invalid_options", std::string("bad option ") + name);
        }
    }
    Check(own == 2, "samples");
    // The same bytes through every container id.
    const auto file = aac::Encode(Tone(8000, 1, 900), aac::Target::m4a, {16, {}}).bytes;
    for (const char* from : {"m4a", "mp4", "mov", "threegp"}) Check(bool(target.convert(from, "aac", file)), from);
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--version") { std::printf("%.*s\n", static_cast<int>(aac::revision.size()), aac::revision.data()); return 0; }
    try {
        RoundTrips();
        EncoderRejections();
        Adts();
        Mp4();
        HandMade();
        Mutations();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("%u checks passed\n", checks);
    return 0;
}
