#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Jupyter notebooks (.ipynb, nbformat 2, 3 and 4): JSON text holding Markdown, code and raw
// cells with saved outputs. Memory-only and bounded; nothing in a notebook is ever executed,
// fetched or rendered. See NOTES.md for the profile.
namespace arken::fmt::ipynb {
inline constexpr std::string_view revision = "arken-fmt-ipynb-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, invalid_encoding, truncated, malformed_json, depth_limit, not_notebook,
    unsupported_version, invalid_notebook, unsupported_cell, unsupported_language, empty_notebook,
    item_limit, model_limit, output_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // cell and output text; document blocks and runs
    std::uint64_t maximumItems = 1'000'000;                 // cells, outputs, blocks (each)
    std::uint32_t maximumDepth = 256;                       // JSON nesting (at most 4096)
};
struct Options {
    bool includeOutputs = true; // Markdown and document; Python never carries outputs
};
// What was read and what the result does not carry. Everything counted here is reported.
struct Counts {
    std::int64_t major = 0, minor = 0;
    std::uint64_t cells = 0, codeCells = 0, markdownCells = 0, rawCells = 0, emptyCells = 0;
    std::uint64_t outputs = 0;               // saved outputs in the source
    std::uint64_t outputsWritten = 0;        // outputs with text in the result
    std::uint64_t outputsExcluded = 0;       // not carried: include_outputs=false, or Python
    std::uint64_t outputsWithoutText = 0;    // images, HTML or empty outputs that leave nothing
    std::uint64_t unknownOutputs = 0;        // output types the profile does not know
    std::uint64_t images = 0, html = 0, otherRepresentations = 0; // dropped MIME representations
    std::uint64_t attachments = 0;           // files embedded in cells
    std::uint64_t widgetStates = 0;          // saved ipywidgets state objects
    std::uint64_t replacedCharacters = 0;    // unpaired surrogates and noncharacters -> U+FFFD
    std::uint64_t controlCharacters = 0;     // removed control characters (escape sequences excluded)
    std::uint64_t ansiSequences = 0;         // terminal escape sequences removed from outputs
    std::uint64_t closedFences = 0;          // Markdown: fence left open by a cell, closed after it
    std::uint64_t magicLines = 0;            // Python: IPython-only lines written as comments
    std::uint64_t foreignCodeCells = 0;      // Python: cells in another language, commented out
    std::uint64_t cellMarkers = 0;           // Python: lines that read as cell markers in the result
    std::uint64_t inlineImages = 0;          // document: Markdown images reduced to their alt text
    std::uint64_t htmlBlocks = 0, htmlTags = 0; // document: HTML kept as literal text
    std::uint64_t linkDefinitions = 0;       // document: reference definitions folded into links
    std::uint64_t listStarts = 0;            // document: ordered lists not starting at 1
    std::uint64_t plainParagraphs = 0;       // document: paragraphs too long for inline parsing
};
struct TextResult {
    Error error = Error::none;
    std::string text;
    std::string language; // as authored; empty when the notebook does not name one
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct DocumentResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    std::string language;
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] TextResult ToMarkdown(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
// Percent format ("# %%" cells). Rejects a notebook whose language is not Python.
[[nodiscard]] TextResult ToPython(std::span<const std::byte>, const Limits& = {}) noexcept;
[[nodiscard]] DocumentResult ToDocument(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::ipynb

// Registers the formats "ipynb" and "py", the notebook transcoders and decoder, and samples.
void arken_fmt_ipynb_register(arken::file_conversion::v1::registry::Registry&);
