#include "arken_fmt_pptxw_v1/pptxw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pptxw = arken::fmt::pptxw;
pptxw::Limits Bounded(const registry::Limits& limits) {
    pptxw::Limits bounded;
    bounded.maximumBlocks = std::min(bounded.maximumBlocks, limits.maximumItems);
    bounded.maximumTableCells = std::min(bounded.maximumTableCells, limits.maximumItems);
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes);
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    return bounded;
}
}

// The format id "pptx" and its decoder are built in; this capsule adds only the encoder.
void arken_fmt_pptxw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "pptx";
    encoder.model = std::string(registry::kind::document);
    encoder.lossy = true;
    encoder.options = {
        {"title", "text", "", "Text of the title slide (one line, at most 300 characters). Without it the first level-1 heading makes the title slide."},
        {"split_level", "integer:1..6", "2", "Headings up to this level start a new slide; deeper ones become bold paragraphs."},
        {"aspect", "choice:16:9|4:3", "16:9", "Slide proportions."},
    };
    encoder.notes = "Editable slides: headings start slides and become titles; paragraphs, bold and italic, nested bulleted and numbered lists, quotes (italic), code (monospace), "
        "http/https/mailto links and tables with a header row. A full slide continues on slides titled '(continued)'; a thematic break starts a new slide. "
        "Line breaking is estimated; code languages and other link schemes are dropped (counted).";
    encoder.run = [](const registry::Model& model, const registry::Options& values, const registry::Limits& limits) {
        pptxw::Options options;
        std::int64_t split = options.splitLevel;
        std::string aspect = "16:9";
        if (!values.integer("split_level", 1, 6, split)) return registry::EncodeFailure("invalid_options", "split_level must be a whole number from 1 to 6.");
        if (!values.choice("aspect", {"16:9", "4:3"}, aspect)) return registry::EncodeFailure("invalid_options", "aspect must be 16:9 or 4:3.");
        options.splitLevel = static_cast<std::uint32_t>(split);
        options.aspect = aspect == "4:3" ? pptxw::Aspect::standard : pptxw::Aspect::wide;
        if (const auto title = values.text("title")) options.title = std::string(*title);
        auto encoded = pptxw::Encode(registry::ModelAs<arken::document::v1::Document>(model), options, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(pptxw::ErrorCode(encoded.error)), std::string(pptxw::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        const auto& r = encoded.report;
        result.report.emplace_back("slides_written", std::to_string(r.slides));
        const std::pair<std::string_view, std::uint64_t> counts[] = {
            {"title_slides", r.titleSlides}, {"continuation_slides", r.continuationSlides}, {"title_slide_titles_repeated", r.titlesRepeated},
            {"untitled_slides", r.untitledSlides}, {"subtitles", r.subtitles}, {"headings_as_bold_paragraphs", r.headingsInBody},
            {"titles_shortened", r.titlesShortened}, {"paragraphs_split", r.paragraphsSplit}, {"tables_written", r.tables},
            {"table_parts_added", r.tablePartsAdded}, {"table_headers_repeated", r.tableHeadersRepeated}, {"table_rows_split", r.tableRowsSplit},
            {"table_cells_padded", r.tableCellsPadded}, {"hyperlinks_written", r.hyperlinks}, {"links_dropped", r.linksDropped},
            {"thematic_breaks_as_slide_breaks", r.thematicBreaks}, {"empty_blocks_skipped", r.emptyBlocksSkipped},
            {"code_languages_dropped", r.codeLanguagesDropped}, {"levels_clamped", r.levelsClamped},
            {"numbering_clamped", r.numberingClamped}, {"characters_replaced", r.charactersReplaced}};
        for (const auto& [name, count] : counts)
            if (count) result.report.emplace_back(std::string(name), std::to_string(count));
        return result;
    };
    target.addEncoder(std::move(encoder));
}
