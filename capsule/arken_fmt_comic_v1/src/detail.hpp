#pragma once
#include "arken_fmt_comic_v1/comic.hpp"

namespace arken::fmt::comic::detail {
using Bytes = std::span<const std::byte>;
// Internal control flow only; the public functions turn it into Result::failure.
struct Reject {
    std::string code, message;
};
[[noreturn]] void Fail(std::string code, std::string message);

inline std::uint8_t U8(Bytes b, std::uint64_t p) { return std::to_integer<std::uint8_t>(b[static_cast<std::size_t>(p)]); }
inline std::uint32_t Le16(Bytes b, std::uint64_t p) { return std::uint32_t(U8(b, p)) | std::uint32_t(U8(b, p + 1)) << 8; }
inline std::uint32_t Le32(Bytes b, std::uint64_t p) { return Le16(b, p) | Le16(b, p + 2) << 16; }
inline std::uint32_t Be16(Bytes b, std::uint64_t p) { return std::uint32_t(U8(b, p)) << 8 | std::uint32_t(U8(b, p + 1)); }
inline std::uint32_t Be32(Bytes b, std::uint64_t p) { return Be16(b, p) << 16 | Be16(b, p + 2); }
bool StartsWith(Bytes, std::string_view, std::uint64_t at = 0) noexcept;

// names.cpp
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
[[nodiscard]] std::string Lower(std::string_view);
[[nodiscard]] std::string_view BaseName(std::string_view) noexcept; // after the last '/' or '\'
// Printable, bounded form of a member name for messages: 'name'.
[[nodiscard]] std::string Quoted(std::string_view name);
enum class Role : std::uint8_t { page, comicInfo, systemFile, companion, other };
[[nodiscard]] Role Classify(std::string_view name);

struct Member {
    std::string name;            // as stored
    bool directory = false;
    std::uint32_t method = 0;    // 0 stored, 8 deflate
    std::uint32_t crc = 0;
    bool checked = false;        // crc is meaningful (ZIP)
    std::uint64_t offset = 0, stored = 0, expanded = 0;
};
struct Listing {
    std::vector<Member> members; // unique file names, archive order
    std::uint64_t specialMembers = 0; // links, devices and FIFOs that were not followed
    bool comment = false;             // the ZIP carries an archive comment
};
// container.cpp, tar.cpp
[[nodiscard]] Listing ReadZip(Bytes, const Limits&);
[[nodiscard]] Listing ReadTar(Bytes, const Limits&);
[[nodiscard]] Listing ReadContainer(Container, Bytes, const Limits&); // names a mislabelled source
// Charges `expandedTotal` before expanding; verifies size and CRC.
[[nodiscard]] std::vector<std::byte> Extract(Bytes source, const Member&, const Limits&, std::uint64_t& expandedTotal);
[[nodiscard]] std::uint32_t Crc32(Bytes) noexcept;

// stb.cpp
enum class Inflate : std::uint8_t { ok, corrupt, overflow };
[[nodiscard]] Inflate InflateRaw(Bytes input, std::uint64_t expected, std::vector<std::byte>& output);
[[nodiscard]] std::vector<std::byte> DeflateZlib(std::span<const std::uint8_t>);

// jpeg.cpp
struct Jpeg {
    std::uint32_t width = 0, height = 0, components = 0, orientation = 1;
    bool adobe = false;         // APP14 present: four-component data is stored inverted
    bool untaggedRgb = false;   // component ids 'R','G','B' without JFIF or APP14
    std::vector<std::byte> profile; // complete embedded ICC profile that matches the components
    bool profileIgnored = false;
};
// Structure walk to the end marker. Throws Reject with a reason that has no member name.
[[nodiscard]] Jpeg ParseJpeg(Bytes);
[[nodiscard]] std::uint32_t ExifOrientation(Bytes tiff); // 1..8; 1 when absent or unusable

// metadata.cpp
struct ComicInfo {
    std::string title, series, number, writer;
    bool rightToLeft = false;
    std::uint64_t unusedFields = 0, shortenedValues = 0; // content that does not reach the PDF
};
[[nodiscard]] bool ParseComicInfo(Bytes, ComicInfo&); // false: not usable, `out` cleared

// raster.cpp
enum class ImageType : std::uint8_t { unknown, jpeg, png, gif, webp, bmp, tiff, avif, heif, jpeg2000, jpegxl };
[[nodiscard]] ImageType SniffImage(Bytes) noexcept;
struct RasterPage {
    std::uint32_t width = 0, height = 0, components = 3; // 1 gray, 3 RGB
    std::vector<std::byte> colour; // zlib over PNG-predicted rows
    std::vector<std::byte> alpha;  // same, one component; empty when opaque
    std::uint64_t extraFrames = 0;
    bool reducedDepth = false;
    bool ignoredOrientation = false; // Exif in PNG or WebP asks for a rotation that is not applied
};
[[nodiscard]] RasterPage DecodePage(ImageType, Bytes, const Limits&, std::uint64_t& decodedPixels);
} // namespace arken::fmt::comic::detail
