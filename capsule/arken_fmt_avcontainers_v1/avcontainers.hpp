#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Audio extraction from legacy video containers: AVI (RIFF and OpenDML), Flash Video, MPEG
// transport streams and MPEG program streams. One audio track is demultiplexed and decoded to
// integer PCM; video is never decoded, only listed in the report. Memory-only, bounded.
namespace arken::fmt::avcontainers {
inline constexpr std::string_view revision = "arken-fmt-avcontainers-v1-r1";

struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels
    std::uint64_t maximumItems = 1'000'000;                  // audio chunks, tags or packets kept
    std::uint32_t maximumChannels = 8;
    std::uint32_t maximumSampleRate = 768'000;
    std::uint32_t maximumStreams = 256;                      // streams declared by one file
    std::uint32_t maximumResyncBytes = 1024 * 1024;          // one search for the next valid structure
};
struct Options {
    std::uint32_t track = 1; // 1-based among the audio streams, in declaration order
    // false: a truncated or damaged file is a typed failure. true: the readable audio is
    // decoded and every damaged place is counted in the report ("damaged_places").
    bool tolerateDamage = false;
};
struct Result {
    std::string code;    // empty on success, otherwise a stable snake_case identifier
    std::string message;
    arken::audio::v1::Audio audio;
    arken::file_conversion::v1::registry::Report report;
    explicit operator bool() const noexcept { return code.empty(); }
};
[[nodiscard]] Result DecodeAvi(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result DecodeFlv(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result DecodeMpegTs(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result DecodeMpegPs(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
} // namespace arken::fmt::avcontainers

// Registers avi, flv, mpegts and mpegps (decoders to the audio model) with their samples.
void arken_fmt_avcontainers_register(arken::file_conversion::v1::registry::Registry&);
