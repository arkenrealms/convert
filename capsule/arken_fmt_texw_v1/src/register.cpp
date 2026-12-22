#include "arken_fmt_texw_v1/texw.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace texw = arken::fmt::texw;

registry::Encoded Encode(texw::Format format, const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (model.kind != registry::kind::document || !model.value)
        return registry::EncodeFailure("invalid_model", "This writer needs a document.");
    texw::Options settings;
    if (!options.boolean("fragment", settings.fragment)) return registry::EncodeFailure("invalid_options", "fragment must be true or false.");
    if (!options.boolean("table_header", settings.tableHeader)) return registry::EncodeFailure("invalid_options", "table_header must be true or false.");
    const auto text = [&](std::string_view name, std::string& out) {
        if (const auto value = options.text(name)) out = std::string(*value);
    };
    text("document_class", settings.documentClass);
    text("title", settings.title);
    text("author", settings.author);
    text("name", settings.name);
    text("section", settings.section);
    texw::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumItems = limits.maximumItems;
    const auto written = texw::Write(format, registry::ModelAs<arken::document::v1::Document>(model), settings, bounded);
    if (!written) return registry::EncodeFailure(std::string(texw::ErrorCode(written.error)), std::string(texw::ErrorMessage(written.error)));
    registry::Encoded result;
    const auto bytes = std::as_bytes(std::span(written.text));
    result.bytes.assign(bytes.begin(), bytes.end());
    const auto count = [&](std::string_view name, std::uint64_t value) {
        if (value) result.report.push_back({std::string(name), std::to_string(value)});
    };
    const auto& c = written.counts;
    count("empty_blocks_skipped", c.emptyBlocksSkipped);
    count("links_dropped", c.linksDropped);
    count("links_as_text", c.linksAsText);
    count("control_characters_dropped", c.controlCharactersDropped);
    count("invalid_bytes_replaced", c.invalidBytesReplaced);
    count("line_breaks_flattened", c.lineBreaksFlattened);
    count("heading_levels_merged", c.headingLevelsMerged);
    count("list_levels_adjusted", c.listLevelsAdjusted);
    count("code_formatting_dropped", c.codeFormattingDropped);
    count("code_languages_dropped", c.codeLanguagesDropped);
    count("code_tabs_expanded", c.codeTabsExpanded);
    count("ragged_table_rows", c.raggedTableRows);
    count("thematic_breaks_approximated", c.thematicBreaksApproximated);
    count("unicode_engine_characters", c.unicodeEngineCharacters);
    if (settings.fragment && !(settings.title.empty() && settings.author.empty())) result.report.push_back({"title_omitted", "true"});
    return result;
}

void Add(registry::Registry& target, texw::Format format, std::string id, std::string name, std::vector<std::string> extensions,
         std::string mediaType, std::vector<registry::OptionSpec> specs, std::string notes) {
    registry::FormatInfo info;
    info.id = id;
    info.name = std::move(name);
    info.family = "markup";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    target.addFormat(std::move(info));
    registry::Encoder encoder;
    encoder.format = std::move(id);
    encoder.model = std::string(registry::kind::document);
    encoder.options = std::move(specs);
    encoder.run = [format](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        return Encode(format, model, options, limits);
    };
    encoder.notes = std::move(notes);
    encoder.lossy = true;
    target.addEncoder(std::move(encoder));
}
}

void arken_fmt_texw_register(registry::Registry& target) {
    const registry::OptionSpec title{"title", "text", "", "Document title, one line of at most 1024 bytes."};
    const registry::OptionSpec author{"author", "text", "", "Document author, one line of at most 1024 bytes."};
    const registry::OptionSpec header{"table_header", "boolean", "true", "Mark the first row of a table with several rows as its header."};
    Add(target, texw::Format::latex, "latex", "LaTeX", {"tex", "latex"}, "application/x-latex",
        {{"document_class", "choice:article|report|book", "article", "report and book map the first heading level to chapters."}, title, author,
         {"fragment", "boolean", "false", "The body only, for \\input into another document; without title and preamble."}, header},
        "Write only. A complete document for pdfLaTeX, LuaLaTeX and XeLaTeX: unnumbered sections, lists, tables, quotes, verbatim code and http, https and mailto "
        "links. Characters pdfLaTeX has no definition for stay UTF-8 and are counted (unicode_engine_characters).");
    Add(target, texw::Format::typst, "typst", "Typst", {"typ"}, "text/x-typst", {title, author, header},
        "Write only. Headings, emphasis, lists, #table, raw blocks, block quotes and http, https and mailto links; every markup character is escaped.");
    Add(target, texw::Format::docbook, "docbook", "DocBook 5 article", {"dbk", "docbook"}, "application/docbook+xml", {title, author, header},
        "Write only. A DocBook 5 article with nested sections; a single opening top heading becomes the title. Paragraphs with line breaks are literallayout; "
        "separators become processing instructions.");
    Add(target, texw::Format::man, "man", "Manual page (man macros)", {"man", "1"}, "text/troff",
        {{"name", "text", "document", "Page name in the title line, at most 128 bytes."},
         {"section", "text", "1", "Manual section: a digit with an optional suffix, n or l."}, header},
        "Write only. ASCII man source for groff and man-db with tbl tables; headings below the second level merge into .SS and link targets follow their text.");
}
