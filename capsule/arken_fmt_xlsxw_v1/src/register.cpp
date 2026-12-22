#include "arken_fmt_xlsxw_v1/xlsxw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace tabular = arken::document::v1::tabular;
namespace xlsxw = arken::fmt::xlsxw;

xlsxw::Limits Bounded(const registry::Limits& limits) {
    xlsxw::Limits bounded;
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    return bounded;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    xlsxw::Options settings;
    if (const auto name = options.text("sheet_name")) {
        if (!xlsxw::ValidSheetName(*name))
            return registry::EncodeFailure("invalid_options", std::string(xlsxw::ErrorMessage(xlsxw::Error::invalid_sheet_name)));
        settings.sheetName = std::string(*name);
    }
    if (!options.boolean("header_row", settings.headerRow)) return registry::EncodeFailure("invalid_options", "header_row must be true or false.");
    std::string longNumbers = "number";
    if (!options.choice("long_numbers", {"number", "text"}, longNumbers))
        return registry::EncodeFailure("invalid_options", "long_numbers must be number or text.");
    settings.longNumbersAsText = longNumbers == "text";
    auto written = xlsxw::Write(registry::ModelAs<tabular::Table>(model), settings, Bounded(limits));
    if (!written) {
        std::string message(xlsxw::ErrorMessage(written.error));
        if (!written.cell.empty()) message += " The first one is " + written.cell + ".";
        return registry::EncodeFailure(std::string(xlsxw::ErrorCode(written.error)), std::move(message));
    }
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    const auto& c = written.counts;
    const std::pair<const char*, std::uint64_t> entries[] = {
        {"text_cells", c.text}, {"number_cells", c.numbers}, {"boolean_cells", c.booleans}, {"date_cells", c.dates}, {"error_cells", c.errors},
        {"shared_strings", c.sharedStrings}, {"numbers_beyond_precision", c.numbersBeyondPrecision}, {"numbers_rewritten", c.numbersRewritten},
        {"numbers_as_text", c.numbersAsText}, {"booleans_as_text", c.booleansAsText}, {"errors_as_text", c.errorsAsText},
        {"dates_as_text", c.datesAsText}, {"time_fractions_rounded", c.fractionsRounded}, {"elapsed_times", c.elapsedTimes},
        {"escaped_characters", c.escapedCharacters}, {"display_texts_dropped", c.displayTextsDropped},
        {"trailing_empty_rows", c.trailingEmptyRows}, {"trailing_empty_columns", c.trailingEmptyColumns}};
    for (const auto& [name, value] : entries) result.report.push_back({name, std::to_string(value)});
    if (c.lossy()) result.report.push_back({"lossy_output", "true"});
    return result;
}
tabular::Table SampleTable() {
    using tabular::CellKind;
    tabular::Table table;
    table.columns = 5;
    table.rows = {
        {{CellKind::text, "item", {}}, {CellKind::text, "qty", {}}, {CellKind::text, "due", {}}, {CellKind::text, "sent", {}}, {CellKind::text, "ok", {}}},
        {{CellKind::text, " bolt & nut", {}}, {CellKind::number, "-12.50", {}}, {CellKind::date, "2024-02-29", {}}, {CellKind::date, "1999-12-31T23:59:58", {}}, {CellKind::boolean, "TRUE", {}}},
        {{CellKind::text, "two\nlines", {}}, {}, {CellKind::error, "#N/A", {}}, {CellKind::date, "08:30:00", {}}, {CellKind::boolean, "FALSE", {}}}};
    return table;
}
} // namespace

void arken_fmt_xlsxw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "xlsx";
    encoder.model = std::string(registry::kind::table);
    encoder.options = {
        {"sheet_name", "text", "Sheet1", "Name of the worksheet: 1 to 31 characters, without : \\ / ? * [ ]. From an Excel or OpenDocument source it also selects the sheet of that name."},
        {"header_row", "boolean", "false", "Make the first row bold and keep it in view while scrolling."},
        {"long_numbers", "choice:number|text", "number", "Numbers with more digits than Excel keeps (such as 20-digit identifiers): number cells that Excel rounds, or exact text cells."}};
    encoder.notes = "One worksheet with typed cells: numbers digit for digit, booleans, errors, ISO dates and times as 1900-system serials. "
                    "Dates before 1900 or with a time zone and numbers Excel cannot hold become text and are counted. No formulas, formatting or merged ranges.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    auto sample = xlsxw::Write(SampleTable(), {"Typed cells", true, false});
    if (sample) target.addSample({"xlsx", "typed-cells", std::move(sample.bytes)});
}
