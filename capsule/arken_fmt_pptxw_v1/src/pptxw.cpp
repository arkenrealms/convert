#include "arken_document_extraction_v1/kit.hpp"
#include "parts.hpp"
#include "text.hpp"
#include <algorithm>
#include <map>
#include <new>

namespace arken::fmt::pptxw {
namespace {
using namespace detail;
namespace document = arken::document::v1;
namespace kit = document::kit;
using document::BlockKind;

struct Stop { Error error; };
std::string N(std::int64_t value) { return std::to_string(value); }

struct Part { std::string xml, relationships; };

// Lays the document out on slides and renders each finished slide at once.
class Deck {
public:
    Deck(const Options& options, const Limits& limits, Report& report)
        : options_(options), limits_(limits), report_(report), geometry_(GeometryFor(options.aspect)), levels_(BodyLevels()) {}

    void write(const document::Document& source) {
        const auto& blocks = source.blocks;
        bool titled = false; // The title slide exists.
        std::size_t next = 0;
        if (!options_.title.empty()) {
            Rich title;
            title.add(options_.title, false, false, {});
            next = titleSlide(std::move(title), blocks, 0);
            titled = true;
        }
        while (next < blocks.size()) {
            const auto& block = blocks[next++];
            switch (block.kind) {
                case BlockKind::heading: {
                    auto text = flatten(block);
                    if (text.blank()) { ++report_.emptyBlocksSkipped; break; }
                    const auto level = headingLevel(block);
                    if (level == 1 && !titled) {
                        titled = true;
                        next = titleSlide(std::move(text), blocks, next);
                    } else if (level <= options_.splitLevel) {
                        finishSlide();
                        titledSlide(std::move(text));
                    } else {
                        ++report_.headingsInBody;
                        numbering_.reset();
                        flow(emphasized(text, true, false), Style{Kind::heading});
                    }
                    break;
                }
                case BlockKind::paragraph:
                case BlockKind::block_quote: {
                    auto text = flatten(block);
                    if (text.blank()) { ++report_.emptyBlocksSkipped; break; }
                    numbering_.reset();
                    const bool quote = block.kind == BlockKind::block_quote;
                    flow(quote ? emphasized(text, false, true) : text, Style{quote ? Kind::quote : Kind::plain});
                    break;
                }
                case BlockKind::list_item: {
                    const auto text = flatten(block);
                    if (text.blank()) { ++report_.emptyBlocksSkipped; break; }
                    Style style{block.ordered ? Kind::ordered : Kind::bullet};
                    if (block.level > 8) ++report_.levelsClamped;
                    style.level = std::min<std::size_t>(block.level, 8);
                    style.number = numbering_.next(style.level, block.ordered);
                    flow(text, style);
                    break;
                }
                case BlockKind::code_block: {
                    const auto text = Flatten(block.runs, Shape::code, report_);
                    if (text.blank()) { ++report_.emptyBlocksSkipped; break; }
                    if (!block.language.empty()) ++report_.codeLanguagesDropped;
                    numbering_.reset();
                    flow(text, Style{Kind::code});
                    break;
                }
                case BlockKind::thematic_break:
                    ++report_.thematicBreaks;
                    numbering_.reset();
                    finishSlide();
                    base_ = {};
                    repeats_ = false;
                    break;
                case BlockKind::table:
                    table(block.rows);
                    break;
                default: throw Stop{Error::invalid_document};
            }
        }
        finishSlide();
        if (slides_.empty()) { openSlide(false); finishSlide(); } // An empty document: one empty slide.
    }
    [[nodiscard]] const std::vector<Part>& slides() const noexcept { return slides_; }
    [[nodiscard]] const Geometry& geometry() const noexcept { return geometry_; }
    [[nodiscard]] const std::string& documentTitle() const noexcept { return documentTitle_; }

private:
    enum class Kind : std::uint8_t { plain, heading, quote, code, bullet, ordered };
    struct Style {
        Kind kind = Kind::plain;
        std::size_t level = 0;
        std::uint64_t number = 0;
    };
    // The model's numbering: a deeper level restarts below a new shallower item, a bullet
    // restarts its level and any other block ends the list (as the Markdown serializer).
    struct Numbering {
        std::vector<std::uint64_t> counters;
        std::uint64_t next(std::size_t level, bool ordered) {
            counters.resize(level + 1, 0);
            if (!ordered) { counters[level] = 0; return 0; }
            return ++counters[level];
        }
        void reset() { counters.clear(); }
    };
    // Shapes of the current slide, top to bottom.
    struct Segment {
        bool table = false, header = false;
        std::string xml;
        std::int64_t y = 0, height = 0;
        std::vector<std::int64_t> columns;
    };
    // Headings at the end of a slide and the state before them: they move on with the text they head.
    struct Held {
        std::vector<Rich> headings;
        std::size_t segments = 0, xml = 0, relationships = 0;
        std::int64_t height = 0, used = 0;
        std::uint64_t replaced = 0;
        std::map<std::string, std::size_t, std::less<>> links;
    };

    // ---- Slides ----
    void openSlide(bool continued) {
        if (slides_.size() >= limits_.maximumSlides) throw Stop{Error::slide_limit};
        open_ = true;
        used_ = 0;
        segments_.clear();
        held_ = {};
        onlyHeadings_ = true;
        links_.clear();
        relationships_ = "<Relationship Id=\"rId1\" Type=\"" + std::string(officeRelationship) + "slideLayout\" Target=\"../slideLayouts/slideLayout2.xml\"/>";
        starts_.fill(0);
        continued_ = continued;
        if (continued) ++report_.continuationSlides;
        else if (repeats_) ++report_.titlesRepeated;
        if (base_.blank() && !continued) ++report_.untitledSlides;
    }
    // Opens the slide that body content needs, if none is open.
    void ensure() { if (!open_) openSlide(false); }
    void overflow() {
        const auto held = std::move(held_);
        if (!held.headings.empty()) {
            segments_.resize(held.segments);
            segments_.back().xml.resize(held.xml);
            segments_.back().height = held.height;
            used_ = held.used;
            relationships_.resize(held.relationships);
            links_ = held.links;
            report_.charactersReplaced = held.replaced;
        }
        finishSlide();
        openSlide(true);
        for (const auto& heading : held.headings) flow(heading, Style{Kind::heading});
    }
    // Called before a heading is written whole.
    void hold(const Rich& heading) {
        if (onlyHeadings_) return; // Already at the top of its slide.
        if (held_.headings.empty())
            held_ = {{}, segments_.size(), segments_.back().xml.size(), relationships_.size(), segments_.back().height, used_, report_.charactersReplaced, links_};
        held_.headings.push_back(heading);
    }
    void content() {
        onlyHeadings_ = false;
        held_ = {};
    }
    // No text needs more lines than all slides hold, so longer ones fail before their lines are stored.
    std::vector<Line> wrap(const Rich& source, const Measure& measure) const {
        constexpr std::size_t slideLines = 40; // Above any slide's: 388.8 pt of 8 pt text.
        const auto most = static_cast<std::size_t>(limits_.maximumSlides) * slideLines;
        auto lines = Wrap(source, measure, most);
        if (lines.size() > most) throw Stop{Error::slide_limit};
        return lines;
    }
    void finishSlide() {
        if (!open_) return;
        open_ = false;
        std::string shapes;
        int id = 2;
        auto title = base_;
        if (continued_) {
            const bool bold = !title.spans.empty() && title.spans.back().bold, italic = !title.spans.empty() && title.spans.back().italic;
            title.add(title.text.empty() ? "(continued)" : " (continued)", bold, italic, {});
        }
        if (!title.blank()) {
            shapes += placeholder(id, "Title", " type=\"title\"", nullptr, titleParagraph(title, geometry_.title, titleSize));
            ++id;
        }
        bool placed = false; // The content placeholder holds the first text.
        for (const auto& segment : segments_) {
            const Box box{geometry_.body.x, geometry_.body.y + segment.y, geometry_.body.width, segment.height};
            if (segment.table) shapes += tableFrame(id, segment, box);
            else if (!placed) {
                shapes += placeholder(id, "Content Placeholder", " idx=\"1\"", segments_.size() > 1 ? &box : nullptr, segment.xml);
                placed = true;
            } else
                shapes += "<p:sp><p:nvSpPr><p:cNvPr id=\"" + N(id) + "\" name=\"TextBox " + N(id - 1) + "\"/><p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr><p:spPr>"
                    + Transform("a", box) + "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/></p:spPr><p:txBody><a:bodyPr wrap=\"square\"><a:noAutofit/></a:bodyPr><a:lstStyle>"
                    + levels_ + "</a:lstStyle>" + segment.xml + "</p:txBody></p:sp>";
            ++id;
        }
        repeats_ = false;
        push(shapes);
    }
    void push(const std::string& shapes) {
        Part part;
        part.xml = std::string(xmlHeader) + "<p:sld" + std::string(mainNamespaces) + "><p:cSld><p:spTree>" + std::string(groupProperties) + shapes
            + "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>";
        part.relationships = std::string(xmlHeader) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">" + relationships_ + "</Relationships>";
        expanded_ += part.xml.size() + part.relationships.size();
        if (expanded_ > limits_.maximumExpandedBytes) throw Stop{Error::output_limit};
        slides_.push_back(std::move(part));
    }
    // A heading at or above the split level: opens its slide.
    void titledSlide(Rich text) {
        numbering_.reset();
        auto full = shorten(text);
        base_ = std::move(text);
        repeats_ = false;
        openSlide(false);
        if (!full.blank()) flow(emphasized(full, true, false), Style{Kind::heading});
    }
    // Writes the title slide; a single short paragraph that is all of the opening section
    // becomes the subtitle. Returns the next block to read.
    std::size_t titleSlide(Rich text, const std::vector<document::Block>& blocks, std::size_t next) {
        finishSlide();
        numbering_.reset();
        auto full = shorten(text);
        documentTitle_ = text.text;
        std::replace(documentTitle_.begin(), documentTitle_.end(), '\n', ' ');
        base_ = std::move(text);
        repeats_ = false;
        openSlide(false);
        open_ = false;
        relationships_ = "<Relationship Id=\"rId1\" Type=\"" + std::string(officeRelationship) + "slideLayout\" Target=\"../slideLayouts/slideLayout1.xml\"/>";
        auto shapes = placeholder(2, "Title", " type=\"ctrTitle\"", nullptr, titleParagraph(base_, geometry_.centerTitle, centerTitleSize));
        if (full.blank() && next < blocks.size() && blocks[next].kind == BlockKind::paragraph && endsSection(blocks, next + 1)) {
            Report counted = report_;
            const auto subtitle = Flatten(blocks[next].runs, Shape::rich, counted);
            if (!subtitle.blank() && CodePoints(subtitle.text) <= 200) {
                report_ = counted;
                ++report_.subtitles;
                ++next;
                shapes += placeholder(3, "Subtitle", " type=\"subTitle\" idx=\"1\"", nullptr, titleParagraph(subtitle, geometry_.subtitle, subtitleSize));
            }
        }
        push(shapes);
        ++report_.titleSlides;
        repeats_ = true; // Body text that follows opens a slide with this title.
        if (!full.blank()) flow(emphasized(full, true, false), Style{Kind::heading});
        return next;
    }
    [[nodiscard]] bool endsSection(const std::vector<document::Block>& blocks, std::size_t at) const {
        if (at >= blocks.size() || blocks[at].kind == BlockKind::thematic_break) return true;
        return blocks[at].kind == BlockKind::heading && blocks[at].level <= options_.splitLevel;
    }
    std::uint32_t headingLevel(const document::Block& block) {
        if (block.level >= 1 && block.level <= 6) return block.level;
        ++report_.levelsClamped;
        return block.level < 1 ? 1 : 6;
    }
    // Cuts an overlong title at a word and returns the full text for the body.
    Rich shorten(Rich& title) {
        if (CodePoints(title.text) <= maximumTitleCodePoints) return {};
        ++report_.titlesShortened;
        auto full = title;
        auto end = PrefixOf(title.text, maximumTitleCodePoints - 1);
        const auto space = title.text.find_last_of(" \n", end);
        if (space != std::string::npos && space > end / 2) end = space;
        title = slice(full, 0, end);
        const auto last = title.spans.back();
        title.add("\xe2\x80\xa6", last.bold, last.italic, last.link);
        return full;
    }
    static Rich slice(const Rich& text, std::size_t begin, std::size_t end) {
        Rich out;
        std::size_t start = 0;
        for (const auto& span : text.spans) {
            const auto from = std::max(start, begin), to = std::min(span.end, end);
            if (from < to) out.add(std::string_view(text.text).substr(from, to - from), span.bold, span.italic, span.link);
            start = span.end;
        }
        return out;
    }
    static Rich emphasized(Rich text, bool bold, bool italic) {
        for (auto& span : text.spans) {
            span.bold = span.bold || bold;
            span.italic = span.italic || italic;
        }
        return text;
    }
    Rich flatten(const document::Block& block) { return Flatten(block.runs, Shape::rich, report_); }

    // ---- Text ----
    void text(std::string& out, std::string_view value) { report_.charactersReplaced += kit::AppendXmlText(out, value); }
    std::string relationshipFor(const std::string& link) {
        const auto [at, added] = links_.try_emplace(link, links_.size() + 2);
        const auto id = "rId" + std::to_string(at->second);
        if (added) {
            relationships_ += "<Relationship Id=\"" + id + "\" Type=\"" + std::string(officeRelationship) + "hyperlink\" Target=\"";
            report_.charactersReplaced += kit::AppendXmlAttribute(relationships_, link);
            relationships_ += "\" TargetMode=\"External\"/>";
        }
        return id;
    }
    // Runs and breaks for the bytes [begin, end) of a text.
    void runs(std::string& out, const Rich& source, std::size_t begin, std::size_t end, std::int64_t size, bool code) {
        const std::string sizeAttribute = size ? " sz=\"" + N(size) + "\"" : std::string();
        std::size_t start = 0;
        auto span = std::upper_bound(source.spans.begin(), source.spans.end(), begin, [](std::size_t at, const Span& s) { return at < s.end; });
        if (span != source.spans.begin()) start = std::prev(span)->end;
        for (; span != source.spans.end() && start < end; ++span) {
            auto from = std::max(start, begin);
            const auto to = std::min(span->end, end);
            start = span->end;
            std::string properties = "<a:rPr" + sizeAttribute + (span->bold ? " b=\"1\"" : "") + (span->italic ? " i=\"1\"" : "") + (code ? " noProof=\"1\"" : "");
            std::string children;
            if (code) children += "<a:latin typeface=\"Courier New\"/><a:cs typeface=\"Courier New\"/>";
            const auto plain = properties + (children.empty() ? "/>" : ">" + children + "</a:rPr>");
            if (!span->link.empty()) children += "<a:hlinkClick r:id=\"" + relationshipFor(span->link) + "\"/>";
            properties += children.empty() ? "/>" : ">" + children + "</a:rPr>";
            while (from < to) {
                const auto line = std::min(std::string_view(source.text).substr(0, to).find('\n', from), to);
                if (line > from) {
                    out += "<a:r>" + properties + "<a:t>";
                    text(out, std::string_view(source.text).substr(from, line - from));
                    out += "</a:t></a:r>";
                }
                if (line < to) out += "<a:br>" + plain + "</a:br>";
                from = line + 1;
            }
        }
    }
    static std::string direction(bool rightToLeft) { return rightToLeft ? " algn=\"r\" rtl=\"1\"" : std::string(); }
    // A title or subtitle, in the largest listed size that is estimated to fit its box.
    std::string titleParagraph(const Rich& title, const Box& box, std::int64_t preferred) {
        std::int64_t size = preferred;
        for (const std::int64_t candidate : {4400, 3600, 3200, 2800, 2400, 2000, 1600, 1400, 1200, 1000}) {
            if (candidate > preferred) continue;
            size = candidate;
            const auto lines = wrap(title, {box.width - 2 * insetX, size, false, false});
            if (static_cast<std::int64_t>(lines.size()) * LineHeight(size) * 9 / 10 <= box.height - 2 * insetY) break;
        }
        std::string out = "<a:p>";
        if (RightToLeft(title.text)) out += preferred == titleSize ? "<a:pPr algn=\"r\" rtl=\"1\"/>" : "<a:pPr rtl=\"1\"/>";
        runs(out, title, 0, title.text.size(), size == preferred ? 0 : size, false);
        return out + "</a:p>";
    }
    static std::string placeholder(int id, std::string_view name, std::string_view attributes, const Box* box, std::string_view paragraphs) {
        std::string out = "<p:sp><p:nvSpPr><p:cNvPr id=\"" + N(id) + "\" name=\"" + std::string(name) + " " + N(id - 1)
            + "\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph" + std::string(attributes) + "/></p:nvPr></p:nvSpPr>";
        out += box ? "<p:spPr>" + Transform("a", *box) + "</p:spPr>" : "<p:spPr/>";
        out += "<p:txBody><a:bodyPr><a:normAutofit/></a:bodyPr><a:lstStyle/>";
        out += paragraphs;
        return out + "</p:txBody></p:sp>";
    }

    // ---- Body ----
    [[nodiscard]] std::int64_t capacity() const noexcept { return geometry_.body.height; }
    [[nodiscard]] std::int64_t textInset() const noexcept { return segments_.empty() || segments_.back().table ? 2 * insetY : 0; }
    [[nodiscard]] bool secondText() const noexcept { // Text after a table: a text box, not the placeholder.
        return std::count_if(segments_.begin(), segments_.end(), [](const Segment& segment) { return !segment.table; }) > 1;
    }
    void flow(const Rich& source, const Style& style) {
        ensure();
        const bool code = style.kind == Kind::code;
        const bool list = style.kind == Kind::bullet || style.kind == Kind::ordered;
        const std::int64_t size = code ? 1400 : bodySizes[style.level];
        const std::int64_t left = list ? levelIndent * static_cast<std::int64_t>(style.level + 1) : style.kind == Kind::quote ? levelIndent : 0;
        const std::int64_t right = style.kind == Kind::quote ? levelIndent : 0;
        const auto lines = wrap(source, {geometry_.body.width - 2 * insetX - left - right, size, code, false});
        const auto lineHeight = LineHeight(size);
        const auto room = [&] { return (capacity() - used_ - textInset() - paragraphGap) / lineHeight; };
        const auto fresh = (capacity() - 2 * insetY - paragraphGap) / lineHeight;
        const std::int64_t keep = style.kind == Kind::heading ? 2 : 0; // Never leave a heading at the foot of a slide.
        const bool rtl = RightToLeft(source.text);
        std::size_t at = 0;
        for (;;) {
            const auto rest = static_cast<std::int64_t>(lines.size() - at);
            const auto free = room();
            if (rest + keep <= free || (rest <= free && (segments_.empty() || onlyHeadings_ || rest + keep > fresh))) {
                if (style.kind != Kind::heading) content();
                else if (at == 0) hold(source);
                paragraph(source, style, lines[at].begin, source.text.size(), rest, at > 0, left, right, code ? size : 0, rtl);
                return;
            }
            if (!segments_.empty() && ((rest + keep <= fresh && !onlyHeadings_) || free < 3)) { overflow(); continue; }
            const auto take = std::max<std::int64_t>(free, 1);
            ++report_.paragraphsSplit;
            content();
            paragraph(source, style, lines[at].begin, lines[at + static_cast<std::size_t>(take) - 1].end, take, at > 0, left, right, code ? size : 0, rtl);
            at += static_cast<std::size_t>(take);
            overflow();
        }
    }
    void paragraph(const Rich& source, const Style& style, std::size_t begin, std::size_t end, std::int64_t lines, bool rest,
                   std::int64_t left, std::int64_t right, std::int64_t size, bool rtl) {
        if (segments_.empty() || segments_.back().table) {
            Segment segment;
            segment.y = used_;
            segment.height = 2 * insetY;
            used_ += segment.height;
            segments_.push_back(std::move(segment));
            starts_.fill(0); // Automatic numbering starts over in each shape.
        }
        const bool box = secondText();
        auto& out = segments_.back().xml;
        out += "<a:p><a:pPr";
        const bool list = style.kind == Kind::bullet || style.kind == Kind::ordered;
        if (list && !rest) {
            if (style.level) out += " lvl=\"" + std::to_string(style.level) + "\"";
            out += direction(rtl);
            if (style.kind == Kind::bullet) {
                out += box ? "><a:buFont typeface=\"Arial\"/><a:buChar char=\"\xe2\x80\xa2\"/></a:pPr>" : "/>";
                std::fill(starts_.begin() + static_cast<std::ptrdiff_t>(style.level), starts_.end(), 0u);
            } else {
                std::fill(starts_.begin() + static_cast<std::ptrdiff_t>(style.level) + 1, starts_.end(), 0u);
                auto& start = starts_[style.level];
                if (start == 0) {
                    if (style.number > 32767) ++report_.numberingClamped;
                    start = std::min<std::uint64_t>(style.number, 32767);
                }
                out += "><a:buFont typeface=\"+mj-lt\"/><a:buAutoNum type=\"arabicPeriod\"" + (start > 1 ? " startAt=\"" + std::to_string(start) + "\"" : std::string()) + "/></a:pPr>";
            }
        } else {
            if (!list) starts_.fill(0);
            out += " marL=\"" + N(left) + "\"" + (right ? " marR=\"" + N(right) + "\"" : std::string()) + (style.level ? " lvl=\"" + std::to_string(style.level) + "\"" : std::string())
                + " indent=\"0\"" + (style.kind == Kind::code ? std::string() : direction(rtl)) + "><a:buNone/></a:pPr>";
        }
        runs(out, source, begin, end, size, style.kind == Kind::code);
        out += "</a:p>";
        const auto height = paragraphGap + lines * LineHeight(size ? size : bodySizes[style.level]);
        segments_.back().height += height;
        used_ += height;
    }

    // ---- Tables ----
    struct CellText { Rich text; std::vector<Line> lines; bool rightToLeft = false; };
    struct RowText { std::vector<CellText> cells; std::size_t lines = 1; };
    struct Grid { std::vector<std::int64_t> widths; std::int64_t size = 1400, inset = insetX, gap = insetY; };
    static constexpr std::int64_t shapeGap = 91440;
    static constexpr std::size_t maximumColumns = 20;

    void table(const std::vector<document::Row>& rows) {
        std::size_t columns = 0, cells = 0;
        for (const auto& row : rows) { columns = std::max(columns, row.size()); cells += row.size(); }
        if (columns && rows.size() > limits_.maximumTableCells / columns) throw Stop{Error::table_limit};
        cells_ += rows.size() * columns;
        if (cells_ > limits_.maximumTableCells) throw Stop{Error::table_limit};
        bool text = false;
        for (const auto& row : rows)
            for (const auto& cell : row)
                for (const auto& run : cell) text = text || run.text.find_first_not_of(" \t\n\r") != std::string::npos || !run.link.empty();
        if (!text) { ++report_.emptyBlocksSkipped; return; }
        ++report_.tables;
        numbering_.reset(); // Like other blocks, only a table that is shown ends a list.
        report_.tableCellsPadded += rows.size() * columns - cells;
        for (std::size_t first = 0; first < columns; first += maximumColumns) {
            if (first) ++report_.tablePartsAdded;
            panel(rows, first, std::min(maximumColumns, columns - first));
        }
    }
    RowText measure(const document::Row& row, std::size_t first, const Grid& grid, bool header) {
        RowText out;
        out.cells.resize(grid.widths.size());
        for (std::size_t i = 0; i < grid.widths.size() && first + i < row.size(); ++i) {
            auto& cell = out.cells[i];
            cell.text = Flatten(row[first + i], Shape::rich, report_);
            cell.rightToLeft = RightToLeft(cell.text.text);
            cell.lines = wrap(cell.text, {grid.widths[i] - 2 * grid.inset, grid.size, false, header});
            out.lines = std::max(out.lines, cell.lines.size());
        }
        return out;
    }
    void panel(const std::vector<document::Row>& rows, std::size_t first, std::size_t columns) {
        Grid grid;
        grid.size = columns <= 5 ? 1400 : columns <= 8 ? 1200 : columns <= 12 ? 1000 : 800;
        if (columns > 8) grid.inset = 45720;
        // Columns share the width by their longest line, each keeping at least a third of an equal share.
        const auto total = geometry_.body.width, least = total / static_cast<std::int64_t>(3 * columns), shared = total - least * static_cast<std::int64_t>(columns);
        std::vector<std::int64_t> natural(columns, 1);
        Report ignored;
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (std::size_t c = 0; c < columns && first + c < rows[r].size(); ++c)
                natural[c] = std::max(natural[c], NaturalWidth(Flatten(rows[r][first + c], Shape::rich, ignored), {0, grid.size, false, r == 0}, total / 2));
        std::int64_t sum = 0, assigned = 0;
        for (const auto width : natural) sum += width;
        for (const auto width : natural) {
            grid.widths.push_back(least + shared * width / sum); // Below 2^48: both factors are under 2^24.
            assigned += grid.widths.back();
        }
        grid.widths.back() += total - assigned;

        const auto lineHeight = LineHeight(grid.size);
        const auto heightOf = [&](std::size_t lines) { return static_cast<std::int64_t>(lines) * lineHeight + 2 * grid.gap; };
        const auto header = measure(rows.front(), first, grid, true);
        const bool repeat = rows.size() > 1 && heightOf(header.lines) <= capacity() / 3;
        ensure();
        bool started = false;
        const auto start = [&](bool withHeader) {
            content();
            Segment segment;
            segment.table = true;
            segment.header = withHeader;
            segment.columns = grid.widths;
            used_ += segments_.empty() ? 0 : shapeGap;
            segment.y = used_;
            segments_.push_back(std::move(segment));
            started = true;
        };
        const auto append = [&](const RowText& row, std::size_t from, std::size_t lines) {
            auto& segment = segments_.back();
            const auto height = heightOf(lines);
            segment.xml += "<a:tr h=\"" + N(height) + "\">";
            for (const auto& cell : row.cells) {
                segment.xml += "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p>";
                const auto align = direction(cell.rightToLeft);
                if (!align.empty()) segment.xml += "<a:pPr" + align + "/>";
                if (from < cell.lines.size()) {
                    const auto last = std::min(cell.lines.size(), from + lines) - 1;
                    runs(segment.xml, cell.text, cell.lines[from].begin, cell.lines[last].end, grid.size, false);
                }
                segment.xml += "<a:endParaRPr sz=\"" + N(grid.size) + "\"/></a:p></a:txBody><a:tcPr marL=\"" + N(grid.inset) + "\" marR=\"" + N(grid.inset)
                    + "\" marT=\"" + N(grid.gap) + "\" marB=\"" + N(grid.gap) + "\"/></a:tc>";
            }
            segment.xml += "</a:tr>";
            segment.height += height;
            used_ += height;
        };
        // The table goes on, on a further slide.
        const auto resume = [&](bool withHeader) {
            overflow();
            ++report_.tablePartsAdded;
            start(withHeader);
            if (withHeader) {
                ++report_.tableHeadersRepeated;
                append(header, 0, header.lines);
            }
        };
        const auto free = [&] { return (capacity() - used_ - (started || segments_.empty() ? 0 : shapeGap) - 2 * grid.gap) / lineHeight; };
        const auto fresh = [&](bool withHeader) { return (capacity() - (withHeader ? heightOf(header.lines) : 0) - 2 * grid.gap) / lineHeight; };
        for (std::size_t r = 0; r < rows.size(); ++r) {
            const auto body = r ? measure(rows[r], first, grid, false) : RowText{};
            const auto& row = r ? body : header;
            if (!r) {
                // Keep the header with the first data row (or the first lines of one taller than a slide).
                auto wanted = heightOf(header.lines);
                if (repeat) {
                    const auto lines = measuredLines(rows[1], first, grid);
                    wanted += heightOf(static_cast<std::int64_t>(lines) <= fresh(true) ? lines : 3);
                }
                if (!segments_.empty() && !onlyHeadings_ && capacity() - used_ - shapeGap < wanted) overflow();
            }
            const bool again = repeat && r > 0;
            std::size_t at = 0;
            for (;;) {
                const auto rest = static_cast<std::int64_t>(row.lines - at);
                const auto room = free();
                if (rest <= room) {
                    if (!started) start(r == 0);
                    append(row, at, static_cast<std::size_t>(rest));
                    break;
                }
                // Nothing but a repeated header on this slide: moving on would not help.
                // Neither would leaving the section's heading or the header row behind on their own.
                const bool leading = room >= 3 && ((!started && onlyHeadings_) || (again && r == 1 && at == 0));
                const bool bare = leading || used_ <= (again ? heightOf(header.lines) : 0);
                if (!bare && (rest <= fresh(again) || room < 3)) {
                    if (started) resume(again);
                    else overflow();
                    continue;
                }
                const auto take = static_cast<std::size_t>(std::max<std::int64_t>(room, 1));
                if (!started) start(r == 0);
                ++report_.tableRowsSplit;
                append(row, at, take);
                at += take;
                resume(again);
            }
        }
    }
    std::size_t measuredLines(const document::Row& row, std::size_t first, const Grid& grid) {
        const Report saved = report_;
        const auto lines = measure(row, first, grid, false).lines;
        report_ = saved;
        return lines;
    }
    static std::string tableFrame(int id, const Segment& segment, const Box& box) {
        std::string out = "<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id=\"" + N(id) + "\" name=\"Table " + N(id - 1)
            + "\"/><p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr><p:nvPr/></p:nvGraphicFramePr>" + Transform("p", box)
            + "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr" + (segment.header ? " firstRow=\"1\"" : "")
            + " bandRow=\"1\"><a:tableStyleId>{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}</a:tableStyleId></a:tblPr><a:tblGrid>";
        for (const auto width : segment.columns) out += "<a:gridCol w=\"" + N(width) + "\"/>";
        return out + "</a:tblGrid>" + segment.xml + "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>";
    }

    const Options& options_;
    const Limits& limits_;
    Report& report_;
    const Geometry geometry_;
    const std::string levels_;
    std::vector<Part> slides_;
    std::uint64_t expanded_ = 0, cells_ = 0;
    std::string documentTitle_;
    Rich base_;            // Title of the current section.
    bool repeats_ = false; // The next opened slide repeats the title slide's title.
    bool open_ = false, continued_ = false;
    bool onlyHeadings_ = true; // The open slide's body holds no other text and no table.
    Held held_;
    std::int64_t used_ = 0;
    std::vector<Segment> segments_;
    std::map<std::string, std::size_t, std::less<>> links_;
    std::string relationships_;
    Numbering numbering_;
    std::array<std::uint64_t, 9> starts_{}; // First number of the running sequence per level, 0 for none.
};

void CheckBudgets(const document::Document& source, const Limits& limits) {
    if (source.blocks.size() > limits.maximumBlocks) throw Stop{Error::block_limit};
    std::uint64_t runs = 0, bytes = 0;
    const auto add = [&](const std::vector<document::Run>& list) {
        runs += list.size() + 1;
        for (const auto& run : list) bytes += run.text.size() + run.link.size();
        if (runs > limits.maximumRuns) throw Stop{Error::block_limit};
        if (bytes > limits.maximumTextBytes) throw Stop{Error::text_limit};
    };
    for (const auto& block : source.blocks) {
        add(block.runs);
        for (const auto& row : block.rows) {
            ++runs;
            for (const auto& cell : row) add(cell);
        }
    }
    if (runs > limits.maximumRuns) throw Stop{Error::block_limit};
}
} // namespace

Result Encode(const document::Document& source, const Options& options, const Limits& limits) noexcept {
    Result result;
    const auto fail = [&](Error error) {
        result = Result{};
        result.error = error;
    };
    try {
        if (options.splitLevel < 1 || options.splitLevel > 6 || (options.aspect != Aspect::wide && options.aspect != Aspect::standard)
            || CodePoints(options.title) > maximumTitleCodePoints || options.title.find_first_of("\r\n") != std::string::npos
            || (!options.title.empty() && options.title.find_first_not_of(" \t") == std::string::npos)
            || limits.maximumSlides < 1 || limits.maximumSlides > 10'000) {
            fail(Error::invalid_options);
            return result;
        }
        CheckBudgets(source, limits);
        Deck deck(options, limits, result.report);
        deck.write(source);
        const auto& slides = deck.slides();
        const auto count = slides.size();
        result.report.slides = count;
        kit::ZipWriteOptions zip;
        zip.maximumOutputBytes = limits.maximumOutputBytes;
        kit::ZipWriter writer(zip);
        std::string title;
        kit::AppendXmlText(title, deck.documentTitle()); // Already counted on the title slide.
        // Failures are sticky: Finish reports the first one.
        writer.Add("[Content_Types].xml", ContentTypes(count));
        writer.Add("_rels/.rels", PackageRelationships());
        writer.Add("docProps/app.xml", AppProperties(count));
        writer.Add("docProps/core.xml", CoreProperties(title));
        writer.Add("ppt/presentation.xml", Presentation(deck.geometry(), options.aspect, count));
        writer.Add("ppt/_rels/presentation.xml.rels", PresentationRelationships(count));
        writer.Add("ppt/presProps.xml", PresentationProperties());
        writer.Add("ppt/tableStyles.xml", TableStyles());
        writer.Add("ppt/theme/theme1.xml", Theme());
        writer.Add("ppt/slideMasters/slideMaster1.xml", Master(deck.geometry()));
        writer.Add("ppt/slideMasters/_rels/slideMaster1.xml.rels", MasterRelationships());
        writer.Add("ppt/slideLayouts/slideLayout1.xml", TitleLayout(deck.geometry()));
        writer.Add("ppt/slideLayouts/_rels/slideLayout1.xml.rels", LayoutRelationships());
        writer.Add("ppt/slideLayouts/slideLayout2.xml", ContentLayout(deck.geometry()));
        writer.Add("ppt/slideLayouts/_rels/slideLayout2.xml.rels", LayoutRelationships());
        for (std::size_t i = 0; i < count && writer.Status() == document::Error::none; ++i) {
            const auto name = "slide" + std::to_string(i + 1) + ".xml";
            writer.Add("ppt/slides/" + name, slides[i].xml);
            writer.Add("ppt/slides/_rels/" + name + ".rels", slides[i].relationships);
        }
        auto archive = writer.Finish();
        if (!archive) {
            fail(archive.error == document::Error::output_limit || archive.error == document::Error::zip_size_limit ? Error::output_limit
                : archive.error == document::Error::allocation_failed ? Error::allocation_failed : Error::package_failed);
            return result;
        }
        result.bytes = std::move(archive.bytes);
    } catch (const Stop& stop) { fail(stop.error); }
    catch (const std::bad_alloc&) { fail(Error::allocation_failed); }
    catch (...) { fail(Error::package_failed); }
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_document: return "invalid_document";
        case Error::block_limit: return "block_limit";
        case Error::text_limit: return "text_limit";
        case Error::table_limit: return "table_limit";
        case Error::slide_limit: return "slide_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::package_failed: return "package_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "PowerPoint presentation written.";
        case Error::invalid_options: return "split_level must be 1 to 6, aspect 16:9 or 4:3, and title one non-blank line of at most 300 characters.";
        case Error::invalid_document: return "The document contains a block of an unknown kind.";
        case Error::block_limit: return "The document has more blocks, runs or cells than this conversion admits.";
        case Error::text_limit: return "The document has more text than this conversion admits.";
        case Error::table_limit: return "The document's tables have more cells than this conversion admits.";
        case Error::slide_limit: return "The document needs more slides than this conversion admits.";
        case Error::output_limit: return "The presentation is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::package_failed: return "The presentation package could not be written.";
    }
    return "PowerPoint conversion failed.";
}
} // namespace arken::fmt::pptxw
