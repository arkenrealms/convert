#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// PCM containers over the canonical integer audio model: WAV variants the built-in codec
// rejects (float, G.711, ADPCM, RIFX, streamed headers), RF64/BW64, Sony Wave64, AIFF-C
// variants, Apple CAF and headerless PCM. Memory-only and bounded; see NOTES.md.
namespace arken::fmt::pcm {
inline constexpr std::string_view revision = "arken-fmt-pcm-v1-r1";
namespace registry = arken::file_conversion::v1::registry;
using Audio = arken::audio::v1::Audio;
using Bytes = std::span<const std::byte>;

struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels
    std::uint32_t maximumChannels = 8;                       // the canonical model's own ceiling
    std::uint32_t maximumSampleRate = 768000;
    std::uint32_t maximumChunks = 4096;
};
struct DecodeOptions {
    std::uint32_t floatBitDepth = 24; // 16, 24 or 32: integer depth that float samples convert to
};
// On failure `audio` is empty.
struct DecodeResult {
    std::optional<registry::Failure> failure;
    Audio audio;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct EncodeResult {
    std::optional<registry::Failure> failure;
    std::vector<std::byte> bytes;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};

// WAV variants the built-in decoder rejects, plus RF64/BW64 content under a .wav name.
// Plain integer RIFF/WAVE fails fast with "handled_by_builtin".
[[nodiscard]] DecodeResult DecodeWavVariant(Bytes, const DecodeOptions& = {}, const Limits& = {});
// RF64 or BW64 with a leading ds64 chunk.
[[nodiscard]] DecodeResult DecodeRf64(Bytes, const DecodeOptions& = {}, const Limits& = {});
[[nodiscard]] DecodeResult DecodeW64(Bytes, const DecodeOptions& = {}, const Limits& = {});
// AIFF-C fl32/fl64/ulaw/alaw/ima4/in24/in32/42ni/23ni, and integer AIFF whose sample rate is
// not a whole number. Everything the built-in reads fails fast with "handled_by_builtin".
[[nodiscard]] DecodeResult DecodeAiffVariant(Bytes, const DecodeOptions& = {}, const Limits& = {});
[[nodiscard]] DecodeResult DecodeCaf(Bytes, const DecodeOptions& = {}, const Limits& = {});

enum class RawEncoding : std::uint32_t { integer, float32, float64, mulaw, alaw };
struct RawLayout {
    std::uint32_t sampleRate = 0, channels = 0;
    RawEncoding encoding = RawEncoding::integer;
    std::uint32_t bitDepth = 16; // integer only: 8, 16, 24 or 32
    bool bigEndian = false;
    bool isSigned = true;        // integer only
};
[[nodiscard]] DecodeResult DecodeRaw(Bytes, const RawLayout&, const DecodeOptions& = {}, const Limits& = {});

// Integer linear PCM writers, exact for every admitted bit depth (4..32).
[[nodiscard]] EncodeResult EncodeRf64(const Audio&, const Limits& = {});
[[nodiscard]] EncodeResult EncodeW64(const Audio&, const Limits& = {});
[[nodiscard]] EncodeResult EncodeCaf(const Audio&, const Limits& = {});
[[nodiscard]] EncodeResult EncodeRaw(const Audio&, bool bigEndian = false, bool isSigned = true, const Limits& = {});

[[nodiscard]] bool SniffRf64(Bytes) noexcept;
[[nodiscard]] bool SniffW64(Bytes) noexcept;
[[nodiscard]] bool SniffCaf(Bytes) noexcept;
} // namespace arken::fmt::pcm

void arken_fmt_pcm_register(arken::file_conversion::v1::registry::Registry&);
