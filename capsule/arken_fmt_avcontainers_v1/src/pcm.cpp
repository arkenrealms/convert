#include "common.hpp"

// Uncompressed, companded and ADPCM audio, plus the DVD and Blu-ray LPCM packings.
namespace arken::fmt::avcontainers::detail {
namespace {
using arken::audio::v1::Audio;
constexpr std::array<std::uint16_t, 89> imaSteps = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
    1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr std::int8_t adjust2[2] = {-1, 2}, adjust3[4] = {-1, -1, 2, 4}, adjust4[8] = {-1, -1, -1, -1, 2, 4, 6, 8},
    adjust5[16] = {-1, -1, -1, -1, -1, -1, -1, -1, 1, 2, 4, 6, 8, 10, 13, 16};
struct ImaState {
    int predictor = 0, index = 0;
    // The reference shift-and-add expansion for a code of `bits` bits, sign in the top bit.
    int step(unsigned code, unsigned bits) noexcept {
        int size = imaSteps[std::size_t(index)], difference = 0;
        for (unsigned mask = 1u << (bits - 2); mask; mask >>= 1) {
            if (code & mask) difference += size;
            size >>= 1;
        }
        difference += size;
        const unsigned top = 1u << (bits - 1);
        predictor = std::clamp(predictor + ((code & top) ? -difference : difference), -32768, 32767);
        const unsigned magnitude = code & (top - 1);
        index += bits == 2 ? adjust2[magnitude] : bits == 3 ? adjust3[magnitude] : bits == 4 ? adjust4[magnitude] : adjust5[magnitude];
        index = std::clamp(index, 0, 88);
        return predictor;
    }
};
int S16(std::uint32_t v) noexcept { return v >= 0x8000u ? int(v) - 0x10000 : int(v); }

Audio Begin(const Context& ctx, const AudioFormat& f, std::uint32_t bits, std::uint64_t frames) {
    CheckSamples(ctx, frames, f.channels);
    Audio audio;
    audio.sampleRate = f.sampleRate;
    audio.channels = f.channels;
    audio.bitsPerSample = bits;
    audio.channelMask = f.channelMask;
    audio.frames = frames;
    audio.samples.reserve(std::size_t(frames) * f.channels);
    return audio;
}
Audio Pcm(Context& ctx, const AudioFormat& f, View v) {
    const std::uint32_t width = f.containerBits / 8;
    const std::uint32_t frameBytes = width * f.channels;
    auto audio = Begin(ctx, f, f.containerBits, v.size / frameBytes);
    const std::size_t count = std::size_t(audio.frames) * f.channels;
    std::uint32_t padding = 0;
    const std::uint32_t unused = f.containerBits - f.validBits;
    const bool big = f.codec == Codec::pcmBigEndian;
    for (std::size_t i = 0, p = 0; i < count; ++i, p += width) {
        std::uint32_t raw = 0;
        for (std::uint32_t k = 0; k < width; ++k) raw |= std::uint32_t(v[p + k]) << (8 * (big ? width - 1 - k : k));
        raw <<= 32 - f.containerBits;
        if (width == 1) raw ^= 0x80000000u; // 8-bit storage is unsigned
        const auto sample = static_cast<std::int32_t>(raw) >> (32 - f.containerBits);
        padding |= static_cast<std::uint32_t>(sample) & ((1u << unused) - 1);
        audio.samples.push_back(sample);
    }
    // Significant bits below the container width are honoured only when the padding is empty.
    if (unused && !padding) {
        for (auto& sample : audio.samples) sample >>= unused;
        audio.bitsPerSample = f.validBits;
    }
    ctx.count("trailing_partial_bytes", v.size % frameBytes);
    return audio;
}
Audio Companded(Context& ctx, const AudioFormat& f, View v) {
    auto audio = Begin(ctx, f, 16, v.size / f.channels);
    const std::size_t count = std::size_t(audio.frames) * f.channels;
    for (std::size_t i = 0; i < count; ++i) {
        const bool a = f.codec == Codec::alaw;
        const unsigned code = v[i] ^ (a ? 0x55u : 0xffu);
        const unsigned exponent = (code >> 4) & 7u, mantissa = code & 15u;
        int magnitude = 0;
        if (a) magnitude = exponent ? int(((mantissa << 4) + 0x108u) << (exponent - 1)) : int((mantissa << 4) + 8u);
        else magnitude = int(((mantissa << 3) + 0x84u) << exponent) - 0x84;
        const bool negative = a ? !(code & 0x80u) : (code & 0x80u) != 0;
        audio.samples.push_back(negative ? -magnitude : magnitude);
    }
    ctx.count("trailing_partial_bytes", v.size % f.channels);
    return audio;
}
// Frames in one IMA or Microsoft ADPCM block of `bytes` bytes; 0 when it holds none.
std::uint64_t BlockFrames(const AudioFormat& f, std::uint64_t bytes) noexcept {
    if (f.codec == Codec::imaAdpcm) {
        const std::uint64_t head = 4ull * f.channels;
        return bytes < head ? 0 : 1 + (bytes - head) / head * 8;
    }
    const std::uint64_t head = 7ull * f.channels;
    return bytes < head ? 0 : 2 + (bytes - head) * 2 / f.channels;
}
void ImaBlock(Context& ctx, const AudioFormat& f, View v, std::size_t p, std::size_t bytes, Audio& audio) {
    std::array<ImaState, 8> state;
    const std::uint32_t channels = f.channels;
    for (std::uint32_t c = 0; c < channels; ++c) {
        state[c].predictor = S16(v.le16(p + 4 * c));
        state[c].index = v[p + 4 * c + 2];
        if (state[c].index > 88) {
            ctx.damage("corrupt_stream", "An ADPCM block header is out of range.");
            state[c].index = 88;
        }
        audio.samples.push_back(state[c].predictor);
    }
    const std::size_t head = 4 * std::size_t(channels);
    std::array<std::array<int, 8>, 8> group{};
    for (std::size_t at = p + head; at + head <= p + bytes; at += head) {
        for (std::uint32_t c = 0; c < channels; ++c)
            for (std::uint32_t i = 0; i < 8; ++i) group[c][i] = state[c].step((v[at + 4 * c + i / 2] >> (4 * (i & 1u))) & 15u, 4);
        for (std::uint32_t i = 0; i < 8; ++i)
            for (std::uint32_t c = 0; c < channels; ++c) audio.samples.push_back(group[c][i]);
    }
}
void MsBlock(Context& ctx, const AudioFormat& f, View v, std::size_t p, std::uint64_t frames, Audio& audio) {
    constexpr std::array<int, 16> adaptation = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
    struct State { std::array<int, 2> coefficient{}; std::int64_t delta = 0, s1 = 0, s2 = 0; };
    std::array<State, 8> state;
    const std::uint32_t channels = f.channels;
    for (std::uint32_t c = 0; c < channels; ++c) {
        std::size_t predictor = v[p + c];
        if (predictor >= f.coefficients.size()) {
            ctx.damage("corrupt_stream", "An ADPCM block header is out of range.");
            predictor = 0;
        }
        state[c].coefficient = f.coefficients[predictor];
        state[c].delta = S16(v.le16(p + channels + 2 * c));
        state[c].s1 = S16(v.le16(p + 3 * channels + 2 * c));
        state[c].s2 = S16(v.le16(p + 5 * channels + 2 * c));
    }
    for (std::uint32_t c = 0; c < channels; ++c) audio.samples.push_back(std::int32_t(state[c].s2));
    for (std::uint32_t c = 0; c < channels; ++c) audio.samples.push_back(std::int32_t(state[c].s1));
    const std::size_t body = p + 7 * std::size_t(channels);
    const std::size_t codes = std::size_t(frames - 2) * channels;
    for (std::size_t i = 0; i < codes; ++i) {
        auto& s = state[i % channels];
        const unsigned code = (i & 1) ? v[body + i / 2] & 15u : v[body + i / 2] >> 4;
        const int signedCode = code >= 8 ? int(code) - 16 : int(code);
        const auto predicted = (s.s1 * s.coefficient[0] + s.s2 * s.coefficient[1]) / 256 + signedCode * s.delta;
        s.s2 = s.s1;
        s.s1 = std::clamp<std::int64_t>(predicted, -32768, 32767);
        s.delta = std::clamp<std::int64_t>(s.delta * adaptation[code] / 256, 16, 0x7fffffff / 768);
        audio.samples.push_back(std::int32_t(s.s1));
    }
}
Audio Adpcm(Context& ctx, const AudioFormat& f, View v) {
    const std::uint64_t blocks = v.size / f.blockAlign, last = v.size % f.blockAlign;
    const std::uint64_t whole = BlockFrames(f, f.blockAlign), partial = BlockFrames(f, last);
    if (!whole) Fail("invalid_header", "The ADPCM block size is too small for its channel count.");
    auto audio = Begin(ctx, f, 16, blocks * whole + partial); // both factors are below 2^32
    for (std::uint64_t i = 0; i <= blocks; ++i) {
        const std::size_t p = std::size_t(i * f.blockAlign), bytes = std::size_t(i < blocks ? f.blockAlign : last);
        const auto frames = i < blocks ? whole : partial;
        if (!frames) continue;
        if (f.codec == Codec::imaAdpcm) ImaBlock(ctx, f, v, p, bytes, audio);
        else MsBlock(ctx, f, v, p, frames, audio);
    }
    if (!partial) ctx.count("trailing_partial_bytes", last);
    ctx.add("lossy_source", "true");
    return audio;
}
// Flash ADPCM: every tag restarts with a 2-bit code size, then blocks of 4096 frames.
struct SwfShape { std::uint32_t bits = 0; std::uint64_t frames = 0; };
SwfShape SwfTag(View v, const Segment& s, std::uint32_t channels) noexcept {
    if (!s.size) return {};
    const std::uint32_t bits = (v[s.offset] >> 6) + 2u;
    const std::uint64_t total = std::uint64_t(s.size) * 8 - 2, head = 22ull * channels, block = head + 4095ull * bits * channels;
    SwfShape shape{bits, total / block * 4096};
    if (total % block >= head) shape.frames += 1 + (total % block - head) / (std::uint64_t(bits) * channels);
    return shape;
}
Audio SwfAdpcm(Context& ctx, const AudioFormat& f, const Elementary& track) {
    const View v{track.bytes.data(), track.bytes.size()};
    std::uint64_t frames = 0;
    for (const auto& s : track.segments) frames += SwfTag(v, s, f.channels).frames;
    auto audio = Begin(ctx, f, 16, frames);
    for (const auto& s : track.segments) {
        const auto shape = SwfTag(v, s, f.channels);
        std::uint64_t bit = std::uint64_t(s.offset) * 8 + 2;
        const auto take = [&](std::uint32_t count) {
            std::uint32_t value = 0;
            for (; count; --count, ++bit) value = (value << 1) | ((v[std::size_t(bit / 8)] >> (7 - bit % 8)) & 1u);
            return value;
        };
        std::array<ImaState, 2> state;
        for (std::uint64_t i = 0; i < shape.frames; ++i)
            for (std::uint32_t c = 0; c < f.channels; ++c) {
                if (i % 4096 == 0) {
                    state[c].predictor = S16(take(16));
                    state[c].index = int(take(6));
                    audio.samples.push_back(state[c].predictor);
                } else audio.samples.push_back(state[c].step(take(shape.bits), shape.bits));
            }
    }
    ctx.add("lossy_source", "true");
    return audio;
}
// Joins the sample bytes that follow a fixed header in every packet; the header must not change.
std::vector<std::uint8_t> StripHeaders(Context& ctx, const Elementary& track, std::size_t header, std::size_t from, std::uint32_t mask) {
    std::vector<std::uint8_t> out;
    out.reserve(track.bytes.size());
    std::optional<std::uint32_t> expected;
    const View v{track.bytes.data(), track.bytes.size()};
    for (const auto& s : track.segments) {
        if (s.size < header) {
            ctx.damage("corrupt_stream", "An LPCM packet is shorter than its header.");
            continue;
        }
        const auto fields = v.be16(s.offset + from) & mask;
        if (expected && *expected != fields)
            Fail("unsupported_variant", "The LPCM audio changes its sample format inside the track.");
        expected = fields;
        const auto first = track.bytes.begin() + std::ptrdiff_t(s.offset + header);
        out.insert(out.end(), first, first + std::ptrdiff_t(s.size - header));
    }
    if (!expected) Fail("no_audio_data", "The audio track holds no complete audio frame.");
    return out;
}
// DVD LPCM: 16-bit big-endian, or groups of two frames whose high 16-bit words come first and
// whose low bytes (24-bit) or low nibbles (20-bit) follow.
Audio DvdLpcm(Context& ctx, AudioFormat f, const Elementary& track) {
    // header: substream id, frame count, access unit pointer (2), flags, format, dynamic range
    const auto data = StripHeaders(ctx, track, 7, 4, 0x00ff);
    unsigned fields = 0;
    for (const auto& s : track.segments)
        if (s.size >= 7) fields = track.bytes[s.offset + 5];
    constexpr std::uint32_t rates[4] = {48000, 96000, 44100, 32000};
    const unsigned quantisation = fields >> 6;
    if (quantisation == 3) Fail("unsupported_variant", "The DVD LPCM sample size is reserved.");
    f.sampleRate = rates[(fields >> 4) & 3u];
    f.channels = (fields & 7u) + 1;
    CheckShape(ctx, f.sampleRate, f.channels);
    f.containerBits = f.validBits = 16;
    f.codec = Codec::pcmBigEndian;
    const View v{data.data(), data.size()};
    if (!quantisation) return Pcm(ctx, f, v);
    const std::uint32_t bits = quantisation == 1 ? 20 : 24, words = 2 * f.channels;
    const std::size_t group = std::size_t(words) * bits / 8;
    auto audio = Begin(ctx, f, bits, v.size / group * 2);
    for (std::size_t p = 0; p + group <= v.size; p += group)
        for (std::uint32_t i = 0; i < words; ++i) {
            const std::int32_t high = S16(v.be16(p + 2 * i));
            const std::size_t low = p + 2 * std::size_t(words);
            if (bits == 24) audio.samples.push_back(high * 256 + v[low + i]);
            else audio.samples.push_back(high * 16 + ((i & 1u) ? v[low + i / 2] & 15 : v[low + i / 2] >> 4));
        }
    ctx.count("trailing_partial_bytes", v.size % group);
    return audio;
}
// Blu-ray LPCM: a 4-byte header per packet, big-endian samples, an unused channel after an odd
// channel count, and an order that differs from WAVE for layouts with surround channels.
Audio BlurayLpcm(Context& ctx, AudioFormat f, const Elementary& track) {
    struct Layout { std::uint32_t channels, mask; std::array<std::uint8_t, 8> order; }; // order[output] = stored index
    constexpr std::array<Layout, 12> layouts = {{{0, 0, {}}, {1, 0x4, {0}}, {0, 0, {}}, {2, 0x3, {0, 1}}, {3, 0x7, {0, 1, 2}},
        {3, 0x103, {0, 1, 2}}, {4, 0x107, {0, 1, 2, 3}}, {4, 0x603, {0, 1, 2, 3}}, {5, 0x607, {0, 1, 2, 3, 4}},
        {6, 0x60f, {0, 1, 2, 5, 3, 4}}, {7, 0x637, {0, 1, 2, 4, 5, 3, 6}}, {8, 0x63f, {0, 1, 2, 7, 4, 5, 3, 6}}}};
    const auto data = StripHeaders(ctx, track, 4, 2, 0xffc0);
    std::uint32_t fields = 0;
    for (const auto& s : track.segments)
        if (s.size >= 4) fields = (std::uint32_t(track.bytes[s.offset + 2]) << 8) | track.bytes[s.offset + 3];
    const std::uint32_t layout = fields >> 12, rate = (fields >> 8) & 15u, depth = (fields >> 6) & 3u;
    if (layout >= layouts.size() || !layouts[layout].channels || (rate != 1 && rate != 4 && rate != 5) || !depth)
        Fail("unsupported_variant", "The Blu-ray LPCM layout, sample rate or sample size is reserved.");
    f.channels = layouts[layout].channels;
    f.sampleRate = rate == 1 ? 48000 : rate == 4 ? 96000 : 192000;
    if (f.channels > 2) f.channelMask = layouts[layout].mask;
    CheckShape(ctx, f.sampleRate, f.channels);
    const std::uint32_t bits = depth == 1 ? 16 : depth == 2 ? 20 : 24, width = depth == 1 ? 2 : 3;
    const View v{data.data(), data.size()};
    const std::size_t frameBytes = std::size_t(f.channels + (f.channels & 1u)) * width;
    auto audio = Begin(ctx, f, bits, v.size / frameBytes);
    for (std::size_t p = 0; p + frameBytes <= v.size; p += frameBytes)
        for (std::uint32_t c = 0; c < f.channels; ++c) {
            const std::size_t at = p + std::size_t(layouts[layout].order[c]) * width;
            if (width == 2) audio.samples.push_back(S16(v.be16(at)));
            else audio.samples.push_back((S16(v.be16(at)) * 256 + v[at + 2]) >> (24 - bits));
        }
    ctx.count("trailing_partial_bytes", v.size % frameBytes);
    return audio;
}
}

Audio DecodeAudio(Context& ctx, const AudioFormat& f, const Elementary& track) {
    ctx.add("audio_pieces", track.segments.size());
    if (track.bytes.empty()) Fail("no_audio_data", "The audio track holds no data.");
    const View v{track.bytes.data(), track.bytes.size()};
    if (f.codec == Codec::mpeg) return DecodeMpegAudio(ctx, f, track);
    if (f.codec == Codec::dvdLpcm) return DvdLpcm(ctx, f, track);
    if (f.codec == Codec::blurayLpcm) return BlurayLpcm(ctx, f, track);
    CheckShape(ctx, f.sampleRate, f.channels);
    if (f.channels > 8) Fail("channel_limit", "The channel count is above the limit.");
    switch (f.codec) {
        case Codec::pcm: case Codec::pcmBigEndian: return Pcm(ctx, f, v);
        case Codec::alaw: case Codec::mulaw: return Companded(ctx, f, v);
        case Codec::imaAdpcm: case Codec::msAdpcm: return Adpcm(ctx, f, v);
        case Codec::swfAdpcm: return SwfAdpcm(ctx, f, track);
        default: break;
    }
    Fail("unsupported_codec", "The audio codec is not decoded by this conversion.");
}
} // namespace arken::fmt::avcontainers::detail
