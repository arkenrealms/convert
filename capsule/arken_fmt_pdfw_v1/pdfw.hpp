#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// PDF 1.7 writer for images and structured documents. Memory-only, bounded and
// deterministic: no clock, no randomness; the file identifier is a hash of the content.
namespace arken::fmt::pdfw {
inline constexpr std::string_view revision = "arken-fmt-pdfw-v1-r1";

enum class Error : std::uint32_t {
    none, invalid_options, invalid_image, image_limit, text_limit, item_limit, column_limit,
    page_limit, output_limit, allocation_failed, font_invalid
};
enum class PageSize : std::uint32_t { image, a3, a4, a5, letter, legal };
enum class FontFamily : std::uint32_t { helvetica, times, courier };

struct Limits {
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumPixels = 128ull * 1024 * 1024;
    std::uint32_t maximumDimension = 1'000'000;
    std::uint64_t maximumTextBytes = 16ull * 1024 * 1024; // UTF-8 bytes of all runs
    std::uint64_t maximumItems = 1'000'000;               // blocks + runs + table rows + table cells
    std::uint32_t maximumColumns = 1024;
    std::uint32_t maximumPages = 50'000;
};
struct Metadata {
    std::string title, author;  // UTF-8, at most 1024 bytes each; empty = absent
    std::string date;           // "YYYY-MM-DD" or "YYYY-MM-DDThh:mm:ssZ"; empty = no dates in the file
};
struct ImageOptions {
    Metadata metadata;
    PageSize pageSize = PageSize::image;
    std::uint32_t dpi = 96;      // 10..2400, used when pageSize is image
    std::uint32_t marginMm = 0;  // 0..100
};
struct DocumentOptions {
    Metadata metadata;
    PageSize pageSize = PageSize::a4;
    FontFamily family = FontFamily::helvetica;
    std::uint32_t marginMm = 20; // 0..100
    std::uint32_t fontSize = 11; // points, 6..72
    bool landscape = false, pageNumbers = false;
};
struct Statistics {
    std::uint64_t pages = 0;
    // Images.
    bool grayscale = false, softMask = false, scaledToPageLimit = false;
    // Documents.
    std::uint64_t blocks = 0, emptyBlocks = 0, standardFonts = 0, embeddedFonts = 0, embeddedCharacters = 0,
        missingGlyphs = 0, lettersSubstituted = 0, ligaturesExpanded = 0, controlCharactersDropped = 0, invisibleCharactersDropped = 0, invalidUtf8Replaced = 0,
        spacesNormalized = 0, hyphensNormalized = 0, rightToLeftCharacters = 0, complexScriptCharacters = 0,
        combiningMarks = 0, links = 0, linksDropped = 0, wordsBroken = 0, codeLinesWrapped = 0,
        codeLanguagesDropped = 0, bookmarks = 0, tablesShrunk = 0, tablesSplitByColumns = 0;
};
struct Result {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    Statistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One page per image: 8-bit DeviceGray when every pixel is gray, otherwise DeviceRGB; an
// alpha channel that is not fully opaque becomes a soft mask. Pixels are stored losslessly.
[[nodiscard]] Result WriteImages(std::span<const arken::image::v1::Image* const>, const ImageOptions& = {},
                                 const Limits& = {}) noexcept;
[[nodiscard]] Result WriteDocument(const arken::document::v1::Document&, const DocumentOptions& = {},
                                   const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::pdfw

// Registers Encoder pdf<-image and Encoder pdf<-document. The format id "pdf" itself is
// registered by the PDF text capsule (arken_fmt_pdf_v1).
void arken_fmt_pdfw_register(arken::file_conversion::v1::registry::Registry&);
