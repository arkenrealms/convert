#include "arken_fmt_ipynb_v1/ipynb.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace ipynb = arken::fmt::ipynb;

ipynb::Limits Bounded(const registry::Limits& limits) {
    ipynb::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
std::vector<registry::OptionSpec> OutputOption() {
    return {{"include_outputs", "boolean", "true", "Include the text of saved cell outputs."}};
}
std::string Shortened(std::string_view text) { // at most 64 bytes, never half a character
    if (text.size() <= 64) return std::string(text);
    std::size_t end = 64;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
    return std::string(text.substr(0, end));
}
// What was read always; what was dropped or changed only when it happened.
registry::Report MakeReport(const ipynb::Counts& c, const std::string& language) {
    registry::Report report = {{"nbformat", std::to_string(c.major) + "." + std::to_string(c.minor)},
        {"language", language.empty() ? "not declared" : Shortened(language)},
        {"cells", std::to_string(c.cells)}, {"code_cells", std::to_string(c.codeCells)},
        {"markdown_cells", std::to_string(c.markdownCells)}, {"raw_cells", std::to_string(c.rawCells)},
        {"outputs", std::to_string(c.outputs)}, {"outputs_written", std::to_string(c.outputsWritten)}};
    const auto add = [&](const char* name, std::uint64_t count) { if (count) report.push_back({name, std::to_string(count)}); };
    add("empty_cells", c.emptyCells);
    add("outputs_excluded", c.outputsExcluded);
    add("outputs_without_text_dropped", c.outputsWithoutText);
    add("unknown_outputs_dropped", c.unknownOutputs);
    add("images_dropped", c.images);
    add("html_outputs_dropped", c.html);
    add("other_representations_dropped", c.otherRepresentations);
    add("attachments_dropped", c.attachments);
    add("widget_states_dropped", c.widgetStates);
    add("ansi_sequences_removed", c.ansiSequences);
    add("control_characters_removed", c.controlCharacters);
    add("characters_replaced", c.replacedCharacters);
    add("open_fences_closed", c.closedFences);
    add("magic_lines_commented", c.magicLines);
    add("other_language_cells_commented", c.foreignCodeCells);
    add("embedded_cell_markers", c.cellMarkers);
    add("inline_images_dropped", c.inlineImages);
    add("html_blocks_as_text", c.htmlBlocks);
    add("html_tags_as_text", c.htmlTags);
    add("link_definitions_removed", c.linkDefinitions);
    add("list_start_numbers_dropped", c.listStarts);
    add("paragraphs_without_inline_formatting", c.plainParagraphs);
    return report;
}
registry::Encoded Text(ipynb::TextResult result) {
    if (!result) return registry::EncodeFailure(std::string(ipynb::ErrorCode(result.error)), std::string(ipynb::ErrorMessage(result.error)));
    registry::Encoded encoded;
    const auto bytes = std::as_bytes(std::span(result.text));
    encoded.bytes.assign(bytes.begin(), bytes.end());
    encoded.report = MakeReport(result.counts, result.language);
    return encoded;
}
void AddSample(registry::Registry& target, const char* name, std::string_view text) {
    registry::Sample sample;
    sample.format = "ipynb";
    sample.name = name;
    const auto bytes = std::as_bytes(std::span(text));
    sample.bytes.assign(bytes.begin(), bytes.end());
    target.addSample(std::move(sample));
}
}

void arken_fmt_ipynb_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "ipynb"; info.name = "Jupyter notebook"; info.family = "document";
    info.extensions = {"ipynb"}; info.mediaType = "application/x-ipynb+json";
    info.sniff = ipynb::Sniff;
    target.addFormat(std::move(info));

    registry::FormatInfo python; // written only: nothing here reads or runs Python
    python.id = "py"; python.name = "Python source (percent format)"; python.family = "code";
    python.extensions = {"py"}; python.mediaType = "text/x-python";
    target.addFormat(std::move(python));

    registry::Transcoder markdown;
    markdown.from = "ipynb"; markdown.to = "markdown"; markdown.lossy = true;
    markdown.options = OutputOption();
    markdown.notes = "nbformat 2, 3 and 4. Markdown cells verbatim, code cells as fenced blocks in the kernel's language, "
        "text outputs and tracebacks as fenced text, raw cells as fenced text. Images, HTML and other rich outputs are dropped and counted.";
    markdown.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        ipynb::Options chosen;
        if (!options.boolean("include_outputs", chosen.includeOutputs)) return registry::EncodeFailure("invalid_options", "include_outputs must be true or false.");
        return Text(ipynb::ToMarkdown(source, chosen, Bounded(limits)));
    };
    target.addTranscoder(std::move(markdown));

    registry::Transcoder script;
    script.from = "ipynb"; script.to = "py"; script.lossy = true;
    script.notes = "Percent format: '# %%' code cells, '# %% [markdown]' and '# %% [raw]' cells as comments; IPython magics, shell "
        "lines and help requests are commented out. Outputs are not carried. Notebooks in another language are rejected.";
    script.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        return Text(ipynb::ToPython(source, Bounded(limits)));
    };
    target.addTranscoder(std::move(script));

    registry::Decoder decoder;
    decoder.format = "ipynb"; decoder.model = std::string(registry::kind::document);
    decoder.options = OutputOption();
    decoder.notes = "nbformat 2, 3 and 4. Markdown cells become headings, paragraphs, lists, quotes, tables and code blocks with bold, "
        "italic and links; HTML and TeX stay as text. Code cells and text outputs become code blocks; images and rich outputs are dropped and counted.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        ipynb::Options chosen;
        if (!options.boolean("include_outputs", chosen.includeOutputs)) return registry::DecodeFailure("invalid_options", "include_outputs must be true or false.");
        auto decoded = ipynb::ToDocument(source, chosen, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(ipynb::ErrorCode(decoded.error)), std::string(ipynb::ErrorMessage(decoded.error)));
        registry::Decoded result;
        result.report = MakeReport(decoded.counts, decoded.language);
        result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
        return result;
    };
    target.addDecoder(std::move(decoder));

    AddSample(target, "nbformat4", R"J({
 "cells": [
  {"cell_type": "markdown", "id": "a1", "metadata": {}, "source": ["# Sample\n", "\n", "Some *text* and a [link](https://example.com/).\n", "\n", "- one\n", "- two"]},
  {"cell_type": "code", "execution_count": 1, "id": "a2", "metadata": {}, "source": ["%matplotlib inline\n", "print('hi')\n", "1 + 1"], "outputs": [
   {"name": "stdout", "output_type": "stream", "text": ["hi\n"]},
   {"data": {"text/plain": ["2"]}, "execution_count": 1, "metadata": {}, "output_type": "execute_result"},
   {"data": {"image/png": "iVBORw0KGgo=\n", "text/plain": ["<Figure size 640x480 with 1 Axes>"]}, "metadata": {}, "output_type": "display_data"},
   {"ename": "ValueError", "evalue": "bad", "output_type": "error", "traceback": ["\u001b[0;31mValueError\u001b[0m: bad"]}]},
  {"cell_type": "raw", "id": "a3", "metadata": {}, "source": "raw text"}
 ],
 "metadata": {"kernelspec": {"display_name": "Python 3", "language": "python", "name": "python3"}, "language_info": {"name": "python", "version": "3.12.0"}},
 "nbformat": 4,
 "nbformat_minor": 5
}
)J");
    AddSample(target, "nbformat3", R"J({
 "metadata": {"name": "old"}, "nbformat": 3, "nbformat_minor": 0,
 "worksheets": [{"cells": [
  {"cell_type": "heading", "level": 2, "metadata": {}, "source": ["Old notebook"]},
  {"cell_type": "code", "collapsed": false, "input": ["x = 2\n", "x"], "language": "python", "metadata": {}, "prompt_number": 1, "outputs": [
   {"metadata": {}, "output_type": "pyout", "prompt_number": 1, "text": ["2"]},
   {"output_type": "stream", "stream": "stdout", "text": ["done\n"]}]}
 ], "metadata": {}}]
}
)J");
}
