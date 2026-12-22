#pragma once
#include "arken_fmt_pcm_v1/pcm.hpp"
#include "arken_fmt_pcm_v1/samples.hpp"
#include <cstring>

// Private: the container parsers reduce a file to one bounded sample span plus a Layout,
// and DecodeSamples turns that into the canonical model.
namespace arken::fmt::pcm::detail {
enum class Coding { integer, ieeeFloat, mulaw, alaw, msAdpcm, imaWav, imaQt };

struct Layout {
    Coding coding = Coding::integer;
    bool bigEndian = false;
    bool offsetBinary = false;     // unsigned integer storage
    std::uint32_t channels = 0, sampleRate = 0;
    std::uint32_t width = 0;       // bytes per stored sample (integer, float, G.711)
    std::uint32_t validBits = 0;   // integer: significant bits, left-justified in width
    std::optional<std::uint32_t> channelMask;
    std::uint32_t blockAlign = 0;  // ADPCM block bytes, all channels
    std::vector<std::pair<std::int32_t, std::int32_t>> coefficients; // MS ADPCM, 8.8 fixed point
    std::optional<std::uint64_t> declaredFrames; // ADPCM: exact length, trims final-block padding
};

[[nodiscard]] DecodeResult Fail(std::string code, std::string message);
[[nodiscard]] EncodeResult EncodeFail(std::string code, std::string message);
[[nodiscard]] bool Tag(Bytes, std::size_t at, const char (&id)[5]) noexcept; // bounds-checked
// Channel count and sample rate against the limits; nullopt when admitted.
[[nodiscard]] std::optional<registry::Failure> CheckShape(std::uint64_t channels, std::uint64_t sampleRate, const Limits&);
// Positive finite rate to a whole number. rounded is set when the source rate was fractional.
[[nodiscard]] std::optional<std::uint32_t> WholeRate(double rate, const Limits&, bool& rounded) noexcept;

// `result.report` may already hold container entries; the sample report is appended.
[[nodiscard]] DecodeResult DecodeSamples(Bytes data, const Layout&, const DecodeOptions&, const Limits&, registry::Report);

// ADPCM (adpcm.cpp). Each call decodes one block of `block` into `out` (interleaved) and
// returns false on an invalid block header. Frame counts come from the matching helper.
[[nodiscard]] std::uint64_t MsAdpcmFrames(std::uint64_t blockBytes, std::uint32_t channels) noexcept;  // 0: too short
[[nodiscard]] std::uint64_t ImaWavFrames(std::uint64_t blockBytes, std::uint32_t channels) noexcept;   // 0: too short
[[nodiscard]] bool DecodeMsAdpcmBlock(Bytes block, const Layout&, std::uint64_t frames, std::int32_t* out) noexcept;
[[nodiscard]] bool DecodeImaWavBlock(Bytes block, std::uint32_t channels, std::uint64_t frames, std::int32_t* out) noexcept;
struct ImaState {
    std::int32_t predictor = 0;
    std::int32_t stepIndex = 0;
};
inline constexpr std::uint32_t imaQtPacketBytes = 34, imaQtPacketFrames = 64;
[[nodiscard]] bool DecodeImaQtPacket(Bytes packet, ImaState&, std::uint32_t stride, std::int32_t* out) noexcept;

// Writers.
struct Sink {
    std::vector<std::byte>& out;
    void word(std::uint64_t value, unsigned width, bool bigEndian = false) {
        for (unsigned i = 0; i < width; ++i)
            out.push_back(std::byte((value >> (8 * (bigEndian ? width - 1 - i : i))) & 0xFF));
    }
    void tag(const char (&id)[5]) {
        for (int i = 0; i < 4; ++i) out.push_back(std::byte(std::uint8_t(id[i])));
    }
};
// Model consistency plus every sample in range; nullopt when encodable.
[[nodiscard]] std::optional<registry::Failure> CheckAudio(const Audio&, const Limits&);
// Left-justified samples of ceil(bits / 8) bytes. flip8 stores 8-bit containers as offset binary.
void PutSamples(Sink&, const Audio&, bool bigEndian, bool offsetBinary);
} // namespace arken::fmt::pcm::detail
