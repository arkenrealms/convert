#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <string>

// Matroska (.mkv, .mka) and WebM (.webm): one audio track of the first segment, demuxed by
// a bounded EBML parser and decoded to canonical integer PCM. Memory-only. See NOTES.md for
// the profile. Video, subtitles, attachments, chapters and tags are ignored and counted.
namespace arken::fmt::matroska {
inline constexpr std::string_view revision = "arken-fmt-matroska-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_doctype, unsupported_version, invalid_element,
    metadata_limit, missing_tracks, no_audio_track, track_not_found, unsupported_codec, unsupported_float,
    encrypted_track, unsupported_compression, corrupt_compression, invalid_lacing, frame_limit, frame_size_limit,
    invalid_timestamp, no_audio_data, invalid_codec_header, unsupported_channel_mapping, channel_limit,
    sample_rate_limit, unsupported_bit_depth, corrupt_stream, format_change, checksum_mismatch, sample_limit,
    allocation_failed, codec_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;  // never more than 1 GiB
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024;  // frames * channels of the result
    std::uint64_t maximumExpandedBytes = 256ull * 1024 * 1024; // frames after zlib / header restoration
    std::uint32_t maximumFrames = 1'000'000;                  // codec frames (after lacing) of the selected track
    std::uint32_t maximumFrameBytes = 16u * 1024 * 1024;      // one codec frame, stored or expanded
    std::uint32_t maximumTracks = 256;
    std::uint32_t maximumClusters = 1'000'000;
    std::uint32_t maximumCodecPrivateBytes = 1024 * 1024;
    std::uint32_t maximumChannels = 8;
    std::uint32_t maximumSampleRate = 768000;
};
// What was selected, what was ignored and what was trimmed.
struct Report {
    std::string docType, codecId;
    std::uint64_t trackNumber = 0;
    std::uint32_t audioTracks = 0, videoTracks = 0, subtitleTracks = 0, otherTracks = 0;
    std::uint64_t blocks = 0, codecFrames = 0;     // of the selected track
    std::uint64_t otherBlocks = 0;                 // of every ignored track
    std::uint32_t attachments = 0, chapters = 0, tags = 0; // ignored elements
    std::uint32_t names = 0;                       // segment title and name of the selected track, which the model cannot hold
    std::uint32_t unknownElements = 0, additionalSegments = 0;
    std::uint64_t junkBytes = 0;                   // filler between the header elements of a live stream
    std::uint64_t trailingBytes = 0;               // bytes after the last segment
    std::uint32_t droppedComments = 0;             // Vorbis comments of Vorbis and FLAC headers
    std::uint32_t droppedMetadataBlocks = 0;       // other FLAC metadata blocks (pictures, seek tables, ...)
    bool lossy = false;
    std::uint64_t trimmedLeading = 0, trimmedTrailing = 0; // sample frames
    std::uint64_t delayFrames = 0;                 // Opus pre-skip or CodecDelay, part of trimmedLeading
    std::uint32_t silencedFrames = 0;              // MPEG audio frames whose bit reservoir is missing
    std::uint32_t infoFrames = 0;                  // Xing/Info frames kept in the stream (decoded as silence)
    std::uint32_t concealedFrames = 0;             // empty Opus frames (lost or DTX), concealed by libopus
    std::uint32_t timestampGaps = 0;               // jumps of more than 50 ms: no silence is inserted
    std::int64_t startMicroseconds = 0;            // timestamp of the first decoded block, CodecDelay removed
    bool preSkipDiffers = false;                   // CodecDelay disagrees with OpusHead (OpusHead wins)
    bool flacLengthDiffers = false;                // STREAMINFO describes another length (cut or joined stream)
};
struct DecodeResult {
    Error error = Error::none;
    std::string detail; // codec id or variant that ErrorText mentions; printable ASCII only
    arken::audio::v1::Audio audio;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct DecodeOptions {
    std::uint32_t audioTrack = 1; // 1-based position among the audio tracks, in file order
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
// ErrorMessage plus the detail (for example the codec id), as shown to a person.
[[nodiscard]] std::string ErrorText(const DecodeResult&);
} // namespace arken::fmt::matroska

// Registers mkv, webm and mka, their decoders and samples with the converter's registry.
void arken_fmt_matroska_register(arken::file_conversion::v1::registry::Registry&);
