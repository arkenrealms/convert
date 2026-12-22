#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Audio processing over the canonical integer PCM model: sample-rate conversion, channel
// mapping and bit-depth conversion. Memory-only, bounded and deterministic; no third-party
// code. NOTES.md documents the profile; the numbers below are the tested contract.
namespace arken::fmt::audiofx {
inline constexpr std::string_view revision = "arken-fmt-audiofx-v1-r1";

// Resampler design, relative to r = min(source rate, target rate).
//  - passband 0 .. passbandEdge * r: gain within +/- passbandRippleDb
//    (44.1 kHz: 20.0 kHz; 48 kHz: 21.8 kHz);
//  - transition passbandEdge * r .. stopbandEdge * r;
//  - from stopbandEdge * r (the lower Nyquist frequency) up, images and aliases are
//    attenuated by at least stopbandAttenuationDb.
inline constexpr double passbandEdge = 0.4535;
inline constexpr double stopbandEdge = 0.5;
inline constexpr double passbandRippleDb = 0.0001;
inline constexpr double stopbandAttenuationDb = 115.0;

inline constexpr std::uint32_t minimumTargetRate = 8000, maximumTargetRate = 384000;
inline constexpr std::uint32_t maximumSourceRate = 768000; // only when resampling
// A result above freeResultSamples (frames * channels) may hold at most maximumExpansion times
// the source frames: a tiny file that declares 1 Hz cannot demand minutes of filtering.
inline constexpr std::uint64_t maximumExpansion = 96, freeResultSamples = 4ull * 1024 * 1024;

enum class Error : std::uint32_t {
    none, invalid_audio, invalid_option, channel_limit, sample_rate_limit, sample_limit,
    unsupported_bit_depth, unsupported_channel_mapping, unsupported_channel_layout,
    audio_too_short, allocation_failed
};
enum class Dither : std::uint32_t { none, tpdf };
// Gain of the 5.1/7.1 to stereo matrix: scaled so that full-scale input cannot clip, or the
// literal ITU-R BS.775 coefficients (1, 0.7071, 0.7071), which saturate on loud material.
enum class Downmix : std::uint32_t { normalized, unity };

struct Settings { // an absent field leaves that property unchanged
    std::optional<std::uint32_t> sampleRate; // 8000..384000
    std::optional<std::uint32_t> channels;   // 1..8
    std::optional<std::uint32_t> bitDepth;   // 8, 16, 24, 32
    Dither dither = Dither::none;
    Downmix downmix = Downmix::normalized;
};
struct Limits {
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels, source and result
    std::uint32_t maximumChannels = 64; // source channels; more than 8 only without a channel change
};
struct Outcome {
    std::uint64_t clippedSamples = 0; // output samples saturated to the target range
    bool changed = false;             // false: the result equals the source
    bool exact = true;                // false: samples were filtered, mixed or rounded
    bool dithered = false;            // dither is skipped when every result is exact
    bool layoutAssumed = false;       // 5.1/7.1 without a declared mask read in WAVE order
    bool lfeDropped = false;          // the LFE channel does not enter the stereo downmix
    double mixGain = 1.0;             // factor applied on top of the BS.775 coefficients
};
struct Result {
    Error error = Error::none;
    arken::audio::v1::Audio audio;
    Outcome outcome;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Order of operations: channel mix, resample, scale to the target depth, dither, round
// half to even, saturate. Everything before the rounding is double precision, so samples
// are rounded exactly once.
[[nodiscard]] Result Process(const arken::audio::v1::Audio&, const Settings&, const Limits& = {}) noexcept;
// round(frames * to / from), halves up; the length Process returns. Rates must be nonzero.
[[nodiscard]] std::uint64_t ResampledFrames(std::uint64_t frames, std::uint32_t from, std::uint32_t to) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::audiofx

// Registers the audio Filter (options sample_rate, channels, bit_depth, dither, downmix).
// This capsule registers no format.
void arken_fmt_audiofx_register(arken::file_conversion::v1::registry::Registry&);
