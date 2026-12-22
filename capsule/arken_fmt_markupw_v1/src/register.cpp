#include "arken_fmt_markupw_v1/markupw.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace markupw = arken::fmt::markupw;

struct Entry {
    markupw::Syntax syntax;
    std::string_view id, name, extension, extension2, mediaType, notes;
};
// A registered format needs an extension; syntaxes without a customary one use their id.
constexpr Entry entries[] = {
    {markupw::Syntax::rst, "rst", "reStructuredText", "rst", "", "text/x-rst",
        "Docutils syntax: list tables, line blocks for hard breaks, code-block directives. No nested emphasis: bold wins over italic, a link over both (counted)."},
    {markupw::Syntax::asciidoc, "asciidoc", "AsciiDoc", "adoc", "asciidoc", "text/asciidoc",
        "Asciidoctor syntax; special characters as numeric references. A single leading level-1 heading becomes the document title."},
    {markupw::Syntax::org, "org", "Org mode", "org", "", "text/org",
        "Org 9 syntax; zero width spaces (the Org manual's escape) keep literal text literal, and an #+OPTIONS line is added when the text needs it (counted)."},
    {markupw::Syntax::mediawiki, "mediawiki", "MediaWiki markup", "wiki", "mediawiki", "text/x-wiki",
        "Character references as escapes; syntaxhighlight for code with a language, pre otherwise; tables with the wikitable class."},
    {markupw::Syntax::textile, "textile", "Textile", "textile", "", "text/x-textile",
        "Character references as escapes; each quoted paragraph is its own bq. block. Textile processors still curl plain apostrophes."},
    {markupw::Syntax::dokuwiki, "dokuwiki", "DokuWiki markup", "dokuwiki", "", "text/x-dokuwiki",
        "%% and nowiki escapes. Headline and link text is literal in DokuWiki, so formatting inside it is dropped (counted); five heading levels."},
    {markupw::Syntax::jira, "jira", "Jira and Confluence wiki markup", "jira", "", "text/x-jira-wiki",
        "Backslash escapes; code macro with a language, noformat otherwise; {*}x{*} for emphasis inside words."},
    {markupw::Syntax::bbcode, "bbcode", "BBCode", "bbcode", "", "text/x-bbcode",
        "Common forum tags (b, i, url, email, list, quote, code, table, hr) with selectable heading tags and escape. Boards may still link bare URLs and show smileys."},
};

std::vector<registry::OptionSpec> Specs(markupw::Syntax syntax) {
    std::vector<registry::OptionSpec> specs{{"table_header", "boolean", "true", "Treat the first row of a table with at least two rows as its header."}};
    if (syntax == markupw::Syntax::bbcode) {
        specs.push_back({"bbcode_heading", "choice:h|heading|bold", "h", "Heading tags: [h1], [heading=1] or [b]."});
        specs.push_back({"bbcode_escape", "choice:zero_width_space|noparse|plain|entity", "zero_width_space",
            "How a literal [ that could start a tag is written: followed by U+200B, in [noparse], in [plain] or as &#91;."});
    }
    return specs;
}
registry::Encoded Run(markupw::Syntax syntax, const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (model.kind != registry::kind::document || !model.value) return registry::EncodeFailure("invalid_model", "The writer needs a document model.");
    markupw::Settings settings;
    if (!options.boolean("table_header", settings.tableHeader)) return registry::EncodeFailure("invalid_options", "table_header must be true or false.");
    std::string heading = "h", escape = "zero_width_space";
    if (!options.choice("bbcode_heading", {"h", "heading", "bold"}, heading))
        return registry::EncodeFailure("invalid_options", "bbcode_heading must be h, heading or bold.");
    if (!options.choice("bbcode_escape", {"zero_width_space", "noparse", "plain", "entity"}, escape))
        return registry::EncodeFailure("invalid_options", "bbcode_escape must be zero_width_space, noparse, plain or entity.");
    settings.bbcodeHeading = heading == "bold" ? markupw::BbcodeHeading::bold
        : heading == "heading" ? markupw::BbcodeHeading::heading_tag : markupw::BbcodeHeading::h_tags;
    settings.bbcodeEscape = escape == "noparse" ? markupw::BbcodeEscape::noparse : escape == "plain" ? markupw::BbcodeEscape::plain
        : escape == "entity" ? markupw::BbcodeEscape::entity : markupw::BbcodeEscape::zero_width_space;
    markupw::Limits bounded;
    bounded.maximumTextBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumItems = limits.maximumItems;
    auto encoded = markupw::Encode(syntax, registry::ModelAs<arken::document::v1::Document>(model), settings, bounded);
    if (!encoded) return registry::EncodeFailure(std::string(markupw::ErrorCode(encoded.error)), std::string(markupw::ErrorMessage(encoded.error)));
    registry::Encoded result;
    const auto bytes = std::as_bytes(std::span(encoded.text));
    result.bytes.assign(bytes.begin(), bytes.end());
    const auto& c = encoded.counts;
    const std::pair<std::string_view, std::uint64_t> values[] = {
        {"written_paragraphs", c.paragraphs}, {"written_headings", c.headings}, {"written_list_items", c.listItems},
        {"written_tables", c.tables}, {"written_block_quotes", c.blockQuotes}, {"written_code_blocks", c.codeBlocks},
        {"written_thematic_breaks", c.thematicBreaks}, {"written_links", c.links},
        {"empty_blocks_dropped", c.emptyBlocksDropped}, {"thematic_breaks_dropped", c.thematicBreaksDropped},
        {"links_dropped", c.linksDropped}, {"styles_dropped", c.stylesDropped}, {"line_breaks_flattened", c.lineBreaksFlattened},
        {"heading_levels_adjusted", c.headingLevelsAdjusted}, {"list_levels_adjusted", c.listLevelsAdjusted},
        {"list_kinds_adjusted", c.listKindsAdjusted}, {"table_cells_padded", c.tableCellsPadded},
        {"control_characters_dropped", c.controlCharactersDropped}, {"code_languages_dropped", c.codeLanguagesDropped},
        {"code_layout_adjusted", c.codeLayoutAdjusted}, {"zero_width_spaces_inserted", c.zeroWidthSpaces}};
    for (const auto& [name, value] : values) result.report.emplace_back(std::string(name), std::to_string(value));
    return result;
}
}

void arken_fmt_markupw_register(registry::Registry& target) {
    for (const auto& entry : entries) {
        registry::FormatInfo info;
        info.id = entry.id; info.name = entry.name; info.family = "markup"; info.mediaType = entry.mediaType;
        info.extensions.emplace_back(entry.extension);
        if (!entry.extension2.empty()) info.extensions.emplace_back(entry.extension2);
        target.addFormat(std::move(info));
        registry::Encoder encoder;
        encoder.format = entry.id; encoder.model = std::string(registry::kind::document);
        encoder.options = Specs(entry.syntax);
        encoder.notes = entry.notes;
        encoder.lossy = true;
        const auto syntax = entry.syntax;
        encoder.run = [syntax](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
            return Run(syntax, model, options, limits);
        };
        target.addEncoder(std::move(encoder));
    }
}
