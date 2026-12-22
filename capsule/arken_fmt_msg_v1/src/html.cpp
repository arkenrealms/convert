#include "detail.hpp"
#include "arken_markup_conversion_v1/api.hpp"
#include <algorithm>

// A tolerant single-pass HTML reader for message bodies: block structure, bold, italic, links and
// data tables. Layout tables (one column or row, nested tables, or cells with block content) flow as
// ordinary paragraphs.
namespace arken::fmt::msg::detail {
namespace {
using namespace arken::document::v1;
constexpr std::size_t maximumTables = 64, maximumLists = 256;

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool Letter(char c) { return Lower(c) >= 'a' && Lower(c) <= 'z'; }

struct Tag {
    std::string name;
    bool closing = false;
    std::string href, alt, style;
    bool hidden = false;
    std::size_t end = 0; // offset after '>'
};

std::string Entities(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '&') {
            out.push_back(in[i]);
            continue;
        }
        std::size_t at = i + 1;
        std::uint32_t value = 0;
        if (at < in.size() && in[at] == '#') {
            ++at;
            const bool hex = at < in.size() && Lower(in[at]) == 'x';
            at += hex;
            const auto first = at;
            for (; at < in.size(); ++at) {
                const char c = Lower(in[at]);
                const int digit = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                if (digit < 0) break;
                if (value < 0x110000) value = value * (hex ? 16u : 10u) + static_cast<std::uint32_t>(digit);
            }
            if (at == first) value = 0;
            else if (value == 0 || value > 0x10ffff || (value >= 0xd800 && value < 0xe000)) value = 0xfffd;
            else if (value >= 0x80 && value < 0xa0) {
                std::uint64_t ignored = 0;
                const auto byte = static_cast<std::byte>(value); // HTML reads these as Windows-1252
                out += DecodeText({&byte, 1}, 1252, ignored);
                i = at - (at < in.size() && in[at] == ';' ? 0 : 1);
                continue;
            }
        } else {
            while (at < in.size() && at - i <= 32 && (Letter(in[at]) || (in[at] >= '0' && in[at] <= '9'))) ++at;
            value = static_cast<std::uint32_t>(arken::markup::v1::NamedCharacterReference(in.substr(i + 1, at - i - 1)));
        }
        if (!value) {
            out.push_back('&');
            continue;
        }
        AppendUtf8(out, value);
        i = at - (at < in.size() && in[at] == ';' ? 0 : 1);
    }
    return out;
}

// Parses the tag at in[at] == '<'. False when it is not a tag (the '<' is text).
bool ReadTag(std::string_view in, std::size_t at, Tag& tag) {
    std::size_t i = at + 1;
    if (i < in.size() && in[i] == '/') {
        tag.closing = true;
        ++i;
    }
    if (i >= in.size() || !Letter(in[i])) return false;
    while (i < in.size() && !Space(in[i]) && in[i] != '>' && in[i] != '/') {
        if (tag.name.size() < 32) tag.name.push_back(Lower(in[i]));
        ++i;
    }
    while (i < in.size() && in[i] != '>') {
        if (Space(in[i]) || in[i] == '/') {
            ++i;
            continue;
        }
        const auto nameAt = i;
        while (i < in.size() && !Space(in[i]) && in[i] != '=' && in[i] != '>' && in[i] != '/') ++i;
        const auto name = in.substr(nameAt, i - nameAt);
        auto next = i;
        while (next < in.size() && Space(in[next])) ++next;
        std::string_view value;
        if (next < in.size() && in[next] == '=') {
            i = next + 1;
            while (i < in.size() && Space(in[i])) ++i;
            if (i < in.size() && (in[i] == '"' || in[i] == '\'')) {
                const auto close = in.find(in[i], i + 1);
                const auto stop = close == in.npos ? in.size() : close;
                value = in.substr(i + 1, stop - i - 1);
                i = close == in.npos ? stop : stop + 1;
            } else {
                const auto from = i;
                while (i < in.size() && !Space(in[i]) && in[i] != '>') ++i;
                value = in.substr(from, i - from);
            }
        }
        if (i == nameAt) ++i; // stray '=' at the start of a name
        if (SameText(name, "href")) tag.href = Entities(value.substr(0, 8192));
        else if (SameText(name, "alt")) tag.alt = Entities(value.substr(0, 8192));
        else if (SameText(name, "style")) tag.style = std::string(value.substr(0, 4096));
        else if (SameText(name, "hidden")) tag.hidden = true;
    }
    if (!tag.style.empty()) {
        std::string tight;
        for (const char c : tag.style)
            if (!Space(c)) tight.push_back(Lower(c));
        tag.hidden = tag.hidden || tight.find("display:none") != tight.npos;
    }
    tag.end = i < in.size() ? i + 1 : i;
    return true;
}

bool OneOf(std::string_view name, std::initializer_list<std::string_view> names) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

class Reader {
public:
    Reader(std::string_view in, Budget& budget, Dropped& dropped) : in_(in), budget_(budget), dropped_(dropped) {}

    Blocks run() {
        std::size_t i = 0;
        while (i < in_.size()) {
            if (in_[i] != '<') {
                const auto next = std::min(in_.find('<', i), in_.size());
                text(Entities(in_.substr(i, next - i)));
                i = next;
                continue;
            }
            if (in_.substr(i, 4) == "<!--") {
                const auto end = in_.find("-->", i + 4);
                i = end == in_.npos ? in_.size() : end + 3;
                continue;
            }
            if (i + 1 < in_.size() && (in_[i + 1] == '!' || in_[i + 1] == '?')) {
                const auto end = in_.find('>', i);
                i = end == in_.npos ? in_.size() : end + 1;
                continue;
            }
            Tag tag;
            if (!ReadTag(in_, i, tag)) {
                text("<");
                ++i;
                continue;
            }
            i = tag.end;
            if (!tag.closing && OneOf(tag.name, {"script", "style", "title", "template", "xml"})) {
                i = skipRaw(i, tag.name);
                continue;
            }
            // Content under a hidden element is dropped up to the matching end tag.
            if (hiddenDepth_ && hiddenName_ == "p" && endsParagraph(tag)) hiddenDepth_ = 0; // its end tag may be left out
            if (hiddenDepth_) {
                if (tag.name == hiddenName_) hiddenDepth_ = tag.closing ? hiddenDepth_ - 1 : hiddenDepth_ + 1;
                continue;
            }
            const bool isVoid = OneOf(tag.name, {"br", "img", "hr", "input", "meta", "link", "col", "area", "base", "wbr", "source", "embed"});
            if (tag.hidden && !tag.closing && !isVoid) {
                ++dropped_.hidden;
                hiddenName_ = tag.name;
                hiddenDepth_ = 1;
                continue;
            }
            element(tag);
        }
        while (!tables_.empty()) closeTable();
        flush();
        return std::move(root_);
    }

private:
    struct Table {
        std::vector<std::vector<Blocks>> rows;
        bool layout = false;
    };
    struct List {
        bool ordered = false;
    };

    static bool endsParagraph(const Tag& tag) {
        if (tag.closing) return OneOf(tag.name, {"div", "td", "th", "tr", "table", "li", "blockquote", "body", "html"});
        return OneOf(tag.name, {"p", "div", "table", "ul", "ol", "dl", "blockquote", "pre", "hr", "h1", "h2", "h3", "h4", "h5", "h6",
                                "address", "article", "aside", "center", "fieldset", "figure", "footer", "form", "header", "main", "nav", "section"});
    }
    std::size_t skipRaw(std::size_t at, const std::string& name) const {
        while (at < in_.size()) {
            at = in_.find("</", at);
            if (at == in_.npos) break;
            if (SameText(in_.substr(at + 2, name.size()), name)) {
                const auto end = in_.find('>', at);
                return end == in_.npos ? in_.size() : end + 1;
            }
            at += 2;
        }
        return in_.size();
    }
    void append(std::string_view value) {
        if (value.empty()) return;
        const bool same = !runs_.empty() && runs_.back().bold == (bold_ > 0) && runs_.back().italic == (italic_ > 0)
            && runs_.back().link == link_;
        budget_.charge(value.size() + (same ? 0 : sizeof(Run) + link_.size()));
        if (same) {
            runs_.back().text += value;
            return;
        }
        Run run;
        run.text = std::string(value);
        run.link = link_;
        run.bold = bold_ > 0;
        run.italic = italic_ > 0;
        runs_.push_back(std::move(run));
    }
    void text(const std::string& value) {
        if (hiddenDepth_) return;
        if (pre_) {
            std::string kept;
            for (const char c : value)
                if (c != '\r') kept.push_back(c);
            append(kept);
            return;
        }
        std::string out;
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (Space(value[i])) {
                if (!afterGap(out)) out.push_back(' ');
                continue;
            }
            const bool nbsp = value[i] == '\xc2' && i + 1 < value.size() && value[i + 1] == '\xa0';
            if (nbsp) {
                out.push_back(' ');
                ++i;
            } else {
                out.push_back(value[i]);
            }
        }
        append(out);
    }
    // White space collapses at the start of a block and after another space or a line break.
    bool afterGap(const std::string& pending) const {
        const auto gap = [](const std::string& text) { return text.empty() || text.back() == ' ' || text.back() == '\n'; };
        return pending.empty() ? runs_.empty() || gap(runs_.back().text) : gap(pending);
    }
    Blocks& target() {
        if (tables_.empty()) return root_;
        auto& table = tables_.back();
        if (table.rows.empty()) table.rows.emplace_back();
        if (table.rows.back().empty()) table.rows.back().emplace_back();
        return table.rows.back().back();
    }
    static void trim(std::vector<Run>& runs) {
        const auto blank = [](char c) { return c == ' ' || c == '\n' || c == '\t'; };
        while (!runs.empty()) {
            auto& last = runs.back().text;
            while (!last.empty() && blank(last.back())) last.pop_back();
            if (!last.empty()) break;
            runs.pop_back();
        }
        std::size_t lead = 0;
        while (lead < runs.size()) {
            auto& first = runs[lead].text;
            std::size_t n = 0;
            while (n < first.size() && blank(first[n])) ++n;
            first.erase(0, n);
            if (!first.empty()) break;
            ++lead;
        }
        runs.erase(runs.begin(), runs.begin() + static_cast<std::ptrdiff_t>(lead));
    }
    void flush() {
        auto runs = std::move(runs_);
        runs_.clear();
        if (!pre_) trim(runs);
        if (runs.empty()) return;
        Block block;
        if (pre_) {
            block.kind = BlockKind::code_block;
            std::string joined;
            for (const auto& run : runs) joined += run.text;
            if (!joined.empty() && joined.front() == '\n') joined.erase(0, 1);
            while (!joined.empty() && joined.back() == '\n') joined.pop_back();
            if (Blank(joined)) return;
            runs.assign(1, Run{std::move(joined), {}, false, false});
        } else if (heading_) {
            block.kind = BlockKind::heading;
            block.level = heading_;
        } else if (item_ && !lists_.empty()) {
            block.kind = BlockKind::list_item;
            block.level = static_cast<std::uint8_t>(std::min<std::size_t>(lists_.size() - 1, 8));
            block.ordered = lists_.back().ordered;
            item_ = false;
        } else if (quote_) {
            block.kind = BlockKind::block_quote;
        }
        block.runs = std::move(runs);
        push(std::move(block));
    }
    void push(Block block) {
        budget_.item();
        budget_.charge(sizeof(Block));
        target().push_back(std::move(block));
    }
    void closeTable() {
        flush();
        auto table = std::move(tables_.back());
        tables_.pop_back();
        std::size_t columns = 0, rows = 0;
        bool data = !table.layout;
        for (const auto& row : table.rows) {
            columns = std::max(columns, row.size());
            rows += !row.empty();
            for (const auto& cell : row)
                for (const auto& block : cell) data = data && block.kind == BlockKind::paragraph;
        }
        if (!data || columns < 2 || rows < 2) {
            for (auto& row : table.rows)
                for (auto& cell : row)
                    for (auto& block : cell) target().push_back(std::move(block));
            return;
        }
        Block block;
        block.kind = BlockKind::table;
        bool any = false;
        for (auto& row : table.rows) {
            if (row.empty()) continue;
            Row cells;
            for (auto& content : row) {
                Cell cell;
                for (auto& paragraph : content) {
                    if (!cell.empty()) cell.back().text += '\n';
                    for (auto& run : paragraph.runs) cell.push_back(std::move(run));
                    any = true;
                }
                cells.push_back(std::move(cell));
            }
            block.rows.push_back(std::move(cells));
        }
        if (any) push(std::move(block));
    }
    void element(const Tag& tag) {
        const auto& name = tag.name;
        const auto count = [&](unsigned& value) {
            if (!tag.closing) ++value;
            else if (value) --value;
        };
        if (name == "br") {
            if (pre_ || !runs_.empty()) {
                if (!pre_ && runs_.back().text.size() > 1 && runs_.back().text.back() == ' ') runs_.back().text.pop_back();
                append("\n");
            }
        } else if (name == "b" || name == "strong") {
            count(bold_);
        } else if (name == "i" || name == "em") {
            count(italic_);
        } else if (name == "a") {
            link_ = tag.closing ? std::string() : tag.href;
        } else if (name == "img") {
            ++dropped_.images;
            if (!Blank(tag.alt)) text(tag.alt);
        } else if (OneOf(name, {"object", "iframe", "embed", "video", "audio", "canvas", "svg"})) {
            if (!tag.closing) ++dropped_.objects;
        } else if (name == "hr") {
            flush();
            Block rule;
            rule.kind = BlockKind::thematic_break;
            push(std::move(rule));
        } else if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            flush();
            heading_ = tag.closing ? std::uint8_t{0} : static_cast<std::uint8_t>(name[1] - '0');
        } else if (name == "pre") {
            flush();
            pre_ = !tag.closing;
        } else if (name == "blockquote") {
            flush();
            count(quote_);
        } else if (name == "ul" || name == "ol") {
            flush();
            item_ = false;
            if (tag.closing) {
                if (!lists_.empty()) lists_.pop_back();
            } else if (lists_.size() < maximumLists) {
                lists_.push_back(List{name == "ol"});
            } else {
                ++dropped_.depth;
            }
        } else if (name == "li") {
            flush();
            item_ = !tag.closing;
        } else if (name == "table") {
            if (tag.closing) {
                if (!tables_.empty()) closeTable();
                return;
            }
            flush();
            if (!tables_.empty()) tables_.back().layout = true;
            if (tables_.size() < maximumTables) tables_.emplace_back();
            else ++dropped_.depth;
        } else if (name == "tr") {
            flush();
            if (!tag.closing && !tables_.empty()) {
                budget_.charge(sizeof(Row));
                tables_.back().rows.emplace_back();
            }
        } else if (name == "td" || name == "th") {
            flush();
            if (!tag.closing && !tables_.empty()) {
                budget_.charge(sizeof(Cell));
                auto& rows = tables_.back().rows;
                if (rows.empty()) rows.emplace_back();
                rows.back().emplace_back();
            }
        } else if (OneOf(name, {"p", "div", "center", "address", "article", "section", "header", "footer", "main", "nav", "aside",
                             "dl", "dt", "dd", "form", "fieldset", "legend", "body", "head", "html", "caption", "tbody", "thead",
                             "tfoot", "figure", "figcaption", "option"})) {
            flush();
        }
    }

    std::string_view in_;
    Budget& budget_;
    Dropped& dropped_;
    Blocks root_;
    std::vector<Table> tables_;
    std::vector<List> lists_;
    std::vector<Run> runs_;
    std::string link_, hiddenName_;
    unsigned bold_ = 0, italic_ = 0, quote_ = 0;
    std::uint64_t hiddenDepth_ = 0;
    std::uint8_t heading_ = 0;
    bool pre_ = false, item_ = false;
};
}

Blocks HtmlToBlocks(std::string_view html, Budget& budget, Dropped& dropped) {
    budget.charge(html.size());
    return Reader(html, budget, dropped).run();
}

std::uint32_t HtmlDeclaredCodePage(Bytes html) noexcept {
    const std::string_view head(reinterpret_cast<const char*>(html.data()), std::min<std::size_t>(html.size(), 4096));
    constexpr std::string_view key = "charset";
    for (std::size_t i = 0; i + key.size() < head.size(); ++i) {
        if (!SameText(head.substr(i, key.size()), key)) continue;
        i += key.size();
        while (i < head.size() && (Space(head[i]) || head[i] == '=' || head[i] == '"' || head[i] == '\'')) ++i;
        const auto from = i;
        while (i < head.size() && (Letter(head[i]) || (head[i] >= '0' && head[i] <= '9') || head[i] == '-' || head[i] == '_')) ++i;
        if (const auto page = CodePageForCharset(head.substr(from, i - from))) return page;
    }
    return 0;
}
} // namespace arken::fmt::msg::detail
