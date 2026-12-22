#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include "arken_fmt_mp4_v1/mp4.hpp"

// Apple Lossless (ALAC) in MP4, M4A and QuickTime files, over Apple's open-source codec.
// Memory-only, bounded, no global state. Decoding and encoding are bit exact.
namespace arken::fmt::alac {
inline constexpr std::string_view revision = "arken-fmt-alac-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    container,             // see DecodeResult::containerError / EncodeResult::containerError
    unsupported_codec,     // the file has audio, but not Apple Lossless
    missing_config,        // no ALAC configuration ("magic cookie") in the sample entry
    invalid_config,        // too short, or a field no encoder writes
    unsupported_version,   // compatibleVersion above 0
    unsupported_bit_depth, // not 16, 20, 24 or 32
    channel_limit,
    sample_rate_limit,
    frame_size_limit,      // packets longer than maximumFrameLength
    corrupt_packet,        // damaged or incomplete packet (DecodeResult::packet)
    sample_limit,          // frames * channels exceeds maximumTotalSamples, or repeated packets without audio exceed the source size
    no_samples,            // nothing to decode or encode
    unsupported_edit_list, // playback rate other than 1, or repeats beyond the sample limit
    multiple_descriptions, // the track switches to a different configuration
    invalid_audio,         // inconsistent model or a sample outside its bit depth
    output_limit,
    allocation_failed,
    codec_failed
};
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;

struct Limits {
    mp4::Limits container;
    std::uint32_t maximumChannels = 8; // the codec has no more
    std::uint32_t maximumSampleRate = 768000;
    std::uint32_t maximumFrameLength = 65536; // frames per packet; every known encoder writes 4096
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels
};

// ALACSpecificConfig plus the optional channel layout record that may follow it.
struct Config {
    std::uint32_t frameLength = 0;
    std::uint32_t compatibleVersion = 0, bitDepth = 0, pb = 0, mb = 0, kb = 0, channels = 0, maxRun = 0;
    std::uint32_t maxFrameBytes = 0, averageBitrate = 0, sampleRate = 0;
    std::uint32_t layoutTag = 0; // CoreAudio channel layout tag; 0 when the cookie has none
};
// Accepts the bare configuration and the older form wrapped in 'frma' and 'alac' atoms.
// nullopt when it is too short.
[[nodiscard]] std::optional<Config> ParseConfig(Bytes cookie) noexcept;

struct DecodeOptions {
    std::uint32_t audioTrack = 0; // 1-based among audio tracks; 0: the first Apple Lossless one
};
struct DecodeReport {
    std::uint32_t audioTrack = 0;      // 1-based number of the decoded track among audio tracks
    std::uint64_t packets = 0, emptyPackets = 0; // emptyPackets: packets that hold no frames
    std::uint64_t leadingFramesTrimmed = 0, trailingFramesTrimmed = 0; // edit list or iTunSMPB
    std::uint32_t editsApplied = 0;
    std::uint64_t emptyFrames = 0;     // leading or inner silence of the edit list, not inserted
    bool channelsReordered = false;    // ALAC order brought into WAVE order
    bool channelLayoutAssumed = false; // more than two channels and no layout record: ALAC default order
    bool channelLayoutIgnored = false; // a layout record outside the ALAC set: stream order kept, no mask
    bool containerRateDiffers = false; // the configuration's sample rate won over the sample entry's
};
struct DecodeResult {
    Error error = Error::none;
    mp4::Error containerError = mp4::Error::none;
    std::uint64_t packet = 0; // 1-based packet of corrupt_packet
    std::string codec;        // fourcc of the track, or of the first audio track for unsupported_codec
    arken::audio::v1::Audio audio;
    DecodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Decodes one Apple Lossless track of a parsed movie. `source` is the span given to mp4::Parse.
[[nodiscard]] DecodeResult Decode(Bytes source, const mp4::Movie&, const DecodeOptions& = {}, const Limits& = {}) noexcept;
// Parse and decode.
[[nodiscard]] DecodeResult Decode(Bytes source, const DecodeOptions& = {}, const Limits& = {}) noexcept;

struct EncodeReport {
    std::uint32_t storedBits = 0;      // 16, 20, 24 or 32
    std::uint32_t widenedFrom = 0;     // the model's depth when it had to be widened (exact, scaled by a power of two)
    std::uint64_t packets = 0;
    bool layoutAssumed = false;        // 3, 5, 6 or 7 channels without a mask: the WAVE default order was assumed
    bool sidesAsBacks = false;         // side surrounds are stored as ALAC's Ls/Rs and read back as rear surrounds
    bool layoutNotRepresentable = false; // stored as discrete channels in model order, without speaker positions
};
struct EncodeResult {
    Error error = Error::none;
    mp4::Error containerError = mp4::Error::none;
    std::vector<std::byte> bytes;
    EncodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// An M4A file with one Apple Lossless track, 4096 frames per packet. Deterministic.
[[nodiscard]] EncodeResult Encode(const arken::audio::v1::Audio&, const Limits& = {}) noexcept;
} // namespace arken::fmt::alac

// Registers the output format alac and Apple Lossless decoders for m4a, mp4, mov and alac.
void arken_fmt_alac_register(arken::file_conversion::v1::registry::Registry&);
