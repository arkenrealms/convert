#include "arken_fmt_stats_v1/stats.hpp"
#include "samples.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace stats = arken::fmt::stats;

struct Entry {
    stats::Format format;
    const char* id;
    const char* name;
    const char* mediaType;
    const char* notes;
};
constexpr Entry entries[] = {
    {stats::Format::sav, "sav", "SPSS system file", "application/x-spss-sav",
     "Reads uncompressed and row-compressed system files of either byte order, long names, very long strings and "
     "declared code pages. Zlib-compressed files (.zsav) are rejected."},
    {stats::Format::por, "por", "SPSS portable file", "application/x-spss-por",
     "Reads portable files with any line ends; base-30 numbers are rounded correctly."},
    {stats::Format::dta, "dta", "Stata dataset", "application/x-stata-dta",
     "Reads formats 104, 105, 108, 110, 111, 113-115 and 117-119 of either byte order, strL included; binary strL "
     "cells are left blank and counted. Format numbers Stata never released are rejected."},
    {stats::Format::sas7bdat, "sas7bdat", "SAS dataset", "application/x-sas-data",
     "Reads 32- and 64-bit files of either byte order, uncompressed and with CHAR or BINARY compression; deleted rows "
     "are skipped and counted. Format catalogs (.sas7bcat) and encrypted files are rejected."},
    {stats::Format::xpt, "xpt", "SAS transport file", "application/x-sas-xport",
     "Reads version 5 and 8 transport files; option dataset selects one member. CPORT files are rejected."},
};
stats::Limits Bounded(const registry::Limits& limits) {
    stats::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumRows = std::min(bounded.maximumRows, limits.maximumItems);
    // A cell takes at most about 128 bytes besides its text; text is held once.
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumModelBytes / 128);
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes / 4);
    bounded.maximumValueLabelBytes = std::min(bounded.maximumValueLabelBytes, limits.maximumModelBytes / 4);
    return bounded;
}
registry::Decoded Run(stats::Format format, registry::Bytes source, const registry::Options& given, const registry::Limits& limits) {
    stats::Options options;
    std::string header = "name", encoding;
    std::int64_t dataset = 1;
    bool valid = given.boolean("value_labels", options.valueLabels) && given.choice("header", {"name", "label"}, header)
        && given.integer("dataset", 1, 1'000'000, dataset);
    if (const auto text = given.text("encoding"); text && *text != "auto") {
        encoding = *text;
        const auto known = stats::Encodings();
        valid = valid && std::find(known.begin(), known.end(), encoding) != known.end();
    }
    if (!valid) return registry::DecodeFailure("invalid_options", std::string(stats::ErrorMessage(stats::Error::invalid_options)));
    options.headerLabels = header == "label";
    options.encoding = std::move(encoding);
    options.dataset = static_cast<std::uint32_t>(dataset);

    auto decoded = stats::Decode(format, source, options, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(stats::ErrorCode(decoded.error)), std::string(stats::ErrorMessage(decoded.error)));
    registry::Decoded result;
    const auto& r = decoded.report;
    const auto add = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto addNonZero = [&](const char* name, std::uint64_t value) { if (value) add(name, value); };
    const auto addText = [&](const char* name, const std::string& value) { if (!value.empty()) result.report.push_back({name, value}); };
    add("rows", r.rows);
    add("columns", r.columns);
    result.report.push_back({"format_version", std::to_string(r.formatVersion)});
    addText("source_encoding", r.encoding);
    addText("compression", r.compression);
    addText("dataset_name", r.tableName);
    addText("dataset_label", r.fileLabel);
    if (format == stats::Format::xpt) {
        add("datasets", r.datasets);
        add("dataset_selected", r.selectedDataset);
    }
    add("system_missing_blank", r.systemMissing);
    add("tagged_missing_blank", r.taggedMissing);
    addNonZero("user_missing_values_kept", r.userMissingKept);
    add("dates_rendered", r.dates);
    addNonZero("dates_left_numeric", r.datesLeftNumeric);
    addNonZero("non_finite_as_text", r.nonFinite);
    add("value_label_sets", r.valueLabelSets);
    add("value_labels", r.valueLabels);
    add("columns_with_value_labels", r.labelledColumns);
    result.report.push_back({"value_labels_applied", options.valueLabels ? "true" : "false"});
    if (options.valueLabels) add("cells_labelled", r.labelledCells);
    addNonZero("value_labels_on_missing_dropped", r.valueLabelsOnMissing);
    add("variable_labels", r.variableLabels);
    addNonZero("unnamed_columns", r.unnamedColumns);
    addText("weight_variable", r.weightVariable);
    addNonZero("notes_dropped", r.notes);
    addNonZero("multiple_response_records_dropped", r.droppedRecords);
    addNonZero("deleted_rows_skipped", r.deletedRows);
    addNonZero("binary_strings_dropped", r.binaryStrings);
    addNonZero("trailing_blank_rows_dropped", r.blankTailRows);
    addNonZero("strings_cut_mid_character", r.repairedStrings);
    addNonZero("strings_assumed_windows_1252", r.assumedEncodingStrings);
    result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
    return result;
}
}

void arken_fmt_stats_register(registry::Registry& target) {
    std::string encodingType = "choice:auto";
    for (const auto name : stats::Encodings()) encodingType += "|" + std::string(name);
    for (const auto& entry : entries) {
        const auto format = entry.format;
        registry::FormatInfo info;
        info.id = entry.id; info.name = entry.name; info.family = "table";
        info.extensions = {entry.id}; info.mediaType = entry.mediaType;
        info.sniff = [format](registry::Bytes bytes) { return stats::Recognize(format, bytes); };
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = entry.id; decoder.model = std::string(registry::kind::table);
        decoder.notes = entry.notes;
        decoder.options.push_back({"header", "choice:name|label", "name", "Header row: variable names, or variable labels where a variable has one."});
        if (format != stats::Format::sas7bdat && format != stats::Format::xpt)
            decoder.options.push_back({"value_labels", "boolean", "false", "Write the label of a labelled value instead of its code."});
        if (format != stats::Format::por)
            decoder.options.push_back({"encoding", encodingType, "auto", "Character encoding of the source; auto uses what the file declares."});
        if (format == stats::Format::xpt)
            decoder.options.push_back({"dataset", "integer:1..1000000", "1", "Which dataset of the transport file to read, counted from 1."});
        decoder.run = [format](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
            return Run(format, source, options, limits);
        };
        target.addDecoder(std::move(decoder));
    }
    for (auto& sample : stats::detail::Samples())
        target.addSample({std::move(sample.format), std::move(sample.name), std::move(sample.bytes)});
}
