#include "detail.hpp"
#include <deque>
#include <utility>

// HTML element tree (arken_markup_conversion_v1/src/html_tree.hpp) -> document model.
// Recursion follows the element tree, whose depth ParseHtml bounds (Limits::maximumDepth).
namespace arken::fmt::docbridge {
namespace detail {
namespace {
using doc::Block;
using doc::BlockKind;
using doc::Run;
using mk::html::Node;
using mk::html::Tree;

struct Format {
    bool bold = false, italic = false;
    const std::string* link = nullptr;
};

// Turns nested content into flat blocks. In `item` mode (a list item) and `cell` mode (a
// table cell) block boundaries become line breaks, because the model has no containers.
class Flow {
public:
    enum class Mode : std::uint8_t {body, item, cell};
    Flow(Builder& builder, ReadReport& report) : builder_(builder), report_(report) {}

    [[nodiscard]] Mode Current() const noexcept { return mode_; }
    // White space collapses to one space and disappears at the start of a line.
    void Collapsed(std::string_view text, const Format& f) {
        std::string out;
        bool space = lastSpace_ || AtLineStart();
        for (const char c : text) {
            if (!Space(c)) { out.push_back(c); space = false; }
            else if (!space) { out.push_back(' '); space = true; }
        }
        if (out.empty()) return;
        Put(out, f);
        lastSpace_ = out.back() == ' ';
    }
    void Literal(std::string_view text, const Format& f) {
        if (text.empty()) return;
        Put(text, f);
        lastSpace_ = false;
    }
    void Break(const Format& f) {
        if (heading_) { Collapsed(" ", f); return; }
        TrimSpaces();
        if (separator_ || runs_.empty()) return; // A break before any content is not a line.
        Put("\n", f);
        lastSpace_ = false;
    }
    void Boundary() {
        if (mode_ == Mode::body) { Emit(); return; }
        Trim();
        if (HasText(runs_)) separator_ = true;
        lastSpace_ = false;
    }
    template <class F> void Paragraph(F&& body) { Boundary(); body(); Boundary(); }
    template <class F> void Heading(int level, F&& body) {
        if (mode_ != Mode::body) { Paragraph(body); return; }
        As(BlockKind::heading, static_cast<std::uint8_t>(level), false, [&] {
            const auto saved = std::exchange(heading_, true);
            body();
            Emit();
            heading_ = saved;
        });
    }
    template <class F> void Quote(F&& body) {
        if (mode_ != Mode::body || meta_.kind == BlockKind::block_quote) {
            ++report_.quotesFlattened;
            Paragraph(body);
            return;
        }
        As(BlockKind::block_quote, 0, false, body);
    }
    template <class F> void Item(int level, bool ordered, F&& body) {
        if (mode_ == Mode::cell) { Paragraph(body); return; }
        if (level > 8) { level = 8; ++report_.listLevelsClamped; }
        Emit();
        const auto mode = std::exchange(mode_, Mode::item);
        const auto written = std::exchange(itemWritten_, false);
        As(BlockKind::list_item, static_cast<std::uint8_t>(level), ordered, body);
        itemWritten_ = written;
        mode_ = mode;
    }
    void Code(std::string text, std::string language) {
        if (!text.empty() && text.back() == '\n') text.pop_back();
        if (mode_ != Mode::body) {
            if (HasText(text)) ++report_.codeInItems;
            Paragraph([&] { Literal(text, {}); });
            return;
        }
        Emit();
        if (!HasText(text)) return;
        Block block;
        block.kind = BlockKind::code_block;
        block.language = std::move(language);
        builder_.Append(block.runs, text, false, false, nullptr);
        builder_.Push(std::move(block));
    }
    void Rule() {
        if (mode_ != Mode::body) { Boundary(); return; }
        Emit();
        Block block;
        block.kind = BlockKind::thematic_break;
        builder_.Push(std::move(block));
    }
    template <class F> doc::Cell Capture(F&& body) {
        auto runs = std::exchange(runs_, {});
        const auto mode = std::exchange(mode_, Mode::cell);
        const auto pending = std::exchange(separator_, false);
        const auto space = std::exchange(lastSpace_, false);
        body();
        Trim();
        auto cell = std::exchange(runs_, std::move(runs));
        mode_ = mode;
        separator_ = pending;
        lastSpace_ = space;
        if (!HasText(cell)) cell.clear();
        return cell;
    }
    void Table(std::vector<doc::Row>&& rows) {
        Emit();
        Block block;
        block.kind = BlockKind::table;
        block.rows = std::move(rows);
        builder_.Push(std::move(block));
        itemWritten_ = true;
    }
    void Emit() {
        Trim();
        separator_ = lastSpace_ = false;
        if (!HasText(runs_)) { runs_.clear(); return; }
        Block block = meta_;
        if (mode_ == Mode::item) {
            // Text after a nested list or table is not a new item.
            if (itemWritten_) { block = Block{}; ++report_.itemContinuations; }
            itemWritten_ = true;
        }
        block.runs = std::exchange(runs_, {});
        builder_.Push(std::move(block));
    }

private:
    template <class F> void As(BlockKind kind, std::uint8_t level, bool ordered, F&& body) {
        Emit();
        const auto saved = meta_;
        meta_ = Block{};
        meta_.kind = kind;
        meta_.level = level;
        meta_.ordered = ordered;
        body();
        Emit();
        meta_ = saved;
    }
    [[nodiscard]] bool AtLineStart() const {
        return separator_ || runs_.empty() || runs_.back().text.back() == '\n';
    }
    void Put(std::string_view text, const Format& f) {
        if (separator_) {
            separator_ = false;
            builder_.Append(runs_, "\n", false, false, nullptr);
        }
        builder_.Append(runs_, text, f.bold, f.italic, f.link);
    }
    void TrimWhile(bool breaks) {
        while (!runs_.empty()) {
            auto& text = runs_.back().text;
            while (!text.empty() && (text.back() == ' ' || (breaks && text.back() == '\n'))) text.pop_back();
            if (!text.empty()) return;
            runs_.pop_back();
        }
    }
    void TrimSpaces() { TrimWhile(false); }
    void Trim() { TrimWhile(true); }

    Builder& builder_;
    ReadReport& report_;
    std::vector<Run> runs_; // Pending inline content; no run is ever empty.
    Block meta_;            // Kind, level and ordering of the block being collected.
    Mode mode_ = Mode::body;
    bool separator_ = false;   // A line break is due before the next content of an item or cell.
    bool lastSpace_ = false;
    bool heading_ = false;
    bool itemWritten_ = false; // The current list item already produced a block.
};

bool Heading(std::string_view name) noexcept { return name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6'; }

class Mapper {
public:
    Mapper(const Tree& tree, const HtmlOptions& options, bool autolink, Builder& builder, ReadReport& report)
        : tree_(tree), options_(options), autolink_(autolink), builder_(builder), report_(report), flow_(builder, report) {
        // Children always follow their parent, so one backward pass finds every element
        // that contains a heading, table or rule: such a table cell is page layout.
        layout_.resize(tree.nodes.size());
        for (std::size_t i = tree.nodes.size(); i-- > 0;)
            for (const auto child : tree.nodes[i].children) {
                const auto& name = tree.nodes[child].name;
                if (layout_[child] || Heading(name) || name == "table" || name == "hr") { layout_[i] = true; break; }
            }
    }
    void Run() {
        Children(0, {});
        flow_.Emit();
    }

private:
    [[nodiscard]] const Node& At(std::uint32_t id) const { return tree_.nodes[id]; }
    static bool Hidden(const Node& n) {
        if (n.Attr("hidden")) return true;
        if (const auto* v = n.Attr("aria-hidden"); v && mk::EqualsNoCase(mk::TrimAsciiSpace(*v), "true")) return true;
        const auto* style = n.Attr("style");
        if (!style) return false;
        std::string compact;
        for (const char c : *style)
            if (!Space(c)) compact.push_back(mk::AsciiLower(c));
        return compact.find("display:none") != std::string::npos || compact.find("visibility:hidden") != std::string::npos;
    }
    // Counts and refuses content that never becomes document text.
    bool Dropped(const Node& n) {
        const std::string_view name = n.name;
        if (In(name, "script", "style", "noscript", "template")) { ++report_.scriptsDropped; return true; }
        if (name == "title") { ++report_.titlesDropped; return true; }
        if (In(name, "link", "meta", "base", "basefont", "bgsound", "col", "colgroup", "param", "source", "track", "wbr", "area")) return true;
        if (In(name, "iframe", "object", "embed", "applet", "svg", "math", "canvas", "audio", "video", "noembed", "noframes", "frame", "map")) {
            ++report_.embeddedDropped;
            return true;
        }
        if (Hidden(n)) { ++report_.hiddenDropped; return true; }
        if (options_.dropNavigation && In(name, "nav", "aside", "header", "footer")) { ++report_.navigationDropped; return true; }
        return false;
    }
    void Children(std::uint32_t id, const Format& f) {
        for (const auto child : At(id).children) {
            if (At(child).text) Text(At(child).data, f);
            else Element(child, f);
        }
    }
    void Text(std::string_view text, const Format& f) {
        if (!autolink_ || f.link || code_) { flow_.Collapsed(text, f); return; }
        std::size_t done = 0;
        for (std::size_t p = 0; p < text.size();) {
            const auto found = NextAddress(text, p);
            if (found.begin == std::string_view::npos) break;
            const auto address = text.substr(found.begin, found.end - found.begin);
            const std::string_view scheme = found.mail ? "mailto:" : address.starts_with("www.") ? "http://" : "";
            if (address.empty() || address.size() > maximumLinkBytes - 7) { p = std::max(found.end, found.begin + 1); continue; }
            flow_.Collapsed(text.substr(done, found.begin - done), f);
            links_.push_back(std::string(scheme) + std::string(address));
            Format linked = f;
            linked.link = &links_.back();
            flow_.Collapsed(address, linked);
            done = p = found.end;
        }
        flow_.Collapsed(text.substr(done), f);
    }
    struct Address { std::size_t begin = std::string_view::npos, end = std::string_view::npos; bool mail = false; };
    // The next bare web or mail address at or after `from` (GFM extended autolinks). An
    // empty range means that something at `begin` only looked like an address.
    static Address NextAddress(std::string_view text, std::size_t from) {
        for (auto p = from; p < text.size(); ++p) {
            p = text.find_first_of("hw@", p);
            if (p == std::string_view::npos) break;
            if (text[p] == '@') {
                const auto local = [&](char c) { return mk::IsAsciiAlnum(c) || c == '.' || c == '-' || c == '_' || c == '+'; };
                auto begin = p, end = p + 1;
                while (begin > from && p - begin < 64 && local(text[begin - 1])) --begin;
                std::size_t dots = 0;
                while (end < text.size() && end - p < 255 && (local(text[end]) && text[end] != '+')) dots += text[end++] == '.';
                while (end > p + 1 && text[end - 1] == '.') { --end; --dots; }
                const auto domain = text.substr(p + 1, end - p - 1);
                if (begin == p || !dots || domain.find("..") != std::string_view::npos || domain.front() == '.' || !mk::IsAsciiAlpha(domain.back())
                    || (end < text.size() && (text[end] == '@' || text[end] == '/')) || (begin > 0 && In(text.substr(begin - 1, 1), "/", ":", "@"))) continue;
                return {begin, end, true};
            }
            if (p && !Space(text[p - 1]) && !In(text.substr(p - 1, 1), "*", "_", "~", "(")) continue;
            const auto rest = text.substr(p, 8);
            if (!rest.starts_with("http://") && rest != "https://" && !rest.starts_with("www.")) continue;
            const auto end = AddressEnd(text, p);
            const auto address = text.substr(p, end - p);
            const auto host = address.find_first_not_of("/:", address.front() == 'w' ? 4 : address.find(':'));
            return {p, host == std::string_view::npos ? p : end, false};
        }
        return {};
    }
    // GFM: trailing punctuation and unbalanced closing parentheses are not part of the address.
    static std::size_t AddressEnd(std::string_view text, std::size_t start) {
        auto end = start;
        std::int64_t balance = 0;
        while (end < text.size() && !Space(text[end]) && text[end] != '<') {
            if (text[end] == '(') ++balance;
            if (text[end] == ')') --balance;
            ++end;
        }
        while (end > start) {
            const char c = text[end - 1];
            if (c == ')' && balance < 0) { ++balance; --end; continue; }
            if (std::string_view("?!.,:;*_~'\"").find(c) == std::string_view::npos) break;
            --end;
        }
        return end;
    }
    void Element(std::uint32_t id, const Format& f) {
        const auto& n = At(id);
        const std::string_view name = n.name;
        if (Dropped(n)) return;
        if (name == "br") { flow_.Break(f); return; }
        if (name == "hr") { flow_.Rule(); return; }
        if (name == "img" || name == "image") { Image(n, f); return; }
        if (name == "input" || name == "keygen") { Input(n, f); return; }
        if (Heading(name)) { flow_.Heading(name[1] - '0', [&] { Children(id, f); }); return; }
        if (In(name, "ul", "ol", "menu", "dir")) { List(id, name == "ol", f); return; }
        if (name == "blockquote") { flow_.Quote([&] { Children(id, f); }); return; }
        if (In(name, "pre", "listing", "xmp", "plaintext")) { Pre(id); return; }
        if (name == "table") { Table(id, f); return; }
        if (name == "dt") {
            Format term = f;
            term.bold = true;
            flow_.Paragraph([&] { Children(id, term); });
            return;
        }
        if (In(name, "p", "div", "section", "article", "main", "header", "footer", "nav", "aside", "address", "center", "figure",
               "figcaption", "form", "fieldset", "details", "summary", "hgroup", "legend", "option", "optgroup", "select", "datalist",
               "caption", "search", "dialog", "li", "dl", "dd", "tr", "td", "th", "thead", "tbody", "tfoot")) {
            flow_.Paragraph([&] { Children(id, f); });
            return;
        }
        if (name == "a") { Anchor(id, f); return; }
        if (name == "q") {
            flow_.Collapsed("\xE2\x80\x9C", f);
            Children(id, f);
            flow_.Collapsed("\xE2\x80\x9D", f);
            return;
        }
        Format inner = f;
        const bool code = In(name, "code", "kbd", "samp", "tt");
        if (name == "b" || name == "strong") inner.bold = true;
        else if (In(name, "i", "em", "cite", "dfn", "var")) inner.italic = true;
        else if (code || In(name, "s", "strike", "del", "u", "ins", "mark", "sub", "sup", "small", "big")) ++report_.formattingDropped;
        code_ += code;
        Children(id, inner);
        code_ -= code;
    }
    void Anchor(std::uint32_t id, const Format& f) {
        Format inner = f;
        if (const auto* href = At(id).Attr("href")) {
            std::string target; // As the URL parser does: no TAB, LF or CR anywhere.
            for (const char c : mk::TrimAsciiSpace(*href))
                if (c != '\t' && c != '\n' && c != '\r') target.push_back(c);
            inner.link = nullptr;
            if (target.size() <= maximumLinkBytes && mk::AbsoluteAllowed(target, true)) {
                links_.push_back(std::move(target));
                inner.link = &links_.back();
            } else {
                ++report_.linksAsText;
            }
        }
        Children(id, inner);
    }
    void Image(const Node& n, const Format& f) {
        const auto* alt = n.Attr("alt");
        if (!alt || !HasText(*alt)) { ++report_.imagesDropped; return; }
        ++report_.imagesAsText;
        flow_.Collapsed(mk::TrimAsciiSpace(*alt), f);
    }
    void Input(const Node& n, const Format& f) {
        const auto* type = n.Attr("type");
        const auto kind = type ? mk::AsciiLower(mk::TrimAsciiSpace(*type)) : std::string();
        if (kind == "checkbox" || kind == "radio") { flow_.Collapsed(n.Attr("checked") ? "[x]" : "[ ]", f); return; }
        if (kind == "image") { Image(n, f); return; }
        if (kind != "hidden") ++report_.formControlsDropped;
    }
    static std::string Plain(std::string_view label) {
        // The first name in the label: "rust,ignore" is rust, "{.python" is python.
        static constexpr std::string_view marks = "_+.#-";
        std::string language;
        for (const char c : label) {
            if (mk::IsAsciiAlnum(c) || (!language.empty() && marks.find(c) != std::string_view::npos)) language.push_back(c);
            else if (!language.empty()) break;
        }
        return language;
    }
    static std::string Language(const Node& n) {
        const auto* classes = n.Attr("class");
        if (!classes) return {};
        const std::string_view s(*classes);
        for (std::size_t p = 0; p < s.size();) {
            while (p < s.size() && Space(s[p])) ++p;
            auto e = p;
            while (e < s.size() && !Space(s[e])) ++e;
            const auto token = s.substr(p, e - p);
            for (const std::string_view prefix : {std::string_view("language-"), std::string_view("lang-")})
                if (token.size() > prefix.size() && token.size() <= prefix.size() + 32 && token.starts_with(prefix))
                    return Plain(token.substr(prefix.size()));
            p = e;
        }
        return {};
    }
    void Pre(std::uint32_t id) {
        std::string text, language = Language(At(id));
        // cmark-gfm writes <pre lang="x"><code>.
        const auto& children = At(id).children;
        if (const auto* lang = At(id).Attr("lang"); lang && language.empty() && lang->size() <= 32 && children.size() == 1 && At(children[0]).name == "code")
            language = Plain(*lang);
        Preformatted(id, text, language);
        flow_.Code(std::move(text), std::move(language));
    }
    void Preformatted(std::uint32_t id, std::string& text, std::string& language) {
        for (const auto child : At(id).children) {
            const auto& n = At(child);
            if (n.text) { text += n.data; continue; } // At most the source size in total.
            if (Dropped(n)) continue;
            if (n.name == "br") { text.push_back('\n'); continue; }
            if (n.name == "img") {
                const auto* alt = n.Attr("alt");
                ++(alt && HasText(*alt) ? report_.imagesAsText : report_.imagesDropped);
                if (alt) text += *alt;
                continue;
            }
            if (language.empty() && n.name == "code") language = Language(n);
            Preformatted(child, text, language);
        }
    }
    void List(std::uint32_t id, bool ordered, const Format& f) {
        const auto& n = At(id);
        if (const auto* start = ordered ? n.Attr("start") : nullptr; start && mk::TrimAsciiSpace(*start) != "1") ++report_.listStartsDropped;
        // Only an enclosing item keeps its text apart from the list; otherwise the list ends the paragraph.
        flow_.Current() == Flow::Mode::cell ? flow_.Boundary() : flow_.Emit();
        ++level_;
        for (const auto child : n.children) {
            const auto& item = At(child);
            if (item.text) {
                if (HasText(item.data)) flow_.Item(level_, ordered, [&] { Text(item.data, f); });
            } else if (item.name == "li") {
                if (Dropped(item)) continue;
                flow_.Item(level_, ordered, [&] { Children(child, f); });
            } else if (In(item.name, "ul", "ol", "menu", "dir")) {
                Element(child, f); // A list directly inside a list is one level deeper.
            } else {
                flow_.Item(level_, ordered, [&] { Element(child, f); });
            }
        }
        --level_;
        flow_.Current() == Flow::Mode::cell ? flow_.Boundary() : flow_.Emit();
    }

    struct CellRef { std::uint32_t id; std::uint32_t columns, rows; };
    using RowRef = std::vector<CellRef>;
    static std::uint32_t Span(const Node& n, std::string_view attribute, std::uint32_t maximum) {
        const auto* value = n.Attr(attribute);
        if (!value) return 1;
        const auto digits = mk::TrimAsciiSpace(*value);
        std::uint32_t span = 0;
        for (const char c : digits) {
            if (!mk::IsAsciiDigit(c)) break;
            span = std::min(maximum, span * 10 + static_cast<std::uint32_t>(c - '0'));
        }
        return std::max(1u, span);
    }
    void CollectRow(std::uint32_t id, std::vector<RowRef>& rows, std::vector<std::uint32_t>& stray) {
        RowRef row;
        for (const auto child : At(id).children) {
            const auto& n = At(child);
            if (n.name != "td" && n.name != "th") { stray.push_back(child); continue; }
            if (Dropped(n)) continue;
            const auto columns = Span(n, "colspan", 1000), down = Span(n, "rowspan", 65534);
            if (columns > 1 || down > 1) ++report_.cellsSpanned;
            row.push_back({child, columns, down});
        }
        if (!row.empty()) rows.push_back(std::move(row));
    }
    void Table(std::uint32_t id, const Format& f) {
        // Row groups in display order: head, bodies, foot. Spans never leave their group.
        std::vector<std::vector<RowRef>> head, bodies(1), foot;
        std::vector<std::uint32_t> captions, stray;
        for (const auto child : At(id).children) {
            const auto& n = At(child);
            if (n.name == "caption") { captions.push_back(child); continue; }
            if (n.name == "tr") {
                if (!Dropped(n)) CollectRow(child, bodies.back(), stray);
                continue;
            }
            if (!In(n.name, "thead", "tbody", "tfoot")) { stray.push_back(child); continue; }
            if (Dropped(n)) continue;
            std::vector<RowRef> group;
            for (const auto row : n.children) {
                if (At(row).name != "tr") { stray.push_back(row); continue; }
                if (!Dropped(At(row))) CollectRow(row, group, stray);
            }
            auto& target = n.name == "thead" ? head : n.name == "tfoot" ? foot : bodies;
            target.push_back(std::move(group));
            if (n.name == "tbody") bodies.emplace_back();
        }
        for (auto& group : bodies) head.push_back(std::move(group));
        for (auto& group : foot) head.push_back(std::move(group));

        for (const auto caption : captions) Element(caption, f);
        // Content outside every cell is shown before the table, as browsers do.
        if (!stray.empty()) {
            flow_.Boundary();
            for (const auto node : stray) {
                if (At(node).text) Text(At(node).data, f);
                else Element(node, f);
            }
            flow_.Boundary();
        }
        std::uint64_t cells = 0;
        bool layout = flow_.Current() == Flow::Mode::cell;
        if (const auto* role = At(id).Attr("role")) layout = layout || In(mk::TrimAsciiSpace(*role), "presentation", "none");
        for (const auto& group : head)
            for (const auto& row : group)
                for (const auto& cell : row) { ++cells; layout = layout || layout_[cell.id]; }
        if (!cells) return;
        if (layout || cells == 1) {
            ++report_.tablesUnwrapped;
            for (const auto& group : head)
                for (const auto& row : group)
                    for (const auto& cell : row) flow_.Paragraph([&] { Children(cell.id, f); });
            return;
        }
        Grid(head, f);
    }
    void Grid(const std::vector<std::vector<RowRef>>& groups, const Format& f) {
        std::vector<doc::Row> rows;
        std::size_t width = 0;
        bool text = false;
        for (const auto& group : groups) {
            std::vector<std::uint32_t> pending; // Rows each column is still covered from above.
            for (const auto& source : group) {
                doc::Row row;
                const auto add = [&](doc::Cell&& cell) {
                    builder_.Cells(1);
                    text = text || !cell.empty();
                    row.push_back(std::move(cell));
                };
                const auto covered = [&] {
                    while (row.size() < pending.size() && pending[row.size()]) {
                        --pending[row.size()];
                        add({});
                    }
                };
                for (const auto& cell : source) {
                    covered();
                    const auto first = row.size();
                    add(flow_.Capture([&] { Children(cell.id, f); }));
                    for (std::uint32_t i = 1; i < cell.columns; ++i) add({});
                    // Overlapping spans are an authoring error; the cell on top wins.
                    if (pending.size() < row.size() && cell.rows > 1) pending.resize(row.size());
                    for (auto i = first; i < row.size() && i < pending.size(); ++i) pending[i] = cell.rows - 1;
                }
                // Forget columns that nothing covers any more, or every later row would scan them again.
                const auto uncover = [&] { while (!pending.empty() && !pending.back()) pending.pop_back(); };
                uncover();
                while (row.size() < pending.size()) {
                    if (pending[row.size()]) --pending[row.size()];
                    add({});
                }
                uncover();
                width = std::max(width, row.size());
                rows.push_back(std::move(row));
            }
        }
        if (!text) return; // Only spacing.
        for (auto& row : rows) {
            builder_.Cells(width - row.size());
            row.resize(width);
        }
        flow_.Table(std::move(rows));
    }

    const Tree& tree_;
    const HtmlOptions& options_;
    const bool autolink_;
    Builder& builder_;
    ReadReport& report_;
    Flow flow_;
    std::vector<bool> layout_;
    std::deque<std::string> links_; // Stable addresses for Format::link.
    int level_ = -1;
    int code_ = 0;
};

bool Latin1Label(std::string_view label) {
    const auto l = mk::AsciiLower(mk::TrimAsciiSpace(label));
    return In(l, "windows-1252", "cp1252", "x-cp1252", "cp819", "ibm819", "iso-8859-1", "iso8859-1", "iso88591", "iso_8859-1", "iso_8859-1:1987",
              "iso-ir-100", "latin1", "l1", "csisolatin1", "ascii", "us-ascii", "ansi_x3.4-1968");
}
// The value after `key` and '=' in a tag: quoted or up to a delimiter.
std::string_view ValueAfter(std::string_view tag, std::size_t at) {
    while (at < tag.size() && (Space(tag[at]) || tag[at] == '=')) ++at;
    if (at < tag.size() && (tag[at] == '"' || tag[at] == '\'')) ++at;
    const auto end = tag.find_first_of(" \t\n\f\r\"';>?/", at);
    return at >= tag.size() ? std::string_view() : tag.substr(at, (end == std::string_view::npos ? tag.size() : end) - at);
}
// Visits every charset declaration (<meta ... charset=x ...> and <?xml ... encoding=x ...?>)
// with its label and the position of the keyword.
template <class F> void Declarations(std::string_view html, F&& visit) {
    for (auto p = html.find('<'); p != std::string_view::npos; p = html.find('<', p + 1)) {
        if (html.substr(p, 4) == "<!--") {
            p = html.find("-->", p + 4);
            if (p == std::string_view::npos) return;
            continue;
        }
        const auto rest = html.substr(p + 1, 5);
        const bool meta = mk::StartsWithNoCase(rest, "meta"), xml = mk::StartsWithNoCase(rest, "?xml");
        if (!meta && !xml) continue;
        const auto close = html.find('>', p);
        if (close == std::string_view::npos) return;
        const auto tag = html.substr(p, close - p);
        const auto lower = mk::AsciiLower(tag);
        const std::string_view key = meta ? "charset" : "encoding";
        for (auto at = lower.find(key); at != std::string::npos; at = lower.find(key, at + 1))
            visit(p + at, ValueAfter(tag, at + key.size()));
        p = close;
    }
}
} // namespace

void MapHtml(Bytes html, const HtmlOptions& options, const Limits& limits, bool autolink, doc::Document& document, ReadReport& report) {
    // The tokenizer looks for "--!>" from every comment to the end of the source, stopping at
    // every dash. Estimate that quadratic work (about 5 ns per dash and 1 ns per 20 bytes)
    // and refuse sources that would need more than a few seconds of it.
    const std::string_view text(reinterpret_cast<const char*>(html.data()), html.size());
    auto dashes = static_cast<std::uint64_t>(std::count(text.begin(), text.end(), '-'));
    std::uint64_t work = 0;
    for (std::size_t p = 0, last = 0; (p = text.find("<!--", p)) != std::string_view::npos; last = p, p += 4) {
        const auto passed = text.substr(last, p - last);
        dashes -= static_cast<std::uint64_t>(std::count(passed.begin(), passed.end(), '-'));
        work += dashes * 5 + (text.size() - p) / 20;
        if (work > 8'000'000'000ull) Fail(Error::work_limit);
    }
    mk::html::TreeStats stats;
    const auto tree = mk::html::ParseHtml(html, {limits.maximumDepth, limits.maximumItems, 64}, stats);
    report.commentsSkipped += stats.commentsSkipped;
    report.unknownEntities += stats.unknownEntities;
    Builder builder(document, report, limits);
    Mapper(tree, options, autolink, builder, report).Run();
    if (!report.blocks || std::all_of(document.blocks.begin(), document.blocks.end(),
            [](const Block& block) { return block.kind == BlockKind::thematic_break; }))
        Fail(Error::empty_document);
}
} // namespace detail

using namespace detail;
ReadResult ReadHtml(Bytes source, const HtmlOptions& options, const Limits& limits) noexcept {
    return Guarded<ReadResult>([&](ReadResult& result) {
        if (!Valid(limits)) Fail(Error::invalid_options);
        if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
        const auto byte = [&](std::size_t i) { return i < source.size() ? std::to_integer<unsigned>(source[i]) : 256u; };
        const bool little = byte(0) == 0xff && byte(1) == 0xfe, big = byte(0) == 0xfe && byte(1) == 0xff;
        const bool utf8Mark = byte(0) == 0xef && byte(1) == 0xbb && byte(2) == 0xbf;
        // As HTML does: an explicit choice wins, then a byte order mark, then the first declaration.
        std::string converted;
        const std::string_view raw(reinterpret_cast<const char*>(source.data()), source.size());
        auto charset = options.charset;
        bool rewrite = charset != Charset::automatic || little || big || utf8Mark;
        if (charset == Charset::automatic && !rewrite) {
            bool declared = false;
            Declarations(raw, [&](std::size_t, std::string_view label) {
                if (!declared && !label.empty() && Latin1Label(label)) charset = Charset::windows1252;
                declared = declared || !label.empty();
            });
        }
        if (charset == Charset::windows1252) {
            converted = Windows1252ToUtf8(source, limits.maximumSourceBytes * 3);
            result.report.charset = "windows-1252";
            rewrite = true;
        } else if (charset == Charset::automatic && (little || big)) {
            converted = Utf16ToUtf8(source.subspan(2), little, limits.maximumSourceBytes * 2);
            result.report.charset = little ? "utf-16le" : "utf-16be";
        } else if (rewrite) {
            converted = std::string(raw);
        }
        if (rewrite) {
            // The declarations no longer describe the bytes: rename the keyword so the tree builder ignores them.
            std::vector<std::size_t> at;
            Declarations(converted, [&](std::size_t position, std::string_view) { at.push_back(position); });
            for (const auto position : at) converted[position] = 'x';
            source = std::as_bytes(std::span(converted.data(), converted.size()));
        }
        MapHtml(source, options, limits, false, result.document, result.report);
    });
}
} // namespace arken::fmt::docbridge
