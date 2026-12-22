#include "xml.hpp"
#include <algorithm>

namespace arken::fmt::fb2 {
namespace {
namespace document = arken::document::v1;
using document::Block;
using document::BlockKind;
using document::Run;
using detail::Fail;
using Line = std::vector<Run>;

bool HasText(const std::vector<Run>& runs) {
    for (const auto& run : runs)
        for (const auto c : run.text)
            if (!detail::Space(c) && static_cast<unsigned char>(c) >= 0x20) return true;
    return false;
}
bool LanguageTag(std::string_view tag) {
    std::size_t length = 0;
    bool first = true;
    for (const auto c : tag) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'), digit = c >= '0' && c <= '9';
        if (c == '-') {
            if (!length) return false;
            length = 0;
            first = false;
        } else if (!(letter || (digit && !first)) || ++length > 8) {
            return false;
        }
    }
    return length > 0 && tag.size() <= 64;
}
bool AllowedLink(std::string_view link) {
    for (const std::string_view scheme : {std::string_view("http://"), std::string_view("https://"), std::string_view("ftp://"), std::string_view("mailto:")}) {
        if (link.size() <= scheme.size()) continue;
        if (std::equal(scheme.begin(), scheme.end(), link.begin(), [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? b - 'A' + 'a' : b); })) return true;
    }
    return false;
}

class Writer {
public:
    Writer(const Limits& limits, EncodeReport& report) : limits_(limits), report_(report) {}

    std::string Body(const std::vector<Block>& blocks) {
        const auto heading = [&](std::size_t i) { return blocks[i].kind == BlockKind::heading && HasText(blocks[i].runs); };
        const auto nextHeading = [&](std::size_t i) {
            while (i < blocks.size() && !heading(i)) ++i;
            return i;
        };
        Put("<body>\n");
        std::size_t at = 0;
        if (!blocks.empty() && heading(0) && blocks[0].level <= 1) {
            Title(blocks[0].runs);
            at = 1;
        }
        if (!at && !Kept(blocks, 0, blocks.size())) throw Fail{Error::no_text};
        // Text before the first section heading has to be a section of its own.
        bool any = false;
        auto next = nextHeading(at);
        if (Kept(blocks, at, next)) {
            Section();
            Content(blocks, at, next);
            Put("</section>\n");
            any = true;
        }
        std::vector<std::uint8_t> open; // heading levels of the open sections; at most six
        while (next < blocks.size()) {
            const auto level = std::clamp<std::uint8_t>(blocks[next].level, 1, 6);
            while (!open.empty() && open.back() >= level) {
                Put("</section>\n");
                open.pop_back();
            }
            open.push_back(level);
            if (open.size() + 1 != level) ++report_.headingLevelsChanged;
            Section();
            Title(blocks[next].runs);
            any = true;
            const auto from = next + 1;
            next = nextHeading(from);
            const bool nested = next < blocks.size() && std::clamp<std::uint8_t>(blocks[next].level, 1, 6) > level;
            const bool content = Kept(blocks, from, next);
            // A section holds either text or sections, never both.
            if (content && nested) Section();
            Content(blocks, from, next);
            if (content && nested) Put("</section>\n");
            if (!content && !nested) Put("<empty-line/>\n");
        }
        for (; !open.empty(); open.pop_back()) Put("</section>\n");
        if (!any) Put("<section>\n<empty-line/>\n</section>\n");
        Put("</body>\n");
        return std::move(out_);
    }
    void Escape(std::string_view text) {
        for (std::size_t at = 0; at < text.size();) {
            const auto start = at;
            char32_t c = 0;
            if (!detail::NextUtf8(text, at, c)) throw Fail{Error::invalid_model};
            if (c == '&') Put("&amp;");
            else if (c == '<') Put("&lt;");
            else if (c == '>') Put("&gt;");
            else if (c == '"') Put("&quot;");
            else if (c == '\r' || !detail::XmlCharacter(c)) ++report_.controlCharactersDropped;
            else Put(text.substr(start, at - start));
        }
    }
    void Put(std::string_view text) {
        if (text.size() > limits_.maximumOutputBytes - std::min<std::uint64_t>(out_.size(), limits_.maximumOutputBytes))
            throw Fail{Error::output_limit};
        out_ += text;
    }
    std::string& Text() { return out_; }

private:
    void Section() {
        Put("<section>\n");
        ++report_.sections;
    }
    static bool KeptBlock(const Block& block) {
        switch (block.kind) {
            case BlockKind::thematic_break: case BlockKind::list_item: return true;
            case BlockKind::code_block: return !block.runs.empty();
            case BlockKind::table:
                return std::any_of(block.rows.begin(), block.rows.end(), [](const auto& row) { return !row.empty(); });
            default: return HasText(block.runs);
        }
    }
    static bool Kept(const std::vector<Block>& blocks, std::size_t from, std::size_t to) {
        for (; from < to; ++from)
            if (KeptBlock(blocks[from])) return true;
        return false;
    }
    static std::vector<Line> Lines(const std::vector<Run>& runs) {
        std::vector<Line> lines(1);
        for (const auto& run : runs) {
            std::string_view rest = run.text;
            for (;;) {
                const auto end = rest.find('\n');
                if (const auto part = rest.substr(0, end); !part.empty()) {
                    auto& piece = lines.back().emplace_back();
                    piece.text = part;
                    piece.link = run.link;
                    piece.bold = run.bold;
                    piece.italic = run.italic;
                }
                if (end == std::string_view::npos) break;
                lines.emplace_back();
                rest.remove_prefix(end + 1);
            }
        }
        return lines;
    }
    void Inline(const Line& runs) {
        for (std::size_t i = 0; i < runs.size();) {
            const auto& link = runs[i].link;
            auto end = i + 1;
            while (end < runs.size() && runs[end].link == link) ++end;
            const bool linked = AllowedLink(link);
            if (linked) {
                Put("<a l:href=\"");
                Escape(link);
                Put("\">");
            } else if (!link.empty()) {
                ++report_.linksDropped;
            }
            for (; i < end; ++i) {
                const auto& run = runs[i];
                if (run.bold) Put("<strong>");
                if (run.italic) Put("<emphasis>");
                Escape(run.text);
                if (run.italic) Put("</emphasis>");
                if (run.bold) Put("</strong>");
            }
            if (linked) Put("</a>");
        }
    }
    void Element(std::string_view name, const Line& runs, std::string_view marker = {}) {
        Put("<");
        Put(name);
        Put(">");
        Put(marker);
        Inline(runs);
        Put("</");
        Put(name);
        Put(">\n");
    }
    void Title(const std::vector<Run>& runs) {
        Put("<title>\n");
        for (const auto& line : Lines(runs))
            if (HasText(line)) Element("p", line);
        Put("</title>\n");
    }
    // One line is a paragraph. FictionBook has no line break, so several are the verses of a poem.
    void Paragraph(const std::vector<Run>& runs) {
        const auto lines = Lines(runs);
        const auto kept = std::count_if(lines.begin(), lines.end(), HasText);
        if (kept == 1) {
            for (const auto& line : lines)
                if (HasText(line)) Element("p", line);
            return;
        }
        Put("<poem>\n");
        bool stanza = false;
        for (const auto& line : lines) {
            const bool text = HasText(line);
            if (text != stanza) Put(text ? "<stanza>\n" : "</stanza>\n");
            stanza = text;
            if (text) Element("v", line);
        }
        if (stanza) Put("</stanza>\n");
        Put("</poem>\n");
    }
    void Table(const Block& block) {
        Put("<table>\n");
        for (const auto& row : block.rows) {
            Put("<tr>");
            if (row.empty()) Put("<td></td>");
            for (const auto& cell : row) {
                Put("<td>");
                bool first = true;
                for (const auto& line : Lines(cell)) {
                    if (!first) {
                        ++report_.cellLineBreaksDropped;
                        Put(" ");
                    }
                    first = false;
                    Inline(line);
                }
                Put("</td>");
            }
            Put("</tr>\n");
        }
        Put("</table>\n");
    }
    void Content(const std::vector<Block>& blocks, std::size_t from, std::size_t to) {
        std::vector<std::uint64_t> counters; // ordered numbering per nesting level
        for (; from < to; ++from) {
            const auto& block = blocks[from];
            if (!KeptBlock(block)) {
                ++report_.emptyBlocksDropped;
                continue;
            }
            if (block.kind != BlockKind::list_item) counters.clear();
            switch (block.kind) {
                case BlockKind::paragraph: case BlockKind::heading: Paragraph(block.runs); break;
                case BlockKind::block_quote:
                    Put("<cite>\n");
                    for (; from < to && blocks[from].kind == BlockKind::block_quote; ++from) {
                        if (HasText(blocks[from].runs)) Paragraph(blocks[from].runs);
                        else ++report_.emptyBlocksDropped;
                    }
                    --from;
                    Put("</cite>\n");
                    break;
                case BlockKind::thematic_break: Put("<empty-line/>\n"); break;
                case BlockKind::table: Table(block); break;
                case BlockKind::code_block: {
                    if (!block.language.empty()) ++report_.codeLanguagesDropped;
                    std::string code;
                    for (const auto& run : block.runs) code += run.text;
                    std::string_view rest = code;
                    if (rest.ends_with('\n')) rest.remove_suffix(1);
                    for (;;) {
                        const auto end = rest.find('\n');
                        Put("<p><code>");
                        Escape(rest.substr(0, end));
                        Put("</code></p>\n");
                        ++report_.codeLines;
                        if (end == std::string_view::npos) break;
                        rest.remove_prefix(end + 1);
                    }
                    break;
                }
                case BlockKind::list_item: {
                    const std::size_t level = std::min<std::size_t>(block.level, 32);
                    counters.resize(level + 1);
                    std::string marker;
                    for (std::size_t i = 0; i < level * 4; ++i) marker += "\xc2\xa0"; // readers trim plain spaces
                    if (block.ordered) {
                        marker += std::to_string(++counters[level]) + ". ";
                    } else {
                        counters[level] = 0;
                        marker += "\xe2\x80\xa2 ";
                    }
                    ++report_.listItemsAsParagraphs;
                    bool first = true;
                    for (const auto& line : Lines(block.runs)) {
                        if (!first && !HasText(line)) continue;
                        Element("p", line, first ? std::string_view(marker) : std::string_view());
                        first = false;
                    }
                    break;
                }
            }
        }
    }

    const Limits& limits_;
    EncodeReport& report_;
    std::string out_;
};
std::string PlainText(const std::vector<Run>& runs) {
    std::string out;
    for (const auto& run : runs)
        for (const auto c : run.text) {
            if (!detail::Space(c)) out.push_back(c);
            else if (!out.empty() && out.back() != ' ') out.push_back(' ');
        }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
// The document id has to be stable for the same content: 128 bits of FNV-1a in UUID form.
std::string Identifier(std::string_view a, std::string_view b) {
    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for (const std::uint64_t seed : {std::uint64_t(0xcbf29ce484222325u), std::uint64_t(0x9e3779b97f4a7c15u)}) {
        auto hash = seed;
        for (const auto part : {a, std::string_view("\0", 1), b})
            for (const auto c : part) hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3u;
        hash ^= hash >> 32;
        for (int shift = 60; shift >= 0; shift -= 4) {
            if (out.size() == 8 || out.size() == 13 || out.size() == 18 || out.size() == 23) out.push_back('-');
            out.push_back(hex[hash >> shift & 15]);
        }
    }
    return out;
}
}

EncodeResult Encode(const document::Document& model, const EncodeOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    try {
        if (!LanguageTag(options.language)) throw Fail{Error::invalid_option};
        std::string title = options.title;
        for (const auto& block : model.blocks) {
            if (!title.empty()) break;
            if (block.kind == BlockKind::heading) title = PlainText(block.runs);
        }
        result.report.titleMissing = title.empty();
        const auto body = Writer(limits, result.report).Body(model.blocks);
        Writer writer(limits, result.report);
        writer.Put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<FictionBook xmlns=\"http://www.gribuser.ru/xml/fictionbook/2.0\" xmlns:l=\"http://www.w3.org/1999/xlink\">\n"
            "<description>\n<title-info>\n<genre>unrecognised</genre>\n<author><nickname>");
        writer.Escape(options.author);
        writer.Put("</nickname></author>\n<book-title>");
        writer.Escape(title);
        writer.Put("</book-title>\n<lang>");
        writer.Put(options.language);
        writer.Put("</lang>\n</title-info>\n<document-info>\n<author><nickname></nickname></author>\n"
            "<program-used>arken-convert</program-used>\n<date></date>\n<id>");
        writer.Put(Identifier(title, body));
        writer.Put("</id>\n<version>1.0</version>\n</document-info>\n</description>\n");
        writer.Put(body);
        writer.Put("</FictionBook>\n");
        const auto bytes = std::as_bytes(std::span(writer.Text()));
        result.bytes.assign(bytes.begin(), bytes.end());
    } catch (const Fail& failure) {
        result = {};
        result.error = failure.error;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
}
