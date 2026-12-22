#include "core.hpp"
#include <algorithm>

namespace arken::fmt::pcm::detail {
namespace {
constexpr std::array<std::int32_t, 89> imaSteps{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};
constexpr std::array<std::int32_t, 8> imaIndex{-1, -1, -1, -1, 2, 4, 6, 8};
constexpr std::array<std::int32_t, 16> msAdaptation{230, 230, 230, 230, 307, 409, 512, 614,
                                                    768, 614, 512, 409, 307, 230, 230, 230};
std::int32_t Clip16(std::int64_t value) noexcept {
    return std::int32_t(std::clamp<std::int64_t>(value, -32768, 32767));
}
std::int32_t Signed16(Bytes b, std::size_t at, bool bigEndian = false) noexcept {
    return std::int16_t(std::uint16_t(ReadWord(b, at, 2, bigEndian)));
}
void Advance(ImaState& state, std::uint32_t nibble) noexcept {
    state.stepIndex = std::clamp(state.stepIndex + imaIndex[nibble & 7u], 0, 88);
}
// WAV form: the magnitude is one product, ((2m + 1) * step) >> 3.
std::int32_t ExpandWav(ImaState& state, std::uint32_t nibble) noexcept {
    const std::int32_t step = imaSteps[std::size_t(state.stepIndex)];
    const std::int32_t difference = (std::int32_t(2 * (nibble & 7u) + 1) * step) >> 3;
    Advance(state, nibble);
    state.predictor = Clip16((nibble & 8u) ? state.predictor - difference : state.predictor + difference);
    return state.predictor;
}
// QuickTime form: each partial product is truncated separately.
std::int32_t ExpandQt(ImaState& state, std::uint32_t nibble) noexcept {
    const std::int32_t step = imaSteps[std::size_t(state.stepIndex)];
    std::int32_t difference = step >> 3;
    if (nibble & 4u) difference += step;
    if (nibble & 2u) difference += step >> 1;
    if (nibble & 1u) difference += step >> 2;
    Advance(state, nibble);
    state.predictor = Clip16((nibble & 8u) ? state.predictor - difference : state.predictor + difference);
    return state.predictor;
}
struct MsState {
    std::int64_t coefficient1 = 0, coefficient2 = 0;
    std::int64_t delta = 0;
    std::int32_t sample1 = 0, sample2 = 0;
};
std::int32_t ExpandMs(MsState& state, std::uint32_t nibble) noexcept {
    const std::int64_t signedNibble = (nibble & 8u) ? std::int64_t(nibble) - 16 : std::int64_t(nibble);
    // The prediction truncates toward zero, like the reference codec and FFmpeg.
    const std::int64_t predicted = (state.sample1 * state.coefficient1 + state.sample2 * state.coefficient2) / 256
        + signedNibble * state.delta;
    state.sample2 = state.sample1;
    state.sample1 = Clip16(predicted);
    // Floor shift (delta may start negative); the upper bound keeps every product in 32 bits.
    state.delta = std::clamp<std::int64_t>((msAdaptation[nibble] * state.delta) >> 8, 16, 0x7FFFFFFF / 768);
    return state.sample1;
}
} // namespace

std::uint64_t MsAdpcmFrames(std::uint64_t blockBytes, std::uint32_t channels) noexcept {
    const std::uint64_t header = 7ull * channels;
    return blockBytes < header ? 0 : 2 + (blockBytes - header) * 2 / channels;
}
std::uint64_t ImaWavFrames(std::uint64_t blockBytes, std::uint32_t channels) noexcept {
    const std::uint64_t header = 4ull * channels;
    return blockBytes < header ? 0 : 1 + (blockBytes - header) / header * 8;
}
bool DecodeMsAdpcmBlock(Bytes block, const Layout& layout, std::uint64_t frames, std::int32_t* out) noexcept {
    const std::uint32_t channels = layout.channels; // 1 or 2, checked by the caller
    std::array<MsState, 2> states{};
    std::size_t at = 0;
    for (std::uint32_t c = 0; c < channels; ++c) {
        const auto predictor = std::to_integer<std::size_t>(block[at++]);
        if (predictor >= layout.coefficients.size()) return false;
        states[c].coefficient1 = layout.coefficients[predictor].first;
        states[c].coefficient2 = layout.coefficients[predictor].second;
    }
    for (std::uint32_t c = 0; c < channels; ++c, at += 2) states[c].delta = Signed16(block, at);
    for (std::uint32_t c = 0; c < channels; ++c, at += 2) states[c].sample1 = Signed16(block, at);
    for (std::uint32_t c = 0; c < channels; ++c, at += 2) states[c].sample2 = Signed16(block, at);
    for (std::uint32_t c = 0; c < channels; ++c) *out++ = states[c].sample2;
    for (std::uint32_t c = 0; c < channels; ++c) *out++ = states[c].sample1;
    const std::uint64_t nibbles = (frames - 2) * channels;
    for (std::uint64_t i = 0; i < nibbles; ++i) {
        const auto packed = std::to_integer<std::uint32_t>(block[at + std::size_t(i / 2)]);
        *out++ = ExpandMs(states[std::size_t(i % channels)], (i & 1u) ? packed & 15u : packed >> 4);
    }
    return true;
}
bool DecodeImaWavBlock(Bytes block, std::uint32_t channels, std::uint64_t frames, std::int32_t* out) noexcept {
    for (std::uint32_t c = 0; c < channels; ++c) {
        ImaState state;
        state.predictor = Signed16(block, std::size_t(c) * 4);
        state.stepIndex = std::to_integer<std::int32_t>(block[std::size_t(c) * 4 + 2]);
        if (state.stepIndex > 88) return false;
        out[c] = state.predictor;
        for (std::uint64_t i = 0; i + 1 < frames; ++i) {
            // Groups of eight nibbles (four bytes) alternate between channels, low nibble first.
            const std::uint64_t at = 4ull * channels + (i / 8 * channels + c) * 4 + (i % 8) / 2;
            const auto packed = std::to_integer<std::uint32_t>(block[std::size_t(at)]);
            out[std::size_t((i + 1) * channels + c)] = ExpandWav(state, (i & 1u) ? packed >> 4 : packed & 15u);
        }
    }
    return true;
}
bool DecodeImaQtPacket(Bytes packet, ImaState& state, std::uint32_t stride, std::int32_t* out) noexcept {
    const std::int32_t head = Signed16(packet, 0, true);
    const std::int32_t stepIndex = head & 0x7F, predictor = head - stepIndex;
    if (stepIndex > 88) return false;
    // The header stores only the predictor's top nine bits: keep the running value when it agrees.
    const std::int32_t difference = predictor - state.predictor;
    if (state.stepIndex != stepIndex || difference > 0x7F || difference < -0x7F) state = ImaState{predictor, stepIndex};
    for (std::size_t i = 0; i < imaQtPacketFrames; ++i) {
        const auto packed = std::to_integer<std::uint32_t>(packet[2 + i / 2]);
        out[i * stride] = ExpandQt(state, (i & 1u) ? packed >> 4 : packed & 15u);
    }
    return true;
}
} // namespace arken::fmt::pcm::detail
