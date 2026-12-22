#include "detail.hpp"
#include <algorithm>
#include <charconv>
#include <map>

// A small Markdown reader for notebook text cells: enough structure for a word-processor
// document. Line based; every step is linear in the cell apart from fixed nesting caps.
namespace arken::fmt::ipynb::detail {
namespace {
namespace doc = arken::document::v1;
constexpr std::size_t npos = std::string_view::npos;
constexpr std::size_t maximumInlineBytes = 256 * 1024; // longer paragraphs stay one plain run
constexpr std::size_t maximumColumns = 1024;
constexpr std::size_t maximumBrackets = 256;
constexpr std::size_t maximumListDepth = 32;
constexpr int maximumQuoteDepth = 8;
using Definitions = std::map<std::string, std::string, std::less<>>;

bool Space(char c) { return c == ' ' || c == '\t' || c == '\n'; }
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool Letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool Punctuation(char c) { return c > 0x20 && c < 0x7f && !Digit(c) && !Letter(c); }
std::string_view Trim(std::string_view s) {
    while (!s.empty() && Space(s.front())) s.remove_prefix(1);
    while (!s.empty() && Space(s.back())) s.remove_suffix(1);
    return s;
}
// Link labels match without regard to case or the amount of white space.
std::string Label(std::string_view s) {
    std::string out;
    bool gap = false;
    for (const char c : Trim(s)) {
        if (Space(c)) { gap = true; continue; }
        if (gap) out.push_back(' ');
        gap = false;
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}
std::size_t RunLength(std::string_view s, std::size_t p) {
    std::size_t n = 0;
    while (p + n < s.size() && s[p + n] == s[p]) ++n;
    return n;
}

// ---- Inline text ----
class Inline {
public:
    Inline(std::string_view text, const Definitions& definitions, Counts& counts)
        : s_(text), definitions_(definitions), counts_(counts) {}

    std::vector<doc::Run> parse(Budget& budget) {
        nextTicks_.assign(s_.size() + 1, 0);
        std::map<std::size_t, std::size_t> seen; // backtick run length -> nearest start to the right
        for (std::size_t end = s_.size(); end > 0;) {
            if (s_[end - 1] != '`') { --end; continue; }
            std::size_t start = end - 1;
            while (start > 0 && s_[start - 1] == '`') --start;
            const auto it = seen.find(end - start);
            nextTicks_[start] = it == seen.end() ? 0 : it->second;
            seen[end - start] = start;
            end = start;
        }
        while (p_ < s_.size()) step();
        flush();
        emphasis(0);
        return build(budget);
    }

private:
    struct Piece { std::string text; int bold = 0, italic = 0; std::size_t link = 0; };
    struct Delimiter {
        std::size_t piece = 0, count = 0, original = 0;
        char c = '*';
        bool canOpen = false, canClose = false;
        std::size_t previous = npos, next = npos;
    };
    struct Bracket { std::size_t piece = 0, delimiters = 0, source = 0; bool image = false, active = true; };

    void flush() {
        if (text_.empty()) return;
        pieces_.push_back(Piece{std::move(text_)});
        text_.clear();
    }
    void step() {
        const char c = s_[p_];
        switch (c) {
            case '\\': return backslash();
            case '`': return code();
            case '$': return math();
            case '<': return angle();
            case '&': return entity();
            case '*': case '_': return delimiter();
            case '[': return open(false);
            case '!':
                if (p_ + 1 < s_.size() && s_[p_ + 1] == '[') { ++p_; return open(true); }
                break;
            case ']': return close();
            case '\n': return lineBreak();
            default: break;
        }
        text_.push_back(c);
        ++p_;
    }
    void lineBreak() {
        std::size_t spaces = 0;
        while (!text_.empty() && text_.back() == ' ') { text_.pop_back(); ++spaces; }
        text_.push_back(spaces >= 2 ? '\n' : ' ');
        ++p_;
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t')) ++p_;
    }
    void backslash() {
        if (s_.substr(p_).starts_with("\\begin{")) {
            const auto end = noEnvironment_ ? npos : s_.find("\\end{", p_);
            const auto stop = end == npos ? npos : s_.find('}', end);
            if (stop != npos) { text_ += s_.substr(p_, stop + 1 - p_); p_ = stop + 1; return; }
            noEnvironment_ = true;
        }
        if (p_ + 1 < s_.size() && s_[p_ + 1] == '\n') { text_.push_back('\n'); p_ += 2; return; }
        if (p_ + 1 < s_.size() && Punctuation(s_[p_ + 1])) { text_.push_back(s_[p_ + 1]); p_ += 2; return; }
        text_.push_back('\\');
        ++p_;
    }
    void code() {
        const auto length = RunLength(s_, p_);
        const auto end = nextTicks_[p_];
        if (end == 0) { text_.append(length, '`'); p_ += length; return; }
        auto body = s_.substr(p_ + length, end - p_ - length);
        if (body.size() >= 2 && Space(body.front()) && Space(body.back()) && !Trim(body).empty()) {
            body.remove_prefix(1);
            body.remove_suffix(1);
        }
        for (const char c : body) text_.push_back(c == '\n' ? ' ' : c);
        p_ = end + length;
    }
    // TeX is kept as written, delimiters included; underscores in it are not emphasis.
    void math() {
        if (p_ + 1 < s_.size() && s_[p_ + 1] == '$') {
            const auto end = noDisplay_ ? npos : s_.find("$$", p_ + 2);
            if (end == npos) { noDisplay_ = true; text_ += "$$"; p_ += 2; return; }
            text_ += s_.substr(p_, end + 2 - p_);
            p_ = end + 2;
            return;
        }
        auto end = noMath_ ? npos : p_ + 1;
        while (end != npos) {
            end = s_.find('$', end);
            if (end == npos || s_[end - 1] != '\\') break;
            ++end;
        }
        if (end == npos) noMath_ = true;
        else if (end > p_ + 1 && !Space(s_[p_ + 1]) && !Space(s_[end - 1]) && !(end + 1 < s_.size() && Digit(s_[end + 1]))) {
            for (const char c : s_.substr(p_, end + 1 - p_)) text_.push_back(c == '\n' ? ' ' : c);
            p_ = end + 1;
            return;
        }
        text_.push_back('$');
        ++p_;
    }
    void angle() {
        const auto end = s_.find_first_of("<>", p_ + 1);
        const char first = p_ + 1 < s_.size() ? s_[p_ + 1] : ' ';
        if (end == npos || s_[end] != '>' || !(Letter(first) || first == '/' || first == '!')) { text_.push_back('<'); ++p_; return; }
        const auto body = s_.substr(p_ + 1, end - p_ - 1);
        p_ = end + 1;
        const bool spaced = body.find_first_of(" \t\n") != npos;
        if (!spaced && (body.starts_with("http://") || body.starts_with("https://") || body.starts_with("mailto:") || body.starts_with("ftp://"))) {
            flush();
            pieces_.push_back(Piece{std::string(body), 0, 0, target(std::string(body))});
            return;
        }
        if (!spaced && first != '/' && body.find('@') != npos && body.find('=') == npos) {
            flush();
            pieces_.push_back(Piece{std::string(body), 0, 0, target("mailto:" + std::string(body))});
            return;
        }
        const auto name = Trim(body.back() == '/' ? body.substr(0, body.size() - 1) : body);
        if (name == "br" || name == "BR" || name == "Br") { text_.push_back('\n'); return; }
        ++counts_.htmlTags;
        text_.push_back('<');
        for (const char c : body) text_.push_back(c == '\n' ? ' ' : c);
        text_.push_back('>');
    }
    void entity() {
        static constexpr std::pair<std::string_view, std::string_view> names[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"},
            {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}, {"&nbsp;", "\xc2\xa0"}, {"&copy;", "\xc2\xa9"},
            {"&mdash;", "\xe2\x80\x94"}, {"&ndash;", "\xe2\x80\x93"}, {"&hellip;", "\xe2\x80\xa6"}, {"&rarr;", "\xe2\x86\x92"},
            {"&times;", "\xc3\x97"}, {"&middot;", "\xc2\xb7"}, {"&deg;", "\xc2\xb0"}, {"&le;", "\xe2\x89\xa4"}, {"&ge;", "\xe2\x89\xa5"}};
        for (const auto& [name, value] : names)
            if (s_.substr(p_).starts_with(name)) { text_ += value; p_ += name.size(); return; }
        // Numeric references to printable characters; anything else stays as written.
        const auto end = s_.substr(0, std::min(s_.size(), p_ + 11)).find(';', p_);
        if (end != npos && s_[p_ + 1] == '#') {
            const bool hex = s_[p_ + 2] == 'x' || s_[p_ + 2] == 'X';
            const auto digits = s_.substr(p_ + (hex ? 3 : 2), end - std::min(end, p_ + (hex ? 3 : 2)));
            std::uint32_t value = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), value, hex ? 16 : 10);
            if (parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() && value >= 0x20 && value != 0x7f &&
                !(value >= 0xd800 && value <= 0xdfff) && value < 0x110000 && (value & 0xfffe) != 0xfffe) {
                AppendUtf8(text_, value);
                p_ = end + 1;
                return;
            }
        }
        text_.push_back('&');
        ++p_;
    }
    // The neighbour of a delimiter run, reduced to white space, punctuation or a letter.
    char before(std::size_t p) const {
        if (p == 0) return ' ';
        if (p >= 2 && s_.substr(p - 2, 2) == "\xc2\xa0") return ' ';
        return p >= 3 && s_.substr(p - 3, 2) == "\xe2\x80" ? general(s_[p - 1]) : s_[p - 1];
    }
    char after(std::size_t p) const {
        if (p >= s_.size() || s_.substr(p, 2) == "\xc2\xa0") return ' ';
        return p + 2 < s_.size() && s_.substr(p, 2) == "\xe2\x80" ? general(s_[p + 2]) : s_[p];
    }
    static char general(char last) { // U+2000..U+203F: typographic spaces, dashes and quotes
        const auto c = static_cast<unsigned char>(last);
        return c <= 0x8a ? ' ' : c >= 0x90 && c <= 0xa7 ? '.' : last;
    }
    void delimiter() {
        const auto count = RunLength(s_, p_);
        const char previous = before(p_), next = after(p_ + count);
        const bool left = !Space(next) && (!Punctuation(next) || Space(previous) || Punctuation(previous));
        const bool right = !Space(previous) && (!Punctuation(previous) || Space(next) || Punctuation(next));
        const bool word = s_[p_] == '_';
        flush();
        Delimiter d;
        d.piece = pieces_.size();
        d.count = d.original = count;
        d.c = s_[p_];
        d.canOpen = left && (!word || !right || Punctuation(previous));
        d.canClose = right && (!word || !left || Punctuation(next));
        pieces_.push_back(Piece{});
        delimiters_.push_back(d);
        p_ += count;
    }
    void open(bool image) {
        flush();
        if (brackets_.size() >= maximumBrackets) { text_ += image ? "![" : "["; ++p_; return; }
        brackets_.push_back(Bracket{pieces_.size(), delimiters_.size(), p_ + 1, image, true});
        pieces_.push_back(Piece{image ? "![" : "["});
        ++p_;
    }
    void close() {
        ++p_;
        if (brackets_.empty()) { text_.push_back(']'); return; }
        const auto bracket = brackets_.back();
        brackets_.pop_back();
        std::string url;
        std::size_t end = npos;
        if (bracket.active) {
            end = destination(p_, url);
            if (end == npos && !definitions_.empty()) {
                auto label = s_.substr(bracket.source, p_ - 1 - bracket.source);
                std::size_t after = p_;
                bool whole = label.find('[') == npos; // a label holds no brackets of its own
                if (p_ < s_.size() && s_[p_] == '[') { // [text][label] or [text][]
                    const auto stop = s_.find_first_of("[]", p_ + 1);
                    if (stop != npos && s_[stop] == ']') {
                        if (stop > p_ + 1) { label = s_.substr(p_ + 1, stop - p_ - 1); whole = true; }
                        after = stop + 1;
                    }
                }
                if (whole && label.size() <= 999) {
                    const auto it = definitions_.find(Label(label));
                    if (it != definitions_.end()) { url = it->second; end = after; }
                }
            }
        }
        if (end == npos) { text_.push_back(']'); return; }
        flush();
        emphasis(bracket.delimiters);
        pieces_[bracket.piece].text.clear();
        p_ = end;
        if (bracket.image) { ++counts_.inlineImages; return; } // the alternative text stays
        const auto link = target(std::move(url));
        for (auto i = bracket.piece; i < pieces_.size(); ++i) pieces_[i].link = link;
        for (auto& outer : brackets_)
            if (!outer.image) outer.active = false;
        // Links do not nest, so inactive openers can never match: forget them.
        while (!brackets_.empty() && !brackets_.back().active) brackets_.pop_back();
    }
    std::size_t target(std::string url) {
        targets_.push_back(std::move(url));
        return targets_.size(); // 0 means no link
    }
    // "(destination "title")" at `p`: the position after it, or npos.
    std::size_t destination(std::size_t p, std::string& url) const {
        const auto space = [&] { while (p < s_.size() && Space(s_[p])) ++p; };
        if (p >= s_.size() || s_[p] != '(') return npos;
        ++p;
        space();
        if (p < s_.size() && s_[p] == '<') {
            const auto end = s_.find_first_of("<>\n", p + 1);
            if (end == npos || s_[end] != '>') return npos;
            url = s_.substr(p + 1, end - p - 1);
            p = end + 1;
        } else {
            int depth = 0;
            for (; p < s_.size() && !Space(s_[p]); ++p) {
                if (s_[p] == '\\' && p + 1 < s_.size() && Punctuation(s_[p + 1])) ++p;
                else if (s_[p] == '(') { if (++depth > 32) return npos; }
                else if (s_[p] == ')') { if (depth-- == 0) break; }
                url.push_back(s_[p]);
            }
        }
        space();
        if (p < s_.size() && (s_[p] == '"' || s_[p] == '\'')) {
            const auto end = s_.substr(0, std::min(s_.size(), p + 2048)).find(s_[p], p + 1);
            if (end == npos) return npos;
            p = end + 1;
            space();
        }
        return p < s_.size() && s_[p] == ')' ? p + 1 : npos;
    }
    // CommonMark's delimiter algorithm over the delimiters from `bottom` on.
    void emphasis(std::size_t bottom) {
        auto& d = delimiters_;
        for (std::size_t i = bottom; i < d.size(); ++i) {
            d[i].previous = i == bottom ? npos : i - 1;
            d[i].next = i + 1 < d.size() ? i + 1 : npos;
        }
        const auto remove = [&](std::size_t i) {
            if (d[i].previous != npos) d[d[i].previous].next = d[i].next;
            if (d[i].next != npos) d[d[i].next].previous = d[i].previous;
        };
        std::size_t floor[2][2][3]; // lowest opener worth trying, by character, canOpen and length
        for (auto& a : floor) for (auto& b : a) for (auto& c : b) c = bottom;
        for (std::size_t closer = bottom < d.size() ? bottom : npos; closer != npos;) {
            if (!d[closer].canClose) { closer = d[closer].next; continue; }
            auto& low = floor[d[closer].c == '_'][d[closer].canOpen][d[closer].original % 3];
            std::size_t opener = d[closer].previous;
            for (; opener != npos && opener >= low; opener = d[opener].previous) {
                if (d[opener].c != d[closer].c || !d[opener].canOpen) continue;
                const bool both = d[opener].canClose || d[closer].canOpen;
                if (!both || (d[opener].original + d[closer].original) % 3 != 0 ||
                    (d[opener].original % 3 == 0 && d[closer].original % 3 == 0)) break;
            }
            if (opener == npos || opener < low) {
                low = closer;
                const auto next = d[closer].next;
                if (!d[closer].canOpen) remove(closer);
                closer = next;
                continue;
            }
            const std::size_t used = d[opener].count >= 2 && d[closer].count >= 2 ? 2 : 1;
            auto& first = pieces_[d[opener].piece + 1];
            auto& last = pieces_[d[closer].piece];
            (used == 2 ? first.bold : first.italic) += 1;
            (used == 2 ? last.bold : last.italic) -= 1;
            d[opener].next = closer; // delimiters between the pair stay literal
            d[closer].previous = opener;
            d[opener].count -= used;
            d[closer].count -= used;
            if (d[opener].count == 0) remove(opener);
            if (d[closer].count == 0) {
                const auto next = d[closer].next;
                remove(closer);
                closer = next;
            }
        }
        for (std::size_t i = bottom; i < d.size(); ++i) pieces_[d[i].piece].text.assign(d[i].count, d[i].c);
        d.resize(bottom);
    }
    std::vector<doc::Run> build(Budget& budget) {
        std::vector<doc::Run> runs;
        int bold = 0, italic = 0;
        std::size_t previousLink = 0;
        for (auto& piece : pieces_) {
            bold += piece.bold;
            italic += piece.italic;
            if (piece.text.empty()) continue;
            if (!runs.empty() && runs.back().bold == (bold > 0) && runs.back().italic == (italic > 0) && previousLink == piece.link) {
                runs.back().text += piece.text;
                continue;
            }
            budget.bytes(sizeof(doc::Run) + (piece.link ? targets_[piece.link - 1].size() : 0));
            doc::Run run;
            run.text = std::move(piece.text);
            if (piece.link) run.link = targets_[piece.link - 1];
            run.bold = bold > 0;
            run.italic = italic > 0;
            runs.push_back(std::move(run));
            previousLink = piece.link;
        }
        return runs;
    }

    std::string_view s_;
    const Definitions& definitions_;
    Counts& counts_;
    std::size_t p_ = 0;
    std::string text_;
    std::vector<Piece> pieces_;
    std::vector<Delimiter> delimiters_;
    std::vector<Bracket> brackets_;
    std::vector<std::string> targets_;
    std::vector<std::size_t> nextTicks_;
    bool noDisplay_ = false, noMath_ = false, noEnvironment_ = false;
};

// ---- Lines and blocks ----
struct Line { std::string_view rest; std::size_t indent = 0; }; // text after the indentation, tab stops of 4
Line Measure(std::string_view line) {
    Line out;
    std::size_t i = 0;
    for (; i < line.size() && (line[i] == ' ' || line[i] == '\t'); ++i) out.indent += line[i] == '\t' ? 4 - out.indent % 4 : 1;
    out.rest = line.substr(i);
    return out;
}
// The line without its first `columns` columns of indentation.
std::string Unindent(std::string_view line, std::size_t columns) {
    if (columns == 0) return std::string(line); // tabs in code stay tabs
    const auto measured = Measure(line);
    std::string out(measured.indent > columns ? measured.indent - columns : 0, ' ');
    out += measured.rest;
    return out;
}
std::size_t FenceLength(std::string_view rest) { // opening fence, 0 when it is not one
    if (rest.empty() || (rest[0] != '`' && rest[0] != '~')) return 0;
    const auto n = RunLength(rest, 0);
    return n < 3 || (rest[0] == '`' && rest.find('`', n) != npos) ? 0 : n;
}
bool Closes(std::string_view rest, char c, std::size_t length) {
    return !rest.empty() && rest[0] == c && RunLength(rest, 0) >= length && Trim(rest.substr(RunLength(rest, 0))).empty();
}
bool Rule(std::string_view rest) {
    if (rest.empty() || (rest[0] != '-' && rest[0] != '*' && rest[0] != '_')) return false;
    std::size_t n = 0;
    for (const char c : rest) {
        if (c == rest[0]) ++n;
        else if (!Space(c)) return false;
    }
    return n >= 3;
}
std::size_t HeadingLevel(std::string_view rest) {
    if (rest.empty() || rest[0] != '#') return 0;
    const auto n = RunLength(rest, 0);
    return n <= 6 && (n == rest.size() || Space(rest[n])) ? n : 0;
}
struct Marker { std::size_t width = 0; bool ordered = false; std::string_view number; };
Marker ListMarker(std::string_view rest) {
    Marker m;
    if (rest.empty()) return m;
    std::size_t n = 0;
    if (rest[0] == '-' || rest[0] == '*' || rest[0] == '+') n = 1;
    else {
        while (n < rest.size() && n < 9 && Digit(rest[n])) ++n;
        if (n == 0 || n >= rest.size() || (rest[n] != '.' && rest[n] != ')')) return m;
        m.ordered = true;
        m.number = rest.substr(0, n);
        ++n;
    }
    if (n < rest.size() && !Space(rest[n])) return m;
    m.width = n;
    return m;
}
bool HtmlBlock(std::string_view rest) {
    if (rest.starts_with("<!--")) return true;
    if (rest.size() < 2 || rest[0] != '<') return false;
    std::string name;
    for (std::size_t i = rest[1] == '/' ? 2 : 1; i < rest.size() && name.size() < 12 && (Letter(rest[i]) || Digit(rest[i])); ++i)
        name.push_back(rest[i] >= 'A' && rest[i] <= 'Z' ? static_cast<char>(rest[i] - 'A' + 'a') : rest[i]);
    static constexpr std::string_view names[] = {"address", "article", "aside", "blockquote", "body", "center", "col", "colgroup",
        "dd", "details", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6",
        "head", "header", "hr", "html", "iframe", "img", "li", "link", "main", "nav", "ol", "p", "pre", "script", "section", "style",
        "summary", "table", "tbody", "td", "tfoot", "th", "thead", "tr", "ul", "video"};
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}
// "[label]: destination ..." as {label, destination}.
bool Definition(std::string_view rest, std::string& label, std::string& url) {
    if (rest.size() < 4 || rest[0] != '[' || rest[1] == '^') return false;
    const auto end = rest.find_first_of("[]", 1);
    if (end == npos || rest[end] != ']' || end + 1 >= rest.size() || rest[end + 1] != ':' || end > 999) return false;
    label = Label(rest.substr(1, end - 1));
    auto tail = Trim(rest.substr(end + 2));
    if (label.empty() || tail.empty()) return false;
    const auto stop = std::min(tail.find_first_of(" \t"), tail.size());
    auto target = tail.substr(0, stop);
    tail = Trim(tail.substr(stop));
    if (!tail.empty() && tail[0] != '"' && tail[0] != '\'' && tail[0] != '(') return false;
    if (target.size() >= 2 && target.front() == '<' && target.back() == '>') target = target.substr(1, target.size() - 2);
    url = target;
    return true;
}
std::vector<std::string_view> TableCells(std::string_view row) {
    row = Trim(row);
    if (row.starts_with('|')) row.remove_prefix(1);
    std::vector<std::string_view> cells;
    std::size_t start = 0, i = 0;
    bool code = false;
    const auto lastTick = row.rfind('`');
    for (; i < row.size() && cells.size() < maximumColumns; ++i) { // the rest stays in the last cell
        if (row[i] == '\\') { ++i; continue; }
        if (row[i] == '`') code = !code;
        if (row[i] != '|' || (code && lastTick != npos && lastTick > i)) continue;
        cells.push_back(Trim(row.substr(start, i - start)));
        start = i + 1;
    }
    if (start < row.size()) cells.push_back(Trim(row.substr(start)));
    return cells;
}
bool TableRule(std::string_view rest, std::size_t columns) {
    if (rest.find('-') == npos || rest.find('|') == npos || rest.find_first_not_of("|-: \t") != npos) return false;
    const auto cells = TableCells(rest);
    for (const auto cell : cells)
        if (cell.find('-') == npos) return false;
    return cells.size() == columns;
}

class Blocks {
public:
    Blocks(std::vector<doc::Block>& out, Budget& budget, Counts& counts, const Definitions& definitions, int quotes)
        : out_(out), budget_(budget), counts_(counts), definitions_(definitions), quotes_(quotes) {}

    void parse(std::string_view text) {
        for (std::size_t at = 0; at <= text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            line(text.substr(at, end - at));
            at = end + 1;
        }
        finish();
    }

private:
    enum class Open { none, text, html, indented, fence, quote, table };
    struct Item { std::size_t content = 0; }; // column where the item's text starts

    doc::BlockKind textKind() const { return quotes_ ? doc::BlockKind::block_quote : doc::BlockKind::paragraph; }
    std::vector<doc::Run> inlineRuns(std::string_view text) {
        budget_.bytes(text.size());
        if (text.size() <= maximumInlineBytes) return Inline(text, definitions_, counts_).parse(budget_);
        ++counts_.plainParagraphs;
        return plain(text);
    }
    static std::vector<doc::Run> plain(std::string_view text) {
        std::vector<doc::Run> runs(1);
        runs[0].text = text;
        return runs;
    }
    void push(doc::Block block) {
        budget_.item();
        out_.push_back(std::move(block));
    }
    void finish() {
        const auto open = open_;
        open_ = Open::none;
        if (open == Open::none) return;
        doc::Block block;
        if (open == Open::quote) {
            const auto text = std::move(text_);
            text_.clear();
            Blocks(out_, budget_, counts_, definitions_, quotes_ + 1).parse(text);
            return;
        }
        if (open == Open::table) { push(std::move(table_)); table_ = {}; return; }
        if (open == Open::text) {
            block.kind = kind_;
            block.level = level_;
            block.ordered = ordered_;
            block.runs = inlineRuns(Trim(text_));
        } else if (open == Open::html) {
            ++counts_.htmlBlocks;
            budget_.bytes(text_.size());
            block.kind = textKind();
            block.runs = plain(Trim(text_));
        } else {
            block.kind = doc::BlockKind::code_block;
            block.language = std::move(language_);
            language_.clear();
            if (open == Open::indented) while (!text_.empty() && Space(text_.back())) text_.pop_back();
            else if (!text_.empty()) text_.pop_back(); // the line break before the closing fence
            budget_.bytes(text_.size());
            block.runs = plain(text_);
        }
        text_.clear();
        if (block.runs.empty() || block.runs[0].text.empty()) return;
        push(std::move(block));
    }
    void startText(doc::BlockKind kind, std::string_view rest) {
        open_ = Open::text;
        kind_ = kind;
        text_ = rest;
        lines_ = 1;
    }
    void startFence(std::string_view rest, std::size_t indent, std::size_t base) {
        open_ = Open::fence;
        fence_ = rest[0];
        fenceLength_ = FenceLength(rest);
        fenceIndent_ = indent;
        fenceBase_ = base;
        auto info = Trim(rest.substr(fenceLength_));
        info = info.substr(0, std::min(info.find_first_of(" \t,"), info.size()));
        if (info.size() >= 2 && info.front() == '{' && info.back() == '}') info = info.substr(1, info.size() - 2);
        if (info.starts_with('.')) info.remove_prefix(1);
        language_ = info.size() <= 64 ? info : std::string_view{};
    }
    static bool starts(std::string_view rest) { // may interrupt a paragraph
        if (HeadingLevel(rest) || FenceLength(rest) || Rule(rest) || rest[0] == '>' || HtmlBlock(rest)) return true;
        const auto marker = ListMarker(rest);
        return marker.width && marker.width < rest.size() && (!marker.ordered || marker.number == "1");
    }
    void line(std::string_view raw) {
        const auto measured = Measure(raw);
        const auto rest = measured.rest;
        const auto indent = measured.indent;
        const bool blank = rest.empty();
        if (open_ == Open::fence) {
            if (blank || indent >= fenceBase_) {
                if (indent < fenceBase_ + 4 && Closes(rest, fence_, fenceLength_)) return finish();
                text_ += Unindent(raw, fenceIndent_);
                text_.push_back('\n');
                return;
            }
            finish(); // the list item holding the fence ended
        }
        if (blank) {
            if (open_ == Open::indented) text_ += Unindent(raw, indentedBase_) + "\n";
            else finish();
            return;
        }
        if (open_ == Open::indented) {
            if (indent >= indentedBase_) { text_ += Unindent(raw, indentedBase_) + "\n"; return; }
            finish();
        }
        if (open_ == Open::quote) {
            if (indent < 4 + base() && rest[0] == '>') { quoteLine(rest); return; }
            if (!quoteBlank_ && !starts(rest)) { text_ += raw; text_.push_back('\n'); return; } // lazy continuation
            finish();
        }
        if (open_ == Open::html) { text_.push_back('\n'); text_ += raw; return; }
        bool dedented = false;
        while (!items_.empty() && indent < items_.back().content) {
            if (open_ == Open::text && !starts(rest) && ListMarker(rest).width == 0) { continueText(rest); return; }
            items_.pop_back();
            dedented = true;
        }
        const auto offset = indent - base();
        if (open_ == Open::text) {
            const bool sibling = dedented && ListMarker(rest).width != 0;
            if (offset >= 4 || (!sibling && !starts(rest) && !setext(rest) && !tableStart(rest))) { continueText(rest); return; }
            if (!dedented && setext(rest)) {
                kind_ = doc::BlockKind::heading;
                level_ = rest[0] == '=' ? 1 : 2;
                finish();
                return;
            }
            if (tableStart(rest)) { beginTable(); return; }
            finish();
        }
        if (open_ == Open::table) {
            if (rest.find('|') != npos && !starts(rest)) { tableRow(rest); return; }
            finish();
        }
        if (offset >= 4) {
            open_ = Open::indented;
            indentedBase_ = base() + 4;
            text_ = Unindent(raw, indentedBase_) + "\n";
            return;
        }
        start(rest, indent);
    }
    std::size_t base() const { return items_.empty() ? 0 : items_.back().content; }
    void continueText(std::string_view rest) {
        text_.push_back('\n');
        // Two trailing spaces are a hard break and must survive; leading ones do not matter.
        text_ += rest;
        ++lines_;
    }
    bool setext(std::string_view rest) const {
        if (kind_ != textKind() || (rest[0] != '=' && rest[0] != '-')) return false;
        return Trim(rest.substr(RunLength(rest, 0))).empty();
    }
    void start(std::string_view rest, std::size_t indent) {
        level_ = 0;
        ordered_ = false;
        if (Rule(rest)) {
            doc::Block block;
            block.kind = doc::BlockKind::thematic_break;
            push(std::move(block));
            return;
        }
        if (const auto level = HeadingLevel(rest)) {
            auto title = Trim(rest.substr(level));
            const auto hashes = title.find_last_not_of('#');
            if (hashes == npos) title = {};
            else if (hashes + 1 < title.size() && Space(title[hashes])) title = Trim(title.substr(0, hashes));
            startText(doc::BlockKind::heading, title);
            level_ = static_cast<std::uint8_t>(level);
            finish();
            return;
        }
        if (FenceLength(rest)) return startFence(rest, indent, base());
        if (rest[0] == '>' && quotes_ < maximumQuoteDepth) {
            open_ = Open::quote;
            text_.clear();
            quoteLine(rest);
            return;
        }
        if (const auto marker = ListMarker(rest); marker.width) return startItem(rest, indent, marker);
        if (HtmlBlock(rest)) {
            open_ = Open::html;
            text_ = rest;
            return;
        }
        std::string label, url;
        if (rest[0] == '[' && !definitions_.empty() && Definition(rest, label, url) && definitions_.find(label) != definitions_.end()) {
            ++counts_.linkDefinitions;
            return;
        }
        startText(textKind(), rest);
    }
    void startItem(std::string_view rest, std::size_t indent, Marker marker) {
        for (;;) {
            if (items_.size() >= maximumListDepth) items_.pop_back();
            const auto after = Measure(rest.substr(marker.width));
            const bool empty = after.rest.empty();
            const auto gap = empty || after.indent > 4 ? 1 : after.indent;
            items_.push_back(Item{indent + marker.width + gap});
            countStart(marker);
            level_ = static_cast<std::uint8_t>(std::min<std::size_t>(items_.size() - 1, 8));
            ordered_ = marker.ordered;
            if (FenceLength(after.rest)) return startFence(after.rest, base(), base());
            const auto inner = ListMarker(after.rest);
            if (inner.width == 0 || inner.width >= after.rest.size() || items_.size() >= maximumListDepth) {
                startText(doc::BlockKind::list_item, after.rest);
                return;
            }
            indent += marker.width + gap;
            rest = after.rest;
            marker = inner;
        }
    }
    // The model has no list start number: count a number that renumbering would change.
    void countStart(const Marker& marker) {
        std::uint32_t value = 0;
        for (const char c : marker.number) value = value * 10 + static_cast<std::uint32_t>(c - '0');
        const bool list = !out_.empty() && out_.back().kind == doc::BlockKind::list_item;
        const auto previous = list && numbers_.size() >= items_.size() ? numbers_[items_.size() - 1] : 0;
        if (marker.ordered && value != 1 && value != previous + 1) ++counts_.listStarts;
        numbers_.resize(items_.size());
        numbers_.back() = value;
    }
    void quoteLine(std::string_view rest) {
        rest.remove_prefix(1);
        if (!rest.empty() && rest[0] == ' ') rest.remove_prefix(1);
        quoteBlank_ = Trim(rest).empty();
        text_ += rest;
        text_.push_back('\n');
    }
    bool tableStart(std::string_view rest) const {
        if (open_ != Open::text || lines_ != 1 || kind_ != textKind() || text_.find('|') == npos || rest.find('|') == npos) return false;
        const auto columns = TableCells(text_).size();
        return columns > 0 && columns <= maximumColumns && TableRule(rest, columns);
    }
    void beginTable() {
        const auto header = std::move(text_);
        text_.clear();
        open_ = Open::table;
        table_ = {};
        table_.kind = doc::BlockKind::table;
        columns_ = TableCells(header).size();
        tableRow(header);
    }
    void tableRow(std::string_view text) {
        const auto cells = TableCells(text);
        budget_.bytes(sizeof(doc::Row) + sizeof(doc::Cell) * columns_);
        doc::Row row(columns_);
        for (std::size_t i = 0; i < cells.size(); ++i) {
            // Cells beyond the header (which GitHub drops) join the last column.
            auto& cell = row[std::min(i, columns_ - 1)];
            if (i >= columns_ && !cells[i].empty()) cell.push_back(doc::Run{" | ", {}, false, false});
            std::string unescaped; // "\|" is a pipe even inside code
            for (std::size_t k = 0; k < cells[i].size(); ++k)
                if (cells[i][k] != '\\' || k + 1 >= cells[i].size() || cells[i][k + 1] != '|') unescaped.push_back(cells[i][k]);
            for (auto& run : inlineRuns(unescaped)) cell.push_back(std::move(run));
        }
        table_.rows.push_back(std::move(row));
    }

    std::vector<doc::Block>& out_;
    Budget& budget_;
    Counts& counts_;
    const Definitions& definitions_;
    int quotes_;
    Open open_ = Open::none;
    std::vector<Item> items_;
    std::string text_, language_;
    std::vector<std::uint32_t> numbers_; // last number at each list depth
    doc::BlockKind kind_ = doc::BlockKind::paragraph;
    std::uint8_t level_ = 0;
    bool ordered_ = false, quoteBlank_ = false;
    std::size_t lines_ = 0, columns_ = 0, indentedBase_ = 0;
    char fence_ = '`';
    std::size_t fenceLength_ = 0, fenceIndent_ = 0, fenceBase_ = 0;
    doc::Block table_;
};

Definitions Collect(std::string_view text, Budget& budget) {
    Definitions out;
    char fence = 0;
    std::size_t length = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        const auto line = Measure(text.substr(at, end - at));
        at = end + 1;
        if (fence) { if (Closes(line.rest, fence, length)) fence = 0; continue; }
        if (const auto n = FenceLength(line.rest)) { fence = line.rest[0]; length = n; continue; }
        std::string label, url;
        if (line.indent < 4 && Definition(line.rest, label, url) && !out.contains(label)) {
            budget.bytes(sizeof(Definitions::value_type) + 64 + label.size() + url.size()); // 64: tree node and allocator
            out.emplace(std::move(label), std::move(url));
        }
    }
    return out;
}
} // namespace

void ParseMarkdown(std::string_view source, std::vector<doc::Block>& out, Budget& budget, Counts& counts) {
    const auto definitions = Collect(source, budget);
    Blocks(out, budget, counts, definitions, 0).parse(source);
}
} // namespace arken::fmt::ipynb::detail
