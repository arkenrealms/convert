#include "arken_fmt_epubw_v1/epubw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace document = arken::document::v1;
namespace epubw = arken::fmt::epubw;
epubw::Limits Bounded(const registry::Limits& limits) {
    epubw::Limits bounded;
    bounded.maximumBlocks = std::min(bounded.maximumBlocks, limits.maximumItems);
    bounded.maximumTableCells = std::min(bounded.maximumTableCells, limits.maximumItems);
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    return bounded;
}
std::string Text(std::string_view text) { return std::string(text); }
registry::Encoded Run(const registry::Model& model, const registry::Options& values, const registry::Limits& limits) {
    const auto misuse = [](std::string message) { return registry::EncodeFailure("invalid_options", std::move(message)); };
    epubw::Options options;
    std::int64_t split = options.splitLevel, depth = options.tocDepth;
    if (!values.integer("split_level", 1, 3, split)) return misuse("split_level must be a whole number from 1 to 3.");
    if (!values.integer("toc_depth", 1, 6, depth)) return misuse("toc_depth must be a whole number from 1 to 6.");
    if (!values.boolean("table_header", options.tableHeader)) return misuse("table_header must be true or false.");
    options.splitLevel = static_cast<std::uint32_t>(split);
    options.tocDepth = static_cast<std::uint32_t>(depth);
    if (const auto title = values.text("title")) options.title = Text(*title);
    if (const auto author = values.text("author")) options.author = Text(*author);
    if (const auto language = values.text("language")) options.language = Text(*language);
    if (const auto modified = values.text("modified")) options.modified = Text(*modified);
    auto encoded = epubw::Encode(registry::ModelAs<document::Document>(model), options, Bounded(limits));
    if (encoded.error == epubw::Error::invalid_options)
        return misuse("title and author must be readable text of at most 1024 bytes, language a tag such as en or pt-BR, and modified a UTC time such as 2024-05-01T12:00:00Z.");
    if (!encoded) return registry::EncodeFailure(Text(epubw::ErrorCode(encoded.error)), Text(epubw::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    const auto& r = encoded.report;
    result.report.emplace_back("chapters_written", std::to_string(r.chapters));
    result.report.emplace_back("toc_entries", std::to_string(r.tocEntries));
    const std::pair<std::string_view, std::uint64_t> counts[] = {
        {"chapter_continuations", r.continuations}, {"sections_per_chapter", r.sectionsPerChapter > 1 ? r.sectionsPerChapter : 0},
        {"toc_labels_shortened", r.tocLabelsShortened}, {"hyperlinks_written", r.links}, {"links_normalized", r.linksNormalized},
        {"links_dropped", r.linksDropped}, {"whitespace_runs_styled", r.whitespaceRuns}, {"list_levels_bridged", r.listLevelsBridged},
        {"levels_clamped", r.levelsClamped}, {"empty_blocks_skipped", r.emptyBlocksSkipped}, {"empty_rows_skipped", r.emptyRowsSkipped},
        {"code_languages_dropped", r.codeLanguagesDropped}, {"characters_replaced", r.charactersReplaced}};
    for (const auto& [name, count] : counts)
        if (count) result.report.emplace_back(Text(name), std::to_string(count));
    if (r.lossy()) result.report.emplace_back("lossy_output", "true");
    return result;
}
// A small book that uses every kind of block.
document::Document SampleBook() {
    using Kind = document::BlockKind;
    document::Document book;
    const auto add = [&](Kind kind, std::string text, std::uint8_t level = 0, bool ordered = false) {
        document::Block block;
        block.kind = kind;
        block.level = level;
        block.ordered = ordered;
        if (!text.empty()) block.runs.push_back({std::move(text), {}, false, false});
        book.blocks.push_back(std::move(block));
    };
    add(Kind::heading, "Chapter one", 1);
    add(Kind::paragraph, "Plain, ");
    book.blocks.back().runs.push_back({"bold", {}, true, false});
    book.blocks.back().runs.push_back({" and ", {}, false, false});
    book.blocks.back().runs.push_back({"linked", "https://example.org/", false, true});
    add(Kind::list_item, "First", 0, true);
    add(Kind::list_item, "Nested", 1);
    add(Kind::block_quote, "Quoted.");
    add(Kind::heading, "Chapter two", 1);
    add(Kind::code_block, "a < b");
    book.blocks.back().language = "c";
    add(Kind::thematic_break, "");
    add(Kind::table, "");
    book.blocks.back().rows = {{{{"k", {}, false, false}}, {{"v", {}, false, false}}}, {{{"1", {}, false, false}}, {{"2", {}, false, false}}}};
    return book;
}
}

// The format id "epub" and its decoder are built in; this capsule adds only the encoder.
void arken_fmt_epubw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "epub";
    encoder.model = std::string(registry::kind::document);
    encoder.options = {
        {"title", "text", "", "Book title. Without it the first level-1 heading, else the first heading, is used."},
        {"author", "text", "", "Author; several names are separated by semicolons."},
        {"language", "text", "en", "Language tag (BCP 47) of the book. Right-to-left languages set the page direction."},
        {"modified", "text", "1980-01-01T00:00:00Z", "Last-modified time to record, in UTC. The clock is never read."},
        {"split_level", "integer:1..3", "1", "Headings up to this level start a new chapter file."},
        {"toc_depth", "integer:1..6", "3", "Headings up to this level are listed in the table of contents."},
        {"table_header", "boolean", "false", "Mark the first row of every table as header cells."},
    };
    encoder.notes = "EPUB 3.3 with an EPUB 2 NCX: headings split chapters and build a nested table of contents; paragraphs, bold and italic, line breaks, nested lists, tables, "
        "block quotes, code blocks, thematic breaks and http/https/ftp/mailto/tel links are written as XHTML. The identifier is derived from the content. "
        "Other links become plain text and characters XML cannot carry become U+FFFD (both counted).";
    encoder.run = Run;
    target.addEncoder(std::move(encoder));

    if (auto book = epubw::Encode(SampleBook())) target.addSample({"epub", "written-book", std::move(book.bytes)});
}
