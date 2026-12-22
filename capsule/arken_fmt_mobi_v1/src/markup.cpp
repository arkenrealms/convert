#include "detail.hpp"
#include <array>
#include <optional>

// A tolerant, single-pass reader for the HTML-like markup of Mobipocket books and the
// XHTML of KF8. It never builds a tree: a bounded stack of open block containers decides
// what kind of block the pending text becomes; bold, italic and links are counters, so
// misnested inline tags behave. Every lookahead is amortised linear in the text.
namespace arken::fmt::mobi::detail {
namespace {
namespace document = arken::document::v1;
using document::BlockKind;
struct Entity { std::string_view name; std::uint32_t value; };
constexpr Entity entities[] = {
#include "entities.inc"
};
bool Alnum(char c) { return (c >= '0' && c <= '9') || (Lower(c) >= 'a' && Lower(c) <= 'z'); }

// Decodes the reference at text[p] == '&'. Returns its length, or 0 when it is literal text.
std::size_t Reference(std::string_view text, std::size_t p, std::string& out, std::uint64_t* unknown) {
    std::size_t q = p + 1;
    if (q < text.size() && text[q] == '#') {
        const bool hex = ++q < text.size() && Lower(text[q]) == 'x';
        if (hex) ++q;
        const auto digits = q;
        std::uint32_t value = 0;
        for (; q < text.size(); ++q) {
            const char c = Lower(text[q]);
            const int d = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) break;
            if (value < 0x110000) value = value * (hex ? 16 : 10) + static_cast<std::uint32_t>(d);
        }
        if (q == digits) return 0;
        if (q < text.size() && text[q] == ';') ++q;
        if (value >= 0x80 && value < 0xa0) { // HTML reads these as CP1252.
            CharacterCounts ignored;
            const char byte = static_cast<char>(static_cast<unsigned char>(value));
            out += ToUtf8(std::string_view(&byte, 1), 1252, ignored);
        } else if (value == 9 || value == 10) {
            out.push_back(static_cast<char>(value));
        } else if (value != 13) {
            const bool valid = value >= 0x20 && value != 0x7f && value < 0x110000 && (value < 0xd800 || value > 0xdfff);
            AppendUtf8(out, valid ? value : 0xfffd);
        }
        return q - p;
    }
    while (q < text.size() && q - p <= 32 && Alnum(text[q])) ++q;
    const auto name = text.substr(p + 1, q - p - 1);
    if (name.empty() || q >= text.size() || text[q] != ';') return 0;
    const auto* found = std::lower_bound(std::begin(entities), std::end(entities), name, [](const Entity& e, std::string_view n) { return e.name < n; });
    if (found == std::end(entities) || found->name != name) {
        if (unknown) ++*unknown;
        return 0;
    }
    AppendUtf8(out, found->value);
    return q + 1 - p;
}
void Decode(std::string_view text, std::string& out, std::uint64_t* unknown) {
    for (std::size_t p = 0; p < text.size();) {
        const auto amp = std::min(text.find('&', p), text.size());
        out.append(text.substr(p, amp - p));
        p = amp;
        if (p == text.size()) break;
        const auto length = Reference(text, p, out, unknown);
        if (!length) out.push_back('&');
        p += length ? length : 1;
    }
}
// No-break spaces are kept in text, but a block made only of them is layout, not content.
bool HasText(std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (Space(text[i])) continue;
        if (text.substr(i, 2) == "\xc2\xa0") { ++i; continue; }
        return true;
    }
    return false;
}
bool HasText(const std::vector<document::Run>& runs) {
    return std::any_of(runs.begin(), runs.end(), [](const document::Run& run) { return HasText(run.text); });
}
bool ExternalLink(std::string_view url) {
    for (const std::string_view scheme : {"http://", "https://", "mailto:"})
        if (url.size() > scheme.size() && EqualsNoCase(url.substr(0, scheme.size()), scheme)) return true;
    return false;
}
constexpr std::size_t npos = std::string_view::npos;
constexpr std::size_t maximumLinkBytes = 8192;
}

std::string DecodeReferences(std::string_view text) {
    std::string out;
    Decode(text, out, nullptr);
    return out;
}
std::string CollapseSpace(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (!Space(c)) out.push_back(c);
        else if (!out.empty() && out.back() != ' ') out.push_back(' ');
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

void ModelWriter::Charge(std::uint64_t bytes) {
    if (bytes > limits_.maximumModelBytes - used_) Fail(Error::text_limit);
    used_ += bytes;
}
void ModelWriter::ChargeItems(std::uint64_t items) {
    if (items > limits_.maximumItems - items_) Fail(Error::item_limit);
    items_ += items;
}
void ModelWriter::Append(std::vector<Run>& runs, std::string_view text, bool bold, bool italic, const std::string& link) {
    if (text.empty()) return;
    Charge(text.size());
    if (!runs.empty() && runs.back().bold == bold && runs.back().italic == italic && runs.back().link == link) {
        runs.back().text.append(text);
        return;
    }
    Charge(sizeof(Run) * 2 + link.size());
    runs.push_back(Run{std::string(text), link, bold, italic});
}
void ModelWriter::Push(Block&& block) {
    ChargeItems(1);
    Charge(sizeof(Block) * 2);
    document_.blocks.push_back(std::move(block));
}
void ModelWriter::Rule() {
    // Leading and repeated breaks separate nothing.
    if (document_.blocks.empty() || document_.blocks.back().kind == BlockKind::thematic_break) return;
    Block block;
    block.kind = BlockKind::thematic_break;
    Push(std::move(block));
}
bool ModelWriter::HasContent() const { return !document_.blocks.empty(); }

class ModelWriter::Parser {
public:
    Parser(ModelWriter& writer, std::string_view text) : w_(writer), counts_(writer.counts_), s_(text) {}
    void Run() {
        std::size_t p = 0;
        while (p < s_.size()) {
            const auto open = std::min(s_.find('<', p), s_.size());
            Text(s_.substr(p, open - p));
            p = open;
            if (p == s_.size()) break;
            const auto after = Markup(p);
            if (after == p) {
                Text(s_.substr(p, 1)); // A stray '<'.
                ++p;
            } else {
                p = after;
            }
        }
        while (!stack_.empty()) Pop();
        Boundary();
    }

private:
    enum class Kind : std::uint8_t { list, item, quote, heading, pre, table, row, cell, innerTable, count };
    enum class TableState : std::uint8_t { none, outside, cell }; // outside: in a table but in no cell.
    struct Frame {
        Kind kind = Kind::list;
        BlockKind block = BlockKind::paragraph;
        std::uint8_t level = 0;
        bool ordered = false, inItem = false, inner = false; // inner: inside a nested table.
        bool pre = false;
        std::uint16_t lists = 0;
        TableState table = TableState::none;
    };
    struct Finder { std::size_t from = 1, result = 0; bool valid = false; };

    // First occurrence of a needle at or after `from`; a miss or a later hit is remembered.
    std::size_t Find(Finder& finder, std::string_view needle, std::size_t from) {
        if (finder.valid && finder.from <= from && (finder.result == npos || finder.result >= from)) return finder.result;
        std::size_t at = from;
        while (true) { // Case-insensitive on the letters after the first character.
            at = s_.find(needle[0], at);
            if (at == npos || EqualsNoCase(s_.substr(at, needle.size()), needle)) break;
            ++at;
        }
        finder = Finder{from, at, true};
        return at;
    }
    [[nodiscard]] Frame Top() const { return stack_.empty() ? Frame{} : stack_.back(); }

    // ---- pending text ----
    void Put(std::string_view text) {
        if (separator_) {
            separator_ = false;
            if (hasText_) w_.Append(runs_, Top().table == TableState::cell ? " " : "\n", false, false, {});
        }
        w_.Append(runs_, text, bold_ > 0, italic_ > 0, link_);
        hasText_ = hasText_ || HasText(text);
        if (!std::all_of(text.begin(), text.end(), Space)) smallest_ = std::min(smallest_, fonts_.empty() ? 3 : fonts_.back());
    }
    void Text(std::string_view raw) {
        if (raw.empty()) return;
        scratch_.clear();
        const bool pre = Top().pre;
        if (pre) {
            Decode(raw, scratch_, &counts_.unknownEntities);
            std::string_view text = scratch_;
            if (firstInPre_ && !text.empty() && text.front() == '\n') text.remove_prefix(1);
            firstInPre_ = false;
            Put(text);
            space_ = false;
            return;
        }
        // Collapse the authored white space first: a referenced space is text.
        bool space = space_ || runs_.empty() || separator_;
        std::string collapsed;
        collapsed.reserve(raw.size());
        for (const char c : raw) {
            if (!Space(c)) { collapsed.push_back(c); space = false; }
            else if (!space) { collapsed.push_back(' '); space = true; }
        }
        if (collapsed.empty()) return;
        Decode(collapsed, scratch_, &counts_.unknownEntities);
        Put(scratch_);
        space_ = collapsed.back() == ' ';
    }
    void TrimRuns() {
        while (!runs_.empty()) {
            auto& text = runs_.back().text;
            while (!text.empty() && Space(text.back())) text.pop_back();
            if (!text.empty()) return;
            runs_.pop_back();
        }
    }
    void Break() {
        if (Top().pre) { Put("\n"); firstInPre_ = false; return; }
        if (separator_ || !hasText_) return;
        if (runs_.back().text.back() == '\n') { // Two breaks in a row are how many books separate paragraphs.
            if (Top().block != BlockKind::heading) Boundary();
            return;
        }
        while (!runs_.back().text.empty() && runs_.back().text.back() == ' ') {
            runs_.back().text.pop_back();
            if (runs_.back().text.empty() && runs_.size() > 1) runs_.pop_back();
        }
        Put("\n");
        space_ = true;
    }
    // Ends the pending block. Inside an item or cell the text continues after a separator.
    void Boundary() {
        const auto top = Top();
        if (top.table == TableState::cell || (top.inItem && top.table == TableState::none)) {
            if (top.block != BlockKind::code_block) TrimRuns();
            if (hasText_) separator_ = true;
            space_ = false;
            return;
        }
        Emit();
    }
    void Emit() {
        const auto top = Top();
        const auto kind = top.table != TableState::none ? BlockKind::paragraph : top.inItem ? BlockKind::list_item : top.block;
        if (kind != BlockKind::code_block) TrimRuns();
        if (hasText_) {
            Block block;
            block.kind = kind;
            if (kind == BlockKind::heading) block.level = top.level;
            if (kind == BlockKind::list_item) {
                block.level = static_cast<std::uint8_t>(std::min<unsigned>(top.lists ? top.lists - 1u : 0u, 8u));
                block.ordered = top.ordered;
            }
            block.runs = std::move(runs_);
            if (top.table == TableState::none) FontHeading(block);
            w_.Push(std::move(block));
        }
        runs_.clear();
        hasText_ = false;
        smallest_ = 7;
        separator_ = false;
        space_ = false;
    }

    // Books written for the first Kindles have no h1..h6: converters set titles in a font
    // of size 5 to 7 (3 is the body size). A short block entirely in such a font is a heading.
    void FontHeading(Block& block) {
        if ((block.kind != BlockKind::paragraph && block.kind != BlockKind::block_quote) || smallest_ < 5) return;
        std::size_t bytes = 0;
        for (const auto& run : block.runs) {
            bytes += run.text.size();
            if (bytes > 200 || run.text.find('\n') != npos) return;
        }
        block.kind = BlockKind::heading;
        block.level = smallest_ == 5 ? 2 : 1;
        ++counts_.fontHeadings;
    }
    void OpenFont() {
        int size = fonts_.empty() ? 3 : fonts_.back();
        if (const auto value = Attribute("size"); value && !value->empty()) {
            const char sign = value->front();
            const auto digits = sign == '+' || sign == '-' ? value->substr(1) : *value;
            if (!digits.empty() && digits.front() >= '0' && digits.front() <= '9') {
                const int n = digits.front() - '0';
                size = std::clamp(sign == '+' ? 3 + n : sign == '-' ? 3 - n : n, 1, 7);
            }
        }
        if (fonts_.size() < 1024) fonts_.push_back(size);
        else ++unmatchedFonts_;
    }
    void CloseFont() {
        if (unmatchedFonts_) --unmatchedFonts_;
        else if (!fonts_.empty()) fonts_.pop_back();
    }

    // ---- containers ----
    void PushFrame(Kind kind, const Frame& frame) {
        if (stack_.size() >= w_.limits_.maximumNesting) Fail(Error::nesting_limit);
        stack_.push_back(frame);
        stack_.back().kind = kind;
        ++open_[static_cast<std::size_t>(kind)];
    }
    void Pop() {
        const auto kind = stack_.back().kind;
        if (kind == Kind::cell) {
            TrimRuns();
            rows_.back().push_back(std::move(runs_));
            runs_.clear();
            hasText_ = separator_ = space_ = false;
        } else if (kind == Kind::item) {
            // A nested item belongs to a cell or ends its own block.
            if (Top().table == TableState::cell) Boundary();
            else Emit();
        } else {
            Boundary();
        }
        --open_[static_cast<std::size_t>(kind)];
        stack_.pop_back();
        if (kind == Kind::table) EndTable();
    }
    void EndTable() {
        bool text = false;
        for (const auto& row : rows_)
            for (const auto& cell : row) text = text || HasText(cell);
        std::erase_if(rows_, [](const document::Row& row) { return row.empty(); });
        if (text) {
            Block block;
            block.kind = BlockKind::table;
            block.rows = std::move(rows_);
            w_.Push(std::move(block));
        }
        rows_.clear();
    }
    [[nodiscard]] std::uint32_t Open(Kind kind) const { return open_[static_cast<std::size_t>(kind)]; }
    // Closes up to and including the nearest open container of a kind, but never leaves
    // the cell or table that encloses the tag.
    bool Close(Kind kind) {
        if (!Open(kind)) return false;
        const bool tabular = kind == Kind::table || kind == Kind::row || kind == Kind::cell || kind == Kind::innerTable;
        std::size_t at = stack_.size();
        while (at > 0) {
            const auto k = stack_[at - 1].kind;
            if (k == kind) break;
            if (!tabular && (k == Kind::cell || k == Kind::innerTable || k == Kind::table)) return false;
            if (tabular && k == Kind::innerTable && kind != Kind::table) return false;
            --at;
        }
        if (at == 0) return false;
        while (stack_.size() >= at) Pop();
        return true;
    }
    void OpenList(bool ordered) {
        // An item's own text comes first; its nested items are blocks of their own.
        if (Top().table == TableState::none && Top().inItem) Emit();
        else Boundary();
        auto frame = Top();
        frame.ordered = ordered;
        if (frame.table == TableState::none) frame.inItem = false;
        if (frame.lists < 0xffff) ++frame.lists;
        PushFrame(Kind::list, frame);
    }
    void OpenItem() {
        // An item ends the previous one of the same list.
        if (!stack_.empty() && Open(Kind::item)) {
            for (std::size_t at = stack_.size(); at > 0; --at) {
                const auto k = stack_[at - 1].kind;
                if (k == Kind::item) { Close(Kind::item); break; }
                if (k == Kind::list || k == Kind::cell || k == Kind::table || k == Kind::innerTable) break;
            }
        }
        Boundary();
        auto frame = Top();
        frame.inItem = true;
        PushFrame(Kind::item, frame);
    }
    void OpenBlock(Kind kind, BlockKind block, std::uint8_t level = 0) {
        Boundary();
        auto frame = Top();
        if (frame.table == TableState::none && !frame.inItem) { frame.block = block; frame.level = level; }
        frame.pre = frame.pre || block == BlockKind::code_block;
        PushFrame(kind, frame);
    }
    void OpenTable() {
        auto frame = Top();
        if (frame.table != TableState::none) {
            Boundary();
            ++counts_.nestedTables;
            frame.inner = true;
            PushFrame(Kind::innerTable, frame);
            return;
        }
        Emit();
        frame.table = TableState::outside;
        PushFrame(Kind::table, frame);
    }
    void OpenRow() {
        if (Top().inner || !Open(Kind::table)) { Boundary(); return; }
        Close(Kind::row);
        while (stack_.back().kind != Kind::table) Pop();
        Emit(); // Text directly inside the table goes before it.
        w_.ChargeItems(1);
        w_.Charge(sizeof(document::Row) * 2);
        rows_.emplace_back();
        PushFrame(Kind::row, Top());
    }
    void OpenCell() {
        if (Top().inner || !Open(Kind::table)) { Boundary(); return; }
        Close(Kind::cell);
        if (!Open(Kind::row)) OpenRow();
        while (stack_.back().kind != Kind::row) Pop();
        Emit();
        w_.ChargeItems(1);
        w_.Charge(sizeof(document::Cell) * 2);
        auto frame = Top();
        frame.table = TableState::cell;
        frame.block = BlockKind::paragraph;
        frame.inItem = false;
        frame.pre = false;
        PushFrame(Kind::cell, frame);
    }
    void Rule() {
        const auto top = Top();
        if (top.table != TableState::none || top.inItem) { Boundary(); return; }
        Emit();
        w_.Rule();
    }

    // ---- tags ----
    // Handles the markup at s_[p] == '<' and returns the position after it, or p when it
    // is literal text.
    std::size_t Markup(std::size_t p) {
        if (p + 1 >= s_.size()) return p;
        const char c = s_[p + 1];
        if (c == '!' || c == '?') {
            if (s_.substr(p, 4) == "<!--") {
                const auto end = Find(commentEnd_, "-->", p + 4);
                if (end != npos) return end + 3;
                ++counts_.malformedTags;
                return p + 4;
            }
            if (s_.substr(p, 9) == "<![CDATA[") {
                const auto end = Find(cdataEnd_, "]]>", p + 9);
                if (end == npos) { ++counts_.malformedTags; return p + 9; }
                std::string escaped;
                for (const char t : s_.substr(p + 9, end - p - 9)) {
                    if (t == '&') escaped += "&amp;";
                    else escaped.push_back(t);
                }
                Text(escaped);
                return end + 3;
            }
            const auto end = Find(tagEnd_, ">", p);
            return end == npos ? p : end + 1;
        }
        const bool closing = c == '/';
        std::size_t q = p + (closing ? 2 : 1);
        const auto nameAt = q;
        if (q >= s_.size() || Lower(s_[q]) < 'a' || Lower(s_[q]) > 'z') {
            if (!closing) return p;
            const auto end = Find(tagEnd_, ">", p);
            return end == npos ? p : end + 1;
        }
        while (q < s_.size() && (Alnum(s_[q]) || s_[q] == ':' || s_[q] == '-' || s_[q] == '_') && q - nameAt < 32) ++q;
        std::string name;
        for (const char t : s_.substr(nameAt, q - nameAt)) name.push_back(Lower(t));
        attributes_.clear();
        bool selfClosing = false;
        std::size_t end = Attributes(q, selfClosing);
        if (end == npos) { // Unbalanced quotes: the tag ends at the first '>'.
            const auto close = Find(tagEnd_, ">", q);
            ++counts_.malformedTags;
            if (close == npos || OpensTag(s_.substr(q, close - q))) return p;
            attributes_.clear();
            selfClosing = false;
            end = close + 1;
        }
        if (closing) { EndTag(name); return end; }
        if (const auto skipped = Skip(name, end, selfClosing); skipped != npos) return skipped;
        StartTag(name);
        if (selfClosing) EndTag(name);
        return end;
    }
    // No tag is read across the start of another one, which also keeps lookahead linear.
    static bool OpensTag(std::string_view text) {
        for (auto at = text.find('<'); at != npos; at = text.find('<', at + 1)) {
            const char c = at + 1 < text.size() ? Lower(text[at + 1]) : ' ';
            if ((c >= 'a' && c <= 'z') || c == '/' || c == '!') return true;
        }
        return false;
    }
    // Reads the attributes from q up to and including '>'; npos when a quoted value is not
    // closed properly.
    std::size_t Attributes(std::size_t q, bool& selfClosing) {
        while (true) {
            while (q < s_.size() && (Space(s_[q]) || s_[q] == '/')) { selfClosing = s_[q] == '/'; ++q; }
            if (q >= s_.size()) return npos;
            if (s_[q] == '>') return q + 1;
            selfClosing = false;
            const auto nameAt = q;
            while (q < s_.size() && !Space(s_[q]) && s_[q] != '=' && s_[q] != '>' && s_[q] != '/' && s_[q] != '<') ++q;
            if (q < s_.size() && s_[q] == '<') return npos;
            const auto name = s_.substr(nameAt, q - nameAt);
            while (q < s_.size() && Space(s_[q])) ++q;
            if (q >= s_.size() || s_[q] != '=') continue;
            ++q;
            while (q < s_.size() && Space(s_[q])) ++q;
            if (q >= s_.size()) return npos;
            std::string_view value;
            if (s_[q] == '"' || s_[q] == '\'') {
                const bool twice = s_[q] == '"';
                const auto close = Find(twice ? doubleQuote_ : singleQuote_, twice ? "\"" : "'", q + 1);
                if (close == npos) return npos;
                value = s_.substr(q + 1, close - q - 1);
                if (OpensTag(value)) return npos;
                q = close + 1;
            } else {
                const auto valueAt = q;
                while (q < s_.size() && !Space(s_[q]) && s_[q] != '>' && s_[q] != '<') ++q;
                value = s_.substr(valueAt, q - valueAt);
            }
            if (attributes_.size() < 64) attributes_.emplace_back(name, value);
        }
    }
    [[nodiscard]] std::optional<std::string_view> Attribute(std::string_view name) const {
        for (const auto& [n, value] : attributes_)
            if (EqualsNoCase(n, name)) return value;
        return std::nullopt;
    }
    // Elements whose whole content is not book text. An element that never closes is not
    // skipped (nothing may be lost to a missing end tag).
    std::size_t Skip(const std::string& name, std::size_t end, bool selfClosing) {
        struct Rule { std::string_view name, close; std::uint64_t MarkupCounts::* count; };
        static constexpr std::array<Rule, 9> rules{{{"head", "</head>", nullptr}, {"script", "</script", &MarkupCounts::scripts}, {"style", "</style", &MarkupCounts::scripts},
            {"svg", "</svg", &MarkupCounts::vector}, {"svg:svg", "</svg:svg", &MarkupCounts::vector}, {"math", "</math", &MarkupCounts::math},
            {"title", "</title", nullptr}, {"guide", "</guide", nullptr}, {"metadata", "</metadata", nullptr}}};
        for (std::size_t i = 0; i < rules.size(); ++i) {
            if (rules[i].name != name) continue;
            if (rules[i].count) ++(counts_.*rules[i].count);
            if (selfClosing) return end;
            auto stop = Find(skipEnd_[i], rules[i].close, end);
            if (i == 0) {
                const auto body = Find(body_, "<body", end);
                if (body < stop) return body;
            }
            if (stop == npos) { ++counts_.malformedTags; return end; }
            const auto close = Find(tagEnd_, ">", stop);
            return close == npos ? s_.size() : close + 1;
        }
        return npos;
    }
    static int HeadingLevel(std::string_view n) { return n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6' ? n[1] - '0' : 0; }
    static bool Block_(std::string_view n) {
        for (const std::string_view b : {"p", "div", "section", "article", "header", "footer", "main", "aside", "nav", "figure", "figcaption", "address", "center",
                 "dl", "dt", "dd", "caption", "body", "html", "form", "fieldset", "legend", "details", "summary", "hgroup", "idx:entry", "mbp:section", "mbp:frameset", "mbp:slave-frame"})
            if (n == b) return true;
        return false;
    }
    void StartTag(const std::string& n) {
        if (Block_(n)) {
            if (n == "idx:entry") ++counts_.dictionaryEntries;
            Boundary();
        } else if (n == "br") {
            Break();
        } else if (n == "b" || n == "strong") {
            ++bold_;
        } else if (n == "i" || n == "em") {
            ++italic_;
        } else if (n == "font") {
            OpenFont();
        } else if (n == "a") {
            Anchor();
        } else if (n == "img" || n == "image") {
            ++counts_.images;
        } else if (n == "mbp:pagebreak") {
            ++counts_.pageBreaks;
            Close(Kind::heading);
            Rule();
        } else if (n == "hr") {
            ++counts_.rules;
            Rule();
        } else if (const int level = HeadingLevel(n)) {
            Close(Kind::heading);
            OpenBlock(Kind::heading, BlockKind::heading, static_cast<std::uint8_t>(level));
        } else if (n == "ul" || n == "ol" || n == "menu" || n == "dir") {
            OpenList(n == "ol");
        } else if (n == "li") {
            OpenItem();
        } else if (n == "blockquote") {
            OpenBlock(Kind::quote, BlockKind::block_quote);
        } else if (n == "pre" || n == "xmp" || n == "listing") {
            OpenBlock(Kind::pre, BlockKind::code_block);
            firstInPre_ = true;
        } else if (n == "table") {
            OpenTable();
        } else if (n == "tr") {
            OpenRow();
        } else if (n == "td" || n == "th") {
            for (const std::string_view span : {"colspan", "rowspan"})
                if (const auto value = Attribute(span); value && !value->empty() && *value != "1") { ++counts_.spannedCells; break; }
            OpenCell();
        } else if (n == "video" || n == "audio" || n == "object" || n == "embed" || n == "iframe" || n == "applet") {
            ++counts_.media;
        } else if (n == "input" || n == "select" || n == "textarea" || n == "button") {
            ++counts_.formControls;
        }
    }
    void EndTag(const std::string& n) {
        if (Block_(n) || n == "tbody" || n == "thead" || n == "tfoot") {
            if (n[0] != 't') Boundary();
        } else if (n == "b" || n == "strong") {
            if (bold_) --bold_;
        } else if (n == "i" || n == "em") {
            if (italic_) --italic_;
        } else if (n == "font") {
            CloseFont();
        } else if (n == "a") {
            link_.clear();
        } else if (HeadingLevel(n)) {
            Close(Kind::heading);
        } else if (n == "ul" || n == "ol" || n == "menu" || n == "dir") {
            Close(Kind::list);
        } else if (n == "li") {
            if (!stack_.empty() && Top().inItem) Close(Kind::item);
        } else if (n == "blockquote") {
            Close(Kind::quote);
        } else if (n == "pre" || n == "xmp" || n == "listing") {
            Close(Kind::pre);
        } else if (n == "table") {
            if (Top().inner) Close(Kind::innerTable);
            else Close(Kind::table);
        } else if (n == "tr") {
            if (Top().inner) Boundary();
            else Close(Kind::row);
        } else if (n == "td" || n == "th") {
            if (Top().inner) Boundary();
            else Close(Kind::cell);
        }
    }
    void Anchor() {
        link_.clear();
        if (Attribute("filepos")) { ++counts_.internalLinks; return; }
        const auto href = Attribute("href");
        if (!href) return; // A target, not a link.
        auto url = DecodeReferences(*href);
        while (!url.empty() && Space(url.front())) url.erase(url.begin());
        while (!url.empty() && Space(url.back())) url.pop_back();
        const bool clean = std::none_of(url.begin(), url.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
        if (ExternalLink(url) && clean && url.size() <= maximumLinkBytes) link_ = std::move(url);
        else if (url.empty() || url.front() == '#' || EqualsNoCase(std::string_view(url).substr(0, 7), "kindle:") || url.find(':') == npos) ++counts_.internalLinks;
        else ++counts_.otherLinks;
    }

    ModelWriter& w_;
    MarkupCounts& counts_;
    std::string_view s_;
    std::vector<Frame> stack_;
    std::array<std::uint32_t, static_cast<std::size_t>(Kind::count)> open_{};
    std::vector<document::Run> runs_;
    std::vector<document::Row> rows_;
    std::vector<std::pair<std::string_view, std::string_view>> attributes_;
    std::string scratch_, link_;
    std::vector<int> fonts_;
    int smallest_ = 7; // Smallest font of the pending block's text.
    std::uint64_t bold_ = 0, italic_ = 0, unmatchedFonts_ = 0;
    bool hasText_ = false; // runs_ holds more than white space; kept so that no break rescans them.
    bool separator_ = false, space_ = false, firstInPre_ = false;
    Finder tagEnd_, commentEnd_, cdataEnd_, doubleQuote_, singleQuote_, body_;
    std::array<Finder, 9> skipEnd_{};
};

void ModelWriter::Markup(std::string_view text) { Parser(*this, text).Run(); }

void ModelWriter::FlattenLayoutQuotations() {
    // Some converters write every indented paragraph as a block quotation. When most of the
    // running text is "quoted", the element is layout.
    std::uint64_t quoted = 0, plain = 0, blocks = 0;
    for (const auto& block : document_.blocks) {
        if (block.kind != BlockKind::block_quote && block.kind != BlockKind::paragraph) continue;
        const bool quote = block.kind == BlockKind::block_quote;
        blocks += quote;
        for (const auto& run : block.runs) (quote ? quoted : plain) += run.text.size();
    }
    if (blocks < 8 || quoted <= plain) return;
    for (auto& block : document_.blocks)
        if (block.kind == BlockKind::block_quote) block.kind = BlockKind::paragraph;
    counts_.layoutQuotations = blocks;
}

void ModelWriter::Plain(std::string_view text) {
    // PalmDOC text has one line per paragraph, or hard-wrapped lines with blank lines
    // between paragraphs. Long average lines mean the former.
    std::uint64_t lines = 0, bytes = 0;
    const auto each = [&](const auto& visit) {
        for (std::size_t p = 0; p <= text.size();) {
            const auto end = std::min(text.find('\n', p), text.size());
            auto line = text.substr(p, end - p);
            while (!line.empty() && Space(line.back())) line.remove_suffix(1);
            visit(line);
            p = end + 1;
        }
    };
    bool blank = false, separated = false;
    each([&](std::string_view line) {
        if (line.empty()) { blank = lines > 0; return; }
        separated = separated || blank;
        ++lines;
        bytes += line.size();
    });
    const bool perLine = !separated || (lines && bytes / lines > 100);
    std::vector<Run> runs;
    const auto flush = [&] {
        if (HasText(runs)) {
            Block block;
            block.runs = std::move(runs);
            Push(std::move(block));
        }
        runs.clear();
    };
    each([&](std::string_view line) {
        if (line.empty() || perLine) flush();
        if (line.empty()) return;
        if (!runs.empty()) Append(runs, "\n", false, false, {});
        Append(runs, line, false, false, {});
    });
    flush();
}

void ModelWriter::Title(const std::string& title) {
    while (!document_.blocks.empty() && document_.blocks.back().kind == BlockKind::thematic_break) document_.blocks.pop_back();
    if (title.empty()) return;
    if (!document_.blocks.empty() && document_.blocks.front().kind == BlockKind::heading) {
        std::string first;
        for (const auto& run : document_.blocks.front().runs) first += run.text;
        if (EqualsNoCase(CollapseSpace(first), title)) return;
    }
    Block block;
    block.kind = BlockKind::heading;
    block.level = 1;
    Append(block.runs, title, false, false, {});
    ChargeItems(1);
    document_.blocks.insert(document_.blocks.begin(), std::move(block));
}
} // namespace arken::fmt::mobi::detail
