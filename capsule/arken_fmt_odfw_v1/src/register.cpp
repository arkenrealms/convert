#include "arken_fmt_odfw_v1/odfw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace odfw = arken::fmt::odfw;
odfw::Limits Bounded(const registry::Limits& limits) {
    odfw::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumContentBytes = std::min(bounded.maximumContentBytes, limits.maximumModelBytes);
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
registry::Encoded Failed(odfw::Error error) {
    return registry::EncodeFailure(std::string(odfw::ErrorCode(error)), std::string(odfw::ErrorMessage(error)));
}
registry::Encoded Misuse(std::string message) { return registry::EncodeFailure("invalid_options", std::move(message)); }
std::string Count(std::uint64_t value) { return std::to_string(value); }
const registry::OptionSpec titleOption{"title", "text", "", "Document title in the file's properties, at most 1024 bytes."};

registry::Encoded EncodeOdt(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (model.kind != registry::kind::document || !model.value) return Failed(odfw::Error::invalid_model);
    odfw::OdtOptions settings;
    std::string breaks = "line", page = "a4";
    if (!options.choice("thematic_breaks", {"line", "page_break"}, breaks)) return Misuse("thematic_breaks must be line or page_break.");
    if (!options.choice("page_size", {"a4", "letter"}, page)) return Misuse("page_size must be a4 or letter.");
    if (!options.boolean("repeat_table_header", settings.tableHeader)) return Misuse("repeat_table_header must be true or false.");
    if (breaks == "page_break") settings.thematicBreak = odfw::ThematicBreak::page_break;
    if (page == "letter") settings.pageSize = odfw::PageSize::letter;
    if (const auto title = options.text("title")) settings.title = std::string(*title);
    auto written = odfw::WriteOdt(registry::ModelAs<arken::document::v1::Document>(model), settings, Bounded(limits));
    if (!written) return Failed(written.error);
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    const auto& r = written.report;
    result.report = {{"links", Count(r.links)}, {"links_dropped", Count(r.linksDropped)}, {"characters_replaced", Count(r.charactersReplaced)},
        {"levels_adjusted", Count(r.levelsAdjusted)}, {"table_rows_padded", Count(r.raggedRows)}, {"empty_tables_dropped", Count(r.emptyTablesDropped)},
        {"code_languages_dropped", Count(r.codeLanguagesDropped)}};
    return result;
}
registry::Encoded EncodeOds(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (model.kind != registry::kind::table || !model.value) return Failed(odfw::Error::invalid_model);
    odfw::OdsOptions settings;
    if (const auto name = options.text("sheet_name")) settings.sheetName = std::string(*name);
    if (const auto title = options.text("title")) settings.title = std::string(*title);
    auto bounded = Bounded(limits);
    bounded.maximumCells = std::min(bounded.maximumCells, limits.maximumItems);
    auto written = odfw::WriteOds(registry::ModelAs<arken::document::v1::tabular::Table>(model), settings, bounded);
    if (!written) return Failed(written.error);
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    const auto& r = written.report;
    result.report = {{"rows_written", Count(r.rows)}, {"columns_written", Count(r.columns)},
        {"sheet_name_adjusted", r.sheetNameAdjusted ? "true" : "false"}, {"characters_replaced", Count(r.charactersReplaced)},
        {"table_rows_padded", Count(r.raggedRows)}, {"error_cells", Count(r.errorCells)}, {"numbers_as_text", Count(r.numbersAsText)},
        {"numbers_beyond_double", Count(r.numbersBeyondDouble)}, {"booleans_as_text", Count(r.booleansAsText)},
        {"dates_as_text", Count(r.datesAsText)}, {"display_text_dropped", Count(r.displayTextDropped)}};
    return result;
}
} // namespace

void arken_fmt_odfw_register(registry::Registry& target) {
    registry::Encoder text;
    text.format = "odt";
    text.model = std::string(registry::kind::document);
    text.options = {{"thematic_breaks", "choice:line|page_break", "line", "Write a thematic break as a horizontal line or as a page break."},
        {"page_size", "choice:a4|letter", "a4", "Paper size, portrait with 2 cm margins."},
        {"repeat_table_header", "boolean", "true", "Mark the first row of a table with several rows as its header, repeated on every page."},
        titleOption};
    text.notes = "OpenDocument 1.3 text: headings, paragraphs, bold and italic, nested lists, tables, links, quotations and preformatted text. "
                 "Links to file, script and other uncommon schemes keep only their text (links_dropped); code language labels are not written.";
    text.lossy = true;
    text.run = EncodeOdt;
    target.addEncoder(std::move(text));

    registry::Encoder sheet;
    sheet.format = "ods";
    sheet.model = std::string(registry::kind::table);
    sheet.options = {{"sheet_name", "text", "Sheet1", "Name of the sheet, at most 1024 bytes; when the source is a workbook the same name also selects its sheet."},
        titleOption};
    sheet.notes = "OpenDocument 1.3 spreadsheet with one sheet of typed cells: number, boolean, date, time and text. Text is never interpreted as a formula; "
                  "error cells become inert error text; a value that does not fit its type is written as text and counted.";
    sheet.lossy = true;
    sheet.run = EncodeOds;
    target.addEncoder(std::move(sheet));
}
