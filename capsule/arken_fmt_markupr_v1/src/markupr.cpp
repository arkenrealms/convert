#include "detail.hpp"
#include <new>
#include <stdexcept>

namespace arken::fmt::markupr {
using namespace detail;
namespace {
// Well-formed UTF-8 without BOM, NUL or controls, with LF line ends.
std::string Prepare(std::span<const std::byte> source, Counts& counts) {
    sv in(reinterpret_cast<const char*>(source.data()), source.size());
    if (begins(in, "\xEF\xBB\xBF")) in.remove_prefix(3);
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const auto b = static_cast<unsigned char>(in[i]);
        if (b < 0x80) {
            if (b == 0) throw Stop{Error::invalid_text};
            if (b == '\r') {
                out += '\n';
                i += i + 1 < in.size() && in[i + 1] == '\n' ? 2 : 1;
                continue;
            }
            if ((b < 0x20 && b != '\n' && b != '\t') || b == 0x7f) ++counts.controlCharactersDropped;
            else out += in[i];
            ++i;
            continue;
        }
        const std::size_t length = b >= 0xC2 && b <= 0xDF ? 2 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xF0 && b <= 0xF4 ? 4 : 0;
        if (!length || in.size() - i < length) throw Stop{Error::invalid_text};
        for (std::size_t k = 1; k < length; ++k)
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) throw Stop{Error::invalid_text};
        const auto second = static_cast<unsigned char>(in[i + 1]);
        if ((b == 0xE0 && second < 0xA0) || (b == 0xED && second > 0x9F) || (b == 0xF0 && second < 0x90) || (b == 0xF4 && second > 0x8F))
            throw Stop{Error::invalid_text};
        if (b == 0xC2 && second < 0xA0) ++counts.controlCharactersDropped;
        else out.append(in.substr(i, length));
        i += length;
    }
    return out;
}
}

DecodeResult Decode(Syntax syntax, std::span<const std::byte> source, const Limits& limits) noexcept {
    DecodeResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) throw Stop{Error::source_limit};
        Builder builder(limits, source.size());
        const auto text = Prepare(source, builder.c);
        switch (syntax) {
        case Syntax::rst: ReadRst(builder, text); break;
        case Syntax::org: ReadOrg(builder, text); break;
        case Syntax::mediawiki: ReadMediawiki(builder, text); break;
        case Syntax::asciidoc: ReadAsciidoc(builder, text); break;
        case Syntax::textile: ReadTextile(builder, text); break;
        }
        if (!builder.visible()) throw Stop{Error::empty_document};
        result.document = std::move(builder.document);
        result.counts = builder.c;
    } catch (const Stop& stop) {
        result = {};
        result.error = stop.error;
    } catch (const std::bad_alloc&) {
        result = {};
        result.error = Error::allocation_failed;
    } catch (const std::length_error&) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::invalid_text: return "invalid_text";
    case Error::empty_document: return "empty_document";
    case Error::item_limit: return "item_limit";
    case Error::line_limit: return "line_limit";
    case Error::text_limit: return "text_limit";
    case Error::complexity_limit: return "complexity_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::source_limit: return "The markup file is larger than this conversion admits.";
    case Error::invalid_text: return "The markup file is not UTF-8 text.";
    case Error::empty_document: return "The markup file holds no visible text.";
    case Error::item_limit: return "The document has more blocks, runs or table cells than this conversion admits.";
    case Error::line_limit: return "The markup file has more lines than this conversion admits.";
    case Error::text_limit: return "The document holds more text than this conversion admits.";
    case Error::complexity_limit: return "The markup is too intricate to read within the work budget.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown error.";
}
std::vector<std::pair<std::string_view, std::uint64_t>> Entries(const Counts& c) {
    std::vector<std::pair<std::string_view, std::uint64_t>> entries{
        {"paragraphs", c.paragraphs}, {"headings", c.headings}, {"list_items", c.listItems}, {"tables", c.tables},
        {"block_quotes", c.blockQuotes}, {"code_blocks", c.codeBlocks}, {"thematic_breaks", c.thematicBreaks}, {"links", c.links}};
    const std::pair<std::string_view, std::uint64_t> others[] = {
        {"comments_dropped", c.commentsDropped}, {"metadata_dropped", c.metadataDropped}, {"drawers_dropped", c.drawersDropped},
        {"templates_dropped", c.templatesDropped}, {"references_dropped", c.referencesDropped}, {"macros_dropped", c.macrosDropped},
        {"conditional_lines_skipped", c.conditionalLinesSkipped}, {"todo_keywords_dropped", c.todoKeywordsDropped},
        {"tags_dropped", c.tagsDropped}, {"priorities_dropped", c.prioritiesDropped}, {"html_tags_dropped", c.htmlTagsDropped},
        {"hidden_text_dropped", c.hiddenTextDropped}, {"attributes_dropped", c.attributesDropped}, {"anchors_dropped", c.anchorsDropped},
        {"source_control_characters_dropped", c.controlCharactersDropped}, {"zero_width_spaces_dropped", c.zeroWidthSpacesDropped},
        {"literal_constructs", c.literalConstructs}, {"fields_kept", c.fieldsKept}, {"definitions_flattened", c.definitionsFlattened},
        {"admonitions", c.admonitions}, {"footnotes_kept", c.footnotesKept}, {"captions_kept", c.captionsKept},
        {"images_replaced", c.imagesReplaced}, {"internal_links_flattened", c.internalLinksFlattened},
        {"inline_code_flattened", c.inlineCodeFlattened}, {"source_styles_dropped", c.stylesDropped}, {"unclosed_markup", c.unclosedMarkup},
        {"item_paragraphs_joined", c.itemParagraphsJoined}, {"indents_flattened", c.indentsFlattened},
        {"cell_blocks_flattened", c.cellBlocksFlattened}, {"merged_cells_expanded", c.mergedCellsExpanded},
        {"heading_levels_clamped", c.headingLevelsClamped}, {"list_levels_clamped", c.listLevelsClamped},
        {"deep_blocks_flattened", c.deepBlocksFlattened}};
    for (const auto& entry : others)
        if (entry.second) entries.push_back(entry);
    return entries;
}
} // namespace arken::fmt::markupr
