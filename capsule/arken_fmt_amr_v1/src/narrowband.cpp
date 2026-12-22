#include "codec.hpp"
#include <algorithm>
#include <array>
#include <new>

#include <sp_dec.h>
#include <amrdecode.h>
#include <amrencode.h>
#include <wmf_to_ets.h>

namespace arken::fmt::amr::detail {
// This drives GSMFrameDecode directly instead of upstream's Decoder_Interface_Decode so that
//  - the quality bit selects SPEECH_BAD / SID_BAD (3GPP TS 26.101 table 1c), which the
//    wrapper cannot express, and
//  - the serial-bit buffer is always initialised: AMRDecode leaves it indeterminate for
//    NO_DATA frames and still parses it.
struct NarrowbandDecoder::State {
    void* codec = nullptr;
    ~State() { GSMDecodeFrameExit(&codec); }
};
NarrowbandDecoder::NarrowbandDecoder() : state_(std::make_unique<State>()) {
    Word8 id[] = "Decoder";
    if (GSMInitDecode(&state_->codec, id) != 0 || !state_->codec) throw std::bad_alloc();
}
NarrowbandDecoder::~NarrowbandDecoder() = default;

void NarrowbandDecoder::decode(std::uint32_t type, bool good, std::span<const std::uint8_t> payload,
                               std::span<std::int16_t, 160> out) {
    auto* codec = static_cast<Speech_Decode_FrameState*>(state_->codec);
    std::array<Word16, MAX_SERIAL_SIZE> bits{};
    std::array<UWord8, 32> octets{};
    std::copy_n(payload.begin(), std::min(payload.size(), octets.size()), octets.begin());
    Mode mode = codec->prev_mode;
    RXFrameType received = RX_NO_DATA;
    if (type <= AMR_122) {
        wmf_to_ets(static_cast<Frame_Type_3GPP>(type), octets.data(), bits.data(), &codec->decoder_amrState.common_amr_tbls);
        mode = static_cast<Mode>(type);
        received = good ? RX_SPEECH_GOOD : RX_SPEECH_BAD;
    } else if (type == AMR_SID) {
        wmf_to_ets(AMR_SID, octets.data(), bits.data(), &codec->decoder_amrState.common_amr_tbls);
        // 35 comfort-noise bits, the SID type indicator, then the 3-bit mode indication (LSB first).
        mode = static_cast<Mode>(bits[36] | (bits[37] << 1) | (bits[38] << 2));
        received = !good ? RX_SID_BAD : bits[35] ? RX_SID_UPDATE : RX_SID_FIRST;
    }
    GSMFrameDecode(codec, mode, bits.data(), received, out.data());
    codec->prev_mode = mode;
}

struct NarrowbandEncoder::State {
    void* codec = nullptr;
    void* sidSync = nullptr;
    ~State() { AMREncodeExit(&codec, &sidSync); }
};
NarrowbandEncoder::NarrowbandEncoder() : state_(std::make_unique<State>()) {
    if (AMREncodeInit(&state_->codec, &state_->sidSync, 0) != 0 || !state_->codec || !state_->sidSync) throw std::bad_alloc();
}
NarrowbandEncoder::~NarrowbandEncoder() = default;

std::size_t NarrowbandEncoder::encode(std::uint32_t mode, std::span<const std::int16_t, 160> speech, std::span<std::uint8_t, 32> out) {
    static constexpr std::array<std::size_t, 8> sizes{13, 14, 16, 18, 20, 21, 27, 32};
    if (mode >= sizes.size()) return 0;
    std::array<Word16, 160> input{};
    std::copy(speech.begin(), speech.end(), input.begin());
    auto type = static_cast<Frame_Type_3GPP>(mode);
    const auto size = AMREncode(state_->codec, state_->sidSync, static_cast<Mode>(mode), input.data(), out.data(), &type, AMR_TX_IETF);
    if (type != static_cast<Frame_Type_3GPP>(mode) || size < 0 || static_cast<std::size_t>(size) != sizes[mode]) return 0;
    out[0] = static_cast<std::uint8_t>((mode << 3) | 0x04); // frame type, good quality
    return sizes[mode];
}
}
