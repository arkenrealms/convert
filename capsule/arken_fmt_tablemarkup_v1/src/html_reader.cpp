#include "detail.hpp"
#include <array>

// HTML table extraction: a tokenizer for the subset of the HTML syntax that decides where tags,
// comments and raw text begin and end, and the "in table" part of the HTML tree construction
// rules (implied tbody and tr, cells closed by the next cell, tables closed by a misplaced
// table). One pass, no document tree, no recursion: open tables are an explicit bounded stack.
namespace arken::fmt::tablemarkup::detail {
namespace {
constexpr auto npos = std::string_view::npos;
template <std::size_t N> bool In(std::string_view name, const std::array<std::string_view, N>& set) noexcept {
    return std::find(set.begin(), set.end(), name) != set.end();
}
constexpr std::array<std::string_view, 9> rawText{"script", "style", "textarea", "title", "xmp", "iframe", "noembed", "noframes", "plaintext"};
constexpr std::array<std::string_view, 14> voidElements{"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr"};
constexpr std::array<std::string_view, 8> replaced{"svg", "audio", "video", "object", "canvas", "select", "annotation", "annotation-xml"};
constexpr std::array<std::string_view, 50> blocks{"address", "article", "aside", "blockquote", "center", "dd", "details", "dialog", "dir",
    "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup",
    "hr", "legend", "li", "main", "menu", "nav", "ol", "optgroup", "option", "p", "pre", "listing", "search", "section", "summary",
    "ul", "table", "caption", "tr", "thead", "tbody", "tfoot", "xmp", "plaintext", "textarea"};
// Elements whose start tag also ends an open element of the same name.
constexpr std::array<std::string_view, 6> selfNesting{"p", "li", "dd", "dt", "option", "optgroup"};
// HTML elements that end foreign (SVG) content when they appear inside it.
constexpr std::array<std::string_view, 41> breakout{"b", "big", "blockquote", "body", "br", "center", "code", "dd", "div", "dl", "dt",
    "em", "embed", "h1", "h2", "h3", "h4", "h5", "h6", "head", "hr", "i", "img", "li", "listing", "menu", "meta", "nobr", "ol", "p",
    "pre", "ruby", "s", "small", "span", "strong", "sub", "sup", "table", "u", "ul"};

// Collects the text of one cell the way a browser lays it out: white space collapses, <br> and
// block boundaries break the line, and pre or `white-space: pre-wrap` keep the text as written.
class CellText {
public:
    CellText(bool breaksAsSpaces, std::uint64_t maximum) : spaces_(breaksAsSpaces), maximum_(maximum) {}
    void begin(bool preserve) {
        text_.clear();
        preserve_ = preserve;
        space_ = afterPre_ = false;
        breaks_ = 0;
        pre_ = 0;
    }
    void add(std::string_view s) {
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '\0') continue;
            const bool wide = c == '\xC2' && i + 1 < s.size() && s[i + 1] == '\xA0';
            if (afterPre_) {
                afterPre_ = false;
                if (c == '\n') continue;
            }
            if (!preserve_ && !(pre_ && !wide) && (Space(c) || wide)) {
                space_ = true;
                if (wide) ++i;
                continue;
            }
            flush();
            if (spaces_ && c == '\n') put(' '); // only preformatted text gets here with a line feed
            else put(c);
        }
    }
    void space() { space_ = true; }
    void lineBreak() {
        if (preserve_) { flush(); put(spaces_ ? ' ' : '\n'); return; }
        if (!text_.empty()) ++breaks_;
        space_ = false;
    }
    void blockBreak() {
        if (!text_.empty() && !breaks_ && text_.back() != '\n') breaks_ = 1;
        if (breaks_) space_ = false;
    }
    void preStart() { blockBreak(); ++pre_; afterPre_ = true; }
    void preEnd() { if (pre_) --pre_; }
    std::string take() {
        if (preserve_) return std::move(text_);
        return std::string(TrimSpace(text_));
    }

private:
    void put(char c) {
        if (text_.size() >= maximum_) Fail(Error::cell_size_limit);
        text_ += c;
    }
    void flush() {
        if (breaks_) {
            if (spaces_) put(' ');
            else for (; breaks_; --breaks_) put('\n');
        } else if (space_ && !text_.empty() && text_.back() != '\n') {
            put(' ');
        }
        breaks_ = 0;
        space_ = false;
    }
    std::string text_;
    bool spaces_, preserve_ = false, space_ = false, afterPre_ = false;
    std::uint64_t maximum_, breaks_ = 0, pre_ = 0;
};

// The rows of the selected table: spans expanded into a rectangular grid, one row group at a time.
class Grid {
public:
    struct Counts { std::uint64_t spans = 0, filled = 0, clipped = 0, overlaps = 0, empty = 0, ragged = 0, headerRows = 0, footerRows = 0; };
    Grid(const Limits& limits, SpanFill fill) : budget_(limits), fill_(fill) {}
    void beginRow() { row_.clear(); own_ = false; }
    void cell(TableCell value, std::uint32_t colspan, std::uint32_t rowspan) {
        own_ = true;
        carry();
        if (colspan > 1 || rowspan != 1) ++counts.spans;
        const auto blank = fill_ == SpanFill::repeat ? value : TableCell{};
        const auto until = rowspan ? rowIndex_ + rowspan : ~0ull;
        const auto index = spanned_.size();
        if (rowspan != 1) spanned_.push_back({blank, until});
        bool overlap = false;
        for (std::uint32_t i = 0; i < colspan; ++i) {
            const auto column = row_.size();
            const auto& content = i ? blank : value;
            budget_.cell(column + 1, content.value.size());
            if (active(column)) overlap = true;
            if (rowspan != 1) {
                if (pending_.size() <= column) pending_.resize(column + 1, npos);
                pending_[column] = index;
            }
            row_.push_back(content);
            if (i) ++counts.filled;
        }
        if (overlap) ++counts.overlaps;
    }
    // A row without cells of its own is not a table row, but it does use up one row of each open span.
    void endRow(std::uint8_t group) {
        if (!own_) {
            ++rowIndex_;
            ++counts.empty;
            return;
        }
        for (;;) {
            carry();
            std::size_t next = row_.size();
            while (next < pending_.size() && !active(next)) ++next;
            if (next >= pending_.size()) break;
            budget_.width(next);
            row_.resize(next);
        }
        ++rowIndex_;
        budget_.row();
        (group == 1 ? head_ : group == 2 ? foot_ : body_).push_back(std::move(row_));
        row_ = {};
    }
    void endGroup() {
        for (const auto& span : spanned_)
            if (span.until != ~0ull && span.until > rowIndex_) ++counts.clipped;
        spanned_.clear();
        pending_.clear();
        rowIndex_ = 0;
    }
    Table take() {
        Table table;
        counts.headerRows = head_.size();
        counts.footerRows = foot_.size();
        table.columns = budget_.columns();
        table.rows = std::move(head_);
        table.rows.reserve(table.rows.size() + body_.size() + foot_.size());
        for (auto* part : {&body_, &foot_})
            for (auto& row : *part) table.rows.push_back(std::move(row));
        for (auto& row : table.rows) {
            if (row.size() < table.columns) ++counts.ragged;
            row.resize(table.columns);
        }
        return table;
    }
    Counts counts;

private:
    struct Span { TableCell value; std::uint64_t until; };
    [[nodiscard]] bool active(std::size_t column) const {
        return column < pending_.size() && pending_[column] != npos && spanned_[pending_[column]].until > rowIndex_;
    }
    void carry() {
        while (active(row_.size())) {
            const auto& value = spanned_[pending_[row_.size()]].value;
            budget_.cell(row_.size() + 1, value.value.size());
            row_.push_back(value);
            ++counts.filled;
        }
    }
    Budget budget_;
    SpanFill fill_;
    std::vector<std::vector<TableCell>> head_, body_, foot_;
    std::vector<TableCell> row_;
    std::vector<Span> spanned_;        // cells of this row group that reach into later rows
    std::vector<std::size_t> pending_; // per column: index into spanned_, or npos
    std::uint64_t rowIndex_ = 0;       // within the row group
    bool own_ = false;
};

class Reader {
public:
    Reader(std::string_view s, const ReadOptions& options, const Limits& limits, ReadResult& result)
        : s_(s), options_(options), limits_(limits), result_(result),
          text_(options.lineBreaksAsSpaces, limits.maximumCellBytes), grid_(limits, options.spanFill) {}

    void run() {
        scan();
        result_.tablesFound = tables_;
        if (!tables_) Fail(Error::no_table);
        if (options_.tableIndex >= tables_) Fail(Error::table_not_found);
        if (!done_) Fail(Error::truncated_table);
        result_.table = grid_.take();
        if (result_.table.rows.empty() || !result_.table.columns) Fail(Error::empty_table);
        report();
    }

private:
    enum class Mode : std::uint8_t { table, section, row, cell, caption };
    enum : std::uint8_t { body = 0, head = 1, foot = 2 };
    struct Frame {
        Mode mode = Mode::table;
        std::uint8_t group = body;
        bool headerCell = false;
        bool hiddenAround = false, hiddenGroup = false, hiddenRow = false, hiddenCell = false;
        std::uint32_t colspan = 1, rowspan = 1;
        std::array<std::uint32_t, blocks.size()> open{}; // blocks open in the current cell, by name
        [[nodiscard]] bool hidden() const noexcept { return hiddenAround || hiddenGroup || hiddenRow || hiddenCell; }
    };

    void scan() {
        std::string name;
        for (std::size_t p = 0; p < s_.size();) {
            const auto lt = std::min(s_.find('<', p), s_.size());
            if (lt > p) characters(s_.substr(p, lt - p), true);
            p = lt;
            if (p >= s_.size()) return;
            const char next = p + 1 < s_.size() ? s_[p + 1] : '\0';
            if (Alpha(next)) {
                Attributes attributes;
                p = ParseTag(s_, p + 1, name, attributes);
                if (p == npos) return;
                start(name, attributes);
                if (!foreign_ && In(name, rawText)) p = raw(name, p);
            } else if (next == '/') {
                const char after = p + 2 < s_.size() ? s_[p + 2] : '\0';
                if (Alpha(after)) {
                    Attributes attributes;
                    p = ParseTag(s_, p + 2, name, attributes);
                    if (p == npos) return;
                    end(name);
                } else {
                    p = s_.find('>', p + 2);
                    if (p == npos) return;
                    ++p;
                }
            } else if (next == '!' || next == '?') {
                if (s_.substr(p, 4) == "<!--") {
                    p = CommentEnd(s_, p);
                } else if (foreign_ && s_.substr(p, 9) == "<![CDATA[") {
                    p = s_.find("]]>", p);
                    if (p != npos) p += 3;
                } else {
                    p = s_.find('>', p + 2);
                    if (p != npos) ++p;
                }
                if (p == npos) return;
            } else {
                characters(s_.substr(p, 1), false);
                ++p;
            }
        }
    }
    // Raw text runs to the matching end tag, or to the end of the source.
    std::size_t raw(std::string_view name, std::size_t p) {
        auto end = p;
        if (name == "plaintext") {
            end = s_.size();
        } else {
            for (;; ++end) {
                end = s_.find("</", end);
                if (end == npos) { end = s_.size(); break; }
                const auto after = end + 2 + name.size();
                if (after < s_.size() && EqualsNoCase(s_.substr(end + 2, name.size()), name)
                    && (Space(s_[after]) || s_[after] == '/' || s_[after] == '>')) break;
            }
        }
        const auto content = s_.substr(p, end - p);
        if (name == "xmp" || name == "plaintext") characters(content, false);
        else if (visible() && !TrimSpace(content).empty()) ++(name == "textarea" ? controls_ : scripts_);
        return end;
    }

    [[nodiscard]] bool selecting() const noexcept { return selected_ != npos; }
    [[nodiscard]] bool inCell() const noexcept { return selecting() && frames_[selected_].mode == Mode::cell; }
    [[nodiscard]] bool visible() const noexcept { return inCell() && !skipping_ && !frames_.back().hidden(); }

    void characters(std::string_view s, bool references) {
        if (!selecting()) return;
        if (!inCell()) {
            if (TrimSpace(s).empty()) return;
            if (frames_[selected_].mode == Mode::caption) captionText_ = true;
            else ++stray_;
            return;
        }
        if (skipping_ || frames_.back().hidden()) {
            if (!skipReplaced_ && !TrimSpace(s).empty()) ++hiddenText_;
            return;
        }
        if (!references) { text_.add(s); return; }
        for (std::size_t p = 0; p < s.size();) {
            const auto amp = std::min(s.find('&', p), s.size());
            text_.add(s.substr(p, amp - p));
            p = amp;
            if (p >= s.size()) break;
            decoded_.clear();
            const auto used = DecodeReference(s, p, References::html, decoded_);
            if (used) {
                text_.add(decoded_);
                p += used;
            } else {
                text_.add("&");
                ++p;
            }
        }
    }

    [[nodiscard]] bool hides(const Attributes& a) const noexcept { return !options_.hiddenContent && (a.hidden || a.display); }
    void start(const std::string& name, const Attributes& a) {
        if (foreign_) {
            if (name == "foreignobject" && !a.selfClosing) ++foreignObject_;
            if (!foreignObject_ && In(name, breakout)) {
                foreign_ = 0;
                if (skipping_ && skip_ == "svg") skipping_ = 0;
            }
        }
        if (name == "svg" && !a.selfClosing) ++foreign_;

        auto* frame = frames_.empty() ? nullptr : &frames_.back();
        const bool structure = name == "tr" || name == "td" || name == "th" || name == "tbody" || name == "thead" || name == "tfoot"
            || name == "caption" || name == "col" || name == "colgroup";
        if (name == "table") {
            if (frame && frame->mode != Mode::cell && frame->mode != Mode::caption) closeTable();
            openTable(a);
            return;
        }
        if (structure) {
            if (!frame) return;
            structural(name, a);
            return;
        }
        if (!inCell()) return;
        content(name, a);
    }
    void openTable(const Attributes& a) {
        if (frames_.size() >= limits_.maximumTableDepth) Fail(Error::depth_limit);
        Frame frame;
        const auto index = tables_++;
        if (selecting()) {
            frame.hiddenAround = frames_.back().hidden() || skipping_ || hides(a);
            if (visible()) { ++nested_; text_.blockBreak(); }
        }
        frames_.push_back(frame);
        if (index == options_.tableIndex) selected_ = frames_.size() - 1;
    }
    void closeTable() {
        closeGroup();
        if (skipping_ && skipDepth_ >= frames_.size()) skipping_ = 0;
        if (selected_ == frames_.size() - 1) {
            selected_ = npos;
            done_ = true;
            skipping_ = 0;
        }
        frames_.pop_back();
        if (visible()) text_.blockBreak();
    }
    [[nodiscard]] bool top() const noexcept { return selected_ == frames_.size() - 1; } // the open table is the selected one
    void closeCell() {
        auto& f = frames_.back();
        if (f.mode == Mode::caption) {
            f.mode = Mode::table;
            if (top() && captionText_) { ++captions_; captionText_ = false; }
            return;
        }
        if (f.mode != Mode::cell) return;
        f.mode = Mode::row;
        // Whatever was being skipped inside this cell ends with it.
        if (skipping_ && skipDepth_ == frames_.size()) skipping_ = 0;
        if (top()) {
            foreign_ = foreignObject_ = 0;
            if (f.hidden()) {
                if (f.hiddenCell && !f.hiddenRow && !f.hiddenGroup) ++hiddenCells_;
            } else {
                grid_.cell(MakeCell(text_.take(), options_.inferTypes && !f.headerCell && f.group != head), f.colspan, f.rowspan);
            }
        } else if (visible()) {
            text_.space();
        }
        f.hiddenCell = false;
    }
    void closeRow() {
        closeCell();
        auto& f = frames_.back();
        if (f.mode != Mode::row) return;
        f.mode = Mode::section;
        if (top()) {
            if (f.hiddenRow || f.hiddenGroup) ++hiddenRows_;
            else grid_.endRow((f.group == head && headDone_) || (f.group == foot && footDone_) ? std::uint8_t{body} : f.group);
        }
        f.hiddenRow = false;
    }
    void closeGroup() {
        closeRow();
        auto& f = frames_.back();
        if (f.mode != Mode::section) return;
        f.mode = Mode::table;
        if (top()) {
            grid_.endGroup();
            headDone_ = headDone_ || f.group == head; // only the first thead and tfoot move to the ends
            footDone_ = footDone_ || f.group == foot;
        }
        f.group = body;
        f.hiddenGroup = false;
    }
    void structural(std::string_view name, const Attributes& a) {
        closeCell();
        if (skipping_ && skipDepth_ == frames_.size()) skipping_ = 0;
        if (name == "td" || name == "th") {
            if (frames_.back().mode != Mode::row) openRow({});
            auto& f = frames_.back();
            f.mode = Mode::cell;
            f.headerCell = name == "th";
            f.hiddenCell = selecting() && hides(a);
            f.colspan = a.colspan;
            f.rowspan = a.rowspan;
            f.open.fill(0);
            if (top()) text_.begin(a.preserve);
        } else if (name == "tr") {
            closeRow();
            openRow(a);
        } else if (name == "tbody" || name == "thead" || name == "tfoot") {
            closeGroup();
            auto& f = frames_.back();
            f.mode = Mode::section;
            f.group = name == "thead" ? head : name == "tfoot" ? foot : body;
            f.hiddenGroup = selecting() && hides(a);
        } else {
            closeGroup();
            if (name == "caption") frames_.back().mode = Mode::caption;
        }
    }
    void openRow(const Attributes& a) {
        auto& f = frames_.back();
        f.mode = Mode::row;
        f.hiddenRow = selecting() && hides(a);
        if (top()) grid_.beginRow();
        else if (visible()) text_.blockBreak();
    }
    // An element inside a cell of the selected table (at any table depth).
    void content(const std::string& name, const Attributes& a) {
        const auto block = Block(name);
        if (skipping_ && !skipReplaced_ && skip_ == "p" && block != blocks.size() && skipDepth_ == frames_.size()) skipping_ = 0; // a block ends a paragraph
        if (skipping_) {
            if (block != blocks.size() && skipDepth_ == frames_.size()) ++inside_[block];
            const bool pair = (skip_ == "dt" && name == "dd") || (skip_ == "dd" && name == "dt");
            if ((name != skip_ && !pair) || skipDepth_ != frames_.size()) return;
            if (In(name, selfNesting) && nestedList()) return; // an item of a list inside the hidden item
            if (!In(name, selfNesting)) {
                if (!(a.selfClosing && foreign_)) ++skipping_;
                return;
            }
            skipping_ = 0;
        }
        if (frames_.back().hidden()) return;
        const bool isVoid = In(name, voidElements);
        if (hides(a)) {
            if (!isVoid && !In(name, rawText)) skip(name, false);
            return;
        }
        if (block != blocks.size()) ++frames_.back().open[block];
        if (In(name, replaced)) {
            ++(name == "select" ? controls_ : embedded_);
            if (!(a.selfClosing && (foreign_ || name == "svg"))) skip(name, true);
            return;
        }
        if (name == "br") text_.lineBreak();
        else if (name == "pre" || name == "listing") text_.preStart();
        else if (In(name, blocks)) text_.blockBreak();
        else if (name == "img") {
            ++images_;
            if (options_.imageText) text_.add(a.alt);
        } else if (name == "a") {
            if (a.link) ++links_;
        } else if (name == "input") {
            if (!EqualsNoCase(a.type, "hidden")) ++controls_;
        } else if (name == "embed" || name == "iframe") {
            ++embedded_;
        }
    }
    void skip(const std::string& name, bool replacedElement) {
        skipping_ = 1;
        skip_ = name;
        skipDepth_ = frames_.size();
        skipReplaced_ = replacedElement;
        inside_.fill(0);
    }
    static std::size_t Block(std::string_view name) noexcept { return static_cast<std::size_t>(std::find(blocks.begin(), blocks.end(), name) - blocks.begin()); }
    [[nodiscard]] bool nestedList() const noexcept {
        for (const std::string_view name : {"ul", "ol", "dl", "menu", "dir"}) if (inside_[Block(name)]) return true;
        return false;
    }
    // An end tag of a block opened before the hidden element also ends that element (its own end tag may be omitted).
    [[nodiscard]] bool endsSkipped(std::size_t block) {
        if (block == blocks.size() || skipDepth_ != frames_.size()) return false;
        if (inside_[block]) { --inside_[block]; return false; }
        return !skipReplaced_ && frames_.back().open[block];
    }
    void end(const std::string& name) {
        if (foreign_) {
            if (name == "foreignobject" && foreignObject_) --foreignObject_;
            if (name == "svg" && --foreign_ == 0) foreignObject_ = 0;
        }
        if (frames_.empty()) return;
        auto& f = frames_.back();
        if (name == "table") { closeTable(); return; }
        if (name == "td" || name == "th") {
            if (f.mode == Mode::cell && f.headerCell == (name == "th")) closeCell();
            return;
        }
        if (name == "tr") {
            if (f.mode == Mode::cell || f.mode == Mode::row) closeRow();
            return;
        }
        if (name == "tbody" || name == "thead" || name == "tfoot") {
            const std::uint8_t group = name == "thead" ? head : name == "tfoot" ? foot : body;
            if (f.mode != Mode::table && f.mode != Mode::caption && f.group == group) closeGroup();
            return;
        }
        if (name == "caption") {
            if (f.mode == Mode::caption) closeCell();
            return;
        }
        if (!inCell()) return;
        if (skipping_) {
            const bool outer = endsSkipped(Block(name));
            if (name == skip_ && skipDepth_ == frames_.size()) {
                if (!(In(name, selfNesting) && nestedList())) --skipping_;
                return;
            }
            if (!outer) return;
            skipping_ = 0;
        }
        if (f.hidden()) return;
        if (const auto block = Block(name); block != blocks.size() && f.open[block]) --f.open[block];
        if (name == "br") text_.lineBreak(); // </br> is a line break in every browser
        else if (name == "pre" || name == "listing") { text_.preEnd(); text_.blockBreak(); }
        else if (In(name, blocks)) text_.blockBreak();
    }

    void report() {
        auto& r = result_.report;
        const auto& c = grid_.counts;
        r.emplace_back("table_syntax", "html");
        Add(r, "tables_found", tables_);
        Add(r, "table_index", options_.tableIndex);
        Add(r, "rows", result_.table.rows.size());
        Add(r, "columns", result_.table.columns);
        Add(r, "header_rows", c.headerRows);
        AddNonZero(r, "footer_rows", c.footerRows);
        AddNonZero(r, "ragged_rows", c.ragged);
        AddNonZero(r, "spanning_cells", c.spans);
        AddNonZero(r, options_.spanFill == SpanFill::repeat ? "span_cells_repeated" : "span_cells_left_blank", c.filled);
        AddNonZero(r, "row_spans_clipped", c.clipped);
        AddNonZero(r, "overlapping_cells", c.overlaps);
        AddNonZero(r, "rows_without_cells_dropped", c.empty);
        AddNonZero(r, "nested_tables_flattened", nested_);
        AddNonZero(r, "captions_dropped", captions_);
        AddNonZero(r, "link_targets_dropped", links_);
        AddNonZero(r, options_.imageText ? "images_replaced_by_text" : "images_dropped", images_);
        AddNonZero(r, "form_controls_dropped", controls_);
        AddNonZero(r, "embedded_content_dropped", embedded_);
        AddNonZero(r, "scripts_and_styles_dropped", scripts_);
        AddNonZero(r, "hidden_rows_dropped", hiddenRows_);
        AddNonZero(r, "hidden_cells_dropped", hiddenCells_);
        AddNonZero(r, "hidden_texts_dropped", hiddenText_);
        AddNonZero(r, "texts_outside_cells_dropped", stray_);
    }

    std::string_view s_;
    const ReadOptions& options_;
    const Limits& limits_;
    ReadResult& result_;
    CellText text_;
    Grid grid_;
    std::vector<Frame> frames_;       // open tables, outermost first
    std::size_t selected_ = npos;     // index into frames_ of the selected table while it is open
    bool done_ = false, headDone_ = false, footDone_ = false, captionText_ = false;
    // A subtree whose text is not collected: open elements named skip_ opened at table depth skipDepth_.
    std::uint64_t skipping_ = 0;
    std::string skip_;
    std::size_t skipDepth_ = 0;
    bool skipReplaced_ = false;
    std::array<std::uint32_t, blocks.size()> inside_{}; // blocks open inside the skipped element, by name
    std::uint64_t foreign_ = 0, foreignObject_ = 0; // open svg and foreignObject elements
    std::string decoded_;
    std::uint64_t tables_ = 0, nested_ = 0, captions_ = 0, links_ = 0, images_ = 0, controls_ = 0, embedded_ = 0, scripts_ = 0,
        hiddenRows_ = 0, hiddenCells_ = 0, hiddenText_ = 0, stray_ = 0;
};

void Style(std::string_view style, Attributes& a) {
    while (!style.empty()) {
        const auto end = std::min(style.find(';'), style.size());
        const auto declaration = style.substr(0, end);
        style.remove_prefix(std::min(end + 1, style.size()));
        const auto colon = declaration.find(':');
        if (colon == npos) continue;
        const auto property = TrimSpace(declaration.substr(0, colon));
        auto value = TrimSpace(declaration.substr(colon + 1));
        if (const auto important = value.find('!'); important != npos) value = TrimSpace(value.substr(0, important));
        if (EqualsNoCase(property, "display")) a.display = EqualsNoCase(value, "none");
        if (EqualsNoCase(property, "white-space"))
            a.preserve = EqualsNoCase(value, "pre") || EqualsNoCase(value, "pre-wrap") || EqualsNoCase(value, "break-spaces");
    }
}
// The HTML rules for parsing non-negative integers: leading white space and trailing garbage are allowed.
std::uint32_t Span(std::string_view value, std::uint32_t minimum, std::uint32_t maximum) {
    value = TrimSpace(value);
    if (!value.empty() && value.front() == '+') value.remove_prefix(1);
    std::uint32_t n = 0;
    std::size_t i = 0;
    for (; i < value.size() && Digit(value[i]); ++i) n = std::min<std::uint32_t>(n * 10 + static_cast<std::uint32_t>(value[i] - '0'), 1'000'000);
    return !i || n < minimum ? 1 : std::min(n, maximum);
}
} // namespace

std::size_t CommentEnd(std::string_view s, std::size_t at) noexcept {
    const auto p = at + 4;
    if (s.substr(p, 1) == ">") return p + 1;
    if (s.substr(p, 2) == "->") return p + 2;
    for (auto q = s.find("--", p); q != npos; q = s.find("--", q + 1)) {
        if (s.substr(q + 2, 1) == ">") return q + 3;
        if (s.substr(q + 2, 2) == "!>") return q + 4;
    }
    return npos;
}
std::size_t ParseTag(std::string_view s, std::size_t p, std::string& name, Attributes& a) {
    const auto n = s.size();
    const auto ends = [&](char c) { return Space(c) || c == '/' || c == '>'; };
    auto start = p;
    while (p < n && !ends(s[p])) ++p;
    name = Lowered(s.substr(start, std::min<std::size_t>(p - start, 64)));
    for (;;) {
        while (p < n && (Space(s[p]) || s[p] == '/')) {
            a.selfClosing = s[p] == '/';
            ++p;
        }
        if (p >= n) return npos;
        if (s[p] == '>') return p + 1;
        a.selfClosing = false;
        start = p++; // a leading '=' belongs to the name
        while (p < n && !ends(s[p]) && s[p] != '=') ++p;
        const auto key = s.substr(start, p - start);
        while (p < n && Space(s[p])) ++p;
        std::string_view value;
        if (p < n && s[p] == '=') {
            ++p;
            while (p < n && Space(s[p])) ++p;
            if (p >= n) return npos;
            if (s[p] == '"' || s[p] == '\'') {
                const auto close = s.find(s[p], p + 1);
                if (close == npos) return npos;
                value = s.substr(p + 1, close - p - 1);
                p = close + 1;
            } else {
                start = p;
                while (p < n && !Space(s[p]) && s[p] != '>') ++p;
                value = s.substr(start, p - start);
            }
        }
        const auto decoded = [&] {
            std::string out;
            for (std::size_t i = 0; i < value.size();) {
                const auto used = value[i] == '&' ? DecodeReference(value, i, References::attribute, out) : 0;
                if (used) i += used;
                else out += value[i++];
            }
            return out;
        };
        if (EqualsNoCase(key, "colspan") && !a.hasColspan) { a.hasColspan = true; a.colspan = Span(decoded(), 1, 1000); }
        else if (EqualsNoCase(key, "rowspan") && !a.hasRowspan) { a.hasRowspan = true; a.rowspan = Span(decoded(), 0, 65534); }
        else if (EqualsNoCase(key, "style") && !a.hasStyle) { a.hasStyle = true; Style(decoded(), a); }
        else if (EqualsNoCase(key, "alt") && !a.hasAlt) { a.hasAlt = true; a.alt = decoded(); }
        else if (EqualsNoCase(key, "type") && !a.hasType) { a.hasType = true; a.type = std::string(value); }
        else if (EqualsNoCase(key, "hidden")) a.hidden = true;
        else if (EqualsNoCase(key, "href")) a.link = true;
    }
}

void ReadHtmlText(std::string_view text, const ReadOptions& options, const Limits& limits, ReadResult& result) {
    Reader(text, options, limits, result).run();
}
} // namespace arken::fmt::tablemarkup::detail
