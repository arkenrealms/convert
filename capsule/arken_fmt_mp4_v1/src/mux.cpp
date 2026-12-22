#include "arken_fmt_mp4_v1/mp4.hpp"
#include <new>

namespace arken::fmt::mp4 {
namespace {
class Writer {
public:
    explicit Writer(std::vector<std::byte>& out) : out_(out) {}
    void u8(std::uint32_t v) { out_.push_back(std::byte(v & 0xff)); }
    void u16(std::uint32_t v) { u8(v >> 8); u8(v); }
    void u32(std::uint32_t v) { u16(v >> 16); u16(v); }
    void u64(std::uint64_t v) { u32(static_cast<std::uint32_t>(v >> 32)); u32(static_cast<std::uint32_t>(v)); }
    void zeros(std::size_t n) { out_.resize(out_.size() + n); }
    void text(std::string_view s) { for (const auto c : s) u8(static_cast<unsigned char>(c)); }
    void bytes(Bytes b) { out_.insert(out_.end(), b.begin(), b.end()); }
    void patch(std::size_t at, std::uint32_t v) {
        for (std::size_t i = 0; i < 4; ++i) out_[at + i] = std::byte((v >> (24 - 8 * i)) & 0xff);
    }
    [[nodiscard]] std::size_t size() const { return out_.size(); }

private:
    std::vector<std::byte>& out_;
};
// Writes the header now and the size when the scope ends.
class Scope {
public:
    Scope(Writer& w, std::uint32_t type) : w_(w), at_(w.size()) { w.u32(0); w.u32(type); }
    Scope(Writer& w, std::uint32_t type, std::uint32_t versionFlags) : Scope(w, type) { w.u32(versionFlags); }
    ~Scope() { w_.patch(at_, static_cast<std::uint32_t>(w_.size() - at_)); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Writer& w_;
    std::size_t at_;
};
void Matrix(Writer& w) {
    for (const std::uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u}) w.u32(v);
}
void Hex(std::string& out, std::uint64_t value, int digits) {
    for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) out += "0123456789ABCDEF"[(value >> shift) & 15];
}
struct Run { std::uint32_t count, value; };
} // namespace

MuxResult MuxM4a(const MuxTrack& track, std::span<const Packet> packets, const Limits& limits) noexcept {
    MuxResult result;
    const auto fail = [&](Error error) { result.error = error; result.bytes = {}; return result; };
    try {
        if (track.sampleEntry == 0 || track.channels == 0 || track.channels > 0xffff || track.bitsPerSample > 0xffff
            || track.sampleRate == 0 || track.timescale == 0 || track.language.size() != 3 || packets.empty()
            || (track.configType == 0 && !track.config.empty()))
            return fail(Error::invalid_option);
        std::uint32_t language = 0;
        for (const auto c : track.language) {
            if (c < 'a' || c > 'z') return fail(Error::invalid_option);
            language = (language << 5) | static_cast<std::uint32_t>(c - 0x60);
        }
        if (packets.size() > limits.maximumSampleRuns) return fail(Error::sample_limit);
        if (track.config.size() > limits.maximumConfigBytes) return fail(Error::invalid_option);

        // Totals, run-length durations and chunks of about half a second.
        std::uint64_t mediaBytes = 0, duration = 0, chunkDuration = 0;
        std::vector<Run> times, chunkRuns; // chunkRuns: value = first chunk, count = samples per chunk
        std::vector<std::uint64_t> chunkOffsets;
        std::uint32_t inChunk = 0, chunkCount = 0;
        const auto closeChunk = [&] {
            ++chunkCount;
            if (chunkRuns.empty() || chunkRuns.back().count != inChunk) chunkRuns.push_back({inChunk, chunkCount});
            inChunk = 0;
            chunkDuration = 0;
        };
        for (const auto& packet : packets) {
            if (packet.bytes.size() > 0xffffffffu) return fail(Error::output_limit);
            if (inChunk == 0) chunkOffsets.push_back(mediaBytes);
            mediaBytes += packet.bytes.size();
            if (mediaBytes > limits.maximumOutputBytes) return fail(Error::output_limit);
            duration += packet.duration;
            chunkDuration += packet.duration;
            if (times.empty() || times.back().value != packet.duration) times.push_back({1, packet.duration});
            else ++times.back().count;
            ++inChunk;
            if (chunkDuration * 2 >= track.timescale) closeChunk();
        }
        if (inChunk) closeChunk();
        const std::uint64_t trimmed = std::uint64_t(track.encoderDelay) + track.padding;
        if (trimmed != 0 && trimmed >= duration) return fail(Error::invalid_option);
        if (track.encoderDelay > 0x7fffffffu) return fail(Error::invalid_option);
        const std::uint64_t presented = duration - trimmed;
        const bool wide = duration > 0xfffffffeull;
        const bool tag = trimmed != 0 && track.timescale == track.sampleRate;

        const std::uint64_t overhead = 1024 + track.config.size() + packets.size() * 4 + times.size() * 8
            + chunkRuns.size() * 12 + chunkOffsets.size() * 4;
        if (mediaBytes + overhead > 0xffffffffull || mediaBytes + overhead > limits.maximumOutputBytes + 1024) return fail(Error::output_limit);
        auto& out = result.bytes;
        out.reserve(static_cast<std::size_t>(mediaBytes + overhead));
        Writer w(out);
        const auto full = [&](std::uint32_t flags) { return (wide ? 0x01000000u : 0u) | flags; };
        const auto time = [&](std::uint64_t v) { if (wide) w.u64(v); else w.u32(static_cast<std::uint32_t>(v)); };
        std::size_t offsetsAt = 0;
        {
            const Scope ftyp(w, Tag("ftyp"));
            for (const auto brand : {Tag("M4A "), 0u, Tag("M4A "), Tag("mp42"), Tag("isom")}) w.u32(brand);
        }
        {
            const Scope moov(w, Tag("moov"));
            {
                const Scope mvhd(w, Tag("mvhd"), full(0));
                time(0); time(0);
                w.u32(track.timescale); time(presented);
                w.u32(0x10000); w.u16(0x100); w.zeros(10);
                Matrix(w);
                w.zeros(24); w.u32(2);
            }
            {
                const Scope trak(w, Tag("trak"));
                {
                    const Scope tkhd(w, Tag("tkhd"), full(7));
                    time(0); time(0);
                    w.u32(1); w.u32(0); time(presented);
                    w.zeros(12); w.u16(0x100); w.zeros(2);
                    Matrix(w);
                    w.zeros(8);
                }
                if (trimmed) {
                    const Scope edts(w, Tag("edts"));
                    const Scope elst(w, Tag("elst"), full(0));
                    w.u32(1);
                    time(presented); time(track.encoderDelay);
                    w.u32(0x10000);
                }
                const Scope mdia(w, Tag("mdia"));
                {
                    const Scope mdhd(w, Tag("mdhd"), full(0));
                    time(0); time(0);
                    w.u32(track.timescale); time(duration);
                    w.u16(language); w.u16(0);
                }
                {
                    const Scope hdlr(w, Tag("hdlr"), 0);
                    w.u32(0); w.u32(Tag("soun")); w.zeros(12); w.text("SoundHandler"); w.u8(0);
                }
                const Scope minf(w, Tag("minf"));
                { const Scope smhd(w, Tag("smhd"), 0); w.u32(0); }
                {
                    const Scope dinf(w, Tag("dinf"));
                    const Scope dref(w, Tag("dref"), 0);
                    w.u32(1);
                    const Scope url(w, Tag("url "), 1);
                }
                const Scope stbl(w, Tag("stbl"));
                {
                    const Scope stsd(w, Tag("stsd"), 0);
                    w.u32(1);
                    const Scope entry(w, track.sampleEntry);
                    w.zeros(6); w.u16(1); w.zeros(8);
                    w.u16(track.channels); w.u16(track.bitsPerSample); w.u32(0);
                    w.u32(track.sampleRate <= 0xffff ? track.sampleRate << 16 : 0);
                    if (track.configType) { const Scope config(w, track.configType); w.bytes(track.config); }
                }
                {
                    const Scope stts(w, Tag("stts"), 0);
                    w.u32(static_cast<std::uint32_t>(times.size()));
                    for (const auto& run : times) { w.u32(run.count); w.u32(run.value); }
                }
                {
                    const Scope stsc(w, Tag("stsc"), 0);
                    w.u32(static_cast<std::uint32_t>(chunkRuns.size()));
                    for (const auto& run : chunkRuns) { w.u32(run.value); w.u32(run.count); w.u32(1); }
                }
                {
                    const Scope stsz(w, Tag("stsz"), 0);
                    w.u32(0); w.u32(static_cast<std::uint32_t>(packets.size()));
                    for (const auto& packet : packets) w.u32(static_cast<std::uint32_t>(packet.bytes.size()));
                }
                {
                    const Scope stco(w, Tag("stco"), 0);
                    w.u32(static_cast<std::uint32_t>(chunkOffsets.size()));
                    offsetsAt = w.size();
                    for (const auto offset : chunkOffsets) w.u32(static_cast<std::uint32_t>(offset));
                }
            }
            if (tag) {
                std::string value = " 00000000 ";
                Hex(value, track.encoderDelay, 8); value += ' ';
                Hex(value, track.padding, 8); value += ' ';
                Hex(value, presented, 16);
                for (int i = 0; i < 8; ++i) value += " 00000000";
                const Scope udta(w, Tag("udta"));
                const Scope meta(w, Tag("meta"), 0);
                {
                    const Scope hdlr(w, Tag("hdlr"), 0);
                    w.u32(0); w.u32(Tag("mdir")); w.u32(Tag("appl")); w.zeros(9);
                }
                const Scope ilst(w, Tag("ilst"));
                const Scope item(w, Tag("----"));
                { const Scope mean(w, Tag("mean"), 0); w.text("com.apple.iTunes"); }
                { const Scope name(w, Tag("name"), 0); w.text("iTunSMPB"); }
                const Scope data(w, Tag("data"), 1);
                w.u32(0);
                w.text(value);
            }
        }
        const std::uint64_t mediaStart = w.size() + 8;
        if (mediaStart + mediaBytes > 0xffffffffull || mediaStart + mediaBytes > limits.maximumOutputBytes) return fail(Error::output_limit);
        for (std::size_t i = 0; i < chunkOffsets.size(); ++i)
            w.patch(offsetsAt + i * 4, static_cast<std::uint32_t>(mediaStart + chunkOffsets[i]));
        const Scope mdat(w, Tag("mdat"));
        for (const auto& packet : packets) w.bytes(packet.bytes);
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
    return result;
}

std::vector<std::byte> MakeEsds(Bytes info, std::uint32_t averageBitrate, std::uint32_t maximumBitrate,
    std::uint32_t bufferBytes, std::uint8_t objectType) {
    std::vector<std::byte> out;
    Writer w(out);
    // Four-byte expandable sizes, as most writers use.
    const auto open = [&](std::uint32_t tag, std::size_t size) {
        w.u8(tag);
        w.u8(0x80 | ((size >> 21) & 0x7f)); w.u8(0x80 | ((size >> 14) & 0x7f)); w.u8(0x80 | ((size >> 7) & 0x7f)); w.u8(size & 0x7f);
    };
    const std::size_t specific = info.empty() ? 0 : 5 + info.size();
    const std::size_t decoder = 13 + specific;
    w.u32(0);
    open(0x03, 3 + 5 + decoder + 5 + 1);
    w.u16(1); w.u8(0);
    open(0x04, decoder);
    w.u8(objectType); w.u8(0x15); // audio stream, not upstream
    w.u8(bufferBytes >> 16); w.u16(bufferBytes);
    w.u32(maximumBitrate); w.u32(averageBitrate);
    if (!info.empty()) { open(0x05, info.size()); w.bytes(info); }
    open(0x06, 1);
    w.u8(2);
    return out;
}
} // namespace arken::fmt::mp4
