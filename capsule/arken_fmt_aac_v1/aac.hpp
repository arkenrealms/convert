#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// AAC audio: ADTS streams, and AAC tracks inside MP4, M4A, MOV and 3GP files (through
// arken_fmt_mp4_v1). Decoding and AAC-LC encoding use the pinned Fraunhofer FDK AAC library
// 2.0.3, whose licence grants no patent licence (see NOTES.md). Memory-only, bounded,
// no global state.
namespace arken::fmt::aac {
inline constexpr std::string_view revision = "arken-fmt-aac-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    source_limit,
    truncated,             // the last ADTS frame or tag is cut off
    wrong_magic,           // not an ADTS stream
    unsupported_adif,      // AAC in an ADIF file
    unsupported_latm,      // AAC in a LATM/LOAS stream
    invalid_header,        // ADTS header with reserved or impossible fields
    lost_sync,             // bytes between ADTS frames that are not a tag
    format_change,         // sample rate, channels or profile change inside the stream
    corrupt_stream,        // the decoder rejected a frame
    container_error,       // the MP4 capsule rejected the file; DecodeResult::code and ::message say why
    unsupported_codec,     // the track is not AAC (detail: the codec)
    unsupported_profile,   // AAC object type outside the profile (detail: the object type)
    missing_configuration, // mp4a track without an AudioSpecificConfig
    invalid_configuration,
    unsupported_channel_layout, // program config element with a layout the library cannot map
    unsupported_edit_list,
    no_samples,
    channel_limit,
    sample_limit,
    sample_rate_unsupported, // encoder: not an AAC rate; no resampling here
    invalid_audio,
    invalid_option,
    bitrate_unavailable,   // encoder: the bitrate does not fit the sample rate and channels
    output_limit,
    allocation_failed,
    codec_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // decoded frames * channels, before trimming
    std::uint64_t maximumItems = 2'000'000;                  // ADTS frames, or MP4 sample runs
};
struct DecodeOptions {
    // false: any damaged frame fails the whole decode. true: damaged frames are concealed,
    // junk between ADTS frames is skipped, and both are counted.
    bool skipDamaged = false;
    std::uint32_t audioTrack = 1; // MP4 only: 1-based among audio tracks
};
struct DecodeReport {
    std::string profile;             // "AAC-LC", "HE-AAC", "HE-AAC v2", "AAC-LD", ...
    std::string container;           // "ADTS" or the MP4 brand
    std::uint64_t packets = 0;       // access units decoded
    std::uint32_t coreSampleRate = 0;
    std::uint32_t coreChannels = 0;
    std::uint64_t leadingFramesTrimmed = 0, trailingFramesTrimmed = 0;
    bool encoderDelayUnknown = false; // no edit list or iTunSMPB: nothing was trimmed
    std::uint64_t startDelayFrames = 0; // empty edits, not written as silence
    std::uint32_t editsApplied = 0;
    bool monoPartsDuplicated = false; // parametric stereo present only in a part of the stream
    bool faacDelay = false;           // the trimmed delay is the known one of FAAC, whose name is in the stream
    bool assumedSideSpeakers = false; // configuration 7 read as 7.1 with side speakers, as FFmpeg writes it
    bool relabelledProfile = false;   // labelled AAC Main, SSR or LTP, but only AAC-LC tools are used
    std::uint64_t damagedPackets = 0; // skipDamaged only
    std::uint64_t skippedBytes = 0;   // skipDamaged only
    std::uint32_t tagsDropped = 0;
    std::uint32_t tracks = 0, audioTracks = 0, videoTracks = 0; // MP4 only
};
struct DecodeResult {
    Error error = Error::none;
    std::string code, message; // of the failure, naming the codec or packet
    arken::audio::v1::Audio audio; // 16-bit, WAVE channel order; channelMask above two channels
    DecodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// ID3v2 tags before or between frames, and ID3v1/APEv2 tags at the end, are skipped.
[[nodiscard]] DecodeResult DecodeAdts(Bytes source, const DecodeOptions& = {}, const Limits& = {}) noexcept;
// The selected audio track must be AAC. Edit list and iTunSMPB are applied.
[[nodiscard]] DecodeResult DecodeMp4(Bytes source, const DecodeOptions& = {}, const Limits& = {}) noexcept;
// ADTS header at the start (after ID3v2), confirmed by the next frame.
[[nodiscard]] bool SniffAdts(Bytes source) noexcept;

enum class Target : std::uint32_t { adts, m4a };
struct EncodeOptions {
    std::optional<std::uint32_t> bitrateKbps; // constant bitrate; default 128 stereo, 96 mono, or the maximum if lower
    std::optional<std::uint32_t> vbr;         // 1 (smallest) .. 5 (best); excludes bitrateKbps
};
struct EncodeReport {
    std::uint32_t bitrate = 0;       // average, bits per second
    std::uint32_t encoderDelay = 0;  // frames in front of the first sample
    std::uint32_t padding = 0;       // frames behind the last sample
    std::uint64_t packets = 0;
    bool roundedTo16Bit = false;
};
struct EncodeResult {
    Error error = Error::none;
    std::string code, message;
    std::vector<std::byte> bytes;
    EncodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// AAC-LC, 1 or 2 channels, 8000..96000 Hz AAC rates.
[[nodiscard]] EncodeResult Encode(const arken::audio::v1::Audio&, Target, const EncodeOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::aac

// Registers aac, AAC decoders for m4a, mp4, mov and threegp, and encoders for aac and m4a.
void arken_fmt_aac_register(arken::file_conversion::v1::registry::Registry&);
