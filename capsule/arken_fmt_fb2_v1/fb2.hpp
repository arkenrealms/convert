#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// FictionBook 2 e-books (.fb2): one XML file holding the book's description, its bodies and
// base64 binaries. Memory-only and bounded; the XML reader is this capsule's own (no DTD, no
// external entities, no recursion). See NOTES.md for the profile.
namespace arken::fmt::fb2 {
inline constexpr std::string_view revision = "arken-fmt-fb2-v1-r1";

enum class Error : std::uint32_t {
    none,
    source_limit,
    unsupported_encoding, // The XML declaration names an encoding outside the profile.
    invalid_encoding,     // Bytes that the encoding does not assign.
    invalid_character,    // A character XML 1.0 forbids.
    malformed_xml,
    truncated,            // The file ends inside the document.
    doctype_rejected,
    unknown_entity,
    depth_limit,
    attribute_limit,
    not_fictionbook,
    missing_body,
    no_text,
    block_limit,
    model_limit,
    table_limit,
    invalid_option,
    invalid_model,
    output_limit,
    allocation_failed,
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumBlocks = 1'000'000;
    std::uint64_t maximumTableCells = 1'000'000; // whole document, after span expansion and padding
    std::uint32_t maximumTableColumns = 1024;
    std::uint32_t maximumDepth = 256;            // open XML elements
    std::uint32_t maximumAttributes = 64;        // per element
    std::uint32_t maximumLinkBytes = 4096;       // a longer link target is dropped (counted)
};
struct DecodeOptions {
    bool includeNotes = false;      // append the note bodies under a "Notes" heading
    bool includeAnnotation = false; // put the book's annotation after the authors, as block quotes
};
// Everything that was read, selected, approximated or left out.
struct DecodeReport {
    std::string encoding;                    // what the bytes were decoded as
    bool encodingDeclarationIgnored = false; // a BOM or the bytes contradict the declaration
    std::uint64_t namedEntities = 0;         // HTML 4 names such as &nbsp; (not XML, but common)
    std::uint64_t sections = 0, noteReferences = 0;
    std::uint64_t notesIncluded = 0, notesDropped = 0; // sections of note bodies
    std::uint64_t annotationsDropped = 0, metadataDropped = 0, stylesheetsDropped = 0;
    std::uint64_t imagesDropped = 0, imageDescriptionsDropped = 0, binariesDropped = 0;
    std::uint64_t internalLinksDropped = 0, oversizedLinksDropped = 0;
    std::uint64_t emptyLinksDropped = 0;     // external links around no text (often only an image)
    std::uint64_t formattingDropped = 0;     // strikethrough, sub, sup, style
    std::uint64_t inlineCode = 0;            // code inside ordinary text, kept as plain text
    std::uint64_t emptyLines = 0, emptyLinesCollapsed = 0, emptyParagraphsDropped = 0;
    std::uint64_t duplicateTitlesMerged = 0, headingLevelsCapped = 0;
    std::uint64_t spansExpanded = 0, tableCellsPadded = 0, emptyTablesDropped = 0;
    std::uint64_t unknownElements = 0;       // read through: their text is kept
    std::uint64_t misplacedElements = 0;     // known elements where FictionBook does not allow them
    std::uint64_t skippedElements = 0;       // unknown children of the root, dropped with their content
    std::uint64_t strayText = 0;             // text outside any paragraph, kept as a paragraph
    std::uint64_t strayTextDropped = 0;      // text in the description or root, dropped
};
struct DecodeResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    DecodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    std::string title;            // empty: the first heading
    std::string author;           // empty: an empty nickname (the model has no author)
    std::string language = "und"; // BCP 47
};
struct EncodeReport {
    bool titleMissing = false;
    std::uint64_t sections = 0, headingLevelsChanged = 0;
    std::uint64_t listItemsAsParagraphs = 0, codeLines = 0, linksDropped = 0;
    std::uint64_t emptyBlocksDropped = 0, controlCharactersDropped = 0, cellLineBreaksDropped = 0;
    std::uint64_t codeLanguagesDropped = 0;
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    EncodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(const arken::document::v1::Document&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
}
void arken_fmt_fb2_register(arken::file_conversion::v1::registry::Registry&);
