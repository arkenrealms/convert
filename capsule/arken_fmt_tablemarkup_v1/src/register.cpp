#include "arken_fmt_tablemarkup_v1/tablemarkup.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace markup = arken::fmt::tablemarkup;

markup::Limits Bounded(const registry::Limits& limits) {
    markup::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumRows = std::min(bounded.maximumRows, limits.maximumItems);
    return bounded;
}
constexpr std::string_view BadOption = "invalid_options";
std::string NotAdmitted(std::string_view name) { return "The value of option '" + std::string(name) + "' is not admitted."; }

using Read = markup::ReadResult (*)(std::span<const std::byte>, const markup::ReadOptions&, const markup::Limits&) noexcept;
registry::Decoded Decode(Read read, bool html, registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    const auto bad = [](std::string_view name) { return registry::DecodeFailure(std::string(BadOption), NotAdmitted(name)); };
    markup::ReadOptions selected;
    std::int64_t index = 0;
    std::string fill = "repeat", breaks = "newline", images = "text", inlines = "text", charset = "auto";
    if (!options.integer("table_index", 0, 999'999, index)) return bad("table_index");
    if (!options.choice("line_breaks", {"newline", "space"}, breaks)) return bad("line_breaks");
    if (!options.choice("image_text", {"text", "drop"}, images)) return bad("image_text");
    if (!options.choice("charset", {"auto", "utf-8", "windows-1252"}, charset)) return bad("charset");
    if (!options.boolean("infer_cell_types", selected.inferTypes)) return bad("infer_cell_types");
    if (!options.choice("span_fill", {"repeat", "blank"}, fill)) return bad("span_fill");
    if (!options.boolean("hidden_content", selected.hiddenContent)) return bad("hidden_content");
    if (!html && !options.choice("inline_markup", {"text", "keep"}, inlines)) return bad("inline_markup");
    selected.tableIndex = static_cast<std::uint64_t>(index);
    selected.spanFill = fill == "blank" ? markup::SpanFill::blank : markup::SpanFill::repeat;
    selected.lineBreaksAsSpaces = breaks == "space";
    selected.imageText = images == "text";
    selected.inlineMarkup = inlines == "keep";
    selected.charset = charset == "utf-8" ? markup::Charset::utf8 : charset == "windows-1252" ? markup::Charset::windows1252 : markup::Charset::automatic;
    auto result = read(source, selected, Bounded(limits));
    if (!result) {
        std::string message(markup::ErrorMessage(result.error));
        if (result.tablesFound) message += " Tables found: " + std::to_string(result.tablesFound) + ".";
        return registry::DecodeFailure(std::string(markup::ErrorCode(result.error)), std::move(message));
    }
    registry::Decoded decoded;
    decoded.report = std::move(result.report);
    decoded.model = registry::MakeModel(registry::kind::table, std::move(result.table));
    return decoded;
}
registry::Encoded Finish(markup::WriteResult&& written) {
    if (!written) return registry::EncodeFailure(std::string(markup::ErrorCode(written.error)), std::string(markup::ErrorMessage(written.error)));
    registry::Encoded encoded;
    const auto* begin = reinterpret_cast<const std::byte*>(written.text.data());
    encoded.bytes.assign(begin, begin + written.text.size());
    encoded.report = std::move(written.report);
    return encoded;
}
std::vector<std::byte> Raw(std::string_view text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + text.size()};
}
} // namespace

void arken_fmt_tablemarkup_register(registry::Registry& target) {
    const std::string table(registry::kind::table);
    std::vector<registry::OptionSpec> reading{
        {"table_index", "integer:0..999999", "0", "Zero-based position of the table in the source, nested tables included."},
        {"line_breaks", "choice:newline|space", "newline", "Line breaks and block boundaries inside a cell as line feeds or as spaces."},
        {"image_text", "choice:text|drop", "text", "Replace an image by its alternative text, or drop it."},
        {"infer_cell_types", "boolean", "true", "Data cells that read as JSON numbers or true/false become typed cells."},
        {"charset", "choice:auto|utf-8|windows-1252", "auto", "Encoding of a source without a byte order mark; auto follows the page's declaration, else UTF-8."},
        {"span_fill", "choice:repeat|blank", "repeat", "Slots covered by colspan and rowspan repeat the cell or stay blank (HTML tables)."},
        {"hidden_content", "boolean", "false", "Keep rows, cells and text hidden with display:none or the hidden attribute (HTML tables)."}};

    registry::Decoder html;
    html.format = "html";
    html.model = table;
    html.options = reading;
    html.notes = "One table of the page: thead, tbody, tfoot, th and td with omitted tags implied, colspan and rowspan expanded, nested tables flattened to text. "
                 "UTF-8, UTF-16 with a byte order mark, Windows-1252 and Latin-1. Everything dropped is counted; a page without a table is rejected.";
    html.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        return Decode(markup::ReadHtml, true, source, options, limits);
    };
    target.addDecoder(std::move(html));

    registry::Decoder markdown;
    markdown.format = "markdown";
    markdown.model = table;
    markdown.options = reading;
    markdown.options.push_back({"inline_markup", "choice:text|keep", "text", "Cells as plain text, or with their Markdown source."});
    markdown.notes = "One GitHub Flavored Markdown pipe table, also inside block quotes and lists; code blocks are not searched. "
                     "A file without a pipe table is searched for raw HTML tables. A file without either is rejected.";
    markdown.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        return Decode(markup::ReadMarkdown, false, source, options, limits);
    };
    target.addDecoder(std::move(markdown));

    registry::Encoder toHtml;
    toHtml.format = "html";
    toHtml.model = table;
    toHtml.options = {{"header_row", "boolean", "true", "The first row holds the column names and becomes thead with th cells."},
        {"full_document", "boolean", "true", "A complete UTF-8 page; false writes the table element only."}};
    toHtml.notes = "One escaped table with the canonical text of every cell; no scripts or links. Cell types are not carried.";
    toHtml.lossy = true;
    toHtml.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        markup::HtmlWriteOptions selected;
        if (!options.boolean("header_row", selected.headerRow)) return registry::EncodeFailure(std::string(BadOption), NotAdmitted("header_row"));
        if (!options.boolean("full_document", selected.fullDocument)) return registry::EncodeFailure(std::string(BadOption), NotAdmitted("full_document"));
        return Finish(markup::WriteHtml(registry::ModelAs<markup::Table>(model), selected, Bounded(limits)));
    };
    target.addEncoder(std::move(toHtml));

    registry::Encoder toMarkdown;
    toMarkdown.format = "markdown";
    toMarkdown.model = table;
    toMarkdown.options = {{"header_row", "boolean", "true", "The first row holds the column names; false writes a blank header above the data."}};
    toMarkdown.notes = "One GitHub Flavored Markdown pipe table; markup characters escaped, line feeds as <br>, numeric columns right-aligned. Cell types are not carried.";
    toMarkdown.lossy = true;
    toMarkdown.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        markup::MarkdownWriteOptions selected;
        if (!options.boolean("header_row", selected.headerRow)) return registry::EncodeFailure(std::string(BadOption), NotAdmitted("header_row"));
        return Finish(markup::WriteMarkdown(registry::ModelAs<markup::Table>(model), selected, Bounded(limits)));
    };
    target.addEncoder(std::move(toMarkdown));

    target.addSample({"html", "table", Raw(
        "<!DOCTYPE html>\n<html><head><title>Fruit</title></head><body><p>Stock</p>\n<table><thead><tr><th>Fruit<th>Count<th>Note</thead>\n"
        "<tbody><tr><td>Apples &amp; pears<td>12<td rowspan=2>fresh</tr><tr><td>Plums<td>3.5</tr></tbody></table></body></html>\n")});
    target.addSample({"markdown", "table", Raw(
        "# Stock\n\n| Fruit | Count | Note |\n| :--- | ---: | --- |\n| Apples \\| pears | 12 | `a|b` **x**\n| Plums | 3.5 | [ripe](https://example.org/) |\n")});
}
