#include "arken_fmt_docxw_v1/docxw.hpp"
#include <algorithm>
#include <stdexcept>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace docxw = arken::fmt::docxw;
namespace doc = arken::document::v1;

registry::Encoded Run(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    docxw::Options settings;
    std::string page = "a4";
    if (!options.choice("page_size", {"a4", "letter"}, page)) return registry::EncodeFailure("invalid_options", "page_size must be a4 or letter.");
    if (page == "letter") settings.pageSize = docxw::PageSize::letter;
    std::int64_t size = settings.fontSize;
    if (!options.integer("font_size", 6, 72, size))
        return registry::EncodeFailure("invalid_options", std::string(docxw::ErrorMessage(docxw::Error::invalid_font_size)));
    settings.fontSize = static_cast<std::uint32_t>(size);
    if (const auto font = options.text("font")) settings.font = *font;
    if (const auto title = options.text("title")) settings.title = *title;
    if (const auto author = options.text("author")) settings.author = *author;

    docxw::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPartBytes = std::min(bounded.maximumPartBytes, limits.maximumModelBytes);
    bounded.maximumBlocks = limits.maximumItems;
    auto encoded = docxw::Encode(registry::ModelAs<doc::Document>(model), settings, bounded);
    if (!encoded) return registry::EncodeFailure(std::string(docxw::ErrorCode(encoded.error)), std::string(docxw::ErrorMessage(encoded.error)));

    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    const auto& r = encoded.report;
    result.report.push_back({"hyperlinks", std::to_string(r.hyperlinks)});
    const std::pair<const char*, std::uint64_t> counts[] = {{"links_as_text", r.linksAsText}, {"links_normalized", r.linksNormalized},
        {"characters_replaced", r.charactersReplaced}, {"carriage_returns_normalized", r.carriageReturns}, {"levels_clamped", r.levelsClamped},
        {"empty_rows_dropped", r.emptyRowsDropped}, {"empty_tables_dropped", r.emptyTablesDropped}, {"tables_split", r.tablesSplit},
        {"code_languages_dropped", r.codeLanguagesDropped}, {"code_formatting_dropped", r.codeFormattingDropped}};
    for (const auto& [name, count] : counts)
        if (count) result.report.push_back({name, std::to_string(count)});
    if (r.lossy()) result.report.push_back({"lossy_output", "true"});
    return result;
}
}

void arken_fmt_docxw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "docx";
    encoder.model = std::string(registry::kind::document);
    encoder.options = {{"page_size", "choice:a4|letter", "a4", "Paper size, portrait with 2.54 cm margins."},
        {"font", "text", "Calibri", "Body and heading font name; code uses Courier New."},
        {"font_size", "integer:6..72", "11", "Body text size in points; headings scale with it."},
        {"title", "text", "", "Title in the document properties."},
        {"author", "text", "", "Author in the document properties."}};
    encoder.notes = "WordprocessingML with real heading, list, quote, code and table styles. Links only for http, https and mailto; others stay plain "
                    "text (counted). Code language labels are dropped (counted). Tables wider than 63 columns are split (counted).";
    encoder.run = Run;
    target.addEncoder(std::move(encoder));

    // This writer's own output: a heading, emphasis, a link, both list kinds and a table.
    doc::Document document;
    const auto block = [&](doc::BlockKind kind, std::uint8_t level, bool ordered, std::vector<doc::Run> runs) {
        doc::Block b;
        b.kind = kind;
        b.level = level;
        b.ordered = ordered;
        b.runs = std::move(runs);
        document.blocks.push_back(std::move(b));
    };
    block(doc::BlockKind::heading, 1, false, {{"Plan", "", false, false}});
    block(doc::BlockKind::paragraph, 0, false, {{"Ship ", "", false, false}, {"today", "", true, false}, {", see ", "", false, false},
        {"notes", "https://example.com/notes", false, false}, {".", "", false, false}});
    block(doc::BlockKind::list_item, 0, true, {{"First", "", false, false}});
    block(doc::BlockKind::list_item, 1, false, {{"Detail", "", false, true}});
    block(doc::BlockKind::list_item, 0, true, {{"Second", "", false, false}});
    doc::Block table;
    table.kind = doc::BlockKind::table;
    table.rows = {{{{"item", "", false, false}}, {{"qty", "", false, false}}}, {{{"bolt", "", false, false}}, {{"2", "", false, false}}}};
    document.blocks.push_back(std::move(table));
    auto encoded = docxw::Encode(document);
    if (!encoded) throw std::runtime_error("DOCX writer sample");
    target.addSample({"docx", "written-structure", std::move(encoded.bytes)});
}
