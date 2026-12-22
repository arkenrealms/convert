#include "arken_fmt_mp4_v1/mp4.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace mp4 = arken::fmt::mp4;
namespace registry = arken::file_conversion::v1::registry;
using mp4::Error;
using mp4::Tag;
using Data = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }

// --- a small box writer, independent of the capsule's muxer ---
struct B {
    Data d;
    B& u8(std::uint32_t v) { d.push_back(std::byte(v & 0xff)); return *this; }
    B& u16(std::uint32_t v) { return u8(v >> 8).u8(v); }
    B& u32(std::uint32_t v) { return u16(v >> 16).u16(v); }
    B& u64(std::uint64_t v) { return u32(static_cast<std::uint32_t>(v >> 32)).u32(static_cast<std::uint32_t>(v)); }
    B& zeros(std::size_t n) { d.resize(d.size() + n); return *this; }
    B& add(const Data& x) { d.insert(d.end(), x.begin(), x.end()); return *this; }
    B& text(const std::string& s) { for (const char c : s) u8(static_cast<unsigned char>(c)); return *this; }
    B& f64(double v) { std::uint64_t raw = 0; std::memcpy(&raw, &v, 8); return u64(raw); }
};
Data Box(std::uint32_t type, const Data& body, bool wide = false) {
    B b;
    if (wide) b.u32(1).u32(type).u64(body.size() + 16);
    else b.u32(static_cast<std::uint32_t>(body.size() + 8)).u32(type);
    return b.add(body).d;
}
Data Box(const char (&type)[5], const Data& body) { return Box(Tag(type), body); }
Data List(std::initializer_list<std::uint32_t> words) { B b; for (const auto w : words) b.u32(w); return b.d; }
Data Join(std::initializer_list<Data> parts) { B b; for (const auto& p : parts) b.add(p); return b.d; }

Data Sound(std::uint32_t codec, std::uint32_t channels, std::uint32_t bits, std::uint32_t rate, const Data& children = {}) {
    return Box(codec, B().zeros(6).u16(1).zeros(8).u16(channels).u16(bits).u32(0).u32(rate << 16).add(children).d);
}
Data SoundV1(std::uint32_t codec, std::uint32_t channels, std::uint32_t rate, std::uint32_t perPacket, std::uint32_t perFrame, const Data& children = {}) {
    return Box(codec, B().zeros(6).u16(1).u16(1).zeros(6).u16(channels).u16(16).u32(0xfffe0000).u32(rate << 16)
        .u32(perPacket).u32(channels ? perFrame / channels : 0).u32(perFrame).u32(2).add(children).d);
}
Data SoundV2(std::uint32_t channels, double rate, std::uint32_t bits, std::uint32_t flags, std::uint32_t bytesPerFrame, std::uint32_t perPacket = 1) {
    return Box("lpcm", B().zeros(6).u16(1).u16(2).zeros(6).u16(3).u16(16).u32(0xfffe0000).u32(0x10000)
        .u32(72).f64(rate).u32(channels).u32(0x7f000000).u32(bits).u32(flags).u32(bytesPerFrame).u32(perPacket).d);
}
struct File {
    std::uint32_t brand = Tag("qt  "), handler = Tag("soun"), timescale = 8000, movieScale = 8000, drefFlags = 1;
    Data entry, stts, stsc, sizes, offsets, edits, moovTail, ctts, stss, media;
    Data build() const {
        Data stbl = Join({Box("stsd", B().u32(0).u32(1).add(entry).d), stts, ctts, stss, stsc, sizes, offsets});
        const auto trak = Box("trak", Join({Box("tkhd", B().u32(1).zeros(8).u32(7).zeros(68).d), edits,
            Box("mdia", Join({Box("mdhd", B().u32(0).zeros(8).u32(timescale).u32(0).u16(0x55c4).u16(0).d),
                Box("hdlr", B().u32(0).u32(0).u32(handler).zeros(13).d),
                Box("minf", Join({Box("dinf", Box("dref", B().u32(0).u32(1).add(Box("url ", List({drefFlags}))).d)), Box("stbl", stbl)}))}))}));
        return Join({Box("ftyp", B().u32(brand).u32(0).u32(brand).d), Box("wide", {}), Box("mdat", media),
            Box("moov", Join({Box("mvhd", B().u32(0).zeros(8).u32(movieScale).u32(0).zeros(80).d), trak, moovTail}))});
    }
    static constexpr std::uint32_t mediaOffset = 20 + 8 + 8;
};
// One chunk, one frame per sample: the classic PCM table.
File Pcm(const Data& entry, const Data& media, std::uint32_t frames, std::uint32_t size) {
    File f;
    f.entry = entry; f.media = media;
    f.stts = Box("stts", List({0, 1, frames, 1}));
    f.stsc = Box("stsc", List({0, 1, 1, frames, 1}));
    f.sizes = Box("stsz", List({0, size, frames}));
    f.offsets = Box("stco", List({0, 1, File::mediaOffset}));
    return f;
}
Data Ramp(std::size_t bytes) { Data d(bytes); for (std::size_t i = 0; i < bytes; ++i) d[i] = std::byte((i * 37 + 11) & 0xff); return d; }

mp4::PcmResult Decode(const Data& file, const mp4::Limits& limits = {}) {
    const auto parsed = mp4::Parse(file, limits);
    mp4::PcmResult r;
    if (!parsed) { r.error = parsed.error; return r; }
    const auto* track = mp4::AudioTrack(parsed.movie);
    if (!track) { r.error = Error::no_audio_track; return r; }
    return mp4::DecodePcm(file, parsed.movie, *track, limits);
}
void Expect(const Data& file, const std::vector<std::int32_t>& samples, std::uint32_t bits, const std::string& what) {
    const auto r = Decode(file);
    Check(bool(r), what + ": " + std::string(mp4::ErrorCode(r.error)));
    Check(r.audio.samples == samples && r.audio.bitsPerSample == bits, what + ": samples differ");
}
void Fails(const Data& file, Error error, const std::string& what, const mp4::Limits& limits = {}) {
    const auto r = Decode(file, limits);
    Check(r.error == error, what + ": expected " + std::string(mp4::ErrorCode(error)) + ", got " + std::string(mp4::ErrorCode(r.error)));
    Check(r.audio.samples.empty(), what + ": partial audio returned");
}
Data Raw(std::initializer_list<int> values) { Data d; for (const int v : values) d.push_back(std::byte(v & 0xff)); return d; }

void Layouts() {
    const auto media = Raw({0x01, 0x80, 0xff, 0x7f, 0x34, 0x12, 0x00, 0x80, 0xff, 0xff, 0x00, 0x00});
    Expect(Pcm(Sound(Tag("sowt"), 1, 16, 8000), media, 6, 2).build(), {-32767, 32767, 0x1234, -32768, -1, 0}, 16, "sowt");
    Expect(Pcm(Sound(Tag("twos"), 2, 16, 8000), media, 3, 4).build(), {0x180, -129, 0x3412, 0x80, -1, 0}, 16, "twos");
    // Classic writers store a sample size of 1; the sound description decides.
    Expect(Pcm(Sound(Tag("twos"), 2, 16, 8000), media, 3, 1).build(), {0x180, -129, 0x3412, 0x80, -1, 0}, 16, "stsz size 1");
    Expect(Pcm(Sound(Tag("raw "), 1, 8, 8000), media, 3, 1).build(), {-127, 0, 127}, 8, "raw 8");
    Expect(Pcm(Sound(Tag("NONE"), 1, 16, 8000), media, 2, 2).build(), {0x180, -129}, 16, "NONE 16");
    Expect(Pcm(Sound(Tag("sowt"), 1, 8, 8000), media, 3, 1).build(), {1, -128, -1}, 8, "sowt 8");
    Expect(Pcm(Sound(Tag("in24"), 1, 16, 8000), media, 4, 3).build(), {0x0180ff, 0x7f3412, 0x0080ff, -65536}, 24, "in24 big-endian");
    const auto enda = Box("wave", Join({Box("frma", List({Tag("in24")})), Box("enda", Raw({0, 1})), Box(0u, {})}));
    Expect(Pcm(SoundV1(Tag("in24"), 1, 8000, 1, 3, enda), media, 4, 3).build(), {-32767, 0x12347f, -32768, 0x0000ff}, 24, "in24 little-endian");
    Expect(Pcm(Sound(Tag("in32"), 1, 16, 8000), media, 3, 4).build(), {0x0180ff7f, 0x34120080, -65536}, 32, "in32");
    Expect(Pcm(Sound(Tag("42ni"), 1, 16, 8000), media, 1, 3).build(), {-32767}, 24, "42ni");
    // lpcm: 20 significant bits in 24, aligned high and low, unsigned, big-endian.
    const auto twenty = Raw({0x10, 0x32, 0x54, 0xf0, 0xff, 0xff});
    Expect(Pcm(SoundV2(1, 96000, 20, 4 | 0x10, 3), twenty, 2, 3).build(), {0x54321, -1}, 20, "lpcm 20 aligned high");
    Expect(Pcm(SoundV2(1, 96000, 20, 4, 3), Raw({0x21, 0x43, 0x05, 0xff, 0xff, 0x0f}), 2, 3).build(), {0x54321, -1}, 20, "lpcm 20 aligned low");
    Expect(Pcm(SoundV2(1, 44100, 8, 8, 1), Raw({0, 128, 255}), 3, 1).build(), {-128, 0, 127}, 8, "lpcm unsigned 8");
    Expect(Pcm(SoundV2(2, 44100, 16, 2 | 4 | 8, 4), Raw({0x12, 0x34, 0x80, 0}), 1, 4).build(), {0x1234, -32768}, 16, "lpcm big-endian");
    const auto rate = Decode(Pcm(SoundV2(1, 96000, 16, 4 | 8, 2), media, 6, 2).build());
    Check(rate && rate.audio.sampleRate == 96000, "version 2 sample rate");
    Expect(Pcm(Sound(Tag("ulaw"), 1, 16, 8000), Raw({0x00, 0x80, 0xff, 0x7f, 0xf0, 0x4e}), 6, 1).build(), {-32124, 32124, 0, 0, 120, -988}, 16, "ulaw");
    Expect(Pcm(Sound(Tag("alaw"), 1, 16, 8000), Raw({0xd5, 0x55, 0x2a, 0xaa}), 4, 1).build(), {8, -8, -32256, 32256}, 16, "alaw");
    const auto pcmC = [](int flags, int bits) { return Box("pcmC", Raw({0, 0, 0, 0, flags, bits})); };
    Expect(Pcm(Sound(Tag("ipcm"), 1, 16, 8000, pcmC(1, 16)), media, 6, 2).build(), {-32767, 32767, 0x1234, -32768, -1, 0}, 16, "ipcm little-endian");
    Expect(Pcm(Sound(Tag("ipcm"), 1, 16, 8000, pcmC(0, 24)), media, 4, 3).build(), {0x0180ff, 0x7f3412, 0x0080ff, -65536}, 24, "ipcm big-endian");
    const auto fixed = Decode(Pcm(Sound(Tag("ipcm"), 1, 16, 8000, pcmC(0, 32)), media, 4, 3).build());
    Check(fixed && fixed.audio.bitsPerSample == 24 && fixed.report.sampleSizeCorrected, "ipcm with a wrong pcmC");

    Fails(Pcm(Sound(Tag("fl32"), 1, 32, 8000), media, 3, 4).build(), Error::unsupported_float, "fl32");
    Fails(Pcm(Sound(Tag("fl64"), 1, 64, 8000), media, 1, 8).build(), Error::unsupported_float, "fl64");
    Fails(Pcm(SoundV2(1, 44100, 32, 1 | 8, 4), media, 3, 4).build(), Error::unsupported_float, "float lpcm");
    Fails(Pcm(Sound(Tag("fpcm"), 1, 16, 8000, pcmC(1, 32)), media, 3, 4).build(), Error::unsupported_float, "fpcm");
    Fails(Pcm(SoundV2(2, 44100, 16, 4 | 8 | 0x20, 4), media, 3, 4).build(), Error::unsupported_pcm, "planar lpcm");
    Fails(Pcm(Sound(Tag("sowt"), 1, 12, 8000), media, 3, 2).build(), Error::unsupported_pcm, "12-bit sowt");
    Fails(Pcm(Sound(Tag("ipcm"), 1, 16, 8000), media, 3, 2).build(), Error::unsupported_pcm, "ipcm without pcmC");
    Fails(Pcm(Sound(Tag("mp4a"), 2, 16, 8000), media, 3, 4).build(), Error::unsupported_codec, "mp4a");
    Fails(Pcm(Sound(Tag("sowt"), 0, 16, 8000), media, 3, 2).build(), Error::channel_limit, "no channels");
    Fails(Pcm(Sound(Tag("sowt"), 9, 8, 8000), Ramp(18), 2, 9).build(), Error::channel_limit, "nine channels");
    Fails(Pcm(Sound(Tag("enca"), 1, 16, 8000, Box("sinf", Box("frma", List({Tag("sowt")})))), media, 3, 2).build(), Error::encrypted, "enca");
    // A sample rate of zero falls back to the media timescale.
    Check(Decode(Pcm(Sound(Tag("sowt"), 1, 16, 0), media, 6, 2).build()).audio.sampleRate == 8000, "timescale fallback");
}

void Channels() {
    const auto media = Raw({1, 2, 3, 4, 5, 6, 11, 12, 13, 14, 15, 16});
    const auto chan = [](std::uint32_t tag, std::uint32_t bitmap, std::initializer_list<std::uint32_t> labels = {}) {
        B b; b.u32(0).u32(tag).u32(bitmap).u32(static_cast<std::uint32_t>(labels.size()));
        for (const auto label : labels) b.u32(label).zeros(16);
        return Box("chan", b.d);
    };
    const auto run = [&](const Data& box) { return Decode(Pcm(Sound(Tag("sowt"), 6, 8, 8000, box), media, 2, 6).build()); };
    auto r = run(chan(0x10000, 0x3f));
    Check(r && r.audio.channelMask == 0x3fu && !r.report.channelsReordered, "bitmap layout");
    r = run(chan((124u << 16) | 6, 0)); // C L R Ls Rs LFE
    Check(r && r.audio.channelMask == 0x3fu && r.report.channelsReordered
        && r.audio.samples == std::vector<std::int32_t>({2, 3, 1, 6, 4, 5, 12, 13, 11, 16, 14, 15}), "MPEG 5.1 D reordering");
    r = run(chan(0, 0, {1, 2, 5, 6, 3, 4}));
    Check(r && r.audio.samples[2] == 5 && r.audio.samples[3] == 6 && r.audio.samples[4] == 3, "described layout");
    r = run(chan((200u << 16) | 6, 0));
    Check(r && !r.audio.channelMask && r.report.channelLayoutIgnored, "unknown layout tag not reported");
    r = run(chan(0, 0, {1, 1, 2, 3, 4, 5}));
    Check(r && !r.audio.channelMask && r.report.channelLayoutIgnored, "duplicate labels not reported");
    r = run({});
    Check(r && !r.audio.channelMask && !r.report.channelLayoutIgnored, "no layout");
}

void Tables() {
    // Compressed-style table: variable sizes over three chunks, two stsc runs, ctts, stss.
    const auto media = Ramp(100);
    File f;
    f.handler = Tag("vide"); f.media = media;
    f.entry = Box("avc1", B().zeros(6).u16(1).zeros(16).u16(64).u16(48).zeros(50).add(Box("avcC", Raw({1, 2, 3}))).d);
    f.stts = Box("stts", List({0, 3, 2, 10, 0, 99, 5, 20}));
    f.ctts = Box("ctts", List({0x01000000, 2, 3, 5, 4, 0xfffffffb}));
    f.stss = Box("stss", List({0, 2, 1, 5}));
    f.stsc = Box("stsc", List({0, 2, 1, 2, 1, 2, 3, 1}));
    f.sizes = Box("stsz", List({0, 0, 7, 3, 4, 5, 0, 7, 8, 9}));
    const std::uint32_t o = File::mediaOffset;
    f.offsets = Box("co64", List({0, 3, 0, o + 50, 0, o, 0, o + 20}));
    const auto verify = [&](const Data& file, const char* what) {
        const auto parsed = mp4::Parse(file);
        Check(bool(parsed) && parsed.movie.tracks.size() == 1, std::string(what) + ": parse");
        const auto& t = parsed.movie.tracks[0];
        Check(t.tableError == Error::none && t.sampleCount == 7 && t.kind == mp4::TrackKind::video && t.id == 7 && t.language == "und", std::string(what) + ": track");
        Check(t.entry()->width == 64 && t.entry()->height == 48 && t.entry()->codecConfig == Raw({1, 2, 3}), std::string(what) + ": entry");
        const std::uint64_t offsets[] = {50, 53, 0, 5, 5, 20, 28}, times[] = {0, 10, 20, 40, 60, 80, 100};
        const std::uint32_t sizes[] = {3, 4, 5, 0, 7, 8, 9};
        for (std::uint64_t i = 0; i < 7; ++i) {
            const auto s = mp4::SampleAt(t, i);
            Check(s && s->offset == offsets[i] + o && s->decodeTime == times[i] && s->size == sizes[i] && s->duration == (i < 2 ? 10u : 20u)
                && s->sync == (i == 0 || i == 4) && s->compositionOffset == (i < 3 ? 5 : -5), std::string(what) + ": sample " + std::to_string(i));
            const auto bytes = mp4::SampleBytes(file, t, i);
            Check(bytes && bytes->size() == sizes[i] && (bytes->empty() || (*bytes)[0] == media[offsets[i]]), std::string(what) + ": bytes");
        }
        Check(!mp4::SampleAt(t, 7) && !mp4::SampleBytes(file, t, 7) && t.mediaDuration == 120, std::string(what) + ": end");
    };
    verify(f.build(), "stsz");
    f.sizes = Box("stz2", B().u32(0).u32(8).u32(7).add(Raw({3, 4, 5, 0, 7, 8, 9})).d);
    verify(f.build(), "stz2 8");
    f.sizes = Box("stz2", B().u32(0).u32(4).u32(7).add(Raw({0x34, 0x50, 0x78, 0x90})).d);
    verify(f.build(), "stz2 4");
    f.sizes = Box("stz2", B().u32(0).u32(16).u32(7).u16(3).u16(4).u16(5).u16(0).u16(7).u16(8).u16(9).d);
    verify(f.build(), "stz2 16");
    Fails(f.build(), Error::no_audio_track, "video only");
    const auto skipped = mp4::Parse(f.build(), {}, {.audioTablesOnly = true});
    Check(skipped && skipped.movie.tracks[0].tableSkipped && skipped.movie.tracks[0].sampleCount == 0, "audioTablesOnly");

    const auto rejects = [&](const std::function<void(File&)>& change, Error error, const char* what) {
        File bad = f;
        change(bad);
        const auto parsed = mp4::Parse(bad.build());
        Check(bool(parsed) && parsed.movie.tracks[0].tableError == error && parsed.movie.tracks[0].runs.empty(), std::string("table accepted: ") + what
            + " " + std::string(mp4::ErrorCode(parsed ? parsed.movie.tracks[0].tableError : parsed.error)));
    };
    rejects([](File& x) { x.stts = Box("stts", List({0, 1, 6, 10})); }, Error::invalid_sample_table, "stts too short");
    rejects([](File& x) { x.stts = Box("stts", List({0, 100, 7, 10})); }, Error::invalid_sample_table, "stts count beyond box");
    rejects([](File& x) { x.stts = {}; }, Error::invalid_sample_table, "stts missing");
    rejects([](File& x) { x.stsc = Box("stsc", List({0, 1, 2, 7, 1})); }, Error::invalid_sample_table, "stsc does not start at 1");
    rejects([](File& x) { x.stsc = Box("stsc", List({0, 1, 1, 2, 1})); }, Error::invalid_sample_table, "chunks hold too few samples");
    rejects([](File& x) { x.stsc = Box("stsc", List({0, 1, 1, 7, 2})); }, Error::invalid_sample_table, "description index");
    rejects([](File& x) { x.stsc = Box("stsc", List({0, 2, 1, 1, 1, 1, 7, 1})); }, Error::invalid_sample_table, "stsc order");
    rejects([](File& x) { x.offsets = Box("stco", List({0, 3, 0, 0, 0xfffffff0})); }, Error::truncated, "offset beyond file");
    rejects([](File& x) { x.offsets = Box("co64", List({0, 3, 0, 0, 0, 0, 0xffffffff, 0xfffffffe})); }, Error::truncated, "64-bit offset overflow");
    rejects([](File& x) { x.sizes = Box("stz2", List({0, 5, 0})); }, Error::invalid_sample_table, "stz2 field size");
    rejects([](File& x) { x.timescale = 0; }, Error::invalid_box, "zero timescale");

    // Constant bit rate packets of classic version 1 descriptions: 64 frames in 34 bytes per channel.
    File ima = Pcm(SoundV1(Tag("ima4"), 2, 8000, 64, 68), Ramp(68 * 5), 320, 1);
    auto parsed = mp4::Parse(ima.build());
    Check(parsed && parsed.movie.tracks[0].sampleCount == 5 && mp4::SampleAt(parsed.movie.tracks[0], 4)->offset == o + 272
        && mp4::SampleAt(parsed.movie.tracks[0], 4)->size == 68 && parsed.movie.tracks[0].mediaDuration == 320, "ima4 packets");

    // A constant table of four billion samples is one record but must fit in the file.
    File bomb = Pcm(Sound(Tag("mp4a"), 1, 16, 8000), Ramp(10), 0xffffffff, 1);
    parsed = mp4::Parse(bomb.build());
    Check(parsed && parsed.movie.tracks[0].tableError == Error::truncated, "constant-size bomb");
    // Empty samples take no file space and are limited by count.
    File empty = Pcm(Sound(Tag("mp4a"), 1, 16, 8000), Ramp(10), 7, 1);
    empty.sizes = Box("stsz", List({0, 0, 7, 0, 0, 0, 0, 0, 0, 0}));
    mp4::Limits limits; limits.maximumSampleRuns = 6;
    Check(mp4::Parse(empty.build(), limits).error == Error::sample_limit, "empty sample limit");
    limits.maximumSampleRuns = 7;
    Check(bool(mp4::Parse(empty.build(), limits)), "empty samples at the limit");
}

void Containers() {
    const auto media = Raw({1, 0, 2, 0, 3, 0, 4, 0});
    const File f = Pcm(Sound(Tag("sowt"), 1, 16, 8000), media, 4, 2);
    const auto good = f.build();
    Expect(good, {1, 2, 3, 4}, 16, "baseline");
    const std::uint32_t moovSize = static_cast<std::uint32_t>(good.size()) - 36 - 8;
    const Data moov(good.end() - moovSize, good.end());
    // 64-bit mdat, last box of size 0, no ftyp, trailing terminator.
    auto wide = f; wide.offsets = Box("stco", List({0, 1, 16}));
    const auto wideFile = wide.build();
    const Data wideMoov(wideFile.end() - moovSize, wideFile.end());
    Expect(Join({Box(Tag("mdat"), media, true), wideMoov}), {1, 2, 3, 4}, 16, "64-bit box without ftyp");
    auto tail = f; tail.offsets = Box("stco", List({0, 1, moovSize + 8}));
    const auto tailFile = tail.build();
    const Data tailMoov(tailFile.end() - moovSize, tailFile.end());
    Expect(Join({tailMoov, List({0, Tag("mdat")}), media}), {1, 2, 3, 4}, 16, "mdat to end of file");
    Expect(Join({good, List({0})}), {1, 2, 3, 4}, 16, "zero terminator");
    Fails(Join({good, Raw({0, 0, 1})}), Error::truncated, "stray bytes");
    const auto parsed = mp4::Parse(Join({Box(Tag("mdat"), media, true), wideMoov}));
    Check(parsed.movie.quickTime && parsed.movie.majorBrand == 0, "quickTime flag");
    Expect(Join({good, moov}), {1, 2, 3, 4}, 16, "a second moov is ignored");
}

void Rejections() {
    const auto media = Raw({1, 0, 2, 0, 3, 0, 4, 0});
    File f = Pcm(Sound(Tag("sowt"), 1, 16, 8000), media, 4, 2);
    Fails({}, Error::truncated, "empty");
    Fails(Ramp(64), Error::not_iso_media, "noise");
    Fails(Box("ftyp", List({Tag("mp42"), 0})), Error::no_movie, "ftyp only");
    Fails(Join({Box("styp", List({Tag("msdh"), 0})), Box("moof", {})}), Error::no_movie, "media segment");
    Fails(Box("moov", Box("cmov", List({0, 0}))), Error::compressed_movie, "compressed movie");
    f.drefFlags = 0;
    Fails(f.build(), Error::external_data, "external data reference");
    f.drefFlags = 1;
    auto big = f; big.moovTail = Box("udta", Join({Box(Tag("\xa9nam"), Raw({0, 1, 0, 0, 65})), Box("meta", Ramp(20)), List({0})}));
    const auto parsed = mp4::Parse(big.build());
    Check(parsed && parsed.movie.tags == 1, "damaged metadata must not fail the movie");
    mp4::Limits limits; limits.maximumTotalSamples = 4;
    Check(bool(Decode(f.build(), limits)), "sample limit boundary");
    limits.maximumTotalSamples = 3;
    Fails(f.build(), Error::sample_limit, "sample limit", limits);
    limits = {}; limits.maximumSourceBytes = f.build().size();
    Check(bool(Decode(f.build(), limits)), "source limit boundary");
    --limits.maximumSourceBytes;
    Fails(f.build(), Error::source_limit, "source limit", limits);
    limits = {}; limits.maximumBoxes = 10;
    Fails(f.build(), Error::box_limit, "box limit", limits);
    limits = {}; limits.maximumTracks = 0;
    Fails(f.build(), Error::track_limit, "track limit", limits);
    // Nested containers of any depth are never followed.
    Data nest = Box("moov", {});
    for (int i = 0; i < 5000; ++i) nest = Box("moov", nest);
    Fails(nest, Error::invalid_box, "deep nesting");
    // Two sample descriptions in use: entry count 2, second chunk uses the second one.
    auto two = f;
    two.entry = Join({Sound(Tag("sowt"), 1, 16, 8000), Sound(Tag("twos"), 1, 16, 8000)});
    two.stsc = Box("stsc", List({0, 2, 1, 2, 1, 2, 2, 2}));
    two.offsets = Box("stco", List({0, 2, File::mediaOffset, File::mediaOffset + 4}));
    auto file = two.build();
    const auto stsd = std::string(reinterpret_cast<const char*>(file.data()), file.size()).find("stsd");
    file[stsd + 11] = std::byte{2};
    Fails(file, Error::multiple_descriptions, "two sample descriptions");
}

void Edits() {
    const auto media = Raw({0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    File f = Pcm(Sound(Tag("sowt"), 1, 8, 8000), media, 10, 1);
    f.movieScale = 4000;
    const auto elst = [](std::initializer_list<std::uint32_t> words) { return Box("edts", Box("elst", List(words))); };
    f.edits = elst({0, 1, 3, 2, 0x10000});
    auto r = Decode(f.build());
    Check(r && r.audio.samples == std::vector<std::int32_t>({2, 3, 4, 5, 6, 7}) && r.audio.frames == 6
        && r.report.leadingFramesTrimmed == 2 && r.report.trailingFramesTrimmed == 2, "single edit");
    f.edits = elst({0, 1, 100, 4, 0x10000});
    Expect(f.build(), {4, 5, 6, 7, 8, 9}, 8, "edit past the end");
    f.edits = elst({0, 2, 50, 0xffffffff, 0x10000, 5, 0, 0x10000});
    r = Decode(f.build());
    Check(r && r.audio.frames == 10 && r.report.emptyFrames == 100, "leading empty edit");
    f.edits = elst({0, 3, 1, 6, 0x10000, 1, 0xffffffff, 0x10000, 2, 0, 0x10000});
    r = Decode(f.build());
    Check(r && r.audio.samples == std::vector<std::int32_t>({6, 7, 0, 1, 2, 3}) && r.report.editsApplied == 2 && r.report.emptyFrames == 2, "two edits");
    f.edits = Box("edts", Box("elst", List({0x01000000, 1, 0, 2, 0, 1, 0x10000})));
    Expect(f.build(), {1, 2, 3, 4}, 8, "64-bit edit");
    f.edits = elst({0, 1, 5, 0, 0x20000});
    Fails(f.build(), Error::unsupported_edit_list, "double speed edit");
    f.edits = elst({0, 1, 5, 10, 0x10000});
    Fails(f.build(), Error::no_samples, "edit starts after the media");
    f.movieScale = 0; f.edits = elst({0, 1, 3, 2, 0x10000});
    Expect(f.build(), {2, 3, 4, 5, 6, 7, 8, 9}, 8, "edit without a movie timescale");
    f.movieScale = 4000;
    f.edits = elst({0, 9, 5, 0, 0x10000});
    Fails(f.build(), Error::invalid_box, "edit count beyond box");
    B many; many.u32(0).u32(100);
    for (int i = 0; i < 100; ++i) many.u32(5).u32(0).u32(0x10000);
    f.edits = Box("edts", Box("elst", many.d));
    mp4::Limits limits; limits.maximumTotalSamples = 999;
    Fails(f.build(), Error::unsupported_edit_list, "repeating edits exceed the limit", limits);
    limits.maximumTotalSamples = 1000;
    Check(Decode(f.build(), limits).audio.frames == 1000, "repeating edits at the limit");
}

void Fragments() {
    const auto media = Raw({1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0});
    File f = Pcm(Sound(Tag("sowt"), 1, 16, 8000), {}, 0, 0);
    f.stts = Box("stts", List({0, 0})); f.stsc = Box("stsc", List({0, 0})); f.offsets = Box("stco", List({0, 0}));
    f.moovTail = Box("mvex", Box("trex", List({0, 7, 1, 1, 2, 0x10000})));
    const auto init = f.build();
    const auto fragment = [&](std::uint32_t tfhdFlags, const Data& tfhdTail, const std::vector<Data>& truns, std::uint32_t track = 7) {
        B traf; traf.add(Box("tfhd", B().u32(tfhdFlags).u32(track).add(tfhdTail).d)).add(Box("tfdt", List({0, 0})));
        for (const auto& t : truns) traf.add(t);
        return Box("moof", Join({Box("mfhd", List({0, 1})), Box("traf", traf.d)}));
    };
    // Default-base-is-moof with a data offset, defaults from trex.
    auto moof = fragment(0x20000, {}, {Box("trun", List({1, 6, 0}))});
    const auto patched = [&](std::uint32_t offset) { return fragment(0x20000, {}, {Box("trun", List({1, 6, offset}))}); };
    moof = patched(static_cast<std::uint32_t>(moof.size()) + 8);
    const auto file = Join({init, moof, Box("mdat", media)});
    Expect(file, {1, 2, 3, 4, 5, 6}, 16, "fragment defaults");
    auto parsed = mp4::Parse(file);
    Check(parsed.movie.fragmented && parsed.movie.fragments == 1 && parsed.movie.tracks[0].runs.size() == 1 && !parsed.movie.tracks[0].runs[0].sync, "fragment run");
    // A hole between fragments joins the audio and is reported, in frames.
    const auto timed = [&](std::uint32_t time, std::uint32_t offset) {
        return Box("moof", Join({Box("mfhd", List({0, 1})), Box("traf", Join({Box("tfhd", List({0x20000, 7})), Box("tfdt", List({0, time})), Box("trun", List({1, 3, offset}))}))}));
    };
    const auto size = static_cast<std::uint32_t>(timed(0, 0).size());
    const auto holed = Decode(Join({init, timed(50, 2 * size + 8), timed(153, size + 8 + 6), Box("mdat", media)}));
    Check(holed && holed.audio.samples == std::vector<std::int32_t>({1, 2, 3, 4, 5, 6}) && holed.report.timelineGapFrames == 100, "hole between fragments not reported");
    Check(Decode(Join({init, timed(50, 2 * size + 8), timed(53, size + 8 + 6), Box("mdat", media)})).report.timelineGapFrames == 0, "adjacent fragments reported as a hole");
    // Explicit base, two runs that follow each other, per-sample sizes and flags.
    const auto base = init.size() + 200;
    B tail; tail.u64(base);
    auto second = fragment(1, tail.d, {Box("trun", List({0x605, 2, 0, 0, 2, 0x10000, 4, 0x10000})), Box("trun", List({0x201, 1, 6, 2}))});
    const std::size_t gap = 200 - second.size() - 8;
    parsed = mp4::Parse(Join({init, second, Box("free", Data(gap - 8)), Box("mdat", media)}));
    Check(bool(parsed), "explicit base parse");
    const auto& t = parsed.movie.tracks[0];
    Check(t.tableError == Error::none && t.sampleCount == 3 && mp4::SampleAt(t, 0)->sync && !mp4::SampleAt(t, 1)->sync
        && mp4::SampleAt(t, 1)->offset == base + 2 && mp4::SampleAt(t, 1)->size == 4 && mp4::SampleAt(t, 2)->offset == base + 6 && mp4::SampleAt(t, 2)->decodeTime == 2, "explicit base samples");
    // Unknown tracks are counted, bad runs only fail their track.
    parsed = mp4::Parse(Join({init, fragment(0x20000, {}, {Box("trun", List({0, 0xffffffff}))}, 99)}));
    Check(parsed && parsed.movie.orphanFragments == 1, "orphan fragment");
    Fails(Join({init, patched(1000000), Box("mdat", media)}), Error::truncated, "fragment data beyond file");
    Fails(Join({init, patched(static_cast<std::uint32_t>(-1000000)), Box("mdat", media)}), Error::invalid_sample_table, "negative data offset");
    Fails(Join({init, fragment(0x20000, {}, {Box("trun", List({0x200, 1000, 0}))})}), Error::invalid_sample_table, "trun count beyond box");
    Fails(init, Error::no_samples, "no fragments");
}

void Descriptors() {
    const auto info = Raw({0x12, 0x10});
    const auto entryOf = [&](const Data& child) {
        File f = Pcm(Sound(Tag("mp4a"), 2, 16, 44100, child), Ramp(10), 1, 10);
        const auto parsed = mp4::Parse(f.build());
        Check(bool(parsed) && parsed.movie.tracks[0].entry(), "descriptor file");
        return *parsed.movie.tracks[0].entry();
    };
    auto e = entryOf(Box("esds", mp4::MakeEsds(info, 1000, 2000)));
    Check(e.codecConfig == info && e.objectType == 0x40 && e.averageBitrate == 1000 && e.maximumBitrate == 2000, "esds");
    e = entryOf(Box("wave", Join({Box("mp4a", List({0})), Box("esds", mp4::MakeEsds(info, 1, 2)), Box(0u, {})})));
    Check(e.codecConfig == info && e.box(Tag("esds"))->insideWave, "esds in wave");
    // Short-form sizes, optional ES fields, URL.
    e = entryOf(Box("esds", Raw({0, 0, 0, 0, 3, 29, 0, 1, 0xe0, 0, 2, 2, 'a', 'b', 0, 3, 4, 17, 0x6b, 0x15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 2, 0x12, 0x10})));
    Check(e.objectType == 0x6b && e.codecConfig == info, "esds optional fields");
    for (std::size_t cut = 0; cut < 40; ++cut) {
        auto whole = mp4::MakeEsds(info, 1, 2);
        whole.resize(std::min(cut, whole.size()));
        (void)entryOf(Box("esds", whole));
    }
    File f = Pcm(Sound(Tag("alac"), 2, 16, 44100, Box("alac", B().u32(0).add(Ramp(24)).d)), Ramp(10), 1, 10);
    Check(mp4::Parse(f.build()).movie.tracks[0].entry()->codecConfig == Ramp(24), "alac cookie");
}

mp4::MuxTrack AacTrack() {
    mp4::MuxTrack t;
    t.config = mp4::MakeEsds(Raw({0x12, 0x10}), 128000, 128000);
    t.sampleRate = t.timescale = 44100;
    return t;
}
void Muxer() {
    const auto media = Ramp(4000);
    std::vector<mp4::Packet> packets;
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < 90; ++i) {
        const std::size_t size = 10 + i % 30;
        packets.push_back({std::span(media).subspan(at, size), i == 89 ? 500u : 1024u});
        at += size;
    }
    auto track = AacTrack();
    track.encoderDelay = 2112; track.padding = 300; track.language = "eng";
    const auto muxed = mp4::MuxM4a(track, packets);
    Check(bool(muxed) && mp4::MuxM4a(track, packets).bytes == muxed.bytes, "mux is not deterministic");
    const auto parsed = mp4::Parse(muxed.bytes);
    Check(bool(parsed) && parsed.movie.majorBrand == Tag("M4A ") && parsed.movie.tracks.size() == 1, "mux parse");
    const auto& t = parsed.movie.tracks[0];
    const std::uint64_t total = 89 * 1024 + 500;
    Check(t.sampleCount == 90 && t.mediaDuration == total && t.duration == total && t.language == "eng" && t.timescale == 44100, "mux track");
    for (std::uint64_t i = 0; i < 90; ++i) {
        const auto bytes = mp4::SampleBytes(muxed.bytes, t, i);
        Check(bytes && std::equal(bytes->begin(), bytes->end(), packets[i].bytes.begin(), packets[i].bytes.end())
            && mp4::SampleAt(t, i)->duration == packets[i].duration, "mux packet");
    }
    Check(parsed.movie.gapless && parsed.movie.gapless->delay == 2112 && parsed.movie.gapless->padding == 300 && parsed.movie.gapless->length == total - 2412, "iTunSMPB");
    const auto trim = mp4::AudioTrimming(parsed.movie, t, 44100);
    Check(trim.source == mp4::Trim::Source::itunes && trim.start == 2112 && trim.frames == total - 2412, "mux trim");
    const auto doubled = mp4::AudioTrimming(parsed.movie, t, 88200);
    Check(doubled.start == 4224, "trim at another rate");
    track.encoderDelay = track.padding = 0;
    const auto plain = mp4::MuxM4a(track, packets);
    const auto plainMovie = mp4::Parse(plain.bytes).movie;
    Check(plainMovie.tracks[0].edits.empty() && !plainMovie.gapless && mp4::AudioTrimming(plainMovie, plainMovie.tracks[0], 44100).source == mp4::Trim::Source::none, "plain mux");
    // Durations beyond 32 bits use version 1 boxes.
    std::vector<mp4::Packet> longPackets(3, {std::span(media).first(4), 0xf0000000u});
    track.encoderDelay = 7;
    const auto wide = mp4::Parse(mp4::MuxM4a(track, longPackets).bytes);
    Check(wide && wide.movie.tracks[0].duration == 3ull * 0xf0000000u && wide.movie.tracks[0].edits[0].mediaTime == 7 && wide.movie.tracks[0].edits[0].duration == 3ull * 0xf0000000u - 7, "64-bit durations");
    const auto fails = [&](const std::function<void(mp4::MuxTrack&)>& change, const char* what) {
        auto bad = AacTrack(); change(bad);
        Check(mp4::MuxM4a(bad, packets).error == Error::invalid_option, std::string("mux accepted ") + what);
    };
    fails([](auto& x) { x.channels = 0; }, "no channels");
    fails([](auto& x) { x.timescale = 0; }, "no timescale");
    fails([](auto& x) { x.sampleRate = 0; }, "no rate");
    fails([](auto& x) { x.language = "EN"; }, "bad language");
    fails([&](auto& x) { x.padding = static_cast<std::uint32_t>(total); }, "all padding");
    fails([](auto& x) { x.configType = 0; }, "config without type");
    Check(mp4::MuxM4a(AacTrack(), {}).error == Error::invalid_option, "mux accepted no packets");
    mp4::Limits limits; limits.maximumOutputBytes = plain.bytes.size();
    track = AacTrack();
    track.language = "eng";
    Check(bool(mp4::MuxM4a(track, packets, limits)), "output limit boundary");
    --limits.maximumOutputBytes;
    const auto over = mp4::MuxM4a(track, packets, limits);
    Check(over.error == Error::output_limit && over.bytes.empty(), "output limit ignored");
}

// Exercises everything a caller may do with an arbitrary file.
bool Exercise(const Data& file) {
    mp4::Limits limits; limits.maximumTotalSamples = 1 << 20; limits.maximumSampleRuns = 1 << 16;
    (void)mp4::Parse(file, limits, {.audioTablesOnly = true});
    const auto parsed = mp4::Parse(file, limits);
    if (!parsed) return false;
    bool decoded = false;
    for (const auto& t : parsed.movie.tracks) {
        for (const std::uint64_t i : {std::uint64_t(0), t.sampleCount / 2, t.sampleCount - 1, t.sampleCount}) {
            const auto bytes = mp4::SampleBytes(file, t, i);
            if (i < t.sampleCount && t.tableError == Error::none && !t.entries[mp4::SampleAt(t, i)->description].externalData && !bytes) throw std::runtime_error("sample bytes missing");
            if (bytes && !bytes->empty()) checks += static_cast<unsigned>(std::to_integer<int>(bytes->front()) + std::to_integer<int>(bytes->back())) & 0;
        }
        (void)mp4::AudioTrimming(parsed.movie, t, 48000);
        const auto pcm = mp4::DecodePcm(file, parsed.movie, t, limits);
        if (pcm && (pcm.audio.samples.size() != pcm.audio.frames * pcm.audio.channels || pcm.audio.samples.empty())) throw std::runtime_error("inconsistent audio");
        if (!pcm && !pcm.audio.samples.empty()) throw std::runtime_error("partial audio");
        decoded = decoded || bool(pcm);
    }
    return decoded;
}
void Sweeps() {
    std::vector<Data> bases;
    registry::Registry formats;
    arken_fmt_mp4_register(formats);
    for (const auto& sample : formats.samples()) bases.push_back(sample.bytes);
    File f = Pcm(SoundV1(Tag("in24"), 2, 8000, 1, 6, Box("wave", Join({Box("enda", Raw({0, 1})), Box(0u, {})}))), Ramp(60), 10, 6);
    f.edits = Box("edts", Box("elst", List({0, 2, 4, 0xffffffff, 0x10000, 5, 2, 0x10000})));
    f.ctts = Box("ctts", List({0, 1, 10, 3})); f.stss = Box("stss", List({0, 2, 1, 5}));
    bases.push_back(f.build());
    File g = Pcm(Sound(Tag("sowt"), 1, 16, 8000), {}, 0, 0);
    g.stts = Box("stts", List({0, 0})); g.stsc = Box("stsc", List({0, 0})); g.offsets = Box("stco", List({0, 0}));
    g.moovTail = Box("mvex", Box("trex", List({0, 7, 1, 1, 2, 0})));
    const auto moof = Box("moof", Box("traf", Join({Box("tfhd", List({0x20000, 7})), Box("trun", List({0x201, 3, 68, 2, 2, 2}))})));
    bases.push_back(Join({g.build(), moof, Box("mdat", Ramp(6))}));
    std::vector<mp4::Packet> packets;
    const auto media = Ramp(300);
    for (std::size_t i = 0; i < 20; ++i) packets.push_back({std::span(media).subspan(i * 15, 15 - i % 3), 1024});
    auto track = AacTrack(); track.encoderDelay = 100; track.padding = 5;
    bases.push_back(mp4::MuxM4a(track, packets).bytes);
    for (const auto& base : bases) {
        for (std::size_t cut = 0; cut < base.size(); ++cut) {
            const Data partial(base.begin(), base.begin() + static_cast<std::ptrdiff_t>(cut));
            Check(!Exercise(partial), "truncated file decoded at " + std::to_string(cut));
        }
        std::uint64_t seed = 0x9e3779b97f4a7c15u;
        const auto random = [&](std::uint64_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed % n; };
        for (int round = 0; round < 15000; ++round) {
            auto mutated = base;
            for (std::uint64_t n = 1 + random(3); n > 0; --n) {
                const auto at = static_cast<std::size_t>(random(mutated.size()));
                static constexpr int extremes[] = {0, 1, 0x7f, 0x80, 0xff};
                mutated[at] = random(2) ? std::byte(random(256)) : std::byte(extremes[random(5)]);
            }
            (void)Exercise(mutated);
            ++checks;
        }
    }
}

void Registry() {
    registry::Registry formats;
    arken_fmt_mp4_register(formats);
    // The capsule registers no encoder; a trivial one proves the route.
    registry::FormatInfo raw; raw.id = "raw"; raw.mediaType = "application/octet-stream";
    formats.addFormat(std::move(raw));
    registry::Encoder encoder; encoder.format = "raw"; encoder.model = std::string(registry::kind::audio);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded e;
        for (const auto s : registry::ModelAs<arken::audio::v1::Audio>(model).samples) { e.bytes.push_back(std::byte(s & 0xff)); e.bytes.push_back(std::byte((s >> 8) & 0xff)); }
        return e;
    };
    formats.addEncoder(std::move(encoder));
    Check(formats.samples().size() == 4, "sample count");
    const auto expected = Raw({0, 0, 0xff, 0x7f, 0, 0x80, 0xff, 0xff, 0x34, 0x12, 1, 0, 0, 1, 0xcc, 0xed});
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "raw", sample.bytes);
        Check(bool(converted) && converted.bytes == expected, sample.format + ": route failed " + (converted.failure ? converted.failure->message : ""));
        for (const auto& info : formats.formats())
            if (info.sniff) Check(info.sniff(sample.bytes) == (info.id == sample.format), info.id + " sniff of " + sample.format);
    }
    for (const auto& [name, id] : {std::pair{"a.M4A", "m4a"}, {"a.m4b", "m4a"}, {"a.mp4", "mp4"}, {"a.m4v", "mp4"}, {"a.mov", "mov"}, {"a.qt", "mov"}, {"a.3gp", "threegp"}, {"a.3g2", "threegp"}})
        Check(formats.formatForFileName(name) == formats.format(id), std::string("extension ") + name);
    Check(!formats.format("mp4")->sniff(Box("ftyp", List({Tag("heic"), 0}))) && !formats.format("mp4")->sniff(Box("ftyp", List({Tag("avif"), 0}))), "image brand taken for a movie");
    Check(!formats.format("mp4")->sniff(Box("ftyp", List({Tag("avci"), 0}))) && !formats.format("mp4")->sniff(Box("ftyp", List({Tag("avcs"), 0}))), "AVC image brand taken for a movie");
    auto tagged = Pcm(Sound(Tag("sowt"), 1, 8, 8000), Raw({1, 2, 3, 4}), 4, 1);
    tagged.moovTail = Box("udta", Join({Box("titl", List({0, 0x15c74869, 0})), Box("chpl", List({0, 0})), Box("free", {})}));
    const auto reported = formats.convert("mov", "raw", tagged.build());
    Check(reported && std::any_of(reported.report.begin(), reported.report.end(), [](const auto& e) { return e.first == "tags_dropped" && e.second == "2"; }), "3GPP asset tags not reported");
    registry::Options options; options.set("audio_track", "2");
    Check(formats.convert("mov", "raw", formats.samples()[2].bytes, options).failure->code == "no_audio_track", "audio_track option");
    options.set("audio_track", "0");
    Check(formats.convert("mov", "raw", formats.samples()[2].bytes, options).failure->code == "invalid_options", "audio_track range");
    const auto aac = Pcm(Sound(Tag("mp4a"), 2, 16, 44100), Ramp(10), 1, 10).build();
    const auto failed = formats.convert("m4a", "raw", aac);
    Check(failed.failure->code == "unsupported_codec" && failed.failure->message.find("mp4a") != std::string::npos, "codec not named");
    registry::Limits limits; limits.maximumModelBytes = 16;
    Check(formats.convert("mov", "raw", formats.samples()[2].bytes, {}, limits).failure.has_value(), "model limit ignored");
    Check(mp4::TagText(0x6d730002) == "ms\\x00\\x02", "tag text");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(mp4::revision).c_str()); return 0; }
    try { Layouts(); Channels(); Tables(); Containers(); Rejections(); Edits(); Fragments(); Descriptors(); Muxer(); Registry(); Sweeps(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("MP4 container checks passed: %u\n", checks);
    return 0;
}
