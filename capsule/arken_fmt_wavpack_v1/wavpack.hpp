#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// WavPack 4/5 audio (.wv) over the canonical integer PCM model. The capsule walks and
// verifies the whole block structure itself before libwavpack (pinned 5.9.0) decodes it, so a
// damaged, truncated or unsupported file is a typed failure and never silence or a partial
// result. Memory-only, bounded, no files, threads or global state.
namespace arken::fmt::wavpack {
inline constexpr std::string_view revision = "arken-fmt-wavpack-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_version, invalid_header, invalid_layout,
    corrupt_block, unsupported_metadata, unsupported_float, unsupported_dsd, unsupported_correction_file,
    no_audio, channel_limit, sample_rate_limit, sample_limit, metadata_limit, corrupt_stream,
    checksum_mismatch, unsupported_bit_depth, invalid_audio, empty_audio, output_limit,
    allocation_failed, codec_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels
    std::uint32_t maximumChannels = 32;
    std::uint32_t maximumTags = 16;              // ID3 and APE tags around the audio
    std::uint32_t maximumTagBytes = 64u * 1024 * 1024; // any single tag
};
enum class Md5 : std::uint32_t {
    absent,         // the file stores none
    verified,       // matches the decoded audio in the original file's sample layout
    not_comparable  // stored and different, but the source is lossy: it describes the original, not this audio
};
// What was read and what was deliberately not carried into the model.
struct Report {
    std::uint32_t streamVersion = 0;         // of the first audio block, 0x402..0x410
    std::uint64_t blocks = 0;                // WavPack blocks, audio and metadata
    bool lossy = false;                      // hybrid mode without its correction file, or dropped low bits;
                                             // false when the stored MD5 proves nothing was lost
    bool unknownLength = false;              // the header did not declare a length; every block was counted
    Md5 md5 = Md5::absent;
    std::uint64_t wrapperBytes = 0;          // stored RIFF/AIFF/CAF... header and trailer bytes, dropped
    std::uint32_t channelIdentities = 0;     // identities of non-Microsoft channels, dropped
    std::uint32_t unknownMetadata = 0;       // optional metadata items this version does not know, dropped
    std::uint32_t id3v1Tags = 0, id3v2Tags = 0, apeTags = 0;
    std::uint64_t tagBytes = 0;
    std::uint64_t trailingBytes = 0;         // bytes after complete audio that are neither blocks nor tags
};
struct DecodeResult {
    Error error = Error::none;
    arken::audio::v1::Audio audio;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    bool channelMaskDropped = false; // the mask names more speakers than there are channels, or is the one WavPack
                                     // implies (mono 4, stereo 3, multichannel 0) and so reads back as "none"
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// Lossless, default compression mode, MD5 stored, no tags. 4..32 bits.
[[nodiscard]] EncodeResult Encode(const arken::audio::v1::Audio&, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::wavpack

void arken_fmt_wavpack_register(arken::file_conversion::v1::registry::Registry&);
