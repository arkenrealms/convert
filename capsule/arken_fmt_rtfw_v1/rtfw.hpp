#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// RTF 1.9 writer for the structural document model: 7-bit output (\ansicpg1252, \uN with a
// one-character fallback), style sheet, list tables, tables, HYPERLINK fields. Memory-only,
// bounded and deterministic. See NOTES.md for the profile.
namespace arken::fmt::rtfw {
inline constexpr std::string_view revision = "arken-fmt-rtfw-v1-r1";

enum class Error : std::uint32_t {
    none, invalid_options, invalid_text, invalid_document, empty_document, item_limit, output_limit, allocation_failed
};
enum class PageSize : std::uint32_t { a4, letter };
struct Options {
    PageSize page = PageSize::a4;
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000; // blocks plus table rows plus table cells
};
// Word numbers list overrides 1..2000; the built-in RTF reader admits 65536 fields and
// 4096 bytes of field instruction. The writer stays inside all three.
inline constexpr std::uint32_t maximumLists = 2000;
inline constexpr std::uint64_t maximumLinkFields = 65536;
inline constexpr std::size_t maximumLinkInstructionBytes = 4096;
inline constexpr std::size_t wordTableColumns = 63;

// Everything written or left out. Counters are per element, never per byte.
struct Report {
    std::uint64_t links = 0;                    // HYPERLINK fields written.
    std::uint64_t linksDropped = 0;             // Link targets not written (their text is kept).
    std::uint64_t numberedLists = 0;            // Numbering sequences that start at 1.
    std::uint64_t numberedListsContinued = 0;   // Sequences past maximumLists that cannot restart.
    std::uint64_t controlCharactersDropped = 0; // C0 controls other than tab and line breaks.
    std::uint64_t headingLevelsClamped = 0;
    std::uint64_t listLevelsClamped = 0;
    std::uint64_t codeLanguagesDropped = 0;     // RTF has no place for a language label.
    std::uint64_t codeRunsUnformatted = 0;      // Formatted or linked runs in code (written plain).
    std::uint64_t emptyBlocksDropped = 0;       // Blocks without any text (list items are kept).
    std::uint64_t emptyRowsDropped = 0;         // Table rows without cells.
    std::uint64_t wideTables = 0;               // Tables beyond the 63 columns Word supports.
    [[nodiscard]] bool lossy() const noexcept {
        return linksDropped || numberedListsContinued || controlCharactersDropped || headingLevelsClamped
            || listLevelsClamped || codeLanguagesDropped || codeRunsUnformatted;
    }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] EncodeResult Encode(const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::rtfw

// Registers the encoder of the built-in "rtf" format (which this capsule does not add) and a sample.
void arken_fmt_rtfw_register(arken::file_conversion::v1::registry::Registry&);
