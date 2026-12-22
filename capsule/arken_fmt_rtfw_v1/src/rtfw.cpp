#include "arken_fmt_rtfw_v1/rtfw.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::rtfw {
namespace {
using document::v1::Block;
using document::v1::BlockKind;
using document::v1::Cell;
using document::v1::Document;
using document::v1::Row;
using document::v1::Run;
using Runs = std::vector<Run>;

constexpr std::size_t levels = 9;
struct Stop { Error error; };

// ---- Text helpers ----

// One strict UTF-8 scalar at p; returns its length, 0 when invalid.
std::size_t DecodeUtf8(std::string_view s, std::size_t p, std::uint32_t& c) {
    const auto lead = static_cast<std::uint8_t>(s[p]);
    std::size_t length = 0;
    std::uint32_t minimum = 0;
    if (lead < 0x80) { c = lead; return 1; }
    if (lead >= 0xc2 && lead <= 0xdf) { length = 2; c = lead & 0x1fu; minimum = 0x80; }
    else if (lead >= 0xe0 && lead <= 0xef) { length = 3; c = lead & 0x0fu; minimum = 0x800; }
    else if (lead >= 0xf0 && lead <= 0xf4) { length = 4; c = lead & 0x07u; minimum = 0x10000; }
    else return 0;
    if (s.size() - p < length) return 0;
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<std::uint8_t>(s[p + i]);
        if ((next & 0xc0u) != 0x80u) return 0;
        c = (c << 6) | (next & 0x3fu);
    }
    if (c < minimum || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
    return length;
}
// Windows-1252 byte for a non-ASCII scalar, 0 when it has none.
unsigned Windows1252(std::uint32_t c) {
    static constexpr std::array<std::uint16_t, 32> high = {
        0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
        0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};
    if (c >= 0xa0 && c <= 0xff) return c;
    if (c < 0x100) return 0;
    for (std::size_t i = 0; i < high.size(); ++i)
        if (high[i] == c) return static_cast<unsigned>(0x80 + i);
    return 0;
}
bool AllowedLink(std::string_view url) {
    for (const std::string_view scheme : {std::string_view("http://"), std::string_view("https://"), std::string_view("mailto:")}) {
        if (url.size() <= scheme.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < scheme.size() && same; ++i) {
            const char c = url[i] >= 'A' && url[i] <= 'Z' ? static_cast<char>(url[i] - 'A' + 'a') : url[i];
            same = c == scheme[i];
        }
        if (same) return true;
    }
    return false;
}
// HYPERLINK "target" as a field instruction (field-level escapes only), or empty when the
// target cannot be written: another scheme, control characters, or too long.
std::string LinkInstruction(std::string_view url) {
    if (!AllowedLink(url) || url.size() > maximumLinkInstructionBytes) return {};
    std::string out = "HYPERLINK \"";
    for (const char c : url) {
        if (static_cast<std::uint8_t>(c) < 0x20 || c == 0x7f) return {};
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    if (out.size() > maximumLinkInstructionBytes) return {};
    return out;
}
// Whether anything of the text is written: other C0 controls are dropped.
bool Writable(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char c) {
        return static_cast<std::uint8_t>(c) >= 0x20 || c == '\t' || c == '\n' || c == '\r'; });
}
bool HasText(const Runs& runs) {
    return std::any_of(runs.begin(), runs.end(), [](const Run& run) { return Writable(run.text); });
}

// ---- List planning ----
// Consecutive list items form one list. Every numbering sequence must start at 1 and every
// bulleted one shows its bullet, for any mixture of kinds and levels, in readers that
// restart level L only after a shallower item of the same \list. List 1 is all bullets;
// further lists number the levels that are numbered anywhere in their group, and a new one
// is opened only when reusing the current one would continue an old sequence.
struct ListItem {
    std::uint32_t list = 0; // \ls number; 0 for other blocks.
    std::uint32_t number = 0; // 0 for a bullet.
};
struct ListDefinition {
    std::uint32_t numbered = 0; // Bit per level.
    std::uint32_t fresh = 0;    // Bit per level: the next number of that level is 1.
};
struct ListPlan {
    std::vector<ListItem> items; // Per block; empty when the document has no list.
    std::vector<ListDefinition> definitions; // Index 0 is \ls1.
};
std::size_t ListLevel(const Block& block) { return std::min<std::size_t>(block.level, levels - 1); }
ListPlan PlanLists(const std::vector<Block>& blocks, Report& report) {
    ListPlan plan;
    const auto isItem = [&](std::size_t i) { return blocks[i].kind == BlockKind::list_item; };
    for (std::size_t begin = 0; begin < blocks.size();) {
        if (!isItem(begin)) { ++begin; continue; }
        if (plan.items.empty()) {
            plan.items.resize(blocks.size());
            plan.definitions.push_back({});
        }
        auto end = begin;
        std::uint32_t numbered = 0;
        for (; end < blocks.size() && isItem(end); ++end)
            if (blocks[end].ordered) numbered |= 1u << ListLevel(blocks[end]);
        std::uint32_t current = 0; // 1-based; 0: none opened in this group yet.
        std::array<std::uint32_t, levels> active{}; // Open numbered sequence per level (list number).
        std::array<std::uint32_t, levels> counters{};
        const auto open = [&] {
            if (plan.definitions.size() < maximumLists) plan.definitions.push_back({numbered, (1u << levels) - 1});
            current = static_cast<std::uint32_t>(plan.definitions.size());
            // Past the cap the last list is shared: it numbers every level so that it fits any group.
            if (plan.definitions.size() == maximumLists) plan.definitions.back().numbered = (1u << levels) - 1;
        };
        for (auto i = begin; i < end; ++i) {
            const auto level = ListLevel(blocks[i]);
            const auto bit = 1u << level;
            const auto shallower = (bit << 1) - 1; // This level and everything above it.
            for (auto deeper = level + 1; deeper < levels; ++deeper) active[deeper] = 0;
            auto& item = plan.items[i];
            if (!blocks[i].ordered) {
                active[level] = 0;
                if (numbered && !current) open();
                item.list = current && !(plan.definitions[current - 1].numbered & bit) ? current : 1;
                if (item.list != 1) plan.definitions[item.list - 1].fresh |= ~shallower;
                continue;
            }
            if (!active[level]) {
                ++report.numberedLists;
                if (!current || !(plan.definitions[current - 1].fresh & bit)) {
                    open();
                    if (!(plan.definitions[current - 1].fresh & bit)) ++report.numberedListsContinued;
                }
                active[level] = current;
                counters[level] = 0;
            }
            current = active[level];
            item.list = current;
            item.number = ++counters[level];
            auto& definition = plan.definitions[current - 1];
            definition.fresh = (definition.fresh & ~bit) | ~shallower;
        }
        begin = end;
    }
    return plan;
}

// ---- Table geometry ----
constexpr std::uint64_t characterWidth = 115, cellPadding = 230; // Twips, 10 pt proportional text.
struct Extent { std::uint64_t line = 0, word = 0; };
// Longest line and longest word of a cell in character cells (wide scripts count twice).
Extent Measure(const Cell& cell) {
    Extent extent;
    std::uint64_t line = 0, word = 0;
    for (const auto& run : cell)
        for (const char c : run.text) {
            const auto byte = static_cast<std::uint8_t>(c);
            if ((byte & 0xc0) == 0x80) continue;
            if (c == '\n' || c == '\r') { line = word = 0; continue; }
            const std::uint64_t width = byte >= 0xe3 ? 2 : 1;
            line += width;
            word = c == ' ' || c == '\t' ? 0 : word + width;
            extent.line = std::max(extent.line, line);
            extent.word = std::max(extent.word, word);
        }
    return extent;
}
// Right edges (\cellx) of the columns, strictly increasing. Natural widths when they fit
// the text area, otherwise shrunk towards the longest word, otherwise shared out.
std::vector<std::uint64_t> ColumnEdges(const std::vector<Row>& rows, std::uint64_t area) {
    std::size_t columns = 0;
    for (const auto& row : rows) columns = std::max(columns, row.size());
    std::vector<std::uint64_t> natural(columns, 2), least(columns, 2);
    for (const auto& row : rows)
        for (std::size_t c = 0; c < row.size(); ++c) {
            const auto extent = Measure(row[c]);
            natural[c] = std::max(natural[c], std::min<std::uint64_t>(extent.line, 60));
            least[c] = std::max(least[c], std::min<std::uint64_t>(extent.word, 24));
        }
    std::uint64_t naturalSum = 0, leastSum = 0;
    for (std::size_t c = 0; c < columns; ++c) {
        natural[c] = natural[c] * characterWidth + cellPadding;
        least[c] = least[c] * characterWidth + cellPadding;
        naturalSum += natural[c];
        leastSum += least[c];
    }
    constexpr std::uint64_t widest = 31680; // Word's largest page coordinate, 22 inches.
    const std::uint64_t shared = std::max(area, std::min<std::uint64_t>(widest, columns * 360));
    const std::uint64_t base = columns ? shared / columns / 2 : 0;
    std::vector<std::uint64_t> edges(columns);
    std::uint64_t edge = 0;
    for (std::size_t c = 0; c < columns; ++c) {
        std::uint64_t width = natural[c];
        if (naturalSum > area) {
            if (leastSum <= area) width = least[c] + (area - leastSum) * (natural[c] - least[c]) / (naturalSum - leastSum);
            else width = base + (shared - columns * base) * least[c] / leastSum;
        }
        edge += std::max<std::uint64_t>(width, 1);
        edges[c] = edge;
    }
    return edges;
}

// ---- Styles ----
// Properties are repeated in every paragraph: RTF readers do not apply a style by number.
// Headings differ by size and colour, not weight, so that bold runs stay visible in them.
constexpr std::string_view normalParagraph = "\\sa160", normalCharacter = "\\f0\\fs22";
constexpr std::string_view cellCharacter = "\\f0\\fs20";
constexpr std::array<std::string_view, 6> headingParagraph = {
    "\\sb360\\sa120\\keepn\\outlinelevel0", "\\sb280\\sa100\\keepn\\outlinelevel1", "\\sb240\\sa80\\keepn\\outlinelevel2",
    "\\sb200\\sa80\\keepn\\outlinelevel3", "\\sb200\\sa80\\keepn\\outlinelevel4", "\\sb200\\sa80\\keepn\\outlinelevel5"};
constexpr std::array<std::string_view, 6> headingCharacter = {
    "\\f0\\fs40\\cf1", "\\f0\\fs32\\cf1", "\\f0\\fs28\\cf1", "\\f0\\fs26\\cf1", "\\f0\\fs24\\cf1", "\\f0\\fs22\\cf1"};
constexpr std::string_view listSpacing = "\\sa60";
constexpr std::string_view quoteParagraph = "\\li720\\ri720\\sa160";
constexpr std::string_view codeParagraph = "\\sa160\\cbpat4", codeCharacter = "\\f1\\fs20\\noproof";
constexpr std::string_view ruleParagraph = "\\sa160\\brdrb\\brdrs\\brdrw10\\brsp20\\brdrcf3";
constexpr std::string_view linkCharacter = "\\cs16\\ul\\cf2";
constexpr unsigned listStyle = 15, quoteStyle = 17, codeStyle = 18, ruleStyle = 19;

class Writer {
public:
    Writer(const Options& options, const Limits& limits, Report& report)
        : options_(options), limits_(limits), report_(report) {}

    std::vector<std::byte> Write(const Document& document) {
        const auto& blocks = document.blocks;
        Validate(blocks);
        const auto plan = PlanLists(blocks, report_);
        Header(plan);
        for (std::size_t i = 0; i < blocks.size(); ++i)
            WriteBlock(blocks[i], plan.items.empty() ? ListItem{} : plan.items[i],
                i + 1 == blocks.size() || blocks[i + 1].kind != BlockKind::list_item);
        if (!written_) throw Stop{Error::empty_document};
        // A table must be followed by a paragraph.
        if (afterTable_) Separator();
        Put("}\n");
        return std::move(out_);
    }

private:
    void Put(std::string_view text) {
        if (text.size() > limits_.maximumOutputBytes - out_.size()) throw Stop{Error::output_limit};
        const auto* first = reinterpret_cast<const std::byte*>(text.data());
        out_.insert(out_.end(), first, first + text.size());
    }
    void Number(std::int64_t value) { Put(std::to_string(value)); }
    void Word(std::string_view word, std::int64_t value) { Put(word); Number(value); }

    void Validate(const std::vector<Block>& blocks) const {
        std::uint64_t left = limits_.maximumItems;
        const auto charge = [&](std::uint64_t count) {
            if (count > left) throw Stop{Error::item_limit};
            left -= count;
        };
        charge(blocks.size());
        for (const auto& block : blocks) {
            if (block.kind > BlockKind::code_block) throw Stop{Error::invalid_document};
            if (block.kind != BlockKind::table) continue;
            charge(block.rows.size());
            for (const auto& row : block.rows) charge(row.size());
        }
    }

    // ---- Header ----
    void Style(std::string_view selector, std::string_view paragraph, std::string_view character, std::string_view name) {
        Put("{"); Put(selector); Put(paragraph); Put(character); Put(" "); Put(name); Put(";}\n");
    }
    void Header(const ListPlan& plan) {
        Put("{\\rtf1\\ansi\\ansicpg1252\\uc1\\deff0\n"
            "{\\fonttbl{\\f0\\fswiss\\fprq2\\fcharset0 Arial;}{\\f1\\fmodern\\fprq1\\fcharset0 Courier New;}}\n"
            // 1 heading, 2 link, 3 rules and table borders, 4 code background; 0 is automatic.
            "{\\colortbl;\\red31\\green56\\blue100;\\red5\\green99\\blue193;\\red160\\green160\\blue160;\\red242\\green242\\blue242;}\n"
            "{\\stylesheet\n");
        Style("\\s0", normalParagraph, normalCharacter, "Normal");
        for (std::size_t i = 0; i < headingParagraph.size(); ++i)
            Style("\\s" + std::to_string(i + 1) + "\\sbasedon0\\snext0", headingParagraph[i], headingCharacter[i], "heading " + std::to_string(i + 1));
        Style("\\s15\\sbasedon0\\snext15\\li720", listSpacing, normalCharacter, "List Paragraph");
        Put("{\\*\\cs16\\additive\\ul\\cf2 Hyperlink;}\n");
        Style("\\s17\\sbasedon0\\snext0", quoteParagraph, normalCharacter, "Quote");
        Style("\\s18\\sbasedon0\\snext18", codeParagraph, codeCharacter, "HTML Preformatted");
        Style("\\s19\\sbasedon0\\snext0", ruleParagraph, normalCharacter, "Horizontal Rule");
        Put("}\n");
        if (!plan.definitions.empty()) Lists(plan);
        Put("{\\*\\generator Arken RTF writer 1;}\n");
        Put(options_.page == PageSize::letter ? "\\paperw12240\\paperh15840" : "\\paperw11906\\paperh16838");
        Put("\\margl1440\\margr1440\\margt1440\\margb1440\\widowctrl\\viewkind4\n");
    }
    void ListIndent(std::size_t level) {
        const auto left = 720 + 360 * static_cast<std::int64_t>(level);
        Word("\\fi-360\\li", left);
        Word("\\lin", left);
    }
    void Lists(const ListPlan& plan) {
        static constexpr std::array<std::string_view, 3> bullets = {"\\u8226\\'95", "\\u9702?", "\\u9642?"};
        Put("{\\*\\listtable\n");
        for (std::size_t d = 0; d < plan.definitions.size(); ++d) {
            Word("{\\list\\listtemplateid", static_cast<std::int64_t>(d + 1));
            for (std::size_t level = 0; level < levels; ++level) {
                const bool numbered = plan.definitions[d].numbered & (1u << level);
                Put(numbered ? "{\\listlevel\\levelnfc0\\levelnfcn0" : "{\\listlevel\\levelnfc23\\levelnfcn23");
                Put("\\leveljc0\\leveljcn0\\levelfollow0\\levelstartat1\\levelspace0\\levelindent0{\\leveltext");
                if (numbered) { Word("\\'02\\'0", static_cast<std::int64_t>(level)); Put(".;}{\\levelnumbers\\'01;}"); }
                else { Put("\\'01"); Put(bullets[level % bullets.size()]); Put(";}{\\levelnumbers;}"); }
                Put("\\f0");
                ListIndent(level);
                Put("}\n");
            }
            Word("{\\listname ;}\\listid", static_cast<std::int64_t>(d + 1));
            Put("}\n");
        }
        Put("}\n{\\*\\listoverridetable");
        for (std::size_t d = 0; d < plan.definitions.size(); ++d) {
            Word("{\\listoverride\\listid", static_cast<std::int64_t>(d + 1));
            Word("\\listoverridecount0\\ls", static_cast<std::int64_t>(d + 1));
            Put("}");
        }
        Put("}\n");
    }

    // ---- Inline content ----
    void Unit(std::uint32_t unit, unsigned fallback) {
        static constexpr char hex[] = "0123456789abcdef";
        Word("\\u", unit > 0x7fff ? static_cast<std::int64_t>(unit) - 0x10000 : static_cast<std::int64_t>(unit));
        if (!fallback) { Put("?"); return; }
        const char escape[4] = {'\\', '\'', hex[fallback >> 4], hex[fallback & 15]};
        Put({escape, sizeof escape});
    }
    // Printable ASCII is literal; every other scalar is \uN plus one fallback character.
    void Text(std::string_view text) {
        for (std::size_t p = 0; p < text.size();) {
            auto q = p;
            while (q < text.size() && text[q] >= 0x20 && text[q] < 0x7f && text[q] != '\\' && text[q] != '{' && text[q] != '}') ++q;
            if (q > p) {
                Put(text.substr(p, q - p));
                carriageReturn_ = false;
                p = q;
                continue;
            }
            std::uint32_t c = 0;
            const auto length = DecodeUtf8(text, p, c);
            if (!length) throw Stop{Error::invalid_text};
            p += length;
            const bool lineFeedOfPair = c == '\n' && carriageReturn_;
            carriageReturn_ = c == '\r';
            if (lineFeedOfPair) continue;
            if (c == '\n' || c == '\r') Put("\\line ");
            else if (c == '\t') Put("\\tab ");
            else if (c < 0x20) ++report_.controlCharactersDropped;
            else if (c < 0x7f) { const char escape[2] = {'\\', static_cast<char>(c)}; Put({escape, sizeof escape}); }
            else if (c < 0x10000) Unit(c, Windows1252(c));
            else { Unit(0xd800 + ((c - 0x10000) >> 10), 0); Unit(0xdc00 + ((c - 0x10000) & 0x3ff), 0); }
        }
    }
    void Formatted(const Run& run) {
        if (run.text.empty()) return;
        if (!run.bold && !run.italic) { Text(run.text); return; }
        Put(run.bold ? run.italic ? "{\\b\\i " : "{\\b " : "{\\i ");
        Text(run.text);
        Put("}");
    }
    // Consecutive runs with one target share one field.
    void Inline(const Runs& runs) {
        carriageReturn_ = false;
        for (std::size_t i = 0; i < runs.size();) {
            const auto& link = runs[i].link;
            auto j = i;
            bool text = false;
            for (; j < runs.size() && runs[j].link == link; ++j) text = text || Writable(runs[j].text);
            const auto instruction = link.empty() || !text || report_.links >= maximumLinkFields ? std::string() : LinkInstruction(link);
            if (!instruction.empty()) {
                ++report_.links;
                const bool pending = carriageReturn_; // A CR LF pair may span the start of the field.
                Put("{\\field{\\*\\fldinst{"); Text(instruction); Put("}}{\\fldrslt{"); Put(linkCharacter); Put(" ");
                carriageReturn_ = pending;
            } else if (!link.empty()) {
                ++report_.linksDropped;
            }
            for (; i < j; ++i) Formatted(runs[i]);
            if (!instruction.empty()) Put("}}}");
        }
    }

    // ---- Blocks ----
    void Paragraph(unsigned style, std::string_view paragraph, std::string_view character) {
        Word("\\pard\\plain\\s", style); Put(paragraph); Put(character); Put(" ");
        written_ = true;
        afterTable_ = false;
    }
    // A minimal empty paragraph: ends a table so that the next one (or the end of the file) stays apart.
    void Separator() { Put("\\pard\\plain\\f0\\fs8\\par\n"); }

    void WriteBlock(const Block& block, const ListItem& item, bool endsList) {
        switch (block.kind) {
            case BlockKind::table: Table(block.rows); return;
            case BlockKind::thematic_break:
                Paragraph(ruleStyle, ruleParagraph, normalCharacter);
                Put("\\par\n");
                return;
            case BlockKind::code_block: Code(block); return;
            case BlockKind::list_item: {
                // Kept even without text: dropping an item would renumber its successors.
                const auto level = ListLevel(block);
                if (block.level >= levels) ++report_.listLevelsClamped;
                Word("\\pard\\plain\\s", listStyle);
                Word("\\ls", item.list);
                Word("\\ilvl", static_cast<std::int64_t>(level));
                ListIndent(level);
                Put(endsList ? normalParagraph : listSpacing); Put(normalCharacter); Put(" ");
                // Marker text for readers without list tables; others skip the group.
                Put("{\\pntext\\f0 ");
                if (item.number) { Number(item.number); Put("."); }
                else Put("\\u8226\\'95");
                Put("\\tab}");
                written_ = true;
                afterTable_ = false;
                Inline(block.runs);
                Put("\\par\n");
                return;
            }
            case BlockKind::paragraph: case BlockKind::heading: case BlockKind::block_quote: break;
        }
        if (!HasText(block.runs)) {
            DropEmpty(block.runs);
            for (const auto& run : block.runs)
                if (!run.link.empty()) ++report_.linksDropped;
            return;
        }
        if (block.kind == BlockKind::heading) {
            const auto level = std::clamp<unsigned>(block.level, 1, 6);
            if (level != block.level) ++report_.headingLevelsClamped;
            Paragraph(level, headingParagraph[level - 1], headingCharacter[level - 1]);
        } else if (block.kind == BlockKind::block_quote) {
            Paragraph(quoteStyle, quoteParagraph, normalCharacter);
        } else {
            Paragraph(0, normalParagraph, normalCharacter);
        }
        Inline(block.runs);
        Put("\\par\n");
    }
    void DropEmpty(const Runs& runs) {
        ++report_.emptyBlocksDropped;
        for (const auto& run : runs)
            for (const char c : run.text)
                if (!Writable({&c, 1})) ++report_.controlCharactersDropped;
    }
    void Code(const Block& block) {
        // The line breaks that end the block are not content (as in the other serializers).
        auto runs = block.runs.size();
        std::size_t lastLength = 0;
        for (; runs; --runs) {
            const auto& text = block.runs[runs - 1].text;
            lastLength = text.size();
            while (lastLength && (text[lastLength - 1] == '\n' || text[lastLength - 1] == '\r')) --lastLength;
            if (lastLength) break;
        }
        if (!block.language.empty()) ++report_.codeLanguagesDropped;
        for (const auto& run : block.runs)
            if (run.bold || run.italic || !run.link.empty()) ++report_.codeRunsUnformatted;
        bool visible = false;
        for (std::size_t i = 0; i < runs && !visible; ++i) {
            const std::string_view text = block.runs[i].text;
            visible = Writable(i + 1 == runs ? text.substr(0, lastLength) : text);
        }
        if (!visible) { DropEmpty(block.runs); return; }
        Paragraph(codeStyle, codeParagraph, codeCharacter);
        carriageReturn_ = false;
        for (std::size_t i = 0; i < runs; ++i) {
            const std::string_view text = block.runs[i].text;
            Text(i + 1 == runs ? text.substr(0, lastLength) : text);
        }
        Put("\\par\n");
    }
    void RowDefinition(const std::vector<std::uint64_t>& edges, std::size_t cells) {
        Put("\\trowd\\trgaph108\\trleft0");
        for (std::size_t c = 0; c < cells; ++c) {
            for (const std::string_view side : {"\\clbrdrt", "\\clbrdrl", "\\clbrdrb", "\\clbrdrr"}) {
                Put(side); Put("\\brdrs\\brdrw10\\brdrcf3");
            }
            // The last cell of a short row (usually a merged one) reaches the table's edge.
            Word("\\cellx", static_cast<std::int64_t>(c + 1 == cells ? edges.back() : edges[c]));
        }
        Put("\n");
    }
    void Table(const std::vector<Row>& rows) {
        const auto edges = ColumnEdges(rows, options_.page == PageSize::letter ? 12240 - 2880 : 11906 - 2880);
        if (edges.size() > wordTableColumns) ++report_.wideTables;
        if (edges.empty()) {
            ++report_.emptyBlocksDropped;
            report_.emptyRowsDropped += rows.size();
            return;
        }
        if (afterTable_) Separator();
        for (const auto& row : rows) {
            if (row.empty()) { ++report_.emptyRowsDropped; continue; }
            RowDefinition(edges, row.size());
            for (const auto& cell : row) {
                Put("\\pard\\plain\\intbl"); Put(cellCharacter); Put(" ");
                Inline(cell);
                Put("\\cell\n");
            }
            Put("\\row\n");
        }
        written_ = true;
        afterTable_ = true;
    }

    const Options& options_;
    const Limits& limits_;
    Report& report_;
    std::vector<std::byte> out_;
    bool written_ = false, afterTable_ = false, carriageReturn_ = false;
};
} // namespace

EncodeResult Encode(const Document& document, const Options& options, const Limits& limits) noexcept {
    EncodeResult result;
    if ((options.page != PageSize::a4 && options.page != PageSize::letter) || !limits.maximumOutputBytes || !limits.maximumItems) {
        result.error = Error::invalid_options;
        return result;
    }
    try {
        result.bytes = Writer(options, limits, result.report).Write(document);
        return result;
    } catch (const Stop& stop) {
        result.error = stop.error;
    } catch (...) {
        result.error = Error::allocation_failed;
    }
    result.bytes.clear();
    result.report = {};
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_text: return "invalid_text";
        case Error::invalid_document: return "invalid_document";
        case Error::empty_document: return "empty_document";
        case Error::item_limit: return "item_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::invalid_options: return "The RTF writer options or limits are invalid.";
        case Error::invalid_text: return "The document contains text that is not valid UTF-8.";
        case Error::invalid_document: return "The document contains an unknown block kind.";
        case Error::empty_document: return "The document has no text, table or separator to write.";
        case Error::item_limit: return "The document has more blocks and table cells than this conversion admits.";
        case Error::output_limit: return "The RTF file would exceed the output size limit.";
        case Error::allocation_failed: return "Memory could not be allocated for the RTF file.";
    }
    return "Unknown RTF writer error.";
}
} // namespace arken::fmt::rtfw
