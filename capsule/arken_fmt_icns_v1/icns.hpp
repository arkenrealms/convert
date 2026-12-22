#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// Apple icon family (.icns): big-endian header ("icns", total length) followed by typed
// elements (four-byte type, length including its own eight bytes, payload). Each picture
// element is one rendition of the same icon. Memory-only, bounded.
namespace arken::fmt::icns {
inline constexpr std::string_view revision = "arken-fmt-icns-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_header, invalid_element, element_limit,
    no_rendition, rendition_out_of_range, unsupported_variant, unsupported_payload, invalid_png,
    unsupported_png, dimension_limit, model_limit, invalid_image, unsupported_size, output_limit,
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // decoded RGBA8
    std::uint64_t maximumPixels = 8ull * 1024 * 1024;       // of a PNG element
    std::uint32_t maximumDimension = 8192;                  // of a PNG element
    std::uint32_t maximumElements = 1024;
};
enum class Coding : std::uint8_t {
    none,     // not a picture (mask, metadata, nested icon family, unknown type)
    png, jpeg2000, argb, rgb, indexed8, indexed4, mono,
    unknown   // a picture type whose payload is none of the codings it may hold
};
enum class Role : std::uint8_t { rendition, mask, metadata, nestedFamily, unknown };
struct Element {
    std::uint32_t type = 0;                 // four character code, big-endian
    std::uint32_t offset = 0, length = 0;   // payload only
    std::uint32_t width = 0, height = 0;    // PNG: from its IHDR; otherwise what the type means
    Role role = Role::unknown;
    Coding coding = Coding::none;
    bool sizeMismatch = false;              // a PNG whose size is not the one its type names
};
struct Directory {
    Error error = Error::none;
    std::vector<Element> elements;          // file order
    // Indexes into `elements` in preference order: largest pixel area, then the richest
    // coding (png, jpeg2000, argb, rgb, 8-bit, 4-bit, 1-bit), then file order.
    std::vector<std::uint32_t> renditions;
    std::uint64_t trailingBytes = 0;        // after the declared end of the family
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct DecodeResult {
    Error error = Error::none;
    std::string_view detail;                // PNG decoder's own sentence, when it has one
    arken::image::v1::Image image;          // frameCount = number of renditions
    Directory directory;
    std::uint32_t selected = 0;             // index into directory.renditions
    std::uint32_t maskType = 0;             // element that supplied alpha, 0 when none did
    std::uint32_t jpeg2000Skipped = 0;      // better renditions passed over as JPEG 2000
    bool cicpApplied = false;               // colour came from a cICP chunk (sRGB or Display P3)
    std::uint64_t ignoredPayloadBytes = 0;  // after the end of the selected element's data
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::string_view detail;
    std::vector<std::byte> bytes;
    std::uint32_t type = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Reads and classifies the element table without decoding any picture.
[[nodiscard]] Directory ReadDirectory(std::span<const std::byte>, const Limits& = {}) noexcept;
// Without `rendition`: the first decodable entry of Directory::renditions, passing over
// JPEG 2000. With it: exactly that entry, or a typed failure.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, std::optional<std::uint32_t> rendition = std::nullopt,
                                  const Limits& = {}) noexcept;
// One PNG element; the image must be 16, 32, 64, 128, 256, 512 or 1024 pixels square.
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const Limits& = {}) noexcept;
[[nodiscard]] std::string TypeName(std::uint32_t type);  // "ic07"; hexadecimal when not printable
[[nodiscard]] std::string_view CodingName(const Element&) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::icns

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_icns_register(arken::file_conversion::v1::registry::Registry&);
