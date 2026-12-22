#include "arken_fmt_epubw_v1/epubw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace epubw = arken::fmt::epubw;
namespace document = arken::document::v1;

std::string OptionMessage(std::string_view name) {
    if (name == "title" || name == "author") return "Option '" + std::string(name) + "' must be 1 to 1024 bytes of visible text without control characters.";
    if (name == "language") return "Option 'language' must be a BCP 47 language tag such as en or pt-BR.";
    if (name == "modified") return "Option 'modified' must be a UTC time written as 2024-01-31T12:00:00Z.";
    if (name == "identifier") return "Option 'identifier' must be 1 to 256 bytes of text without white space.";
    if (name == "split_level") return "Option 'split_level' must be a whole number from 1 to 3.";
    if (name == "toc_depth") return "Option 'toc_depth' must be a whole number from 1 to 6.";
    if (name == "table_header") return "Option 'table_header' must be true or false.";
    return "An EPUB option is invalid.";
}
registry::Encoded Misuse(std::string_view name) { return registry::EncodeFailure("invalid_options", OptionMessage(name)); }

registry::Encoded Encode(const registry::Model& model, const registry::Options& values, const registry::Limits& limits) {
    if (model.kind != registry::kind::document || !model.value)
        return registry::EncodeFailure("invalid_model", "The EPUB writer needs a document.");
    epubw::Options options;
    const auto text = [&](std::string_view name, std::string& out) {
        const auto value = values.text(name);
        if (value) out = std::string(*value);
        return !value || !value->empty(); // Absent keeps the default; present must say something.
    };
    if (!text("title", options.title)) return Misuse("title");
    if (!text("author", options.author)) return Misuse("author");
    if (!text("language", options.language)) return Misuse("language");
    if (!text("modified", options.modified)) return Misuse("modified");
    if (!text("identifier", options.identifier)) return Misuse("identifier");
    std::int64_t split = options.splitLevel, depth = options.tocDepth;
    if (!values.integer("split_level", 1, 3, split)) return Misuse("split_level");
    if (!values.integer("toc_depth", 1, 6, depth)) return Misuse("toc_depth");
    if (!values.boolean("table_header", options.tableHeader)) return Misuse("table_header");
    options.splitLevel = static_cast<std::uint32_t>(split);
    options.tocDepth = static_cast<std::uint32_t>(depth);
    epubw::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumBlocks = limits.maximumItems;
    auto written = epubw::Write(registry::ModelAs<document::Document>(model), options, bounded);
    if (!written) {
        if (written.error == epubw::Error::invalid_options) return Misuse(written.option);
        return registry::EncodeFailure(std::string(epubw::ErrorCode(written.error)), std::string(epubw::ErrorMessage(written.error)));
    }
    registry::Encoded result;
    const auto& r = written.report;
    const auto count = [&](std::string_view name, std::uint64_t value) { result.report.emplace_back(std::string(name), std::to_string(value)); };
    result.report.emplace_back("identifier", r.identifier);
    result.report.emplace_back("direction", r.direction);
    count("chapter_files", r.chapters);
    count("chapter_continuations", r.chapterContinuations);
    count("chapters_merged", r.chaptersMerged);
    count("toc_entries", r.tocEntries);
    count("toc_entries_omitted", r.tocEntriesOmitted);
    count("toc_labels_clipped", r.labelsClipped);
    count("blocks_written", r.blocks);
    count("empty_blocks_dropped", r.emptyBlocksDropped);
    count("links_written", r.links);
    count("links_escaped", r.linksEscaped);
    count("links_dropped", r.linksDropped);
    count("replaced_characters", r.replacedCharacters);
    count("carriage_returns_normalized", r.carriageReturnsNormalized);
    count("preserved_whitespace", r.preservedWhitespace);
    count("list_level_gaps", r.listLevelGaps);
    count("code_languages_dropped", r.codeLanguagesDropped);
    if (r.lossy()) result.report.emplace_back("lossy_output", "true");
    result.bytes = std::move(written.bytes);
    return result;
}
document::Block Text(document::BlockKind kind, std::string text, std::uint8_t level = 0) {
    document::Block block;
    block.kind = kind;
    block.level = level;
    block.runs.push_back(document::Run{std::move(text), {}, false, false});
    return block;
}
} // namespace

void arken_fmt_epubw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "epub";
    encoder.model = std::string(registry::kind::document);
    encoder.notes = "EPUB 3.3 with an EPUB 2 NCX: headings, paragraphs, nested lists, tables, links, block quotes, thematic breaks and "
                    "code blocks, one file per chapter. Links only for http, https, ftp, mailto and tel; other targets become plain text. "
                    "The identifier is derived from the content and the modification time is fixed unless given.";
    encoder.options = {
        {"title", "text", "", "Book title; the first heading when absent."},
        {"author", "text", "", "Book author."},
        {"language", "text", "en", "BCP 47 language tag of the text; right-to-left languages also set the direction."},
        {"identifier", "text", "", "Unique identifier such as urn:isbn:...; derived from the content when absent."},
        {"modified", "text", "2000-01-01T00:00:00Z", "Modification time recorded in the book, in UTC."},
        {"split_level", "integer:1..3", "1", "Headings up to this level start a new chapter file."},
        {"toc_depth", "integer:1..6", "3", "Deepest heading level listed in the table of contents."},
        {"table_header", "boolean", "false", "Mark the first row of every table as column headers."},
    };
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    using document::BlockKind;
    document::Document sample;
    sample.blocks.push_back(Text(BlockKind::heading, "Sample", 1));
    sample.blocks.push_back(Text(BlockKind::paragraph, "One paragraph."));
    sample.blocks.push_back(Text(BlockKind::list_item, "An item"));
    sample.blocks.push_back(Text(BlockKind::list_item, "A nested item", 1));
    sample.blocks.push_back(Text(BlockKind::heading, "Second chapter", 1));
    sample.blocks.push_back(Text(BlockKind::block_quote, "A quotation."));
    auto written = epubw::Write(sample);
    if (written) target.addSample(registry::Sample{"epub", "epubw-sample.epub", std::move(written.bytes)});
}
