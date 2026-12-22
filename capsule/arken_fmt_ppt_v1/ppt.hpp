#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// PowerPoint 97-2003 binary presentations ([MS-PPT]: .ppt, .pps, .pot) to the document model.
// Read-only, memory-only, bounded. The profile is in NOTES.md.
namespace arken::fmt::ppt {
inline constexpr std::string_view revision = "arken-fmt-ppt-v1-r1";

enum class Error : std::uint32_t {
    none,
    source_limit,
    not_compound_file,    // no OLE2 signature
    open_xml_package,     // a ZIP (PPTX) package under a legacy extension
    truncated,            // the compound file ends before data it refers to
    invalid_container,    // the compound file is damaged or beyond the reader's limits
    not_presentation,     // no "PowerPoint Document" stream
    unsupported_version,  // PowerPoint 95 or earlier
    encrypted,
    corrupt_edit_chain,   // no usable UserEditAtom or persist directory
    corrupt_document,     // the document container or slide list is missing or inconsistent
    corrupt_record,       // a record runs past its container
    missing_slide,        // a listed slide or requested notes page cannot be resolved
    no_slides,
    nesting_limit,
    record_limit,
    slide_limit,
    block_limit,
    model_limit,
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // blocks, runs, text and working tables
    std::uint64_t maximumRecords = 8'000'000;               // record headers visited
    std::uint64_t maximumBlocks = 1'000'000;                // blocks plus table cells
    std::uint32_t maximumSlides = 65'536;
    std::uint32_t maximumDepth = 64;                        // nested shape groups
};
struct Options {
    bool includeNotes = false;
};
struct Statistics {
    std::uint64_t slides = 0, hiddenSlides = 0, tables = 0, links = 0, wordArt = 0, unplacedOutlineTexts = 0;
    std::uint64_t notesIncluded = 0, notesDropped = 0; // notes pages
    std::uint64_t footerPlaceholdersDropped = 0;       // date, footer, header and slide-number shapes
    std::uint64_t slideFootersDropped = 0;             // slides whose settings show footer or header text
    std::uint64_t dateFieldsDropped = 0, internalLinksDropped = 0, shapeLinksDropped = 0;
    std::uint64_t picturesDropped = 0, objectsDropped = 0, commentsDropped = 0, deletedShapesSkipped = 0;
    std::uint64_t damagedStyles = 0;                   // text kept, formatting partly or wholly ignored
    std::uint64_t charactersDropped = 0, charactersRepaired = 0; // controls; unpaired surrogates
    std::uint64_t edits = 0;                           // saves recorded in the file
    bool macrosDropped = false, editChainRepaired = false, dualStorage = false;
};
struct Result {
    Error error = Error::none;
    arken::document::v1::Document document;
    Statistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Extract(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::ppt

// Registers the format, its document decoder and a sample with the converter's registry.
void arken_fmt_ppt_register(arken::file_conversion::v1::registry::Registry&);
