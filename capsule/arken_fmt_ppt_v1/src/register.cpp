#include "arken_fmt_ppt_v1/ppt.hpp"
#include "arken_fmt_ppt_v1/src/sample.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace ppt = arken::fmt::ppt;

registry::Decoded Decode(registry::Bytes source, const registry::Options& given, const registry::Limits& limits) {
    ppt::Options options;
    if (!given.boolean("include_notes", options.includeNotes))
        return registry::DecodeFailure("invalid_options", "include_notes must be true or false.");
    ppt::Limits bounded;
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumModelBytes = std::min(bounded.maximumModelBytes, limits.maximumModelBytes);
    bounded.maximumBlocks = std::min(bounded.maximumBlocks, limits.maximumItems);
    auto extracted = ppt::Extract(source, options, bounded);
    if (!extracted)
        return registry::DecodeFailure(std::string(ppt::ErrorCode(extracted.error)), std::string(ppt::ErrorMessage(extracted.error)));
    registry::Decoded result;
    const auto& s = extracted.statistics;
    const auto add = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { result.report.push_back({name, value ? "true" : "false"}); };
    add("slides", s.slides);
    add("hidden_slides_included", s.hiddenSlides);
    add("tables", s.tables);
    add("links", s.links);
    add("wordart_texts", s.wordArt);
    add("unplaced_outline_texts", s.unplacedOutlineTexts);
    add("notes_included", s.notesIncluded);
    add("notes_dropped", s.notesDropped);
    add("footer_placeholders_dropped", s.footerPlaceholdersDropped);
    add("slide_footers_dropped", s.slideFootersDropped);
    add("date_fields_dropped", s.dateFieldsDropped);
    add("internal_links_dropped", s.internalLinksDropped);
    add("shape_links_dropped", s.shapeLinksDropped);
    add("pictures_dropped", s.picturesDropped);
    add("embedded_objects_dropped", s.objectsDropped);
    add("comments_dropped", s.commentsDropped);
    add("deleted_shapes_skipped", s.deletedShapesSkipped);
    add("damaged_styles_ignored", s.damagedStyles);
    add("control_characters_dropped", s.charactersDropped);
    add("characters_repaired", s.charactersRepaired);
    add("saved_edits", s.edits);
    flag("macros_dropped", s.macrosDropped);
    flag("edit_chain_repaired", s.editChainRepaired);
    flag("dual_storage", s.dualStorage);
    result.model = registry::MakeModel(registry::kind::document, std::move(extracted.document));
    return result;
}
}

void arken_fmt_ppt_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "ppt";
    info.name = "PowerPoint 97-2003 presentation";
    info.family = "document";
    info.extensions = {"ppt", "pps", "pot"};
    info.mediaType = "application/vnd.ms-powerpoint";
    info.sniff = [](registry::Bytes bytes) { return ppt::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "ppt";
    decoder.model = std::string(registry::kind::document);
    decoder.options = {{"include_notes", "boolean", "false", "Add each slide's speaker notes after its content."}};
    decoder.notes = "PowerPoint 97-2003 text: a 'Slide N' heading per slide in presentation order, titles, bulleted and "
                    "numbered lists with levels, tables, text boxes, WordArt, bold, italic and hyperlinks. Pictures, "
                    "embedded objects, comments, footers and macros are counted and left out. Encrypted files and "
                    "PowerPoint 95 or earlier are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    target.addSample({"ppt", "two-slides", ppt::sample::File()});
}
