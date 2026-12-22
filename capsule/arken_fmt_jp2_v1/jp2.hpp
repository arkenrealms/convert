#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// JPEG 2000 (ISO/IEC 15444-1): the JP2 container, single-codestream JPX (15444-2) and JPH
// (15444-15) files, and bare codestreams. The container is parsed and written here; the
// codestream goes through the pinned OpenJPEG library over a bounded memory stream.
// Memory-only, single-threaded, deterministic. See NOTES.md for the profile.
namespace arken::fmt::jp2 {
inline constexpr std::string_view revision = "arken-fmt-jp2-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, wrong_magic, truncated, invalid_container, invalid_codestream,
    missing_tiles, dimension_limit, pixel_limit, complexity_limit, component_limit,
    unsupported_bit_depth, unsupported_compression, missing_codestream,
    fragmented_codestream, multiple_codestreams, unsupported_composition, invalid_palette,
    invalid_channel_definition, unsupported_channels, unsupported_cmyk, unsupported_lab,
    unsupported_colour_space, colour_channel_mismatch, invalid_icc_profile, icc_profile_limit,
    unsupported_icc_profile, codec_failure, allocation_failed,
    invalid_image, invalid_options, output_limit
};
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumPixels = 16ull * 1024 * 1024;
    std::uint32_t maximumDimension = 16384;
    // Work and memory that the codestream header can demand independently of its pixel count.
    std::uint64_t maximumBlocksPerTile = 1024 * 1024;       // precincts plus code-blocks
    std::uint64_t maximumPackets = 16ull * 1024 * 1024;     // all tiles, components, resolutions, layers
    // Positions that the packet progressions (every POC entry walks them again) step through.
    // Precinct sizes that differ per component make them far exceed the packet count.
    std::uint64_t maximumPacketVisits = 128ull * 1024 * 1024;
    std::uint32_t maximumTiles = 16384;                     // the codec keeps about 12 KiB per tile
    std::uint32_t maximumIccBytes = 4 * 1024 * 1024;
};

enum class Container : std::uint32_t { codestream, jp2, jpx, jph };
enum class Alpha : std::uint32_t { none, straight, premultiplied, assumed };
enum class ColourSource : std::uint32_t { srgb, gray, sycc, icc, assumed_gray, assumed_rgb, assumed_sycc };

// What the source held and what happened to it.
struct Info {
    Container container = Container::codestream;
    std::uint32_t components = 0;          // codestream components
    std::uint32_t bitsPerChannel = 0;      // highest precision of the channels used
    std::uint32_t signedComponents = 0;    // converted by adding half the range
    std::uint32_t upsampledComponents = 0; // subsampled components replicated to full size
    std::uint32_t tiles = 0, tileParts = 0, layers = 0, resolutions = 0;
    bool reversible = false;               // 5/3 transform in the main header
    bool highThroughput = false;           // HTJ2K block coder
    ColourSource colour = ColourSource::srgb;
    Alpha alpha = Alpha::none;
    std::uint32_t paletteEntries = 0;
    std::uint64_t paletteIndicesClamped = 0;
    bool paletteDepthCorrected = false;    // entries exceed their declared depth
    bool componentMappingAssumed = false;  // palette without a usable cmap box
    std::uint32_t channelsDropped = 0;     // channels of unspecified meaning
    std::uint32_t colourSpecificationsIgnored = 0;
    bool profileIgnored = false;           // DecodeOptions::ignoreProfile took effect
    std::uint32_t metadataBoxesDropped = 0; // xml, uuid, resolution, ... boxes
    std::uint32_t codestreamsIgnored = 0;  // further codestreams of a JP2 file
    std::uint64_t trailingBytesIgnored = 0;
    bool headerMismatch = false;           // ihdr disagrees with the codestream, which governs
    bool missingEndMarker = false;         // every tile-part complete, only EOC absent
    std::uint32_t codecWarnings = 0;
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    Info info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct DecodeOptions {
    // Reads the samples as sRGB (or gray) instead of converting them with the embedded ICC
    // profile. The only way to read a file whose profile is broken.
    bool ignoreProfile = false;
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}, const DecodeOptions& = {}) noexcept;

struct EncodeOptions {
    bool container = true;      // JP2 file; false: bare codestream
    std::uint32_t quality = 0;  // target PSNR in dB, 20..100 (irreversible 9/7); 0: not set
    std::uint32_t rate = 0;     // target compression ratio, 2..1000 (irreversible 9/7); 0: not set
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint32_t components = 0; // 1 gray, 2 gray+alpha, 3 RGB, 4 RGBA
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Reversible 5/3 unless quality or rate (not both) is set. Gray and opaque images are
// written with fewer components; the decoded pixels are the same.
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const EncodeOptions& = {},
                                  const Limits& = {}) noexcept;
} // namespace arken::fmt::jp2

// Registers jp2, j2k and jpx with the converter's registry.
void arken_fmt_jp2_register(arken::file_conversion::v1::registry::Registry&);
