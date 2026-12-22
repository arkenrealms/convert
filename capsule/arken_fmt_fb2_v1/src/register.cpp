#include "arken_fmt_fb2_v1/fb2.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace fb2 = arken::fmt::fb2;
namespace document = arken::document::v1;
fb2::Limits Bounded(const registry::Limits& limits) {
    fb2::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumBlocks = limits.maximumItems;
    bounded.maximumTableCells = std::min(bounded.maximumTableCells, limits.maximumItems);
    return bounded;
}
void Count(registry::Report& report, std::string_view name, std::uint64_t value, bool always = false) {
    if (value || always) report.push_back({std::string(name), std::to_string(value)});
}
void CountBlocks(registry::Report& report, const document::Document& model) {
    std::uint64_t kinds[7] = {}, rows = 0;
    for (const auto& block : model.blocks) {
        ++kinds[static_cast<std::size_t>(block.kind)];
        rows += block.rows.size();
    }
    using K = document::BlockKind;
    const auto of = [&](K kind) { return kinds[static_cast<std::size_t>(kind)]; };
    Count(report, "paragraphs", of(K::paragraph), true);
    Count(report, "headings", of(K::heading), true);
    Count(report, "tables", of(K::table), true);
    Count(report, "table_rows", rows, true);
    Count(report, "block_quotes", of(K::block_quote), true);
    Count(report, "code_blocks", of(K::code_block), true);
    Count(report, "thematic_breaks", of(K::thematic_break), true);
}
constexpr std::string_view sampleText = R"(<?xml version="1.0" encoding="UTF-8"?>
<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0" xmlns:l="http://www.w3.org/1999/xlink">
<description><title-info><genre>unrecognised</genre>
<author><first-name>Ada</first-name><last-name>Reader</last-name></author>
<book-title>Small book</book-title><lang>en</lang></title-info>
<document-info><author><nickname>arken</nickname></author><date></date><id>sample</id><version>1.0</version></document-info></description>
<body><title><p>Small book</p></title>
<section><title><p>One</p></title><epigraph><p>Quoted.</p></epigraph>
<p>Plain, <strong>strong</strong> and <emphasis>emphasis</emphasis>, a <a l:href="https://example.com/">link</a> and a note<a l:href="#n1" type="note">[1]</a>.</p>
<empty-line/><poem><stanza><v>First line</v><v>Second line</v></stanza></poem>
<section><title><p>Two</p></title><table><tr><th>a</th><th>b</th></tr><tr><td>1</td><td>2</td></tr></table></section></section></body>
<body name="notes"><section id="n1"><title><p>1</p></title><p>A footnote.</p></section></body>
<binary id="dot.png" content-type="image/png">AAAA</binary></FictionBook>
)";
}

void arken_fmt_fb2_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "fb2";
    info.name = "FictionBook 2";
    info.family = "ebook";
    info.extensions = {"fb2"};
    info.mediaType = "application/x-fictionbook+xml";
    info.sniff = [](registry::Bytes bytes) { return fb2::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "fb2";
    decoder.model = std::string(registry::kind::document);
    decoder.options = {
        {"include_notes", "boolean", "false", "Append the footnote bodies under a Notes heading."},
        {"include_annotation", "boolean", "false", "Put the book's annotation after the authors, as block quotes."}};
    decoder.notes = "FictionBook 2.0-2.2 in UTF-8, UTF-16 or a declared single-byte code page (Windows 1250-1254 and 1257, KOI8-R/U, "
        "ISO 8859-1/2/5/9/15, IBM 866): book title, authors, nested section titles as headings, paragraphs, epigraphs and cites as "
        "block quotes, poems with line breaks, code, tables and external links. Images, other metadata and, unless asked for, notes and "
        "the annotation are dropped and counted. Files that are not well-formed XML, have a DTD or use unknown entities are rejected, "
        "as is a zipped .fb2.zip.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        fb2::DecodeOptions settings;
        if (!options.boolean("include_notes", settings.includeNotes))
            return registry::DecodeFailure("invalid_options", "include_notes must be true or false.");
        if (!options.boolean("include_annotation", settings.includeAnnotation))
            return registry::DecodeFailure("invalid_options", "include_annotation must be true or false.");
        auto decoded = fb2::Decode(source, settings, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(fb2::ErrorCode(decoded.error)), std::string(fb2::ErrorMessage(decoded.error)));
        registry::Decoded result;
        const auto& r = decoded.report;
        auto& out = result.report;
        out.push_back({"source_encoding", r.encoding});
        if (r.encodingDeclarationIgnored) out.push_back({"encoding_declaration_ignored", "true"});
        CountBlocks(out, decoded.document);
        Count(out, "sections", r.sections, true);
        Count(out, "images_dropped", r.imagesDropped, true);
        Count(out, "binaries_dropped", r.binariesDropped, true);
        Count(out, "notes_included", r.notesIncluded, true);
        Count(out, "notes_dropped", r.notesDropped, true);
        Count(out, "annotations_dropped", r.annotationsDropped, true);
        Count(out, "metadata_fields_dropped", r.metadataDropped, true);
        Count(out, "note_references", r.noteReferences);
        Count(out, "image_descriptions_dropped", r.imageDescriptionsDropped);
        Count(out, "stylesheets_dropped", r.stylesheetsDropped);
        Count(out, "internal_links_dropped", r.internalLinksDropped);
        Count(out, "oversized_links_dropped", r.oversizedLinksDropped);
        Count(out, "empty_links_dropped", r.emptyLinksDropped);
        Count(out, "formatting_dropped", r.formattingDropped);
        Count(out, "inline_code_as_text", r.inlineCode);
        Count(out, "empty_lines_collapsed", r.emptyLinesCollapsed);
        Count(out, "empty_paragraphs_dropped", r.emptyParagraphsDropped);
        Count(out, "duplicate_titles_merged", r.duplicateTitlesMerged);
        Count(out, "heading_levels_capped", r.headingLevelsCapped);
        Count(out, "table_spans_expanded", r.spansExpanded);
        Count(out, "table_cells_padded", r.tableCellsPadded);
        Count(out, "empty_tables_dropped", r.emptyTablesDropped);
        Count(out, "html_entities", r.namedEntities);
        Count(out, "unknown_elements_read_through", r.unknownElements);
        Count(out, "misplaced_elements", r.misplacedElements);
        Count(out, "unknown_root_elements_dropped", r.skippedElements);
        Count(out, "stray_text_as_paragraphs", r.strayText);
        Count(out, "stray_text_dropped", r.strayTextDropped);
        result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "fb2";
    encoder.model = std::string(registry::kind::document);
    encoder.lossy = true;
    encoder.options = {
        {"title", "text", "", "Book title; by default the first heading."},
        {"author", "text", "", "Author, written as the nickname; empty by default."},
        {"language", "text", "und", "Language tag of the book, such as en or pt-BR."}};
    encoder.notes = "FictionBook 2.1 in UTF-8. Headings open nested sections; list items are paragraphs with a marker, because FictionBook "
        "has no lists; a paragraph with line breaks is a poem; code is one paragraph per line. Links only for http, https, ftp and "
        "mailto. The document id is a hash of the content and no date is written.";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        fb2::EncodeOptions settings;
        settings.title = options.text("title").value_or("");
        settings.author = options.text("author").value_or("");
        settings.language = options.text("language").value_or("und");
        auto encoded = fb2::Encode(registry::ModelAs<document::Document>(model), settings, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(fb2::ErrorCode(encoded.error)), std::string(fb2::ErrorMessage(encoded.error)));
        registry::Encoded result;
        const auto& r = encoded.report;
        auto& out = result.report;
        Count(out, "sections_written", r.sections, true);
        if (r.titleMissing) out.push_back({"title_missing", "true"});
        Count(out, "heading_levels_changed", r.headingLevelsChanged);
        Count(out, "list_items_as_paragraphs", r.listItemsAsParagraphs);
        Count(out, "code_lines", r.codeLines);
        Count(out, "code_languages_dropped", r.codeLanguagesDropped);
        Count(out, "links_dropped", r.linksDropped);
        Count(out, "empty_blocks_dropped", r.emptyBlocksDropped);
        Count(out, "control_characters_dropped", r.controlCharactersDropped);
        Count(out, "cell_line_breaks_dropped", r.cellLineBreaksDropped);
        result.bytes = std::move(encoded.bytes);
        return result;
    };
    target.addEncoder(std::move(encoder));

    registry::Sample sample;
    sample.format = "fb2";
    sample.name = "small-book";
    const auto bytes = std::as_bytes(std::span(sampleText));
    sample.bytes.assign(bytes.begin(), bytes.end());
    target.addSample(std::move(sample));
}
