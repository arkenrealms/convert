#include "codec.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <new>
#include <vector>

#include <pvamrwbdecoder.h>
#include <pvamrwbdecoder_api.h>
#include <pvamrwbdecoder_cnst.h>
// Needs the type names of the headers above.
#include <dtx.h>

namespace arken::fmt::amr::detail {
// The frame logic of upstream's amrwb/wrapper.cpp (D_IF_decode), itself 3GPP TS 26.173's
// decoder main loop, with the quality bit honoured and every buffer initialised.
struct WidebandDecoder::State {
    std::vector<std::max_align_t> memory;
    void* codec = nullptr;
    int16* scratch = nullptr;
    std::array<int16, KAMRWB_NB_BITS_MAX> bits{};
    int16 previousMode = 0;
    bool homing = false, homed = true;
    RX_State received{};
};
WidebandDecoder::WidebandDecoder() : state_(std::make_unique<State>()) {
    const auto size = static_cast<std::size_t>(pvDecoder_AmrWbMemRequirements());
    state_->memory.resize(size / sizeof(std::max_align_t) + 1);
    pvDecoder_AmrWb_Init(&state_->codec, state_->memory.data(), &state_->scratch);
    state_->received.prev_ft = RX_SPEECH_GOOD;
    state_->received.prev_mode = 0;
}
WidebandDecoder::~WidebandDecoder() = default;

void WidebandDecoder::decode(std::uint32_t type, bool good, std::span<const std::uint8_t> payload,
                             std::span<std::int16_t, 320> out) {
    auto& s = *state_;
    std::array<uint8, 64> octets{};
    std::copy_n(payload.begin(), std::min(payload.size(), octets.size()), octets.begin());
    auto mode = static_cast<int16>(type);
    int16 received = RX_NO_DATA;
    mime_unsorting(octets.data(), s.bits.data(), &received, &mode, good ? 1 : 0, &s.received);
    const bool speech = type < 9; // only speech frames can be decoder homing frames
    if (received == RX_NO_DATA || received == RX_SPEECH_LOST) mode = s.previousMode;
    else s.previousMode = mode;
    if (!speech) {
        s.homing = false;
    } else if (s.homed) {
        s.homing = pvDecoder_AmrWb_homing_frame_test_first(s.bits.data(), mode) != 0;
    }
    if (s.homing && s.homed) {
        std::fill(out.begin(), out.end(), static_cast<std::int16_t>(EHF_MASK));
    } else {
        int16 length = 0;
        pvDecoder_AmrWb(mode, s.bits.data(), out.data(), &length, s.codec, received, s.scratch);
    }
    for (auto& sample : out) sample = static_cast<std::int16_t>(sample & ~3); // 14-bit codec output
    if (speech && !s.homed) s.homing = pvDecoder_AmrWb_homing_frame_test(s.bits.data(), mode) != 0;
    if (s.homing) pvDecoder_AmrWb_Reset(s.codec, 1);
    s.homed = s.homing;
}
}
