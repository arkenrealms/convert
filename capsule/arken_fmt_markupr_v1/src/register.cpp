#include "arken_fmt_markupr_v1/markupr.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace markupr = arken::fmt::markupr;

struct Entry {
    markupr::Syntax syntax;
    std::string_view id, notes, sample;
};
constexpr Entry entries[] = {
    {markupr::Syntax::rst, "rst",
        "Titles, paragraphs, lists, literal and code blocks, quotes, grid, simple, list and CSV tables, emphasis, links with named, anonymous and embedded targets, "
        "substitutions, admonitions. Other directives stay as preformatted text (counted); comments are dropped (counted).",
        "Sample\n======\n\nA *small* **file** with ``code`` and a `link <https://example.org/>`_.\n\n- one\n\n  1. nested\n\n- two\n\nExample::\n\n    x = 1\n\n"
        "=====  =====\nName   Value\n=====  =====\na      1\n=====  =====\n\n----\n\nEnd.\n"},
    {markupr::Syntax::org, "org",
        "Headlines (TODO keywords, priorities and tags dropped, counted), paragraphs, lists, source, example and quote blocks, tables, emphasis, links. "
        "#+TITLE is a level-1 heading; drawers, planning lines and other keywords are dropped (counted).",
        "#+TITLE: Sample\n* TODO First :work:\nA /small/ *file* with =code= and a [[https://example.org/][link]].\n\n- [X] one\n  1. nested\n- two\n\n"
        "#+BEGIN_SRC python\nx = 1\n#+END_SRC\n\n| Name | Value |\n|------+-------|\n| a    | 1     |\n\n-----\n\nEnd.\n"},
    {markupr::Syntax::mediawiki, "mediawiki",
        "Headings, paragraphs, lists, apostrophe emphasis, internal links as text, external links, tables with spans, pre, nowiki, syntaxhighlight, blockquote. "
        "Templates, references, categories and comments are dropped (counted).",
        "== Sample ==\nA ''small'' '''file''' with a [https://example.org/ link] and a [[Page|page]].{{stub}}\n\n* one\n*# nested\n* two\n\n"
        "<syntaxhighlight lang=\"python\">\nx = 1\n</syntaxhighlight>\n\n{| class=\"wikitable\"\n! Name !! Value\n|-\n| a || 1\n|}\n\n----\n\nEnd.\n"},
    {markupr::Syntax::asciidoc, "asciidoc",
        "Title, sections, paragraphs, lists with continuations, listing, literal, quote, example, sidebar and open blocks, tables with spans, emphasis, links, "
        "attribute references, ifdef and ifndef. Attribute entries, block macros and includes are dropped (counted).",
        "= Sample\n:toc:\n\nA _small_ *file* with `code` and a https://example.org/[link].\n\n* one\n.. nested\n* two\n\n[source,python]\n----\nx = 1\n----\n\n"
        "[%header,cols=\"2*\"]\n|===\n|Name |Value\n|a |1\n|===\n\n'''\n\nEnd.\n"},
    {markupr::Syntax::textile, "textile",
        "h1. to h6., p., bq., bc., pre., footnotes, lists, tables with spans, phrase marks, links with aliases, images as alternative text, simple HTML. "
        "Line breaks inside a paragraph are kept.",
        "h1. Sample\n\nA _small_ *file* with @code@ and a \"link\":https://example.org/.\n\n* one\n## nested\n* two\n\nbc(python). x = 1\n\n"
        "|_. Name |_. Value |\n| a | 1 |\n\n---\n\nEnd.\n"},
};
registry::Decoded Run(markupr::Syntax syntax, registry::Bytes source, const registry::Limits& limits) {
    markupr::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumTextBytes = limits.maximumModelBytes / 2;
    bounded.maximumItems = limits.maximumItems;
    auto decoded = markupr::Decode(syntax, source, bounded);
    if (!decoded) return registry::DecodeFailure(std::string(markupr::ErrorCode(decoded.error)), std::string(markupr::ErrorMessage(decoded.error)));
    registry::Decoded result;
    for (const auto& [name, value] : markupr::Entries(decoded.counts)) result.report.emplace_back(std::string(name), std::to_string(value));
    result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
    return result;
}
}

void arken_fmt_markupr_register(registry::Registry& target) {
    for (const auto& entry : entries) {
        registry::Decoder decoder;
        decoder.format = entry.id;
        decoder.model = std::string(registry::kind::document);
        decoder.notes = entry.notes;
        const auto syntax = entry.syntax;
        decoder.run = [syntax](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Run(syntax, source, limits); };
        target.addDecoder(std::move(decoder));
        registry::Sample sample;
        sample.format = entry.id;
        sample.name = "tour";
        const auto bytes = std::as_bytes(std::span(entry.sample));
        sample.bytes.assign(bytes.begin(), bytes.end());
        target.addSample(std::move(sample));
    }
}
