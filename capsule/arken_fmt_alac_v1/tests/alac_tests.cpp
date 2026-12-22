#include "arken_fmt_alac_v1/alac.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
namespace mp4 = arken::fmt::mp4;
namespace alac = arken::fmt::alac;
namespace registry = arken::file_conversion::v1::registry;
using arken::audio::v1::Audio;
using mp4::Tag;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
struct Random {
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    std::uint32_t next() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return static_cast<std::uint32_t>(state >> 21); }
};
enum class Signal { mixed, silence, noise, extremes };
Audio Make(std::uint32_t bits, std::uint32_t channels, std::uint32_t frames, Signal signal = Signal::mixed, std::uint32_t rate = 44100) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = bits; audio.frames = frames;
    Random random;
    random.state += bits * 131 + channels * 17 + frames;
    const std::int64_t high = (std::int64_t(1) << (bits - 1)) - 1, low = -high - 1;
    for (std::uint32_t f = 0; f < frames; ++f)
        for (std::uint32_t c = 0; c < channels; ++c) {
            const auto r = static_cast<std::int64_t>(random.next());
            std::int64_t value = 0;
            if (signal == Signal::noise) value = low + r % (high - low + 1);
            else if (signal == Signal::extremes) value = (r & 1) ? high : low;
            else if (signal == Signal::mixed) {
                // A slow parabola wave plus a little noise, silence for a while, and a few spikes.
                const std::int64_t t = std::int64_t(f * (c + 3) % 200) - 100;
                value = high * (5000 - t * t) / 9000 + r % (high / 500 + 1);
                if (f % 1000 > 800) value = 0;
                if (f % 997 == 5) value = c % 2 ? low : high;
            }
            audio.samples.push_back(static_cast<std::int32_t>(value));
        }
    return audio;
}
bool Same(const Audio& a, const Audio& b) {
    return a.samples == b.samples && a.frames == b.frames && a.channels == b.channels && a.sampleRate == b.sampleRate && a.bitsPerSample == b.bitsPerSample;
}

// --- Hand-made packets ---
struct Bits {
    Buffer out;
    unsigned used = 0;
    void put(std::uint64_t value, unsigned count) {
        for (; count > 64; --count) put(0, 1);
        while (count-- > 0) {
            if (used == 0) out.push_back(std::byte{0});
            out.back() |= std::byte(((value >> count) & 1) << (7 - used));
            used = (used + 1) % 8;
        }
    }
    void align() { used = 0; }
};
void Escape(Bits& b, unsigned tag, unsigned bits, std::initializer_list<std::int32_t> values, unsigned channels = 1) {
    b.put(tag, 3); b.put(0, 4); b.put(0, 12); b.put(9, 4); // partial frame, uncompressed
    b.put(values.size() / channels, 32);
    for (const auto v : values) b.put(static_cast<std::uint32_t>(v), bits);
}
Buffer Cookie(std::uint32_t frameLength, std::uint32_t bits, std::uint32_t channels, std::uint32_t rate = 8000) {
    Bits b;
    b.put(frameLength, 32); b.put(0, 8); b.put(bits, 8); b.put(40, 8); b.put(10, 8); b.put(14, 8); b.put(channels, 8); b.put(255, 16);
    b.put(0, 32); b.put(0, 32); b.put(rate, 32);
    return b.out;
}
void Append(Buffer& to, const Buffer& from) { to.insert(to.end(), from.begin(), from.end()); }
Buffer Atom(const char (&type)[5], const Buffer& body, bool full = false) {
    Bits b;
    b.put(body.size() + (full ? 12 : 8), 32); b.put(Tag(type), 32);
    if (full) b.put(0, 32);
    Append(b.out, body);
    return b.out;
}
Buffer Four(std::uint32_t v) { Bits b; b.put(v, 32); return b.out; }
Buffer LayoutRecord(std::uint32_t tag) {
    auto body = Four(tag);
    Append(body, Four(0)); Append(body, Four(0));
    return Atom("chan", body, true);
}
Buffer File(const Buffer& cookie, const std::vector<Buffer>& packets, std::uint32_t channels, std::uint32_t bits = 16,
    std::uint32_t duration = 4, std::uint32_t delay = 0, std::uint32_t padding = 0, std::uint32_t codec = Tag("alac")) {
    mp4::MuxTrack track;
    track.sampleEntry = codec; track.configType = Tag("alac");
    track.config = Four(0);
    Append(track.config, cookie);
    track.channels = channels; track.bitsPerSample = bits; track.sampleRate = track.timescale = 8000;
    track.encoderDelay = delay; track.padding = padding;
    std::vector<mp4::Packet> list;
    for (const auto& p : packets) list.push_back({p, duration});
    const auto muxed = mp4::MuxM4a(track, list);
    Check(bool(muxed), "fixture could not be muxed");
    return muxed.bytes;
}
std::size_t Find(const Buffer& bytes, const char* text, std::size_t from = 0) {
    for (std::size_t i = from; i + 4 <= bytes.size(); ++i)
        if (!std::memcmp(bytes.data() + i, text, 4)) return i;
    throw std::runtime_error("fixture has no such box");
}

void RoundTrips() {
    for (const std::uint32_t bits : {16u, 20u, 24u, 32u})
        for (std::uint32_t channels = 1; channels <= 8; ++channels)
            for (const std::uint32_t frames : {1u, 9u, 4096u, 9001u})
                for (const auto signal : {Signal::mixed, Signal::silence, Signal::noise, Signal::extremes}) {
                    if (signal != Signal::mixed && frames == 4096) continue;
                    const auto audio = Make(bits, channels, frames, signal);
                    const auto where = std::to_string(bits) + "-bit " + std::to_string(channels) + "-channel " + std::to_string(frames) + "-frame signal " + std::to_string(static_cast<int>(signal));
                    const auto encoded = alac::Encode(audio);
                    Check(bool(encoded), "encode failed: " + where + ": " + std::string(alac::ErrorCode(encoded.error)));
                    Check(alac::Encode(audio).bytes == encoded.bytes, "encoding is not deterministic: " + where);
                    Check(encoded.report.packets == (frames + 4095) / 4096 && encoded.report.storedBits == bits && !encoded.report.widenedFrom, "encode report: " + where);
                    const auto decoded = alac::Decode(encoded.bytes);
                    Check(bool(decoded), "decode failed: " + where + ": " + std::string(alac::ErrorCode(decoded.error)));
                    auto expected = audio;
                    if (channels == 7) // no mask: the WAVE default L R C LFE Cs Ls Rs is stored and read back as L R C LFE Ls Rs Cs
                        for (std::size_t p = 0; p < expected.samples.size(); p += 7) std::rotate(expected.samples.begin() + static_cast<std::ptrdiff_t>(p) + 4, expected.samples.begin() + static_cast<std::ptrdiff_t>(p) + 5, expected.samples.begin() + static_cast<std::ptrdiff_t>(p) + 7);
                    Check(Same(decoded.audio, expected), "round trip changed audio: " + where);
                }
    for (const std::uint32_t bits : {4u, 8u, 12u, 17u, 21u, 25u, 31u}) {
        const auto audio = Make(bits, 2, 5000);
        const auto encoded = alac::Encode(audio);
        const auto decoded = alac::Decode(encoded.bytes);
        Check(encoded && decoded && encoded.report.widenedFrom == bits && decoded.audio.bitsPerSample == encoded.report.storedBits, "widening failed");
        const auto shift = encoded.report.storedBits - bits;
        bool exact = true;
        for (std::size_t i = 0; i < audio.samples.size(); ++i) exact = exact && std::int64_t(audio.samples[i]) * (std::int64_t(1) << shift) == decoded.audio.samples[i];
        Check(exact, "widening is not exact");
    }
    for (const std::uint32_t rate : {1u, 8000u, 11025u, 48000u, 65535u, 65536u, 96000u, 192000u, 384000u, 768000u}) {
        const auto audio = Make(16, 2, 4500, Signal::mixed, rate);
        Check(Same(alac::Decode(alac::Encode(audio).bytes).audio, audio), "sample rate lost: " + std::to_string(rate));
    }
}

void Layouts() {
    const auto with = [](std::uint32_t channels, std::optional<std::uint32_t> mask) {
        auto audio = Make(16, channels, 100, Signal::noise);
        audio.channelMask = mask;
        return audio;
    };
    // Layouts Apple Lossless has: exact samples and mask.
    for (const auto& [channels, mask] : {std::pair{3u, 0x7u}, {4u, 0x107u}, {5u, 0x37u}, {6u, 0x3fu}, {7u, 0x13fu}, {8u, 0xffu}}) {
        const auto audio = with(channels, mask);
        const auto encoded = alac::Encode(audio);
        const auto decoded = alac::Decode(encoded.bytes);
        Check(decoded && Same(decoded.audio, audio) && decoded.audio.channelMask == mask, "layout lost: " + std::to_string(channels));
        Check(!encoded.report.layoutAssumed && !encoded.report.layoutNotRepresentable && !encoded.report.sidesAsBacks, "layout report");
        Check(decoded.report.channelsReordered && !decoded.report.channelLayoutAssumed && !decoded.report.channelLayoutIgnored, "decode layout report");
    }
    for (const auto& [channels, mask] : {std::pair{5u, 0x607u}, {6u, 0x60fu}}) {
        const auto audio = with(channels, mask);
        const auto encoded = alac::Encode(audio);
        const auto decoded = alac::Decode(encoded.bytes);
        Check(decoded && Same(decoded.audio, audio) && encoded.report.sidesAsBacks && decoded.audio.channelMask == (channels == 5 ? 0x37u : 0x3fu), "side surrounds");
    }
    // Others: samples exact, no positions.
    for (const auto& [channels, mask] : {std::pair{3u, std::optional(0xbu)}, {4u, std::optional(0x33u)}, {4u, std::optional<std::uint32_t>()}, {8u, std::optional(0x63fu)},
             {8u, std::optional<std::uint32_t>()}, {6u, std::optional(0u)}, {5u, std::optional(0x3fu)}, {2u, std::optional(0u)}, {1u, std::optional(1u)}}) {
        const auto audio = with(channels, mask);
        const auto encoded = alac::Encode(audio);
        const auto decoded = alac::Decode(encoded.bytes);
        Check(decoded && Same(decoded.audio, audio) && encoded.report.layoutNotRepresentable && !decoded.audio.channelMask && !decoded.report.channelsReordered && !decoded.report.channelLayoutIgnored,
            "unrepresentable layout: " + std::to_string(channels));
    }
    Check(!alac::Encode(with(1, 4u)).report.layoutNotRepresentable && !alac::Encode(with(2, 3u)).report.layoutNotRepresentable, "plain mask reported as dropped");

    // Stream order C L R (Ls Rs) (LFE) from hand-made packets, with and without the record.
    Bits b;
    Escape(b, 0, 16, {30, 31, 32, 33});
    Escape(b, 1, 16, {10, 20, 11, 21, 12, 22, 13, 23}, 2);
    Escape(b, 1, 16, {40, 50, 41, 51, 42, 52, 43, 53}, 2);
    Escape(b, 3, 16, {60, 61, 62, 63}); // LFE element
    b.put(7, 3);
    auto cookie = Cookie(4096, 16, 6);
    auto decoded = alac::Decode(File(cookie, {b.out}, 6));
    Check(decoded && decoded.report.channelLayoutAssumed && decoded.audio.channelMask == 0x3fu
        && std::equal(decoded.audio.samples.begin(), decoded.audio.samples.begin() + 6, std::initializer_list<std::int32_t>{10, 20, 30, 60, 40, 50}.begin()), "5.1 order");
    Append(cookie, LayoutRecord((124u << 16) | 6));
    decoded = alac::Decode(File(cookie, {b.out}, 6));
    Check(decoded && !decoded.report.channelLayoutAssumed && decoded.audio.channelMask == 0x3fu, "5.1 record");
    cookie = Cookie(4096, 16, 6);
    Append(cookie, LayoutRecord((121u << 16) | 6)); // a layout the codec does not define
    decoded = alac::Decode(File(cookie, {b.out}, 6));
    Check(decoded && decoded.report.channelLayoutIgnored && !decoded.audio.channelMask && decoded.audio.samples[0] == 30, "foreign layout record");
}

void Cookies() {
    Bits b;
    Escape(b, 0, 16, {1, -2, 32767, -32768});
    b.put(7, 3);
    const auto good = [&](const Buffer& cookie, const char* what) {
        const auto decoded = alac::Decode(File(cookie, {b.out}, 1));
        Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({1, -2, 32767, -32768}) && decoded.audio.sampleRate == 8000, what);
    };
    const auto plain = Cookie(4096, 16, 1);
    good(plain, "bare cookie");
    good(Atom("alac", plain, true), "alac wrapper");
    auto old = Atom("frma", Four(Tag("alac")));
    Append(old, Atom("alac", plain, true));
    Append(old, Four(8)); Append(old, Four(0));
    good(old, "frma and alac wrappers");
    auto zero = Cookie(4096, 16, 0, 0);
    good(zero, "channel count and rate from the sample entry");
    // QuickTime version 1 entry: 'wave' atom holding frma, alac and a terminator.
    {
        auto file = File(plain, {b.out}, 1);
        const auto entry = Find(file, "alac", Find(file, "stsd")); // sample entry type
        const auto inner = Find(file, "alac", entry + 4);
        auto wave = Atom("frma", Four(Tag("alac")));
        Append(wave, Atom("alac", plain, true));
        Append(wave, Four(8)); Append(wave, Four(0));
        Buffer box = Four(4); // samples per packet and the other version 1 fields
        Append(box, Four(0)); Append(box, Four(0)); Append(box, Four(2));
        Append(box, Atom("wave", wave));
        const auto grow = static_cast<std::uint32_t>(box.size() - (plain.size() + 12));
        file.erase(file.begin() + static_cast<std::ptrdiff_t>(inner) - 4, file.begin() + static_cast<std::ptrdiff_t>(inner + 8 + plain.size()));
        file.insert(file.begin() + static_cast<std::ptrdiff_t>(inner) - 4, box.begin(), box.end());
        file[entry + 13] = std::byte{1}; // version 1
        const auto add = [&](std::size_t at) {
            std::uint32_t v = 0;
            for (std::size_t i = 0; i < 4; ++i) v = (v << 8) | std::to_integer<std::uint32_t>(file[at + i]);
            v += grow;
            for (std::size_t i = 0; i < 4; ++i) file[at + i] = std::byte((v >> (24 - 8 * i)) & 0xff);
        };
        add(entry - 4);
        for (const char* name : {"moov", "trak", "mdia", "minf", "stbl", "stsd"}) add(Find(file, name) - 4);
        add(Find(file, "stco") + 12);
        const auto decoded = alac::Decode(file);
        Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({1, -2, 32767, -32768}), "QuickTime wave atom: " + std::string(alac::ErrorCode(decoded.error)) + " " + std::string(mp4::ErrorCode(decoded.containerError)));
    }
    const auto bad = [&](Buffer cookie, std::size_t at, unsigned value, alac::Error error, const char* what) {
        cookie[at] = std::byte(value);
        const auto decoded = alac::Decode(File(cookie, {b.out}, 1));
        Check(decoded.error == error && decoded.audio.samples.empty(), what);
    };
    bad(plain, 4, 1, alac::Error::unsupported_version, "newer version accepted");
    bad(plain, 5, 8, alac::Error::unsupported_bit_depth, "8-bit accepted");
    bad(plain, 5, 33, alac::Error::unsupported_bit_depth, "33-bit accepted");
    // FFmpeg writes Rice limit 0 when nothing is compressed; it cannot describe a compressed packet.
    auto stored = plain;
    stored[8] = std::byte{0};
    good(stored, "zero Rice limit with uncompressed packets");
    {
        auto file = alac::Encode(Make(16, 1, 5000)).bytes;
        file[Find(file, "alac", Find(file, "alac", Find(file, "stsd")) + 4) + 16] = std::byte{0};
        const auto decoded = alac::Decode(file);
        Check(decoded.error == alac::Error::corrupt_packet && decoded.packet == 1 && decoded.audio.samples.empty(), "compressed packet with a zero Rice limit accepted");
    }
    bad(plain, 8, 17, alac::Error::invalid_config, "large Rice limit accepted");
    bad(plain, 9, 9, alac::Error::channel_limit, "nine channels accepted");
    bad(plain, 0, 1, alac::Error::frame_size_limit, "huge packets accepted");
    bad(plain, 2, 0, alac::Error::invalid_config, "zero frame length accepted");
    bad(plain, 20, 255, alac::Error::sample_rate_limit, "absurd rate accepted");
    Check(alac::Decode(File(Buffer(plain.begin(), plain.begin() + 23), {b.out}, 1)).error == alac::Error::invalid_config, "short cookie accepted");
    Check(alac::Decode(File({}, {b.out}, 1)).error == alac::Error::missing_config, "missing cookie accepted");
    alac::Limits limits;
    limits.maximumFrameLength = 4095;
    Check(alac::Decode(File(plain, {b.out}, 1), {}, limits).error == alac::Error::frame_size_limit, "frame length limit ignored");
}

void Packets() {
    const auto mono = Cookie(4, 16, 1);
    const auto decode = [&](const Bits& b, const Buffer& cookie, std::uint32_t channels = 1, std::uint32_t bits = 16) { return alac::Decode(File(cookie, {b.out}, channels, bits)); };
    {   // Fill and data stream elements around the audio, both length forms, aligned data.
        Bits b;
        b.put(6, 3); b.put(3, 4); b.put(0x123456, 24);
        b.put(6, 3); b.put(15, 4); b.put(3, 8); for (int i = 0; i < 17; ++i) b.put(0xa5, 8);
        b.put(4, 3); b.put(0, 4); b.put(1, 1); b.put(2, 8); b.align(); b.put(0xffff, 16);
        Escape(b, 0, 16, {5, 6, 7, 8});
        b.put(4, 3); b.put(0, 4); b.put(0, 1); b.put(255, 8); b.put(1, 8); for (int i = 0; i < 256; ++i) b.put(0xff, 8);
        b.put(7, 3);
        const auto decoded = decode(b, mono);
        Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({5, 6, 7, 8}), "fill and data elements");
    }
    for (const unsigned bits : {20u, 24u, 32u}) { // uncompressed packets of every depth
        const auto high = static_cast<std::int32_t>((std::int64_t(1) << (bits - 1)) - 1);
        Bits b;
        Escape(b, 1, bits, {high, -high - 1, 1, -1}, 2);
        b.put(7, 3);
        const auto decoded = decode(b, Cookie(4, bits, 2), 2, bits);
        Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({high, -high - 1, 1, -1}), "uncompressed packet");
    }
    const auto rejected = [&](const Bits& b, const char* what, std::uint32_t channels = 1, std::uint32_t bits = 16) {
        const auto decoded = decode(b, Cookie(4, bits, channels), channels, bits);
        Check(decoded.error == alac::Error::corrupt_packet && decoded.packet == 1 && decoded.audio.samples.empty() && decoded.audio.sampleRate == 0, what);
    };
    { Bits b; Escape(b, 0, 16, {1, 2}); b.align(); b.out.resize(9); rejected(b, "packet without end element accepted"); }
    { Bits b; Escape(b, 0, 16, {1, 2, 3, 4, 5}); b.put(7, 3); rejected(b, "packet longer than the frame length accepted"); }
    {   // An empty packet is fine behind audio, but is no audio by itself.
        Bits b, empty;
        Escape(b, 0, 16, {1, 2, 3, 4}); b.put(7, 3);
        Escape(empty, 0, 16, {}); empty.put(7, 3);
        const auto decoded = alac::Decode(File(mono, {b.out, empty.out}, 1));
        Check(decoded && decoded.audio.frames == 4 && decoded.report.packets == 2 && decoded.report.emptyPackets == 1, "empty final packet");
        Check(decode(empty, mono).error == alac::Error::no_samples, "file without frames accepted");
    }
    { Bits b; b.put(7, 3); rejected(b, "packet without audio accepted"); }
    { Bits b; Escape(b, 0, 16, {1}); b.put(7, 3); rejected(b, "missing channel accepted", 2); }
    { Bits b; Escape(b, 0, 16, {1}); Escape(b, 0, 16, {1}); b.put(7, 3); rejected(b, "extra channel accepted"); }
    { Bits b; Escape(b, 1, 16, {1, 2}, 2); b.put(7, 3); rejected(b, "pair in a mono track accepted"); }
    { Bits b; Escape(b, 0, 16, {1, 2}); Escape(b, 0, 16, {1}); b.put(7, 3); rejected(b, "channels of different length accepted", 2); }
    { Bits b; b.put(2, 3); b.put(0, 60); rejected(b, "coupling element accepted"); }
    { Bits b; b.put(5, 3); b.put(0, 60); rejected(b, "program element accepted"); }
    { Bits b; b.put(0, 3); b.put(0, 4); b.put(1, 12); b.put(0, 80); rejected(b, "reserved header bits accepted"); }
    { Bits b; b.put(0, 3); b.put(0, 16); b.put(6, 4); b.put(0, 400); rejected(b, "shift 3 accepted", 1, 24); }
    { Bits b; b.put(0, 3); b.put(0, 16); b.put(4, 4); b.put(0, 400); rejected(b, "shift of all 16 bits accepted"); }
    { Bits b; b.put(1, 3); b.put(0, 16); b.put(0, 4); b.put(0, 800); rejected(b, "33-bit pair accepted", 2, 32); }
    { Bits b; b.put(1, 3); b.put(0, 16); b.put(0, 4); b.put(32, 8); b.put(1, 8); b.put(0, 800); rejected(b, "mix shift 32 accepted", 2); }
    {   // Shifted 20-bit audio: no prediction, one residual behind the escape prefix.
        Bits b;
        b.put(0, 3); b.put(0, 16); b.put(10, 4); b.put(1, 32); b.put(0, 16); b.put(0, 8); b.put(4 << 5, 8); // one frame, order 0
        b.put(0x5a, 8);  // low byte
        b.put(0x1ff, 9); b.put(2 * 0x123 - 1, 12); // escape prefix, then the 12-bit residual -0x123
        b.put(7, 3);
        const auto decoded = decode(b, Cookie(4, 20, 1), 1, 20);
        Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({-0x123 * 256 + 0x5a}), "shifted 20-bit packet");
    }
    // A prediction order above the packet length must stay inside the buffers: valid or rejected.
    { Bits b; b.put(0, 3); b.put(0, 16); b.put(0, 4); b.put(0, 16); b.put(0xf0, 8); b.put((4 << 5) | 30, 8); b.put(0, 480 + 400); b.put(7, 3); (void)decode(b, Cookie(1, 16, 1)); ++checks; }
}

// Many samples that share the bytes of one large packet.
void SharedPackets() {
    const auto shared = [](std::uint32_t count, bool silent) {
        Bits first, tiny, large;
        Escape(first, 0, 16, {1, 2, 3, 4}); first.put(7, 3);
        tiny.put(0, 24);
        if (silent) while (large.out.size() < 60000) large.put(6u << 4, 7); // empty fill elements
        if (silent) Escape(large, 0, 16, {});
        else Escape(large, 0, 16, {5, 6, 7, 8});
        large.put(7, 3);
        std::vector<Buffer> packets(count + 2, tiny.out);
        packets.front() = first.out; packets.back() = large.out;
        auto file = File(Cookie(4, 16, 1), packets, 1, 16, 8000); // a second per packet: one chunk each
        const auto sizes = Find(file, "stsz") + 16, offsets = Find(file, "stco") + 12;
        for (std::size_t i = 1; i <= count; ++i)
            for (const auto table : {sizes, offsets}) std::memcpy(file.data() + table + 4 * i, file.data() + table + 4 * (count + 1), 4);
        return file;
    };
    // 40,000 passes over 60,000 bytes without a frame would take a minute or more.
    const auto silent = alac::Decode(shared(40000, true));
    Check(silent.error == alac::Error::sample_limit && silent.audio.samples.empty(), "repeated packets without audio accepted");
    Check(bool(alac::Decode(shared(0, true))), "one packet of fill elements refused");
    const auto audible = alac::Decode(shared(3000, false));
    Check(audible && audible.audio.frames == 4 * 3002 && audible.audio.samples.back() == 8, "shared packets with audio refused");
}
void Containers() {
    const auto audio = Make(16, 2, 5000);
    const auto bytes = alac::Encode(audio).bytes;
    // Encoder delay and padding.
    Bits first, second;
    Escape(first, 0, 16, {1, 2, 3, 4}); first.put(7, 3);
    Escape(second, 0, 16, {5, 6, 7, 8}); second.put(7, 3);
    auto decoded = alac::Decode(File(Cookie(4, 16, 1), {first.out, second.out}, 1, 16, 4, 1, 2));
    Check(decoded && decoded.audio.samples == std::vector<std::int32_t>({2, 3, 4, 5, 6}) && decoded.report.leadingFramesTrimmed == 1 && decoded.report.trailingFramesTrimmed == 2, "edit list");
    Check(alac::Decode(File(Cookie(4, 16, 1), {first.out}, 1, 16, 4, 0, 0, Tag("mp4a"))).error == alac::Error::unsupported_codec, "AAC accepted");
    const auto damaged = [&](const char (&box)[5], std::size_t at, unsigned value) { auto copy = bytes; copy[Find(copy, box) + at] = std::byte(value); return copy; };
    Check(alac::Decode(damaged("stts", 11, 0)).error == alac::Error::container, "broken sample table accepted");
    Check(alac::Decode(damaged("url ", 7, 0)).containerError == mp4::Error::external_data, "external data accepted");
    Check(alac::Decode(bytes, {.audioTrack = 1}) && alac::Decode(bytes, {.audioTrack = 2}).containerError == mp4::Error::no_audio_track, "track selection");
    Check(alac::Decode(damaged("soun", 0, 'x')).containerError == mp4::Error::no_audio_track, "file without audio accepted");
    // The mp4 reader's own rejections pass through.
    Check(alac::Decode({}).error == alac::Error::container, "empty source accepted");
    alac::Limits limits;
    limits.container.maximumSourceBytes = bytes.size() - 1;
    Check(alac::Decode(bytes, {}, limits).containerError == mp4::Error::source_limit, "source limit ignored");
    limits = {}; limits.maximumTotalSamples = audio.samples.size();
    Check(bool(alac::Decode(bytes, {}, limits)) && bool(alac::Encode(audio, limits)), "limit boundary rejected");
    --limits.maximumTotalSamples;
    Check(alac::Decode(bytes, {}, limits).error == alac::Error::sample_limit && alac::Encode(audio, limits).error == alac::Error::sample_limit, "sample limit ignored");
    limits = {}; limits.container.maximumOutputBytes = bytes.size();
    Check(alac::Encode(audio, limits).bytes == bytes, "output limit boundary rejected");
    --limits.container.maximumOutputBytes;
    Check(alac::Encode(audio, limits).error == alac::Error::output_limit, "output limit ignored");
    limits = {}; limits.maximumChannels = 1;
    Check(alac::Decode(bytes, {}, limits).error == alac::Error::channel_limit && alac::Encode(audio, limits).error == alac::Error::channel_limit, "channel limit ignored");

    const auto refuse = [&](auto change, alac::Error error, const char* what) { auto copy = audio; change(copy); const auto r = alac::Encode(copy); Check(r.error == error && r.bytes.empty(), what); };
    refuse([](Audio& a) { a.samples[7] = 32768; }, alac::Error::invalid_audio, "out-of-range sample accepted");
    refuse([](Audio& a) { a.samples.pop_back(); }, alac::Error::invalid_audio, "short buffer accepted");
    refuse([](Audio& a) { a.samples.clear(); a.frames = 0; }, alac::Error::no_samples, "empty audio accepted");
    refuse([](Audio& a) { a.bitsPerSample = 33; }, alac::Error::unsupported_bit_depth, "33-bit model accepted");
    refuse([](Audio& a) { a.bitsPerSample = 3; }, alac::Error::unsupported_bit_depth, "3-bit model accepted");
    refuse([](Audio& a) { a.channels = 0; }, alac::Error::channel_limit, "no channels accepted");
    refuse([](Audio& a) { a.channels = 9; }, alac::Error::channel_limit, "nine channels accepted");
    refuse([](Audio& a) { a.sampleRate = 0; }, alac::Error::sample_rate_limit, "zero rate accepted");
    refuse([](Audio& a) { a.sampleRate = 768001; }, alac::Error::sample_rate_limit, "absurd rate accepted");
    refuse([](Audio& a) { a.frames = ~0ull; }, alac::Error::sample_limit, "overflowing frame count accepted");
}

void Damage() {
    std::size_t survived = 0, runs = 0;
    alac::Limits limits;
    limits.maximumTotalSamples = 1 << 18;
    for (const std::uint32_t bits : {16u, 20u, 24u, 32u})
        for (const std::uint32_t channels : {1u, 2u, 6u}) {
            const auto audio = Make(bits, channels, 4096 + 300);
            const auto bytes = alac::Encode(audio).bytes;
            for (std::size_t cut = 0; cut < bytes.size(); cut += cut < 1024 ? 1 : 97) {
                const auto partial = alac::Decode(std::span(bytes).first(cut), {}, limits);
                Check(!partial && partial.audio.samples.empty(), "truncated file accepted");
            }
            const auto media = Find(bytes, "mdat") + 4;
            Random random;
            for (int round = 0; round < 1500; ++round) {
                auto copy = bytes;
                const auto edits = 1 + random.next() % 4;
                for (std::uint32_t i = 0; i < edits; ++i) {
                    // Headers of the file, of the packets, and anywhere.
                    const auto zone = random.next() % 3;
                    const auto at = zone == 0 ? random.next() % media : zone == 1 ? media + random.next() % 60 : random.next() % copy.size();
                    copy[at] = std::byte(random.next() & 0xff);
                }
                const auto decoded = alac::Decode(copy, {}, limits);
                Check(decoded ? decoded.audio.samples.size() == decoded.audio.frames * decoded.audio.channels && decoded.audio.frames > 0 : decoded.audio.samples.empty(), "inconsistent result");
                survived += decoded ? 1 : 0;
                ++runs;
            }
            // Random packets behind a valid header.
            for (int round = 0; round < 300; ++round) {
                auto copy = bytes;
                for (auto at = media + 3; at < copy.size(); ++at) copy[at] = std::byte(random.next() & (round % 2 ? 0xff : 0x11));
                const auto decoded = alac::Decode(copy, {}, limits);
                Check(!decoded || decoded.audio.samples.size() == decoded.audio.frames * decoded.audio.channels, "inconsistent result");
                ++runs;
            }
        }
    std::printf("mutations: %zu, still decodable: %zu\n", runs, survived);
}

void Registry() {
    registry::Registry formats;
    arken_fmt_mp4_register(formats);
    arken_fmt_alac_register(formats);
    Check(formats.format("alac") && formats.formatForFileName("a.m4a") == formats.format("m4a"), "m4a files must stay with the m4a format");
    Check(formats.samples().size() == 8, "samples missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "alac", sample.bytes);
        Check(bool(converted) && converted.mediaType == "audio/mp4" && !converted.lossy, "sample did not convert: " + sample.format + "/" + sample.name);
        Check(converted.bytes == formats.convert(sample.format, "alac", sample.bytes).bytes, "conversion is not deterministic");
        Check(formats.convert("alac", "alac", converted.bytes).bytes == converted.bytes, "second generation differs");
        if (sample.format != "alac") Check(formats.format(sample.format)->sniff(sample.bytes), "sniffing rejected " + sample.format);
    }
    const auto& sample = *std::find_if(formats.samples().begin(), formats.samples().end(), [](const auto& s) { return s.name == "alac24-stereo"; });
    registry::Options options;
    options.set("audio_track", "1");
    const auto converted = formats.convert("m4a", "alac", sample.bytes, options);
    Check(bool(converted) && std::find(converted.report.begin(), converted.report.end(), std::pair<std::string, std::string>("audio_codec", "alac")) != converted.report.end(), "option or report");
    options.set("audio_track", "0");
    Check(formats.convert("m4a", "alac", sample.bytes, options).failure->code == "invalid_options", "track 0 accepted");
    registry::Options unknown;
    unknown.set("quality", "5");
    Check(formats.convert("m4a", "alac", sample.bytes, unknown).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(!formats.convert("alac", "alac", sample.bytes, {}, limits), "model limit ignored");
    // Not Apple Lossless: the codec is named.
    registry::Registry alone;
    arken_fmt_alac_register(alone);
    Bits b;
    Escape(b, 0, 16, {1}); b.put(7, 3);
    const auto foreign = alone.convert("alac", "alac", File(Cookie(4, 16, 1), {b.out}, 1, 16, 1, 0, 0, Tag("ac-3")));
    Check(foreign.failure && foreign.failure->code == "unsupported_codec" && foreign.failure->message.find("ac-3") != std::string::npos, "codec not named");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(alac::revision).c_str()); return 0; }
    try { RoundTrips(); Layouts(); Cookies(); Packets(); SharedPackets(); Containers(); Damage(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Apple Lossless checks passed: %u\n", checks);
    return 0;
}
