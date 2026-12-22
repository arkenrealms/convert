#include "pcm_layout.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::mp4 {
namespace internal {
PcmLayout DescribePcm(const SampleEntry& e) noexcept {
    PcmLayout l;
    l.pcm = true;
    l.bits = e.bitsPerSample;
    const auto whole = [&](std::uint32_t maximum) {
        if (l.bits == 0 || l.bits % 8 != 0 || l.bits > maximum) l.error = Error::unsupported_pcm;
        else l.width = l.bits / 8;
    };
    const auto wide = [&](std::uint32_t bits, bool bigEndian) { l.bits = bits; l.width = bits / 8; l.bigEndian = bigEndian; };
    const auto isFloat = [&](std::uint32_t bits) { l.bits = bits; l.width = bits / 8; l.error = Error::unsupported_float; };
    switch (e.codec) {
    case Tag("sowt"): case Tag("twos"):
        if (l.bits == 0) l.bits = 16;
        l.bigEndian = e.codec == Tag("twos");
        whole(32);
        break;
    case Tag("raw "): case Tag("NONE"): case 0:
        if (l.bits == 0) l.bits = 8;
        l.bigEndian = true;
        whole(16);
        l.isSigned = l.bits != 8;
        break;
    case Tag("in24"): wide(24, !e.littleEndian); break;
    case Tag("in32"): wide(32, !e.littleEndian); break;
    case Tag("42ni"): wide(24, false); break;
    case Tag("23ni"): wide(32, false); break;
    case Tag("fl32"): case Tag("23lf"): isFloat(32); break;
    case Tag("fl64"): case Tag("46lf"): isFloat(64); break;
    case Tag("ulaw"): case 0x6d730007: wide(16, false); l.width = 1; l.companding = Companding::ulaw; break;
    case Tag("alaw"): case 0x6d730006: wide(16, false); l.width = 1; l.companding = Companding::alaw; break;
    case Tag("lpcm"):
        if (e.entryVersion != 2) { l.bigEndian = !e.littleEndian; whole(32); break; }
        if (e.channels == 0 || e.samplesPerPacket != 1 || e.bytesPerPacket % e.channels != 0
            || e.bytesPerPacket / e.channels > 8 || ((e.formatFlags & 0x20) != 0 && e.channels > 1)) {
            l.error = Error::unsupported_pcm;
            break;
        }
        l.width = e.bytesPerPacket / e.channels;
        l.bigEndian = (e.formatFlags & 2) != 0;
        l.isSigned = (e.formatFlags & 4) != 0;
        l.alignedHigh = (e.formatFlags & 0x10) != 0;
        if (e.formatFlags & 1) l.error = Error::unsupported_float;
        else if (l.width == 0 || l.width > 4 || l.bits < 4 || l.bits > l.width * 8) l.error = Error::unsupported_pcm;
        break;
    case Tag("ipcm"): case Tag("fpcm"):
        if (const auto* config = e.box(Tag("pcmC")); config && config->payload.size() >= 6) {
            l.bigEndian = (std::to_integer<std::uint32_t>(config->payload[4]) & 1) == 0;
            l.bits = std::to_integer<std::uint32_t>(config->payload[5]);
            if (e.codec == Tag("fpcm")) isFloat(l.bits);
            else whole(32);
        } else l.error = Error::unsupported_pcm;
        break;
    default: return {};
    }
    if (e.channels > 0 && e.channels <= 256) l.frameBytes = l.width * e.channels;
    return l;
}

std::uint64_t Rescale(std::uint64_t value, std::uint64_t to, std::uint64_t from) noexcept {
    if (from == 0) return 0;
    if (to == from) return value;
    __extension__ using Wide = unsigned __int128;
    const Wide scaled = (Wide(value) * to + from / 2) / from;
    return scaled > ~std::uint64_t(0) ? ~std::uint64_t(0) : static_cast<std::uint64_t>(scaled);
}
} // namespace internal

namespace {
using internal::Companding;
using internal::PcmLayout;
std::uint32_t Byte(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t Word(Bytes b, std::size_t p) { return (Byte(b, p) << 24) | (Byte(b, p + 1) << 16) | (Byte(b, p + 2) << 8) | Byte(b, p + 3); }

std::int32_t Ulaw(std::uint32_t code) {
    code = ~code & 0xff;
    const auto magnitude = static_cast<std::int32_t>((((code & 15) << 3) + 0x84) << ((code >> 4) & 7)) - 0x84;
    return (code & 0x80) ? -magnitude : magnitude;
}
std::int32_t Alaw(std::uint32_t code) {
    code ^= 0x55;
    const auto exponent = (code >> 4) & 7;
    std::uint32_t magnitude = ((code & 15) << 4) + 8;
    if (exponent) magnitude = (magnitude + 0x100) << (exponent - 1);
    return (code & 0x80) ? static_cast<std::int32_t>(magnitude) : -static_cast<std::int32_t>(magnitude);
}

// CoreAudio channel labels, in file order. Empty: no usable declaration.
std::vector<std::uint32_t> LayoutLabels(const SampleEntry& e, bool& declared) {
    constexpr std::uint32_t L = 1, R = 2, C = 3, F = 4, S = 5, T = 6, Lc = 7, Rc = 8, B = 9, X = 33, Y = 34; // S/T surrounds, X/Y rear surrounds
    struct Known { std::uint32_t tag; std::array<std::uint8_t, 8> labels; };
    static constexpr Known known[] = {
        {100, {C}}, {101, {L, R}}, {108, {L, R, S, T}}, {113, {L, R, C}}, {114, {C, L, R}}, {115, {L, R, C, B}}, {116, {C, L, R, B}},
        {117, {L, R, C, S, T}}, {118, {L, R, S, T, C}}, {119, {L, C, R, S, T}}, {120, {C, L, R, S, T}},
        {121, {L, R, C, F, S, T}}, {122, {L, R, S, T, C, F}}, {123, {L, C, R, S, T, F}}, {124, {C, L, R, S, T, F}},
        {125, {L, R, C, F, S, T, B}}, {126, {L, R, C, F, S, T, Lc, Rc}}, {127, {C, Lc, Rc, L, R, S, T, F}},
        {128, {L, R, C, F, S, T, X, Y}}, {131, {L, R, B}}, {132, {L, R, S, T}}, {133, {L, R, F}}, {134, {L, R, F, B}},
        {135, {L, R, F, S, T}}, {136, {L, R, C, F}}, {137, {L, R, C, F, B}}, {138, {L, R, S, T, F}}};
    std::vector<std::uint32_t> labels;
    if (const auto* chan = e.box(Tag("chan")); chan && chan->payload.size() >= 16) {
        const Bytes p = chan->payload;
        const auto tag = Word(p, 4), bitmap = Word(p, 8), count = Word(p, 12);
        declared = true;
        if (tag == 0x10000) {
            for (std::uint32_t bit = 0; bit < 11; ++bit)
                if (bitmap & (1u << bit)) labels.push_back(bit + 1);
            if (bitmap >> 11) labels.clear();
        } else if (tag == 0) {
            if (count == e.channels && count <= (p.size() - 16) / 20)
                for (std::uint32_t i = 0; i < count; ++i) labels.push_back(Word(p, 16 + std::size_t(i) * 20));
        } else {
            for (const auto& candidate : known)
                if (tag == ((candidate.tag << 16) | e.channels))
                    for (const auto label : candidate.labels)
                        if (label) labels.push_back(label);
        }
        // A discrete or bitmap-free declaration ("no layout known") says nothing.
        if ((tag >> 16) == 147 || (tag == 0x10000 && bitmap == 0) || (tag == 0 && count == 0) || tag == 0xffffffffu || (tag >> 16) == 0xffff) declared = false;
    } else if (const auto* chnl = e.box(Tag("chnl")); chnl && chnl->payload.size() >= 6) {
        // ISO 14496-12 channel layout: only version 0 with explicit speaker positions is mapped.
        const Bytes p = chnl->payload;
        declared = true;
        static constexpr std::array<std::uint8_t, 15> speakers = {L, R, C, F, S, T, Lc, Rc, X, Y, B, 0, 0, 10, 11};
        if (Byte(p, 0) == 0 && (Byte(p, 4) & 1) && Byte(p, 5) == 0 && p.size() - 6 >= e.channels)
            for (std::uint32_t i = 0; i < e.channels; ++i) {
                const auto position = Byte(p, 6 + i);
                labels.push_back(position < speakers.size() ? speakers[position] : 0);
            }
        else if (Byte(p, 0) == 0 && (Byte(p, 4) & 1) && ((Byte(p, 5) == 1 && e.channels == 1) || (Byte(p, 5) == 2 && e.channels == 2))) declared = false;
    }
    return labels;
}
// WAVE speaker bit of every channel, or empty when the layout has no exact WAVE equivalent.
std::vector<std::uint32_t> SpeakerBits(const std::vector<std::uint32_t>& labels, std::uint32_t channels) {
    if (labels.size() != channels) return {};
    const bool rear = std::find(labels.begin(), labels.end(), 33u) != labels.end();
    std::vector<std::uint32_t> bits;
    std::uint32_t mask = 0;
    for (const auto label : labels) {
        std::uint32_t bit = 0;
        if (label >= 1 && label <= 11) bit = 1u << (label - 1);
        if (rear && (label == 5 || label == 6)) bit = label == 5 ? 0x200 : 0x400; // sides beside rears
        if (label == 33) bit = 0x10;
        if (label == 34) bit = 0x20;
        if (bit == 0 || (mask & bit)) return {};
        mask |= bit;
        bits.push_back(bit);
    }
    return bits;
}
struct Segment { std::uint64_t start, count; };
} // namespace

bool IsPcm(const SampleEntry& entry) noexcept { return internal::DescribePcm(entry).pcm; }

PcmResult DecodePcm(Bytes source, const Movie& movie, const Track& track, const Limits& limits) noexcept {
    PcmResult result;
    const auto fail = [&](Error error) { result.error = error; result.audio = {}; return result; };
    try {
        const auto* entry = track.entry();
        if (!entry) return fail(track.tableError == Error::none ? Error::no_samples : track.tableError);
        const auto& e = *entry;
        if (e.encrypted) return fail(Error::encrypted);
        auto layout = internal::DescribePcm(e);
        if (!layout.pcm) return fail(Error::unsupported_codec);
        if (layout.error != Error::none) return fail(layout.error);
        if (e.channels == 0 || e.channels > limits.maximumChannels || layout.frameBytes == 0) return fail(Error::channel_limit);
        if (e.sampleRate == 0 || e.sampleRate > limits.maximumSampleRate) return fail(Error::sample_rate_limit);
        if (track.tableError != Error::none) return fail(track.tableError);
        if (e.externalData) return fail(Error::external_data);
        if (track.tableSkipped || track.sampleCount == 0) return fail(Error::no_samples);

        // FFmpeg 6.x writes 24-bit ipcm with a pcmC box that says 32 bits. A table with one frame
        // per sample is unambiguous, so the stored sample size wins over the declared one.
        if (const auto& run = track.runs.front(); e.codec == Tag("ipcm") && run.duration == 1 && track.timescale == e.sampleRate
            && run.size != layout.frameBytes && run.size % e.channels == 0 && run.size / e.channels >= 1 && run.size / e.channels <= 4) {
            layout.width = run.size / e.channels;
            layout.bits = layout.width * 8;
            layout.frameBytes = run.size;
            result.report.sampleSizeCorrected = true;
        }

        std::uint64_t frames = 0, expected = track.runs.front().decodeTime, gap = 0;
        for (const auto& run : track.runs) {
            if (run.description != 0) return fail(Error::multiple_descriptions);
            if (run.size % layout.frameBytes != 0) return fail(Error::invalid_sample_table);
            const std::uint64_t bytes = std::uint64_t(run.size) * run.count;
            if (run.offset > source.size() || bytes > source.size() - run.offset) return fail(Error::truncated);
            frames += bytes / layout.frameBytes;
            gap += run.decodeTime - expected; // decode times never run backwards
            expected = run.decodeTime + std::uint64_t(run.duration) * run.count;
            if (frames > limits.maximumTotalSamples / e.channels) return fail(Error::sample_limit);
        }
        if (frames == 0) return fail(Error::no_samples);
        result.report.timelineGapFrames = internal::Rescale(gap, e.sampleRate, track.timescale);

        // Presentation: which frames, in which order.
        std::vector<Segment> segments;
        std::uint64_t presented = 0;
        for (const auto& edit : track.edits)
            if (edit.mediaTime >= 0 && edit.rate != 0x10000) return fail(Error::unsupported_edit_list);
        const auto trim = AudioTrimming(movie, track, e.sampleRate);
        result.report.emptyFrames = trim.emptyFrames;
        if (!trim.complex) {
            if (trim.start >= frames) return fail(Error::no_samples);
            const auto left = frames - trim.start;
            segments.push_back({trim.start, trim.frames ? std::min(*trim.frames, left) : left});
            presented = segments[0].count;
            result.report.leadingFramesTrimmed = trim.start;
            result.report.trailingFramesTrimmed = left - presented;
            result.report.editsApplied = trim.source == Trim::Source::none ? 0 : 1;
        } else {
            result.report.emptyFrames = 0;
            for (const auto& edit : track.edits) {
                if (edit.mediaTime < 0) {
                    const auto empty = internal::Rescale(edit.duration, e.sampleRate, movie.timescale);
                    result.report.emptyFrames += std::min(~std::uint64_t(0) - result.report.emptyFrames, empty);
                    continue;
                }
                ++result.report.editsApplied;
                const auto start = internal::Rescale(static_cast<std::uint64_t>(edit.mediaTime), e.sampleRate, track.timescale);
                if (start >= frames) continue;
                const auto count = std::min(internal::Rescale(edit.duration, e.sampleRate, movie.timescale), frames - start);
                segments.push_back({start, count});
                presented += count; // each term <= 2^26 and at most 2^32 edits: no overflow
                if (presented > limits.maximumTotalSamples / e.channels) return fail(Error::unsupported_edit_list);
            }
        }
        if (presented == 0) return fail(Error::no_samples);

        auto& audio = result.audio;
        audio.sampleRate = e.sampleRate; audio.channels = e.channels; audio.bitsPerSample = layout.bits; audio.frames = frames;
        result.report.sampleRateRounded = e.sampleRateRounded;
        result.report.companded = layout.companding != Companding::none;
        audio.samples.resize(static_cast<std::size_t>(frames * e.channels));
        std::size_t out = 0;
        const std::uint32_t width = layout.width, unused = 32 - layout.bits;
        for (const auto& run : track.runs) {
            const auto bytes = static_cast<std::size_t>(std::uint64_t(run.size) * run.count);
            const auto data = source.subspan(static_cast<std::size_t>(run.offset), bytes);
            for (std::size_t p = 0; p < bytes; p += width) {
                std::uint32_t raw = 0;
                if (layout.bigEndian) for (std::uint32_t i = 0; i < width; ++i) raw = (raw << 8) | Byte(data, p + i);
                else for (std::uint32_t i = width; i-- > 0;) raw = (raw << 8) | Byte(data, p + i);
                std::int32_t value = 0;
                if (layout.companding == Companding::ulaw) value = Ulaw(raw);
                else if (layout.companding == Companding::alaw) value = Alaw(raw);
                else {
                    if (layout.alignedHigh) raw >>= width * 8 - layout.bits;
                    if (!layout.isSigned) raw ^= 1u << (layout.bits - 1);
                    value = static_cast<std::int32_t>(raw << unused) >> unused; // sign extension (C++20: arithmetic)
                }
                audio.samples[out++] = value;
            }
        }

        if (segments.size() == 1) {
            auto& s = audio.samples;
            const auto from = static_cast<std::ptrdiff_t>(segments[0].start * e.channels);
            const auto count = static_cast<std::ptrdiff_t>(segments[0].count * e.channels);
            if (from != 0) std::copy(s.begin() + from, s.begin() + from + count, s.begin());
            s.resize(static_cast<std::size_t>(count));
        } else {
            std::vector<std::int32_t> joined;
            joined.reserve(static_cast<std::size_t>(presented * e.channels));
            for (const auto& segment : segments) {
                const auto from = audio.samples.begin() + static_cast<std::ptrdiff_t>(segment.start * e.channels);
                joined.insert(joined.end(), from, from + static_cast<std::ptrdiff_t>(segment.count * e.channels));
            }
            audio.samples = std::move(joined);
        }
        audio.frames = presented;

        bool declared = false;
        const auto bits = SpeakerBits(LayoutLabels(e, declared), e.channels);
        if (bits.empty()) result.report.channelLayoutIgnored = declared;
        else {
            std::vector<std::uint32_t> order(e.channels);
            for (std::uint32_t i = 0; i < e.channels; ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return bits[a] < bits[b]; });
            std::uint32_t mask = 0;
            for (const auto bit : bits) mask |= bit;
            const bool plain = (e.channels == 1 && mask == 4) || (e.channels == 2 && mask == 3);
            if (!plain) audio.channelMask = mask;
            if (!std::is_sorted(order.begin(), order.end())) {
                result.report.channelsReordered = true;
                std::vector<std::int32_t> frame(e.channels);
                for (std::size_t p = 0; p < audio.samples.size(); p += e.channels) {
                    for (std::uint32_t i = 0; i < e.channels; ++i) frame[i] = audio.samples[p + order[i]];
                    std::copy(frame.begin(), frame.end(), audio.samples.begin() + static_cast<std::ptrdiff_t>(p));
                }
            }
        }
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
    return result;
}
} // namespace arken::fmt::mp4
