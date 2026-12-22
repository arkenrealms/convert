#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Sun/NeXT audio (.au, .snd): big-endian header (magic ".snd", data offset, data size,
// encoding, sample rate, channels) followed by interleaved samples. Memory-only, bounded.
namespace arken::fmt::au {
inline constexpr std::string_view revision = "arken-fmt-au-v1-r2";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_header, unsupported_encoding,
    channel_limit, sample_rate_limit, sample_limit, unsupported_bit_depth, invalid_audio, output_limit,
    invalid_option, unfinalized_header
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // frames * channels
    std::uint32_t maximumChannels = 8;
    std::uint32_t maximumAnnotationBytes = 1024 * 1024;
    // Integer depth that IEEE float encodings convert to: 16, 24 or 32.
    std::uint32_t floatBitDepth = 24;
};
struct DecodeResult {
    Error error = Error::none;
    arken::audio::v1::Audio audio;
    std::uint32_t annotationBytes = 0; // header annotation skipped, never carried
    std::uint32_t encoding = 0;        // the header's encoding number
    std::uint64_t trailingBytes = 0;   // bytes after the declared audio data, never carried
    bool unknownLength = false;        // the header held 0xffffffff: the data ran to the end of the file
    // IEEE float sources only: values beyond +-1.0 and NaN samples (see samples.hpp).
    bool floatSource = false;
    std::uint64_t clippedSamples = 0, nanSamples = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Linear PCM encodings 2 (8-bit), 3 (16-bit), 4 (24-bit) and 5 (32-bit); G.711 mu-law (1) and
// A-law (27) expanded to 16 bits; IEEE float (6) and double (7) converted to
// Limits::floatBitDepth. A data size of 0xffffffff means "to end of file". Other encodings are
// typed rejections.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// Writes a 24-byte header and big-endian samples; bitsPerSample must be 8, 16, 24 or 32.
[[nodiscard]] EncodeResult Encode(const arken::audio::v1::Audio&, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::au

// Registers the format, its decoder/encoder and a sample with the converter's registry.
void arken_fmt_au_register(arken::file_conversion::v1::registry::Registry&);
