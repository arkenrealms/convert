#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Statistical package data files (SPSS .sav and .por, Stata .dta, SAS .sas7bdat and .xpt)
// decoded into the canonical table model through the pinned ReadStat readers. Memory-only:
// ReadStat sees the source through io callbacks over the byte span and never a path. Every
// count is checked before the rows it describes are stored. See NOTES.md for the profile.
namespace arken::fmt::stats {
inline constexpr std::string_view revision = "arken-fmt-stats-v1-r1";
namespace tabular = arken::document::v1::tabular;

enum class Format : std::uint8_t { sav, por, dta, sas7bdat, xpt };
enum class Error : std::uint32_t {
    none, invalid_options, source_limit, wrong_magic, unsupported_variant, unsupported_version,
    unsupported_compression, unsupported_encoding, encoding_invalid, truncated, malformed,
    no_variables, dataset_not_found, row_limit, column_limit, cell_limit, cell_size_limit,
    text_limit, value_label_limit, work_limit, memory_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumRows = 1'048'576;                 // data rows, without the header row
    std::uint64_t maximumColumns = 16'384;
    std::uint64_t maximumCells = 2'000'000;                // (rows + header) x columns
    std::uint64_t maximumCellBytes = 1024 * 1024;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;  // sum over all cells
    std::uint64_t maximumValueLabels = 1'000'000;
    std::uint64_t maximumValueLabelBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 1024ull * 1024 * 1024; // declared rows x record size
};
struct Options {
    bool headerLabels = false;  // header row: variable label (name when it has none) instead of the name
    bool valueLabels = false;   // replace labelled codes by their label text
    std::string encoding;       // empty: what the file declares; otherwise one of Encodings()
    std::uint32_t dataset = 1;  // xpt: which member of the library, counted from 1
};
struct Report {
    int formatVersion = 0;
    std::string encoding;            // declared or chosen source encoding, empty when the file has none
    std::string compression;         // "none", "rows" or "binary"
    std::string tableName, fileLabel, weightVariable;
    std::uint64_t rows = 0, columns = 0;
    std::uint64_t datasets = 1, selectedDataset = 1; // xpt members
    std::uint64_t systemMissing = 0, taggedMissing = 0; // blank cells
    std::uint64_t userMissingKept = 0;    // SPSS user-missing values: the value is kept
    std::uint64_t dates = 0;              // cells rendered as ISO 8601
    std::uint64_t datesLeftNumeric = 0;   // date-formatted values without an ISO 8601 rendering
    std::uint64_t nonFinite = 0;          // infinities, written as text
    std::uint64_t valueLabelSets = 0, valueLabels = 0, labelledColumns = 0, labelledCells = 0;
    std::uint64_t valueLabelsOnMissing = 0; // labels of missing values, never applied
    std::uint64_t variableLabels = 0;     // variables that carry a label
    std::uint64_t unnamedColumns = 0;     // named VAR<n> here
    std::uint64_t notes = 0;              // documents and notes, not carried
    std::uint64_t droppedRecords = 0;     // SPSS multiple response set records, not carried
    std::uint64_t deletedRows = 0;        // SAS rows marked deleted, skipped
    std::uint64_t binaryStrings = 0;      // Stata binary strL cells, left blank
    std::uint64_t blankTailRows = 0;      // xpt: all-blank rows at the end, taken as padding
    std::uint64_t repairedStrings = 0;    // UTF-8 cut inside its last character: that character dropped
    std::uint64_t assumedEncodingStrings = 0; // no declared encoding and not UTF-8: read as windows-1252
};
struct DecodeResult {
    Error error = Error::none;
    tabular::Table table; // rows[0] is the header
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(Format, std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Recognize(Format, std::span<const std::byte>) noexcept;
[[nodiscard]] std::span<const std::string_view> Encodings() noexcept; // accepted Options::encoding values
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::stats

// Registers sav, por, dta, sas7bdat and xpt with their decoders and samples.
void arken_fmt_stats_register(arken::file_conversion::v1::registry::Registry&);
