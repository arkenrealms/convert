#pragma once
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Comic book archives: CBZ (a ZIP of page images) and CBT (a TAR of page images).
// ToPdf writes one PDF page per image in natural order; JPEG data is carried untouched.
// WriteCbz packs an archive model that holds only images. Memory-only, bounded, deterministic.
namespace arken::fmt::comic {
inline constexpr std::string_view revision = "arken-fmt-comic-v1-r1";

enum class Container : std::uint8_t { zip, tar };
enum class PageSize : std::uint8_t { image, a4, letter };
struct Settings {
    std::uint32_t dpi = 96; // 10..2400; sizes the page when pageSize is image
    PageSize pageSize = PageSize::image;
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumMembers = 65'534;
    std::uint64_t maximumPages = 10'000;
    std::uint64_t maximumMemberBytes = 64ull * 1024 * 1024;        // one expanded member
    std::uint64_t maximumExpandedBytes = 1024ull * 1024 * 1024;    // every expanded member together
    std::uint64_t maximumPixels = 32ull * 1024 * 1024;             // one decoded page (the image codec's own caps also apply)
    std::uint64_t maximumDecodedPixels = 512ull * 1024 * 1024;     // every decoded page together
    std::uint64_t maximumJpegPixels = 256ull * 1024 * 1024;        // one embedded JPEG page (never decoded here)
};
struct Result {
    std::optional<arken::file_conversion::v1::registry::Failure> failure;
    std::vector<std::byte> bytes;
    arken::file_conversion::v1::registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] Result ToPdf(Container, std::span<const std::byte>, const Settings& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result WriteCbz(const arken::file_conversion::v1::models::Archive&, const Limits& = {}) noexcept;
// True when the container is readable, holds at least one page image and nothing but images and
// the small companion files comics carry. Never throws; does not expand any member.
[[nodiscard]] bool LooksLikeComic(Container, std::span<const std::byte>) noexcept;
// Page order: path segments compared in turn, digits by value, ASCII letters without case.
[[nodiscard]] bool NaturalLess(std::string_view, std::string_view) noexcept;
} // namespace arken::fmt::comic

// Registers cbz and cbt, cbz->pdf and cbt->pdf, and the cbz encoder for image-only archives.
// The pdf format itself belongs to another capsule.
void arken_fmt_comic_register(arken::file_conversion::v1::registry::Registry&);
