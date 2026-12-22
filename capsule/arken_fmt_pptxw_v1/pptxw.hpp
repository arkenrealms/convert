#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// PowerPoint (.pptx) writer: arken::document::v1::Document -> PresentationML package.
// Memory-only, bounded and deterministic. See NOTES.md for the mapping.
namespace arken::fmt::pptxw {
inline constexpr std::string_view revision = "arken-fmt-pptxw-v1-r1";

enum class Error : std::uint32_t {
    none, invalid_options, invalid_document, block_limit, text_limit, table_limit, slide_limit,
    output_limit, allocation_failed, package_failed
};
struct Limits {
    std::uint64_t maximumBlocks = 1'000'000;                  // Blocks of the document.
    std::uint64_t maximumRuns = 8'000'000;                    // Runs, cells and rows together.
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;     // Text and link targets.
    std::uint64_t maximumTableCells = 1'000'000;              // Per document, including padding.
    std::uint64_t maximumSlides = 10'000;                     // At most 10000.
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // Slide XML before compression.
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
};
enum class Aspect : std::uint8_t { wide, standard }; // 16:9 (13.33 x 7.5 in), 4:3 (10 x 7.5 in)
struct Options {
    std::uint32_t splitLevel = 2; // 1..6: headings up to this level start a slide.
    Aspect aspect = Aspect::wide;
    std::string title;            // Non-empty: makes the title slide instead of the first level-1 heading.
};
inline constexpr std::size_t maximumTitleCodePoints = 300;

// What was written, repeated, approximated or left out.
struct Report {
    std::uint64_t slides = 0, titleSlides = 0;
    std::uint64_t continuationSlides = 0;    // Titled "... (continued)": the previous slide was full.
    std::uint64_t titlesRepeated = 0;        // Body text after a title slide sits on a slide with the same title.
    std::uint64_t untitledSlides = 0;
    std::uint64_t subtitles = 0;
    std::uint64_t headingsInBody = 0;        // Below split level: bold paragraphs.
    std::uint64_t titlesShortened = 0;       // Over 300 characters: the full heading is repeated in the body.
    std::uint64_t paragraphsSplit = 0;       // Cuts of one paragraph, item, quote or code block across slides.
    std::uint64_t tables = 0;
    std::uint64_t tablePartsAdded = 0;       // Further table objects because rows or columns did not fit.
    std::uint64_t tableHeadersRepeated = 0;
    std::uint64_t tableRowsSplit = 0;        // Cuts inside one row taller than a slide.
    std::uint64_t tableCellsPadded = 0;
    std::uint64_t hyperlinks = 0;            // Link groups written.
    std::uint64_t linksDropped = 0;          // Link groups with another scheme or an invalid address; text kept.
    std::uint64_t thematicBreaks = 0;        // Became slide boundaries.
    std::uint64_t emptyBlocksSkipped = 0;    // Blocks and tables without any text.
    std::uint64_t codeLanguagesDropped = 0;
    std::uint64_t levelsClamped = 0;         // Heading or list levels outside the model's range.
    std::uint64_t numberingClamped = 0;      // Continued numbering beyond 32767.
    std::uint64_t charactersReplaced = 0;    // Not representable in XML: U+FFFD in the slides.
};
struct Result {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Encode(const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::pptxw

// Registers only the pptx <- document encoder: the pptx format id and its decoder are built in.
void arken_fmt_pptxw_register(arken::file_conversion::v1::registry::Registry&);
