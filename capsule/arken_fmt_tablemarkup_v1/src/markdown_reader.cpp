#include "detail.hpp"
#include <array>
#include <set>

// GFM pipe tables. A line scanner follows the CommonMark block rules that decide whether a line
// can belong to a table (block quotes, list items, fenced and indented code, raw HTML blocks,
// headings, paragraphs); cells are split at unescaped pipes and their inline markup is reduced
// to plain text with the CommonMark delimiter rules. No recursion.
namespace arken::fmt::tablemarkup::detail {
namespace {
constexpr auto npos = std::string_view::npos;
constexpr std::array<std::string_view, 62> htmlBlocks{"address", "article", "aside", "base", "basefont", "blockquote", "body", "caption",
    "center", "col", "colgroup", "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer",
    "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hr", "html", "iframe", "legend", "li", "link",
    "main", "menu", "menuitem", "nav", "noframes", "ol", "optgroup", "option", "p", "param", "section", "source", "summary", "table",
    "tbody", "td", "tfoot", "th", "thead", "title", "tr", "track", "ul"};
bool Blank(char c) noexcept { return c == ' ' || c == '\t'; }
bool AlphaNumeric(char c) noexcept { return Alpha(c) || Digit(c); }
std::string_view Trim(std::string_view s) noexcept { return TrimSpace(s); }

// ---- Inline markup ----
// The end of an HTML tag, comment, processing instruction or declaration at s[at] == '<'
// (CommonMark "raw HTML"), or npos. `dead` remembers terminators known to be absent, so that a
// long run of unterminated openings stays linear.
struct Absent { bool comment = false, instruction = false, cdata = false, declaration = false; };
std::size_t InlineHtml(std::string_view s, std::size_t at, Absent& absent) noexcept {
    auto p = at + 1;
    if (p >= s.size()) return npos;
    const auto until = [&](std::string_view end, std::size_t from, bool& missing) {
        if (missing) return npos;
        const auto found = s.find(end, from);
        if (found == npos) { missing = true; return npos; }
        return found + end.size();
    };
    if (s[p] == '?') return until("?>", p + 1, absent.instruction);
    if (s[p] == '!') {
        const auto rest = s.substr(p + 1);
        if (rest.starts_with("-->") ) return p + 4;
        if (rest.starts_with("--->")) return p + 5;
        if (rest.starts_with("--")) return until("-->", p + 3, absent.comment);
        if (rest.starts_with("[CDATA[")) return until("]]>", p + 8, absent.cdata);
        if (rest.empty() || !Alpha(rest[0])) return npos;
        return until(">", p + 1, absent.declaration);
    }
    const auto skip = [&] { const auto start = p; while (p < s.size() && Space(s[p])) ++p; return p != start; };
    const bool closing = s[p] == '/';
    if (closing) ++p;
    if (p >= s.size() || !Alpha(s[p])) return npos;
    while (p < s.size() && (AlphaNumeric(s[p]) || s[p] == '-')) ++p;
    if (closing) {
        skip();
        return p < s.size() && s[p] == '>' ? p + 1 : npos;
    }
    for (;;) {
        const bool spaced = skip();
        if (p >= s.size()) return npos;
        if (s[p] == '>') return p + 1;
        if (s[p] == '/') return p + 1 < s.size() && s[p + 1] == '>' ? p + 2 : npos;
        if (!spaced || !(Alpha(s[p]) || s[p] == '_' || s[p] == ':')) return npos;
        while (p < s.size() && (AlphaNumeric(s[p]) || s[p] == '_' || s[p] == ':' || s[p] == '.' || s[p] == '-')) ++p;
        const auto afterName = p;
        skip();
        if (p >= s.size() || s[p] != '=') { p = afterName; continue; }
        ++p;
        skip();
        if (p >= s.size()) return npos;
        if (s[p] == '"' || s[p] == '\'') {
            p = s.find(s[p], p + 1);
            if (p == npos) return npos;
            ++p;
        } else {
            const auto start = p;
            while (p < s.size() && !Space(s[p]) && s[p] != '"' && s[p] != '\'' && s[p] != '=' && s[p] != '<' && s[p] != '>' && s[p] != '`') ++p;
            if (p == start) return npos;
        }
    }
}
std::size_t Autolink(std::string_view s, std::size_t at) noexcept {
    auto p = at + 1;
    if (p >= s.size() || !AlphaNumeric(s[p])) return npos;
    const auto start = p;
    if (Alpha(s[p])) {
        while (p < s.size() && p - start < 33 && (AlphaNumeric(s[p]) || s[p] == '+' || s[p] == '.' || s[p] == '-')) ++p;
        if (p - start >= 2 && p - start <= 32 && p < s.size() && s[p] == ':') {
            while (p < s.size() && static_cast<unsigned char>(s[p]) > ' ' && s[p] != '<' && s[p] != '>') ++p;
            return p < s.size() && s[p] == '>' ? p + 1 : npos;
        }
    }
    p = start;
    while (p < s.size() && (AlphaNumeric(s[p]) || std::string_view(".!#$%&'*+/=?^_`{|}~-").find(s[p]) != npos)) ++p;
    if (p >= s.size() || s[p] != '@') return npos;
    const auto domain = ++p;
    while (p < s.size() && (AlphaNumeric(s[p]) || s[p] == '.' || s[p] == '-')) ++p;
    return p > domain && p < s.size() && s[p] == '>' ? p + 1 : npos;
}
std::string Label(std::string_view s) { // reference labels match without case and with collapsed white space
    std::string out;
    for (const char c : Trim(s)) {
        if (Space(c)) { if (out.back() != ' ') out += ' '; }
        else out += Lower(c);
    }
    return out;
}
enum class Side : std::uint8_t { space, punctuation, other };
Side Classify(char32_t c) noexcept {
    if (c == 0 || c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000)
        return Side::space;
    if (c < 0x80) return Punctuation(static_cast<char>(c)) ? Side::punctuation : Side::other;
    if (c == 0xA1 || c == 0xA7 || c == 0xAB || c == 0xB6 || c == 0xB7 || c == 0xBB || c == 0xBF || (c >= 0x2010 && c <= 0x2027)
        || (c >= 0x2030 && c <= 0x205E && c != 0x2044 && c != 0x2052) || (c >= 0x2308 && c <= 0x230B) || (c >= 0x3001 && c <= 0x3003)
        || (c >= 0x3008 && c <= 0x3011) || (c >= 0x3014 && c <= 0x301F) || (c >= 0xFF01 && c <= 0xFF0F && c != 0xFF04 && c != 0xFF0B)
        || c == 0xFF1A || c == 0xFF1B || c == 0xFF1F || c == 0xFF20 || (c >= 0xFF3B && c <= 0xFF3D) || c == 0xFF3F || (c >= 0xFF5F && c <= 0xFF65))
        return Side::punctuation;
    return Side::other;
}
char32_t Scalar(std::string_view s, std::size_t at) noexcept { // valid UTF-8, `at` on a first byte
    const auto a = static_cast<unsigned char>(s[at]);
    const std::size_t length = a < 0x80 ? 1 : a < 0xE0 ? 2 : a < 0xF0 ? 3 : 4;
    char32_t c = length == 1 ? a : a & (0xFFu >> (length + 1));
    for (std::size_t i = 1; i < length && at + i < s.size(); ++i) c = c << 6 | (static_cast<unsigned char>(s[at + i]) & 63u);
    return c;
}
char32_t Before(std::string_view s, std::size_t at) noexcept {
    if (!at) return 0;
    --at;
    while (at && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) --at;
    return Scalar(s, at);
}

struct InlineCounts { std::uint64_t links = 0, images = 0, tags = 0; };
class Inline {
public:
    Inline(const ReadOptions& options, const std::set<std::string, std::less<>>& references, InlineCounts& counts)
        : options_(options), references_(references), counts_(counts) {}
    std::string run(std::string_view s) {
        s_ = s;
        nodes_.clear();
        delimiters_.clear();
        brackets_.clear();
        backticks_.clear();
        scannedBackticks_ = false;
        inactive_ = 0;
        absent_ = {};
        std::size_t p = 0;
        while (p < s.size()) p = step(p);
        emphasis(0);
        return join();
    }

private:
    struct Node {
        std::string text;
        bool fixed = false;       // written as a character reference: never trimmed
        char mark = 0;            // delimiter run of this character
        std::uint32_t length = 0; // its remaining length
        std::uint32_t original = 0;
        bool opens = false, closes = false;
    };
    struct Bracket { std::size_t node, delimiters, source; bool image, nested; };

    void text(std::string_view t) {
        if (nodes_.empty() || nodes_.back().fixed || nodes_.back().mark || nodes_.back().text == "\n") nodes_.emplace_back();
        nodes_.back().text += t;
    }
    void barrier() { nodes_.emplace_back(); } // later text must not join a node that a bracket may remove
    void lineBreak() {
        nodes_.emplace_back();
        nodes_.back().text = options_.lineBreaksAsSpaces ? " " : "\n";
        barrier();
    }
    std::size_t step(std::size_t p) {
        const char c = s_[p];
        switch (c) {
        case '\\':
            if (p + 1 < s_.size() && Punctuation(s_[p + 1])) { text(s_.substr(p + 1, 1)); return p + 2; }
            text("\\");
            return p + 1;
        case '`': return code(p);
        case '&': {
            std::string decoded;
            const auto used = DecodeReference(s_, p, References::markdown, decoded);
            if (!used) { text("&"); return p + 1; }
            nodes_.emplace_back();
            nodes_.back().text = std::move(decoded);
            nodes_.back().fixed = true;
            return p + used;
        }
        case '<': return angle(p);
        case '*': case '_': case '~': return delimiter(p);
        case '!':
            if (p + 1 < s_.size() && s_[p + 1] == '[') { open(p, true); return p + 2; }
            text("!");
            return p + 1;
        case '[': open(p, false); return p + 1;
        case ']': return close(p);
        default: {
            const auto end = std::min(s_.find_first_of("\\`&<*_~![]", p), s_.size());
            text(s_.substr(p, end - p));
            return end;
        }
        }
    }
    std::size_t code(std::size_t p) {
        auto q = p;
        while (q < s_.size() && s_[q] == '`') ++q;
        const auto length = q - p;
        if (!scannedBackticks_) { // positions of every run, by length, once
            for (auto i = p; i < s_.size();) {
                if (s_[i] != '`') { ++i; continue; }
                const auto start = i;
                while (i < s_.size() && s_[i] == '`') ++i;
                backticks_[i - start].push_back(start);
            }
            scannedBackticks_ = true;
        }
        const auto runs = backticks_.find(length);
        if (runs != backticks_.end()) {
            const auto close = std::lower_bound(runs->second.begin(), runs->second.end(), q);
            if (close != runs->second.end()) {
                auto content = s_.substr(q, *close - q);
                if (content.size() >= 2 && content.front() == ' ' && content.back() == ' ' && content.find_first_not_of(' ') != npos)
                    content = content.substr(1, content.size() - 2);
                text(content);
                return *close + length;
            }
        }
        text(s_.substr(p, length));
        return q;
    }
    std::size_t angle(std::size_t p) {
        if (const auto end = Autolink(s_, p); end != npos) {
            text(s_.substr(p + 1, end - p - 2));
            return end;
        }
        const auto end = InlineHtml(s_, p, absent_);
        if (end == npos) { text("<"); return p + 1; }
        ++counts_.tags;
        const auto name = p + 1 < s_.size() && s_[p + 1] == '/' ? p + 2 : p + 1;
        if (Alpha(s_[name])) {
            Attributes attributes;
            std::string tag;
            (void)ParseTag(s_.substr(0, end), name, tag, attributes);
            if (tag == "br") {
                lineBreak();
                --counts_.tags;
            } else if (tag == "img" && name == p + 1) {
                ++counts_.images;
                --counts_.tags;
                if (options_.imageText) text(attributes.alt);
            } else if (tag == "a" && attributes.link) {
                ++counts_.links;
            }
        }
        return end;
    }
    std::size_t delimiter(std::size_t p) {
        const char c = s_[p];
        auto q = p;
        while (q < s_.size() && s_[q] == c) ++q;
        const auto before = Classify(Before(s_, p)), after = Classify(q < s_.size() ? Scalar(s_, q) : 0);
        const bool left = after != Side::space && (after != Side::punctuation || before != Side::other);
        const bool right = before != Side::space && (before != Side::punctuation || after != Side::other);
        Node node;
        node.mark = c;
        node.length = node.original = static_cast<std::uint32_t>(q - p);
        node.opens = c == '_' ? left && (!right || before == Side::punctuation) : left;
        node.closes = c == '_' ? right && (!left || after == Side::punctuation) : right;
        if (c == '~' && q - p > 2) node.opens = node.closes = false;
        nodes_.push_back(std::move(node));
        if (nodes_.back().opens || nodes_.back().closes) delimiters_.push_back(nodes_.size() - 1);
        return q;
    }
    void open(std::size_t p, bool image) {
        nodes_.emplace_back();
        nodes_.back().text = image ? "![" : "[";
        if (!brackets_.empty()) brackets_.back().nested = true;
        brackets_.push_back({nodes_.size() - 1, delimiters_.size(), p + (image ? 2 : 1), image, false});
        barrier();
    }
    std::size_t close(std::size_t p) {
        if (brackets_.empty()) { text("]"); return p + 1; }
        const auto bracket = brackets_.back();
        brackets_.pop_back();
        const bool inactive = brackets_.size() < inactive_; // a link cannot contain another link
        inactive_ = std::min(inactive_, brackets_.size());
        if (!bracket.image && inactive) {
            text("]");
            return p + 1;
        }
        auto end = destination(p + 1);
        if (end == npos) end = reference(p, bracket);
        if (end == npos) { text("]"); return p + 1; }
        nodes_[bracket.node].text.clear();
        if (bracket.image) {
            ++counts_.images;
            if (!options_.imageText) {
                nodes_.resize(bracket.node + 1);
                delimiters_.resize(bracket.delimiters);
            }
        } else {
            ++counts_.links;
        }
        emphasis(bracket.delimiters);
        if (!bracket.image) inactive_ = brackets_.size();
        barrier();
        return end;
    }
    // (destination "title") after the closing bracket.
    [[nodiscard]] std::size_t destination(std::size_t p) const noexcept {
        if (p >= s_.size() || s_[p] != '(') return npos;
        const auto space = [&] { while (p < s_.size() && Space(s_[p])) ++p; };
        ++p;
        space();
        if (p < s_.size() && s_[p] == '<') {
            for (++p; p < s_.size() && s_[p] != '>'; ++p) {
                if (s_[p] == '<' || s_[p] == '\n') return npos;
                if (s_[p] == '\\' && p + 1 < s_.size() && Punctuation(s_[p + 1])) ++p;
            }
            if (p >= s_.size()) return npos;
            ++p;
        } else {
            for (unsigned depth = 0; p < s_.size() && static_cast<unsigned char>(s_[p]) > ' '; ++p) {
                if (s_[p] == '\\' && p + 1 < s_.size() && Punctuation(s_[p + 1])) { ++p; continue; }
                if (s_[p] == '(' && ++depth > 32) return npos;
                if (s_[p] == ')') {
                    if (!depth) break;
                    --depth;
                }
            }
        }
        const auto end = p;
        space();
        if (p > end && p < s_.size() && (s_[p] == '"' || s_[p] == '\'' || s_[p] == '(')) {
            const char close = s_[p] == '(' ? ')' : s_[p];
            for (++p; p < s_.size() && s_[p] != close; ++p) {
                if (close == ')' && s_[p] == '(') return npos;
                if (s_[p] == '\\' && p + 1 < s_.size() && Punctuation(s_[p + 1])) ++p;
            }
            if (p >= s_.size()) return npos;
            ++p;
            space();
        }
        return p < s_.size() && s_[p] == ')' ? p + 1 : npos;
    }
    // [text][label], [label][] and [label], when the document defines the label.
    [[nodiscard]] std::size_t reference(std::size_t p, const Bracket& bracket) const {
        if (references_.empty()) return npos;
        const auto defined = [&](std::size_t from, std::size_t to) {
            if (from == bracket.source && bracket.nested) return false; // a label holds no brackets
            const auto label = s_.substr(from, to - from);
            return label.size() <= 1000 && !Trim(label).empty() && references_.contains(Label(label));
        };
        if (p + 1 < s_.size() && s_[p + 1] == '[') {
            auto q = p + 2;
            while (q < s_.size() && q - p < 1003 && s_[q] != ']' && s_[q] != '[') q += s_[q] == '\\' ? 2 : 1;
            if (q < s_.size() && s_[q] == ']') {
                if (q > p + 2) return defined(p + 2, q) ? q + 1 : npos;
                return defined(bracket.source, p) ? q + 1 : npos;
            }
        }
        return defined(bracket.source, p) ? p + 1 : npos;
    }
    // The CommonMark "process emphasis" procedure over delimiters_[bottom..]: matched delimiters
    // vanish, the others stay as text.
    void emphasis(std::size_t bottom) {
        std::vector<std::size_t> openers; // indices into nodes_ of runs that may still open
        std::array<std::size_t, 24> floor{}; // per kind of closer: openers below this never match
        const auto kindOf = [](const Node& n) {
            const std::size_t base = n.mark == '*' ? 0 : n.mark == '_' ? 6 : 12 + 6 * (n.original == 2);
            return n.mark == '~' ? base : base + (n.opens ? 3 : 0) + n.original % 3;
        };
        for (auto d = bottom; d < delimiters_.size(); ++d) {
            auto& closer = nodes_[delimiters_[d]];
            while (closer.closes && closer.length) {
                const auto kind = kindOf(closer);
                auto at = openers.size();
                bool found = false;
                while (at > floor[kind]) {
                    const auto& opener = nodes_[openers[--at]];
                    if (opener.mark != closer.mark) continue;
                    if (closer.mark == '~') {
                        if (opener.length != closer.length) continue;
                    } else if ((opener.closes || closer.opens) && (opener.original + closer.original) % 3 == 0
                               && (opener.original % 3 || closer.original % 3)) {
                        continue;
                    }
                    found = true;
                    break;
                }
                if (!found) { floor[kind] = openers.size(); break; }
                auto& opener = nodes_[openers[at]];
                const auto used = closer.mark == '~' ? closer.length : opener.length >= 2 && closer.length >= 2 ? 2u : 1u;
                opener.length -= used;
                closer.length -= used;
                openers.resize(opener.length ? at + 1 : at); // runs between the pair stay literal
                for (auto& f : floor) f = std::min(f, openers.size());
            }
            if (closer.opens && closer.length) openers.push_back(delimiters_[d]);
        }
        delimiters_.resize(bottom);
    }
    std::string join() const {
        std::string out;
        std::size_t keep = 0; // bytes that trimming must not remove
        for (const auto& node : nodes_) {
            if (node.mark) out.append(node.length, node.mark);
            else if (out.empty() && !node.fixed) out += TrimLeft(node.text);
            else out += node.text;
            if (node.fixed) keep = out.size();
        }
        while (out.size() > keep && Space(out.back())) out.pop_back();
        return out;
    }
    static std::string_view TrimLeft(std::string_view s) noexcept {
        while (!s.empty() && Space(s.front())) s.remove_prefix(1);
        return s;
    }

    const ReadOptions& options_;
    const std::set<std::string, std::less<>>& references_;
    InlineCounts& counts_;
    std::string_view s_;
    std::vector<Node> nodes_;
    std::vector<std::size_t> delimiters_; // nodes_ indices of runs that can open or close
    std::vector<Bracket> brackets_;
    std::size_t inactive_ = 0; // the first this many entries of brackets_ cannot start a link any more
    std::map<std::size_t, std::vector<std::size_t>> backticks_;
    bool scannedBackticks_ = false;
    Absent absent_;
};

// ---- Rows ----
// Cells of one row: split at pipes without a backslash before them (GitHub does not look at a
// second backslash either), `\|` reduced to `|`, trimmed.
template <class Each> void SplitRow(std::string_view line, Each each) {
    line = Trim(line);
    std::size_t p = !line.empty() && line.front() == '|' ? 1 : 0;
    std::string cell;
    while (p < line.size()) {
        cell.clear();
        for (; p < line.size() && line[p] != '|'; ++p) {
            if (line[p] == '\\' && p + 1 < line.size() && line[p + 1] == '|') ++p;
            cell += line[p];
        }
        each(Trim(cell));
        ++p;
    }
}
std::size_t CountCells(std::string_view line) {
    std::size_t count = 0;
    SplitRow(line, [&](std::string_view) { ++count; });
    return count;
}
// The number of columns of a delimiter row, 0 when the line is not one.
std::size_t DelimiterRow(std::string_view line) noexcept {
    line = Trim(line);
    if (line.empty() || (line[0] != '|' && line[0] != ':' && line[0] != '-')) return 0;
    std::size_t p = line[0] == '|' ? 1 : 0, columns = 0;
    const auto space = [&] { while (p < line.size() && Space(line[p])) ++p; };
    do {
        space();
        if (p < line.size() && line[p] == ':') ++p;
        const auto start = p;
        while (p < line.size() && line[p] == '-') ++p;
        if (p == start) return 0;
        if (p < line.size() && line[p] == ':') ++p;
        space();
        ++columns;
        if (p < line.size() && line[p++] != '|') return 0;
    } while (p < line.size());
    return columns;
}

// ---- Blocks ----
struct Cursor { // a position in a line; `column` counts tabs to the next multiple of four
    std::string_view line;
    std::size_t p = 0;
    std::size_t column = 0, partial = 0; // columns left over from a partly consumed tab
    [[nodiscard]] std::size_t indent(std::size_t& next) const noexcept {
        std::size_t c = column + partial;
        next = p;
        while (next < line.size() && Blank(line[next])) c += line[next++] == '\t' ? 4 - c % 4 : 1;
        return c - column;
    }
    void advance(std::size_t columns) noexcept {
        while (columns) {
            if (partial) {
                const auto n = std::min(partial, columns);
                partial -= n;
                column += n;
                columns -= n;
                continue;
            }
            if (p >= line.size() || !Blank(line[p])) return;
            partial = line[p++] == '\t' ? 4 - column % 4 : 1;
        }
    }
    void jump(std::size_t to, std::size_t indentColumns) noexcept { column += indentColumns; p = to; partial = 0; }
};

class Scanner {
public:
    Scanner(std::string_view s, const ReadOptions& options, const Limits& limits, ReadResult& result)
        : s_(s), options_(options), limits_(limits), result_(result) {}
    void run() {
        for (std::size_t p = 0; p < s_.size();) {
            const auto end = std::min(s_.find('\n', p), s_.size());
            const auto before = tables_;
            code_ = false;
            line(s_.substr(p, end - p));
            if (!code_ && before == tables_) collectHtml(s_.substr(p, end - p));
            p = end + 1;
        }
        if (!tables_) {
            if (htmlText_.empty()) Fail(Error::no_table);
            ReadHtmlText(htmlText_, options_, limits_, result_);
            return;
        }
        result_.tablesFound = tables_;
        if (options_.tableIndex >= tables_) Fail(Error::table_not_found);
        build();
    }

private:
    struct Container { bool quote; std::size_t indent; };
    enum class Leaf : std::uint8_t { none, paragraph, fence, html, table };

    void line(std::string_view text) {
        Cursor c{text};
        std::size_t next = 0, matched = 0;
        for (; matched < containers_.size(); ++matched) {
            const auto indent = c.indent(next);
            if (containers_[matched].quote) {
                if (indent > 3 || next >= text.size() || text[next] != '>') break;
                c.jump(next + 1, indent + 1);
                if (c.p < text.size() && Blank(text[c.p])) c.advance(1);
            } else if (next < text.size()) {
                if (indent < containers_[matched].indent) break;
                c.advance(containers_[matched].indent);
            }
        }
        const bool all = matched == containers_.size();
        if (!all && leaf_ != Leaf::paragraph) leaf_ = Leaf::none;
        auto indent = c.indent(next);
        if (leaf_ == Leaf::fence) {
            code_ = true;
            auto q = next;
            while (q < text.size() && text[q] == fence_) ++q;
            if (indent <= 3 && q - next >= fenceLength_ && Trim(text.substr(q)).empty()) leaf_ = Leaf::none;
            return;
        }
        if (leaf_ == Leaf::html) {
            htmlLine_ = true;
            continueHtml(text.substr(next));
            return;
        }
        htmlLine_ = false;
        bool fresh = false; // a new container or the end of the old leaf: no lazy continuation, no table
        const auto enter = [&] {
            if (!fresh) containers_.resize(matched);
            fresh = true;
            leaf_ = Leaf::none;
        };
        for (;;) {
            indent = c.indent(next);
            const auto rest = text.substr(std::min(next, text.size()));
            if (rest.empty()) {
                if (!all && !fresh) containers_.resize(matched);
                leaf_ = Leaf::none;
                return;
            }
            const bool paragraph = leaf_ == Leaf::paragraph;
            if (indent > 3) {
                if (paragraph) break; // continuation text
                enter();
                code_ = true;
                return;
            }
            if (rest[0] == '>') {
                enter();
                push({true, 0});
                c.jump(next + 1, indent + 1);
                if (c.p < text.size() && Blank(text[c.p])) c.advance(1);
                continue;
            }
            if (heading(rest)) { enter(); return; }
            if (openFence(rest)) { enter(); leaf_ = Leaf::fence; code_ = true; return; }
            if (openHtml(rest, paragraph)) { enter(); leaf_ = Leaf::html; htmlLine_ = true; continueHtml(rest); return; }
            if (paragraph && all && setext(rest)) { leaf_ = Leaf::none; return; }
            if (thematic(rest)) { enter(); return; }
            std::size_t marker = 0;
            if (listMarker(rest, paragraph && all, marker)) {
                enter();
                Cursor after = c;
                after.jump(next + marker, indent + marker);
                std::size_t content = 0;
                auto padding = after.indent(content);
                if (content >= text.size() || padding > 4) padding = 1;
                push({false, indent + marker + padding});
                after.advance(padding);
                c = after;
                continue;
            }
            break;
        }
        const auto content = Trim(text.substr(next));
        if (leaf_ == Leaf::table && content == "|") leaf_ = Leaf::none; // no cell: the table is over
        if (leaf_ == Leaf::table) {
            if (tables_ - 1 == options_.tableIndex) rows_.push_back(content);
            if (rows_.size() > limits_.maximumRows + 1) Fail(Error::row_limit);
            return;
        }
        if (leaf_ == Leaf::paragraph && all && !fresh) {
            const auto columns = indent > 3 || visited_ ? 0 : DelimiterRow(content);
            visited_ = visited_ || columns; // GitHub looks at one delimiter row per paragraph
            if (columns && columns == CountCells(last_)) {
                leaf_ = Leaf::table;
                if (defined_ != references_.end()) references_.erase(defined_); // it was the header row
                defined_ = references_.end();
                if (tables_++ == options_.tableIndex) rows_.push_back(last_);
                return;
            }
        } else if (!all && !fresh && leaf_ != Leaf::paragraph) {
            containers_.resize(matched);
        }
        if (leaf_ != Leaf::paragraph) {
            definitions_ = true;
            visited_ = false;
        }
        defined_ = references_.end();
        definitions_ = definitions_ && definition(content); // definitions open a paragraph, one per line
        leaf_ = Leaf::paragraph;
        last_ = content;
    }
    void push(Container container) {
        if (containers_.size() >= limits_.maximumContainerDepth) Fail(Error::depth_limit);
        containers_.push_back(container);
    }
    static bool heading(std::string_view s) noexcept {
        const auto n = std::min(s.find_first_not_of('#'), s.size());
        return n >= 1 && n <= 6 && (n == s.size() || Blank(s[n]));
    }
    bool openFence(std::string_view s) noexcept {
        if (s[0] != '`' && s[0] != '~') return false;
        const auto n = std::min(s.find_first_not_of(s[0]), s.size());
        if (n < 3 || (s[0] == '`' && s.find('`', n) != npos)) return false;
        fence_ = s[0];
        fenceLength_ = n;
        return true;
    }
    static bool setext(std::string_view s) noexcept {
        if (s[0] != '=' && s[0] != '-') return false;
        const auto n = std::min(s.find_first_not_of(s[0]), s.size());
        return Trim(s.substr(n)).empty();
    }
    static bool thematic(std::string_view s) noexcept {
        if (s[0] != '*' && s[0] != '-' && s[0] != '_') return false;
        std::size_t count = 0;
        for (const char c : s) {
            if (c == s[0]) ++count;
            else if (!Space(c)) return false;
        }
        return count >= 3;
    }
    static bool listMarker(std::string_view s, bool interrupts, std::size_t& length) noexcept {
        std::size_t p = 0;
        if (s[0] == '-' || s[0] == '+' || s[0] == '*') {
            p = 1;
        } else {
            while (p < s.size() && p < 9 && Digit(s[p])) ++p;
            if (!p || p >= s.size() || (s[p] != '.' && s[p] != ')')) return false;
            if (interrupts && s.substr(0, p) != "1") return false;
            ++p;
        }
        if (p < s.size() && !Blank(s[p])) return false;
        if (interrupts && Trim(s.substr(p)).empty()) return false;
        length = p;
        return true;
    }
    // CommonMark HTML block kinds 1 to 7; sets the text that ends the block (empty: a blank line).
    bool openHtml(std::string_view s, bool paragraph) {
        if (s.size() < 2 || s[0] != '<') return false;
        blockEnd_ = {};
        for (const std::string_view name : {"script", "pre", "style", "textarea"})
            if (EqualsNoCase(s.substr(1, name.size()), name) && (s.size() == name.size() + 1 || Space(s[name.size() + 1]) || s[name.size() + 1] == '>')) {
                blockEnd_ = "</";
                return true;
            }
        if (s.starts_with("<!--")) { blockEnd_ = "-->"; return true; }
        if (s[1] == '?') { blockEnd_ = "?>"; return true; }
        if (s.starts_with("<![CDATA[")) { blockEnd_ = "]]>"; return true; }
        if (s[1] == '!' && s.size() > 2 && Alpha(s[2])) { blockEnd_ = ">"; return true; }
        const std::size_t start = s[1] == '/' ? 2 : 1;
        auto p = start;
        while (p < s.size() && AlphaNumeric(s[p])) ++p;
        if (p - start <= 12 && (p == s.size() || Space(s[p]) || s[p] == '>' || s.substr(p, 2) == "/>")) {
            const auto name = Lowered(s.substr(start, p - start));
            if (std::find(htmlBlocks.begin(), htmlBlocks.end(), name) != htmlBlocks.end()) return true;
        }
        if (paragraph || !(Alpha(s[1]) || s[1] == '/')) return false;
        Absent absent;
        const auto end = InlineHtml(s, 0, absent);
        return end != npos && Trim(s.substr(end)).empty();
    }
    void continueHtml(std::string_view s) {
        bool ends = false;
        if (blockEnd_.empty()) ends = Trim(s).empty();
        else if (blockEnd_ == "</")
            for (const std::string_view close : {"</script>", "</pre>", "</style>", "</textarea>"}) ends = ends || FindNoCase(s, close, 0) != npos;
        else ends = s.find(blockEnd_) != npos;
        if (ends) leaf_ = Leaf::none;
    }
    // What follows "[label]:": a destination and an optional title, which may go on in the next lines.
    static bool Destination(std::string_view s) noexcept {
        std::size_t p = 0;
        if (s[0] == '<') {
            p = s.find('>');
            if (p == npos) return false;
            ++p;
        } else {
            while (p < s.size() && !Space(s[p])) ++p;
        }
        if (p == s.size()) return true;
        if (!Space(s[p])) return false;
        const auto title = Trim(s.substr(p));
        const char close = title[0] == '(' ? ')' : title[0];
        if (close != ')' && close != '"' && close != '\'') return false;
        const auto end = title.find(close, 1);
        return end == npos || title.back() == close;
    }
    // [label]: destination (only the label matters here).
    bool definition(std::string_view s) {
        if (s.size() < 4 || s[0] != '[' || s[1] == '^') return false;
        std::size_t p = 1;
        while (p < s.size() && p < 1001 && s[p] != ']' && s[p] != '[') p += s[p] == '\\' ? 2 : 1;
        if (p + 2 >= s.size() || s[p] != ']' || s[p + 1] != ':' || Trim(s.substr(p + 2)).empty()) return false;
        if (!Destination(Trim(s.substr(p + 2)))) return false;
        auto label = Label(s.substr(1, p - 1));
        if (label.empty()) return false;
        const auto [at, added] = references_.insert(std::move(label));
        if (added) defined_ = at;
        return true;
    }
    // Raw HTML tables, for files that hold no pipe table: from the HTML block that opens a table
    // to the line that closes it, whatever Markdown makes of the lines between.
    void collectHtml(std::string_view text) {
        if (tables_) { htmlText_.clear(); return; }
        const auto count = [&](std::string_view tag) {
            std::uint64_t n = 0;
            for (std::size_t p = 0; (p = FindNoCase(text, tag, p)) != npos; p += tag.size()) ++n;
            return n;
        };
        const auto opened = count("<table");
        if (!htmlTables_ && (!htmlLine_ || !opened)) return;
        const auto closed = count("</table");
        htmlTables_ = htmlTables_ + opened > closed ? htmlTables_ + opened - closed : 0;
        htmlText_ += text;
        htmlText_ += '\n';
    }

    void build() {
        Budget budget(limits_);
        InlineCounts counts;
        Inline inlines(options_, references_, counts);
        const auto columns = CountCells(rows_.front());
        budget.width(columns);
        std::uint64_t excess = 0, padded = 0;
        bool blankHeader = false;
        auto& table = result_.table;
        table.columns = columns;
        for (std::size_t r = 0; r < rows_.size(); ++r) {
            std::vector<TableCell> row;
            budget.row();
            SplitRow(rows_[r], [&](std::string_view source) {
                if (row.size() >= columns) {
                    if (!source.empty()) ++excess;
                    return;
                }
                if (source.size() > limits_.maximumCellBytes) Fail(Error::cell_size_limit);
                auto value = options_.inlineMarkup ? std::string(source) : inlines.run(source);
                budget.cell(row.size() + 1, value.size());
                row.push_back(MakeCell(std::move(value), options_.inferTypes && r));
            });
            if (row.size() < columns) ++padded;
            row.resize(columns);
            if (!r && rows_.size() > 1 && std::all_of(row.begin(), row.end(), [](const TableCell& c) { return c.value.empty(); })) {
                blankHeader = true;
                continue;
            }
            table.rows.push_back(std::move(row));
        }
        auto& report = result_.report;
        report.emplace_back("table_syntax", "markdown");
        Add(report, "tables_found", tables_);
        Add(report, "table_index", options_.tableIndex);
        Add(report, "rows", table.rows.size());
        Add(report, "columns", columns);
        Add(report, "header_rows", blankHeader ? 0 : 1);
        if (blankHeader) report.emplace_back("blank_header_dropped", "true");
        AddNonZero(report, "ragged_rows", padded);
        AddNonZero(report, "excess_cells_dropped", excess);
        AddNonZero(report, "link_targets_dropped", counts.links);
        AddNonZero(report, options_.imageText ? "images_replaced_by_text" : "images_dropped", counts.images);
        AddNonZero(report, "html_tags_dropped", counts.tags);
    }

    std::string_view s_;
    const ReadOptions& options_;
    const Limits& limits_;
    ReadResult& result_;
    std::vector<Container> containers_;
    Leaf leaf_ = Leaf::none;
    bool code_ = false, htmlLine_ = false, definitions_ = false, visited_ = false;
    char fence_ = 0;
    std::size_t fenceLength_ = 0;
    std::string_view blockEnd_;
    std::string_view last_;              // the last line of the open paragraph
    std::uint64_t tables_ = 0;
    std::vector<std::string_view> rows_; // of the selected table, header first
    std::set<std::string, std::less<>> references_;
    std::set<std::string, std::less<>>::iterator defined_ = references_.end(); // added by the last line
    std::uint64_t htmlTables_ = 0;       // raw HTML tables open while collecting
    std::string htmlText_;
};
} // namespace

void ReadMarkdownText(std::string_view text, const ReadOptions& options, const Limits& limits, ReadResult& result) {
    std::string clean;
    if (text.find('\0') != npos) { // Markdown replaces NUL
        for (const char c : text) {
            if (c) clean += c;
            else clean += "\xEF\xBF\xBD";
        }
        text = clean;
    }
    Scanner(text, options, limits, result).run();
}
} // namespace arken::fmt::tablemarkup::detail
