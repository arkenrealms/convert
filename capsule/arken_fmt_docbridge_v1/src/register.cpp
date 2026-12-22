#include "arken_fmt_docbridge_v1/docbridge.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace bridge = arken::fmt::docbridge;

bridge::Limits Bounded(const registry::Limits& limits) {
    bridge::Limits bounded; // The HTML and Markdown source limit and the nesting limit are the capsule's own.
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumTextBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = std::min<std::uint64_t>(limits.maximumItems, 4'000'000);
    return bounded;
}
bool ReadCharset(const registry::Options& options, bridge::Charset& charset) {
    std::string choice = "auto";
    if (!options.choice("charset", {"auto", "utf-8", "windows-1252"}, choice)) return false;
    charset = choice == "auto" ? bridge::Charset::automatic : choice == "utf-8" ? bridge::Charset::utf8 : bridge::Charset::windows1252;
    return true;
}
registry::Decoded InvalidOption(const char* message) { return registry::DecodeFailure("invalid_options", message); }

registry::Decoded Decoded(bridge::ReadResult&& read) {
    if (!read) return registry::DecodeFailure(std::string(bridge::ErrorCode(read.error)), std::string(bridge::ErrorMessage(read.error)));
    registry::Decoded result;
    const auto& r = read.report;
    result.report = {{"blocks", std::to_string(r.blocks)}, {"source_charset", r.charset}};
    const auto count = [&](const char* name, std::uint64_t value) {
        if (value) result.report.push_back({name, std::to_string(value)});
    };
    count("headings", r.headings);
    count("list_items", r.listItems);
    count("tables", r.tables);
    count("code_blocks", r.codeBlocks);
    count("links", r.links);
    count("links_as_text", r.linksAsText);
    count("images_as_text", r.imagesAsText);
    count("images_dropped", r.imagesDropped);
    count("scripts_styles_dropped", r.scriptsDropped);
    count("embedded_dropped", r.embeddedDropped);
    count("hidden_dropped", r.hiddenDropped);
    count("navigation_dropped", r.navigationDropped);
    count("titles_dropped", r.titlesDropped);
    count("form_controls_dropped", r.formControlsDropped);
    count("comments_skipped", r.commentsSkipped);
    count("inline_formatting_dropped", r.formattingDropped);
    count("list_starts_dropped", r.listStartsDropped);
    count("list_levels_clamped", r.listLevelsClamped);
    count("item_continuations_as_paragraphs", r.itemContinuations);
    count("code_blocks_as_item_text", r.codeInItems);
    count("quotes_flattened", r.quotesFlattened);
    count("layout_tables_unwrapped", r.tablesUnwrapped);
    count("spanned_cells_expanded", r.cellsSpanned);
    count("unknown_entities", r.unknownEntities);
    count("control_characters_replaced", r.controlsReplaced);
    count("page_breaks", r.pageBreaks);
    count("raw_html_interpreted", r.rawHtml);
    count("link_definitions", r.linkDefinitions);
    count("link_definitions_unused", r.linkDefinitionsUnused);
    count("front_matter_bytes_dropped", r.frontMatterBytes);
    result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
    return result;
}
void AddSample(registry::Registry& target, const char* format, const char* name, std::string_view text) {
    registry::Sample sample;
    sample.format = format;
    sample.name = name;
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
}

void arken_fmt_docbridge_register(registry::Registry& target) {
    const std::string document(registry::kind::document);
    const registry::OptionSpec charset{"charset", "choice:auto|utf-8|windows-1252", "auto",
        "How to read the source bytes; auto accepts UTF-8 and marked UTF-16, and for HTML a declared Latin-1 or windows-1252 page."};

    registry::Decoder html;
    html.format = "html"; html.model = document;
    html.options = {charset, {"drop_navigation", "boolean", "false", "Leave out nav, aside, header and footer elements."}};
    html.notes = "Tolerant HTML5: headings, paragraphs, nested lists, tables (spans expanded, layout tables unwrapped), http/https/mailto links, "
                 "bold, italic, block quotes, code blocks with language, thematic and line breaks. Images become their alternative text; "
                 "scripts, styles, embedded and hidden content are dropped and counted. Up to 16 MiB.";
    html.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        bridge::HtmlOptions read;
        if (!ReadCharset(options, read.charset)) return InvalidOption("charset must be auto, utf-8 or windows-1252.");
        if (!options.boolean("drop_navigation", read.dropNavigation)) return InvalidOption("drop_navigation must be true or false.");
        return Decoded(bridge::ReadHtml(source, read, Bounded(limits)));
    };
    target.addDecoder(std::move(html));

    registry::Decoder markdown;
    markdown.format = "markdown"; markdown.model = document;
    markdown.notes = "CommonMark with GFM tables, strikethrough (as plain text), bare web addresses, inline and reference links, and raw HTML, "
                     "mapped like HTML. YAML and TOML front matter is dropped and counted; footnotes stay literal. UTF-8, up to 16 MiB.";
    markdown.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        return Decoded(bridge::ReadMarkdown(source, Bounded(limits)));
    };
    target.addDecoder(std::move(markdown));

    registry::Decoder text;
    text.format = "txt"; text.model = document;
    text.options = {charset, {"join_lines", "boolean", "false", "Join the lines of each paragraph with spaces instead of keeping line breaks."}};
    text.notes = "UTF-8 (or marked UTF-16) plain text: blank lines separate paragraphs, line breaks are kept, form feeds become thematic breaks.";
    text.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        bridge::TextOptions read;
        if (!ReadCharset(options, read.charset)) return InvalidOption("charset must be auto, utf-8 or windows-1252.");
        if (!options.boolean("join_lines", read.joinLines)) return InvalidOption("join_lines must be true or false.");
        return Decoded(bridge::ReadText(source, read, Bounded(limits)));
    };
    target.addDecoder(std::move(text));

    registry::Encoder encoder;
    encoder.format = "html"; encoder.model = document;
    encoder.options = {{"title", "text", "", "The page title; by default the first heading, else \"Document\"."},
                       {"header_row", "boolean", "false", "Write the first row of every table as header cells."}};
    encoder.notes = "A complete UTF-8 HTML5 page without styles, scripts or other active content; every character is escaped and only "
                    "http, https and mailto targets become links.";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        bridge::WriteOptions write;
        if (const auto title = options.text("title")) write.title = std::string(*title);
        if (!options.boolean("header_row", write.headerRow))
            return registry::EncodeFailure("invalid_options", "header_row must be true or false.");
        const auto written = bridge::WriteHtml(registry::ModelAs<arken::document::v1::Document>(model), write, Bounded(limits));
        if (!written) return registry::EncodeFailure(std::string(bridge::ErrorCode(written.error)), std::string(bridge::ErrorMessage(written.error)));
        registry::Encoded result;
        const auto bytes = std::as_bytes(std::span(written.html.data(), written.html.size()));
        result.bytes.assign(bytes.begin(), bytes.end());
        const auto& r = written.report;
        const auto count = [&](const char* name, std::uint64_t value) {
            if (value) result.report.push_back({name, std::to_string(value)});
        };
        count("html_blocks", r.blocks);
        count("html_links", r.links);
        count("html_links_as_text", r.linksAsText);
        count("html_empty_blocks_skipped", r.emptyBlocks);
        count("html_code_languages_dropped", r.languagesDropped);
        count("html_list_levels_adjusted", r.levelsAdjusted);
        count("html_control_characters_replaced", r.controlsReplaced);
        return result;
    };
    target.addEncoder(std::move(encoder));

    AddSample(target, "html", "article",
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Sample</title></head><body><h1>Sample</h1>"
        "<p>Some <b>bold</b> text with a <a href=\"https://example.com/\">link</a>.</p><ul><li>One<ol><li>Nested</li></ol></li></ul>"
        "<table><tr><th>Key</th><th>Value</th></tr><tr><td>a</td><td>1</td></tr></table>"
        "<pre><code class=\"language-cpp\">int main() {}\n</code></pre></body></html>\n");
    AddSample(target, "markdown", "readme",
        "# Sample\n\nSome **bold** text with a [link][home].\n\n- One\n  1. Nested\n\n| Key | Value |\n| --- | --- |\n| a | 1 |\n\n"
        "```cpp\nint main() {}\n```\n\n[home]: https://example.com/\n");
    AddSample(target, "txt", "paragraphs", "Sample\n\nFirst line\nsecond line\n\fNext page\n");
}
