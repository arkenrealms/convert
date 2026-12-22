#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <array>

// AMR speech files in the RFC 4867 section 5 single-channel storage format: a magic line
// ("#!AMR\n" or "#!AMR-WB\n") followed by 20 ms frames, each a one-byte header (frame type,
// quality bit) and an octet-aligned payload. Memory-only, bounded. AMR-NB (8 kHz) is read
// and written, AMR-WB (16 kHz) is read; the codecs are opencore-amr 0.1.6.
namespace arken::fmt::amr {
inline constexpr std::string_view revision = "arken-fmt-amr-v1-r1";

enum class Band : std::uint32_t { narrow, wide };
[[nodiscard]] constexpr std::uint32_t SampleRate(Band band) noexcept { return band == Band::narrow ? 8000 : 16000; }
[[nodiscard]] constexpr std::uint32_t FrameSamples(Band band) noexcept { return band == Band::narrow ? 160 : 320; }

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, wrong_band, multichannel, reserved_frame_type,
    no_frames, sample_limit, frame_limit, output_limit, unsupported_sample_rate,
    unsupported_channels, unsupported_bit_depth, invalid_audio, invalid_mode, allocation_failed, codec_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 128ull * 1024 * 1024; // decoded or encoded PCM samples
    std::uint64_t maximumFrames = 1'000'000;                  // 20 ms frames: 5 h 33 min
};
// What the frame headers said. Counted before anything is decoded.
struct FrameStats {
    std::uint64_t frames = 0;
    std::array<std::uint64_t, 9> speechFrames{}; // per speech mode (8 in AMR-NB, 9 in AMR-WB)
    std::uint64_t sidFrames = 0;        // comfort-noise descriptors
    std::uint64_t noDataFrames = 0;     // discontinuous transmission: synthesised by the decoder
    std::uint64_t lostFrames = 0;       // AMR-WB SPEECH_LOST: concealed by the decoder
    std::uint64_t badQualityFrames = 0; // quality bit 0 on a speech or SID frame: concealed
    std::uint64_t paddingBitsSet = 0;   // headers with a non-zero reserved bit (ignored)
};
struct DecodeResult {
    Error error = Error::none;
    arken::audio::v1::Audio audio;
    FrameStats stats;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t frames = 0;
    std::uint32_t paddedSamples = 0; // silence added to complete the last 20 ms frame
    explicit operator bool() const noexcept { return error == Error::none; }
};
// AMR-NB speech modes 0..7 and AMR-WB speech modes 0..8, in kbps.
[[nodiscard]] std::string_view ModeName(Band, std::uint32_t mode) noexcept;
inline constexpr std::uint32_t defaultMode = 7; // 12.2 kbps

// Every frame yields exactly FrameSamples(band) samples of 16-bit mono PCM. The whole frame
// structure is validated before the first frame is decoded.
[[nodiscard]] DecodeResult Decode(Band, std::span<const std::byte>, const Limits& = {}) noexcept;
// AMR-NB at one fixed mode, discontinuous transmission off. Mono, 8000 Hz, 16-bit only.
[[nodiscard]] EncodeResult EncodeNarrowband(const arken::audio::v1::Audio&, std::uint32_t mode = defaultMode,
    const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::amr

// Registers amr and awb, their decoders, the amr encoder and samples with the converter's registry.
void arken_fmt_amr_register(arken::file_conversion::v1::registry::Registry&);
