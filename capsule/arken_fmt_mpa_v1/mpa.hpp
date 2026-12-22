#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// MPEG-1 and MPEG-2 (low sampling frequency) Audio Layer I and Layer II elementary streams
// (.mp1, .mp2, .mpa) to 16-bit PCM. Decode only: there is no encoder. Memory-only, bounded.
namespace arken::fmt::mpa {
inline constexpr std::string_view revision = "arken-fmt-mpa-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, no_frames, truncated, invalid_tag, tag_limit, unsupported_container,
    unsupported_layer, unsupported_version, free_format, layer_change, sample_rate_change,
    channel_change, lost_sync, crc_mismatch, corrupt_frame, frame_limit, sample_limit,
    allocation_failed, codec_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumFrames = 1'000'000;                 // MPEG frames (384 or 1152 samples per channel)
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // PCM frames * channels
    std::uint32_t maximumLeadingBytes = 64 * 1024;           // bytes searched for the first frame
    std::uint32_t maximumTags = 64;
};
struct Settings {
    // Protected frames carry a CRC-16 over the header, bit allocation and scale factor
    // selection. true: a mismatch rejects the file. false: mismatches are counted only.
    bool verifyCrc = true;
    // A file cut inside its last frame is rejected as truncated unless this is set; then
    // the incomplete frame is dropped and its bytes are counted.
    bool allowTruncatedTail = false;
};
enum class Mode : std::uint32_t { stereo = 0, jointStereo = 1, dualChannel = 2, mono = 3 };
struct Report {
    std::uint32_t layer = 0;             // 1 or 2
    std::uint32_t version = 0;           // 1 = MPEG-1, 2 = MPEG-2 low sampling frequencies
    Mode mode = Mode::stereo;            // of the first frame
    std::uint64_t mpegFrames = 0;
    std::uint32_t minimumBitrateKbps = 0, maximumBitrateKbps = 0;
    std::uint64_t protectedFrames = 0;   // frames with a CRC
    std::uint64_t crcMismatches = 0;     // only with verifyCrc = false
    std::uint64_t dualChannelFrames = 0; // two independent programmes kept as left and right
    std::uint64_t emphasisFrames = 0;    // frames that ask for de-emphasis, which is not applied
    std::uint64_t ancillaryFrames = 0;   // frames with non-zero data after the audio, not carried
    std::uint32_t id3v2Tags = 0, id3v1Tags = 0, apeTags = 0;
    std::uint64_t tagBytes = 0;
    std::uint64_t leadingBytes = 0;      // bytes before the first frame that are not a tag
    std::uint64_t trailingZeroBytes = 0; // zero padding after the last frame
    std::uint64_t truncatedTailBytes = 0;// only with allowTruncatedTail = true
};
struct DecodeResult {
    Error error = Error::none;
    std::uint64_t byteOffset = 0; // where the failure was found, best effort
    arken::audio::v1::Audio audio;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Settings& = {}, const Limits& = {}) noexcept;
// True when the bytes (after any ID3v2 tag) start with two consecutive consistent frames of
// this layer, or are exactly one frame of it.
[[nodiscard]] bool Sniff(std::span<const std::byte>, std::uint32_t layer) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::mpa

// Registers mp2 and mp1, their decoders and samples with the converter's registry.
void arken_fmt_mpa_register(arken::file_conversion::v1::registry::Registry&);
