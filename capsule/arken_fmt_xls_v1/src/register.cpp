#include "arken_fmt_xls_v1/xls.hpp"
#include "fixture.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace xls = arken::fmt::xls;
namespace tabular = arken::document::v1::tabular;
namespace fixture = arken::fmt::xls::fixture;
constexpr std::size_t maximumListedSheets = 64;

registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    xls::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    bounded.maximumModelBytes = limits.maximumModelBytes;
    const auto sheet = options.text("sheet");
    if (sheet && (sheet->empty() || sheet->size() > 1024))
        return registry::DecodeFailure("invalid_options", "sheet must be a sheet name or a zero-based index.");
    auto decoded = sheet ? xls::Decode(source, *sheet, bounded) : xls::Decode(source, tabular::SheetSelector{}, bounded);
    if (!decoded) return registry::DecodeFailure(std::string(decoded.failure->code), std::string(decoded.failure->message));

    registry::Decoded result;
    const auto text = [&](const char* name, std::string value) { result.report.push_back({name, std::move(value)}); };
    const auto count = [&](const char* name, std::uint64_t value) { text(name, std::to_string(value)); };
    const auto& report = decoded.report;
    const auto& details = decoded.details;
    count("biff_version", details.biffVersion);
    count("date_system", details.date1904 ? 1904 : 1900);
    count("rows", report.rows);
    count("columns", report.columns);
    count("sheet_count", report.sheets.size());
    count("selected_sheet", report.selectedSheet);
    count("hidden_sheets", static_cast<std::uint64_t>(std::count_if(report.sheets.begin(), report.sheets.end(),
        [](const auto& s) { return s.state != tabular::SheetState::visible; })));
    count("merged_ranges", report.mergedRanges.size());
    count("formulas", report.formulas);
    count("formulas_without_value", report.formulasWithoutValue);
    count("dates", details.dates);
    count("dates_kept_as_numbers", details.datesKeptAsNumbers);
    count("comments_dropped", details.comments);
    count("hyperlinks_dropped", details.hyperlinks);
    count("objects_dropped", details.objects);
    count("embedded_charts_dropped", details.embeddedCharts);
    count("rich_text_cells_flattened", details.richTextCells);
    count("phonetic_guides_dropped", details.phoneticCells);
    text("macros_dropped", details.macros ? "true" : "false");
    // Repairs, only when there were any.
    if (details.repairedCharacters) count("characters_repaired", details.repairedCharacters);
    if (details.nonFiniteNumbers) count("non_finite_numbers", details.nonFiniteNumbers);
    if (details.unknownErrors) count("unknown_error_codes", details.unknownErrors);
    if (details.replacedCells) count("replaced_cells", details.replacedCells);
    // One entry of each per sheet; sheet_count is complete when the lists are cut.
    const auto listed = std::min(report.sheets.size(), maximumListedSheets);
    for (std::size_t i = 0; i < listed; ++i) text("sheet_names", report.sheets[i].name);
    for (std::size_t i = 0; i < listed; ++i) {
        const auto state = report.sheets[i].state;
        text("sheet_states", state == tabular::SheetState::visible ? "visible" : state == tabular::SheetState::hidden ? "hidden" : "very_hidden");
    }
    for (std::size_t i = 0; i < listed; ++i) {
        const auto kind = report.sheets[i].kind;
        text("sheet_types", kind == tabular::SheetKind::worksheet ? "worksheet" : kind == tabular::SheetKind::chartsheet ? "chart" : "macro");
    }
    result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
    return result;
}

// Two sheets: "Data" with text, a number, a date, a formula result and a boolean, and hidden "More".
fixture::Buffer SampleStream(std::uint32_t version) {
    using namespace fixture;
    const bool biff8 = version == 0x0600;
    Buffer globals;
    AddRecord(globals, 0x42, Fields({biff8 ? 1200u : 1252u}));
    AddRecord(globals, 0x22, Fields({0}));
    for (const std::uint32_t format : {0u, 14u}) {
        auto xf = Fields({0, format});
        xf.resize(biff8 ? 20 : 16);
        AddRecord(globals, 0xe0, xf);
    }
    const auto label = [&](std::uint32_t row, std::uint32_t column, std::string_view text) {
        auto data = Fields({row, column, 0, static_cast<std::uint32_t>(text.size())});
        if (biff8) Put(data, 0, 1);
        PutText(data, text);
        return data;
    };
    const auto number = [](std::uint32_t row, std::uint32_t column, std::uint32_t xf, double value) {
        auto data = Fields({row, column, xf});
        PutDouble(data, value);
        return data;
    };
    Buffer first, second;
    AddRecord(first, 0x204, label(0, 0, "Item"));
    AddRecord(first, 0x204, label(0, 1, "Value"));
    AddRecord(first, 0x204, label(1, 0, "Caf\xe9"));
    AddRecord(first, 0x203, number(1, 1, 0, 1234.5));
    AddRecord(first, 0x204, label(2, 0, "Date"));
    AddRecord(first, 0x203, number(2, 1, 1, 45292)); // 2024-01-01
    AddRecord(first, 0x204, label(3, 0, "Sum"));
    auto formula = number(3, 1, 0, 3);
    formula.resize(formula.size() + 8);
    AddRecord(first, 0x06, formula);
    AddRecord(first, 0x204, label(4, 0, "Flag"));
    AddRecord(first, 0x205, Fields({4, 1, 0, 1}));
    AddRecord(second, 0x204, label(0, 0, "hidden"));
    return Stream(version, globals, {{"Data", first}, {"More", second, 1}});
}
}

void arken_fmt_xls_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "xls";
    info.name = "Excel 97-2003 workbook";
    info.family = "table";
    info.extensions = {"xls", "xlt"};
    info.mediaType = "application/vnd.ms-excel";
    info.sniff = xls::Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "xls";
    decoder.model = std::string(registry::kind::table);
    decoder.options = {{"sheet", "text", "", "Exact sheet name, or a zero-based index (hidden sheets included) when no sheet has that name; "
                                             "the first visible worksheet when absent."}};
    decoder.notes = "One worksheet of an Excel 97-2003 (BIFF8) or Excel 5.0/95 (BIFF5/7) workbook. Cached values only: formulas are never "
                    "evaluated. Dates become ISO 8601; merged ranges are counted, not expanded; formatting, comments, links, charts, images "
                    "and macros are not carried and counted. Encrypted workbooks, Excel 2 to 4 files, chart and macro sheets, and Excel "
                    "5.0/95 text in double-byte code pages are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    target.addSample({"xls", "biff8", fixture::Compound("Workbook", SampleStream(0x0600))});
    target.addSample({"xls", "biff5", fixture::Compound("Book", SampleStream(0x0500))});
}
