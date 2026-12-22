#include "arken_fmt_doc_v1/doc.hpp"
#include "builder.hpp"
#include <algorithm>
#include <utility>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace doc = arken::fmt::doc;

registry::Decoded Decode(registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
    doc::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumPropertyBytes = limits.maximumModelBytes;
    bounded.maximumCharacters = std::min(bounded.maximumCharacters, limits.maximumModelBytes / 4); // text, field map and model together
    bounded.maximumItems = limits.maximumItems;
    auto decoded = doc::Decode(source, bounded);
    if (decoded.error == doc::Error::container) return registry::DecodeFailure(decoded.containerCode, decoded.containerMessage);
    if (!decoded) return registry::DecodeFailure(std::string(doc::ErrorCode(decoded.error)), std::string(doc::ErrorMessage(decoded.error)));
    registry::Decoded result;
    const auto& s = decoded.stats;
    const auto always = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto some = [&](const char* name, std::uint64_t value) {
        if (value) always(name, value);
    };
    always("word_version", s.nFib);
    always("characters", s.characters);
    always("paragraphs", s.paragraphs);
    always("headings", s.headings);
    always("list_items", s.listItems);
    always("tables", s.tables);
    always("links", s.links);
    some("page_breaks", s.pageBreaks);
    if (s.isTemplate) result.report.push_back({"template", "true"});
    if (s.fastSaved) result.report.push_back({"fast_saved", "true"});
    if (s.macros) result.report.push_back({"macros_dropped", "true"});
    some("footnote_characters_dropped", s.footnoteCharacters);
    some("endnote_characters_dropped", s.endnoteCharacters);
    some("header_characters_dropped", s.headerCharacters);
    some("annotation_characters_dropped", s.annotationCharacters);
    some("text_box_characters_dropped", s.textBoxCharacters);
    some("header_text_box_characters_dropped", s.headerTextBoxCharacters);
    some("macro_characters_dropped", s.macroCharacters);
    some("unassigned_characters_dropped", s.unassignedCharacters);
    some("pictures_dropped", s.pictures);
    some("drawings_dropped", s.drawings);
    some("embedded_objects_dropped", s.embeddedObjects);
    some("note_references_dropped", s.noteReferences);
    some("annotation_references_dropped", s.annotationReferences);
    some("deleted_revision_characters_dropped", s.deletedCharacters);
    some("hidden_characters_kept", s.hiddenCharacters);
    some("fields_without_result_dropped", s.fieldsWithoutResult);
    some("unmatched_field_marks_dropped", s.unmatchedFieldMarks);
    some("internal_links_dropped", s.internalLinks);
    some("optional_hyphens_dropped", s.optionalHyphens);
    some("control_characters_dropped", s.controlCharacters);
    some("invalid_characters_replaced", s.invalidCharacters);
    some("column_breaks_as_line_breaks", s.columnBreaks);
    some("continuous_section_breaks_dropped", s.continuousSections);
    some("empty_paragraphs_dropped", s.emptyParagraphs);
    some("nested_table_cells_flattened", s.nestedTableCells);
    some("heading_numbers_dropped", s.numberedHeadings);
    some("heading_levels_clamped", s.clampedHeadings);
    some("symbols_mapped", s.symbolsMapped);
    some("symbols_unmapped", s.symbolsUnmapped);
    some("anomalies", s.anomalies);
    result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
    return result;
}
}

void arken_fmt_doc_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "doc";
    info.name = "Word 97-2003 document";
    info.family = "document";
    info.extensions = {"doc", "dot"};
    info.mediaType = "application/msword";
    info.sniff = doc::Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "doc";
    decoder.model = std::string(registry::kind::document);
    decoder.notes = "Word 97-2003 binary documents and templates: main text with headings, lists, tables, links, bold and italic. "
                    "Footnotes, headers, comments, text boxes, pictures and macros are counted, not returned. "
                    "Word 95 and older and password-protected files are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    auto features = doc::builder::FeatureSpec();
    target.addSample({"doc", "features", doc::builder::Build(features)});
    doc::builder::Spec plain;
    plain.paragraphs = {{u"Hello from Word.\r", 0, {}, {}}, {u"Unicode: \u03b1\u03b2\u03b3 \U0001f600\r", 0, {}, {}}};
    plain.wideOnly = true;
    plain.firstTable = true;
    target.addSample({"doc", "unicode-0table", doc::builder::Build(plain)});
}
