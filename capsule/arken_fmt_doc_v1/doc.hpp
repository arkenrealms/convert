#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// Word 97-2003 binary documents and templates ([MS-DOC]) -> the canonical document model.
// Read-only, memory-only, bounded. Only the main story is returned; everything else that the
// file holds is counted in Stats. See NOTES.md for the profile.
namespace arken::fmt::doc {
inline constexpr std::string_view revision = "arken-fmt-doc-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    source_limit,
    wrong_magic,          // not an OLE compound file
    container,            // the compound file itself is damaged: see DecodeResult::containerCode
    not_word_document,    // a compound file without a WordDocument stream, or a foreign one
    unsupported_version,  // Word 95 and older
    encrypted,            // password protection (RC4, CryptoAPI) or XOR obfuscation
    corrupt_header,       // FIB
    missing_table_stream,
    corrupt_piece_table,
    corrupt_formatting,   // a property page or section record outside the file
    corrupt_styles,
    text_limit,
    item_limit,           // blocks plus table cells
    work_limit,           // absurd amount of property data for the size of the text
    field_depth_limit,
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumCharacters = 64ull * 1024 * 1024;   // UTF-16 units of the main story
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;  // text plus model records
    std::uint64_t maximumItems = 1'000'000;                  // blocks plus table cells
    std::uint64_t maximumPropertyBytes = 512ull * 1024 * 1024; // property bytes interpreted in total
    std::uint32_t maximumFieldDepth = 64;
};
// What was read, approximated and left out. Counts are UTF-16 units or occurrences.
struct Stats {
    std::uint32_t nFib = 0;               // writer version: 193 = Word 97, 217 = 2000, 257 = 2002, 268 = 2003, 274 = 2007
    std::uint32_t codePageLanguage = 0;   // FIB lid
    bool isTemplate = false, fastSaved = false, macros = false;
    std::uint64_t characters = 0, pieces = 0;
    std::uint64_t paragraphs = 0, headings = 0, listItems = 0, tables = 0, links = 0, pageBreaks = 0;
    // Other stories, not returned.
    std::uint64_t footnoteCharacters = 0, headerCharacters = 0, macroCharacters = 0, annotationCharacters = 0,
        endnoteCharacters = 0, textBoxCharacters = 0, headerTextBoxCharacters = 0;
    std::uint64_t unassignedCharacters = 0; // stored after the last declared story: the header is probably damaged
    // Dropped or approximated in the main story.
    std::uint64_t pictures = 0, drawings = 0, noteReferences = 0, annotationReferences = 0;
    std::uint64_t deletedCharacters = 0, hiddenCharacters = 0; // hidden text is kept
    std::uint64_t fields = 0, fieldsWithoutResult = 0, unmatchedFieldMarks = 0, internalLinks = 0;
    std::uint64_t optionalHyphens = 0, controlCharacters = 0, invalidCharacters = 0, columnBreaks = 0;
    std::uint64_t continuousSections = 0, emptyParagraphs = 0, nestedTableCells = 0, numberedHeadings = 0, clampedHeadings = 0;
    std::uint64_t symbolsMapped = 0, symbolsUnmapped = 0;
    std::uint64_t embeddedObjects = 0;
    std::uint64_t anomalies = 0; // malformed property records ignored, rows closed without a row mark, ...
};
struct DecodeResult {
    Error error = Error::none;
    std::string containerCode, containerMessage; // set for Error::container
    arken::document::v1::Document document;
    Stats stats;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(Bytes, const Limits& = {}) noexcept;
// A compound file that holds a WordDocument stream (any Word version).
[[nodiscard]] bool Sniff(Bytes) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::doc

// Registers the format, its document decoder and samples with the converter's registry.
void arken_fmt_doc_register(arken::file_conversion::v1::registry::Registry&);
