#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::markupr::detail {
Builder::Builder(const Limits& limits, std::uint64_t sourceBytes)
    : limits_(limits), budget_(10'000'000 + sourceBytes * std::min<std::uint64_t>(limits.workPerByte, 1000)),
      items_(limits.maximumItems), text_(limits.maximumTextBytes), lines_(limits.maximumLines) {}
void Builder::items(std::uint64_t count) {
    if (count > items_) throw Stop{Error::item_limit};
    items_ -= count;
}
void Builder::text(std::uint64_t bytes) {
    if (bytes > text_) throw Stop{Error::text_limit};
    text_ -= bytes;
}
void Builder::hold(std::size_t lines) {
    if (lines > lines_) throw Stop{Error::line_limit};
    lines_ -= lines;
}
void Builder::put(Runs& out, sv piece, const Style& style) {
    if (piece.empty()) return;
    text(piece.size());
    work(piece.size());
    if (out.empty() || out.back().bold != style.bold || out.back().italic != style.italic || out.back().link != style.link) {
        items();
        text(style.link.size());
        doc::Run run;
        run.bold = style.bold;
        run.italic = style.italic;
        run.link = std::string(style.link);
        out.push_back(std::move(run));
    }
    out.back().text += piece;
}
void Builder::tidy(Runs& runs) {
    Runs result;
    char last = '\n'; // at the start white space is dropped
    for (auto& run : runs) {
        std::string clean;
        clean.reserve(run.text.size());
        for (const char c : run.text) {
            if (c == ' ' || c == '\t') {
                if (last == ' ' || last == '\n') continue;
                clean += ' ';
                last = ' ';
            } else if (c == '\n') {
                if (last == ' ') {
                    if (!clean.empty()) clean.pop_back();
                    else if (!result.empty()) {
                        result.back().text.pop_back();
                        if (result.back().text.empty()) result.pop_back();
                    }
                }
                if (result.empty() && clean.empty()) {
                    last = '\n';
                    continue;
                }
                clean += '\n';
                last = '\n';
            } else {
                clean += c;
                last = c;
            }
        }
        if (clean.empty()) continue;
        if (!result.empty() && result.back().bold == run.bold && result.back().italic == run.italic && result.back().link == run.link)
            result.back().text += clean;
        else {
            run.text = std::move(clean);
            result.push_back(std::move(run));
        }
    }
    while (!result.empty()) {
        auto& tail = result.back().text;
        while (!tail.empty() && space(tail.back())) tail.pop_back();
        if (!tail.empty()) break;
        result.pop_back();
    }
    runs = std::move(result);
}
Item Builder::item(const Context& context, bool ordered) {
    if (context.item) place(*context.item);
    Item result;
    result.level = context.level;
    if (result.level > 8) {
        result.level = 8;
        ++c.listLevelsClamped;
    }
    result.ordered = ordered;
    return result;
}
Context Builder::inside(Item& item, const Context& context) {
    Context inner;
    inner.item = &item;
    inner.level = context.level + 1;
    inner.depth = context.depth + 1;
    return inner;
}
void Builder::place(Item& item) {
    if (item.placed) return;
    items();
    doc::Block block;
    block.kind = Kind::list_item;
    block.level = static_cast<std::uint8_t>(item.level);
    block.ordered = item.ordered;
    item.placed = true;
    item.index = document.blocks.size();
    ++c.listItems;
    document.blocks.push_back(std::move(block));
}
void Builder::paragraph(Runs runs, const Context& context) {
    tidy(runs);
    if (runs.empty()) return;
    visible_ = true;
    if (context.item) {
        auto& item = *context.item;
        if (!item.placed) {
            place(item);
            document.blocks[item.index].runs = std::move(runs);
            return;
        }
        if (item.index + 1 == document.blocks.size()) {
            auto& target = document.blocks.back().runs;
            if (target.empty()) {
                target = std::move(runs);
                return;
            }
            ++c.itemParagraphsJoined;
            text(1);
            target.back().text += '\n';
            for (auto& run : runs) {
                auto& tail = target.back();
                if (tail.bold == run.bold && tail.italic == run.italic && tail.link == run.link) tail.text += run.text;
                else target.push_back(std::move(run));
            }
            return;
        }
    }
    items();
    doc::Block block;
    block.kind = context.quote ? Kind::block_quote : Kind::paragraph;
    ++(context.quote ? c.blockQuotes : c.paragraphs);
    block.runs = std::move(runs);
    document.blocks.push_back(std::move(block));
}
void Builder::push(doc::Block block, const Context& context) {
    if (context.item) place(*context.item);
    items();
    document.blocks.push_back(std::move(block));
}
void Builder::heading(std::size_t level, Runs runs) {
    tidy(runs);
    if (runs.empty()) return;
    visible_ = true;
    if (level > 6) {
        level = 6;
        ++c.headingLevelsClamped;
    }
    doc::Block block;
    block.kind = Kind::heading;
    block.level = static_cast<std::uint8_t>(level);
    block.runs = std::move(runs);
    ++c.headings;
    push(std::move(block), {});
}
void Builder::code(std::string code, sv language, const Context& context) {
    // Blank first and last lines carry nothing.
    std::size_t start = 0;
    for (std::size_t at = 0; at < code.size() && space(code[at]); ++at)
        if (code[at] == '\n') start = at + 1;
    std::size_t end = code.size();
    while (end > start && space(code[end - 1])) --end;
    if (end == start) return;
    code.resize(end);
    code.erase(0, start);
    text(code.size() + language.size());
    visible_ = true;
    doc::Block block;
    block.kind = Kind::code_block;
    block.language = std::string(language);
    doc::Run run;
    run.text = std::move(code);
    items();
    block.runs.push_back(std::move(run));
    ++c.codeBlocks;
    push(std::move(block), context);
}
void Builder::table(std::vector<doc::Row> rows, const Context& context) {
    bool any = false;
    for (const auto& row : rows)
        for (const auto& cell : row)
            if (!cell.empty()) any = true;
    if (!any) return;
    visible_ = true;
    doc::Block block;
    block.kind = Kind::table;
    block.rows = std::move(rows);
    ++c.tables;
    push(std::move(block), context);
}
void Builder::rule(const Context& context) {
    doc::Block block;
    block.kind = Kind::thematic_break;
    ++c.thematicBreaks;
    push(std::move(block), context);
}

void Region::trimEnd() {
    while (!lines.empty() && blank(lines.back())) {
        lines.pop_back();
        builder_.release(1);
    }
}
void Region::dedent(std::size_t from) {
    std::size_t common = npos;
    for (std::size_t i = from; i < lines.size(); ++i)
        if (!blank(lines[i])) common = std::min(common, indent(lines[i]));
    if (common == npos || !common) return;
    for (std::size_t i = from; i < lines.size(); ++i) lines[i].remove_prefix(std::min(common, lines[i].size()));
}

doc::Cell Subdocument::flatten() {
    auto& c = builder_.c;
    // The blocks do not appear as such in the document.
    c.paragraphs = counts_.paragraphs;
    c.headings = counts_.headings;
    c.listItems = counts_.listItems;
    c.tables = counts_.tables;
    c.blockQuotes = counts_.blockQuotes;
    c.codeBlocks = counts_.codeBlocks;
    c.thematicBreaks = counts_.thematicBreaks;
    auto& blocks = builder_.document.blocks;
    if (blocks.size() == 1 && blocks[0].kind == Kind::paragraph) return std::move(blocks[0].runs);
    if (!blocks.empty()) ++c.cellBlocksFlattened;
    doc::Cell out;
    std::vector<std::size_t> numbers;
    const auto append = [&](const Runs& runs) {
        for (const auto& run : runs) {
            Style style;
            style.bold = run.bold;
            style.italic = run.italic;
            style.link = run.link;
            builder_.put(out, run.text, style);
        }
    };
    for (const auto& block : blocks) {
        if (!out.empty()) builder_.put(out, "\n", {});
        if (block.kind == Kind::list_item) {
            numbers.resize(block.level + std::size_t(1), 0);
            builder_.put(out, block.ordered ? std::to_string(++numbers.back()) + ". " : "- ", {});
        } else numbers.clear();
        append(block.runs);
        for (const auto& row : block.rows) {
            for (std::size_t i = 0; i < row.size(); ++i) {
                if (i) builder_.put(out, " | ", {});
                append(row[i]);
            }
            builder_.put(out, "\n", {});
        }
    }
    if (!out.empty()) {
        auto& tail = out.back().text;
        while (!tail.empty() && tail.back() == '\n') tail.pop_back();
        if (tail.empty()) out.pop_back();
    }
    return out;
}

void Grid::row() {
    if (!rows_.empty()) finishRow();
    builder_.items();
    rows_.emplace_back();
}
void Grid::fill() {
    if (rows_.empty()) return;
    auto& row = rows_.back();
    while (row.size() < held_.size() && held_[row.size()]) {
        --held_[row.size()];
        builder_.items();
        ++builder_.c.mergedCellsExpanded;
        row.emplace_back();
    }
}
void Grid::finishRow() {
    if (rows_.empty()) return;
    auto& row = rows_.back();
    fill();
    auto last = held_.size();
    while (last > row.size() && !held_[last - 1]) --last;
    builder_.work(held_.size() - std::min(row.size(), held_.size()));
    while (row.size() < last) {
        builder_.items();
        row.emplace_back();
        fill();
    }
}
void Grid::cell(doc::Cell cell, std::size_t columns, std::size_t rows) {
    if (rows_.empty()) row();
    fill();
    auto& row = rows_.back();
    columns = std::clamp<std::size_t>(columns, 1, 1000);
    rows = std::clamp<std::size_t>(rows, 1, 65535);
    for (std::size_t i = 0; i < columns; ++i) {
        builder_.items();
        if (rows > 1) {
            if (held_.size() <= row.size()) held_.resize(row.size() + 1, 0);
            held_[row.size()] = rows - 1;
        } else if (row.size() < held_.size() && held_[row.size()]) --held_[row.size()]; // overlapping spans
        if (i) {
            ++builder_.c.mergedCellsExpanded;
            row.emplace_back();
        } else row.push_back(std::move(cell));
    }
}
std::vector<doc::Row> Grid::finish() {
    finishRow();
    std::erase_if(rows_, [](const doc::Row& row) { return row.empty(); });
    return std::move(rows_);
}

sv trimRight(sv s) noexcept {
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}
sv trim(sv s) noexcept {
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    return trimRight(s);
}
std::size_t indent(sv s) noexcept {
    std::size_t n = 0;
    while (n < s.size() && (s[n] == ' ' || s[n] == '\t')) ++n;
    return n;
}
std::string lowered(sv s) {
    std::string out(s);
    for (auto& c : out) c = lower(c);
    return out;
}
bool same(sv a, sv b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == y; });
}
bool starts(sv text, sv prefix) noexcept { return same(text.substr(0, prefix.size()), prefix); }
std::size_t findCi(sv text, sv needle, std::size_t from) noexcept {
    for (std::size_t i = from; i + needle.size() <= text.size(); ++i)
        if (lower(text[i]) == needle[0] && starts(text.substr(i), needle)) return i;
    return npos;
}
Lines split(Builder& builder, sv text) {
    Lines lines;
    std::size_t at = 0;
    while (at < text.size()) {
        auto end = text.find('\n', at);
        if (end == npos) end = text.size();
        builder.hold(1);
        lines.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return lines;
}
std::string join(Builder& builder, const Lines& lines, std::size_t from, std::size_t to, char separator) {
    std::string out;
    for (std::size_t i = from; i < to; ++i) {
        builder.work(lines[i].size() + 1);
        if (i > from) out += separator;
        out += lines[i];
    }
    return out;
}
bool allOf(sv text, char c) noexcept {
    return !text.empty() && text.find_first_not_of(c) == npos;
}
char32_t decodeAt(sv s, std::size_t at, std::size_t& length) noexcept {
    const auto byte = [&](std::size_t i) { return i < s.size() ? static_cast<unsigned char>(s[i]) : 0u; };
    const auto b = byte(at);
    if (b < 0x80) { length = 1; return b; }
    if (b < 0xE0) { length = 2; return ((b & 0x1Fu) << 6) | (byte(at + 1) & 0x3Fu); }
    if (b < 0xF0) { length = 3; return ((b & 0x0Fu) << 12) | ((byte(at + 1) & 0x3Fu) << 6) | (byte(at + 2) & 0x3Fu); }
    length = 4;
    return ((b & 0x07u) << 18) | ((byte(at + 1) & 0x3Fu) << 12) | ((byte(at + 2) & 0x3Fu) << 6) | (byte(at + 3) & 0x3Fu);
}
char32_t decodeBefore(sv s, std::size_t at) noexcept {
    if (!at) return 0;
    std::size_t start = at - 1;
    while (start && at - start < 4 && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
    std::size_t length = 0;
    return decodeAt(s, start, length);
}
namespace {
bool symbol(char32_t c) noexcept { // non-ASCII white space and punctuation
    return (c >= 0xA0 && c <= 0xBF && c != 0xAA && c != 0xB5 && c != 0xBA) || c == 0xD7 || c == 0xF7 || (c >= 0x2000 && c <= 0x206F)
        || (c >= 0x2190 && c <= 0x2BFF) || (c >= 0x3000 && c <= 0x3004) || (c >= 0x3008 && c <= 0x3020) || (c >= 0xFF01 && c <= 0xFF0F)
        || (c >= 0xFF1A && c <= 0xFF20) || c >= 0x1F000;
}
}
bool wordBefore(sv s, std::size_t at) noexcept {
    if (!at) return false;
    if (!high(s[at - 1])) return alnum(s[at - 1]);
    return !symbol(decodeBefore(s, at));
}
bool wordAt(sv s, std::size_t at) noexcept {
    if (at >= s.size()) return false;
    if (!high(s[at])) return alnum(s[at]);
    std::size_t length = 0;
    return !symbol(decodeAt(s, at, length));
}
void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}
unsigned columns(char32_t c) noexcept {
    if ((c >= 0x300 && c <= 0x36F) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x200B && c <= 0x200F)
        || (c >= 0x3099 && c <= 0x309A) || (c >= 0x0591 && c <= 0x05BD) || (c >= 0x064B && c <= 0x065F))
        return 0;
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) || (c >= 0x3041 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3)
        || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6)
        || (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD)
        || c == 0x2705 || c == 0x274C || c == 0x2728 || c == 0x231A || c == 0x231B || c == 0x26A1 || c == 0x2B50)
        return 2;
    return 1;
}
std::size_t width(sv s) noexcept {
    std::size_t total = 0;
    for (std::size_t i = 0, length = 0; i < s.size(); i += length) total += columns(decodeAt(s, i, length));
    return total;
}
std::size_t scheme(sv s, std::size_t at) noexcept {
    const char c = lower(s[at]);
    if (c != 'h' && c != 'f' && c != 'm') return 0;
    if (wordBefore(s, at)) return 0;
    const auto rest = s.substr(at);
    std::size_t length = 0;
    for (const sv candidate : {sv("https://"), sv("http://"), sv("ftp://"), sv("mailto:")})
        if (starts(rest, candidate)) length = candidate.size();
    if (!length || at + length >= s.size() || (!alnum(s[at + length]) && !high(s[at + length]) && s[at + length] != '[')) return 0;
    return length;
}
std::size_t addressEnd(sv s, std::size_t at, sv stops) noexcept {
    std::size_t end = at, open = 0, close = 0;
    for (; end < s.size(); ++end) {
        const char c = s[end];
        if (static_cast<unsigned char>(c) <= ' ' || c == '<' || c == '>' || c == '"' || c == '`' || stops.find(c) != npos) break;
        if (begins(s.substr(end), "\xC2\xA0") || begins(s.substr(end), "\xE2\x80\x8B")) break;
        open += c == '(';
        close += c == ')';
    }
    while (end > at) {
        const char c = s[end - 1];
        if (c == ')' && close > open) --close;
        else if (sv(".,;:!?'").find(c) == npos) break;
        --end;
    }
    return end;
}
bool absolute(sv target) noexcept {
    std::size_t i = 0;
    while (i < target.size() && (alnum(target[i]) || target[i] == '+' || target[i] == '-' || target[i] == '.')) ++i;
    return i > 1 && i < target.size() && target[i] == ':' && alpha(target[0]);
}
namespace {
struct Named { sv name; char32_t value; };
constexpr Named names[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"ndash", 0x2013}, {"mdash", 0x2014},
    {"hellip", 0x2026}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E},
    {"bull", 0x2022}, {"trade", 0x2122}, {"euro", 0x20AC}, {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193},
    {"harr", 0x2194}, {"lArr", 0x21D0}, {"rArr", 0x21D2}, {"hArr", 0x21D4}, {"minus", 0x2212}, {"infin", 0x221E}, {"asymp", 0x2248},
    {"ne", 0x2260}, {"le", 0x2264}, {"ge", 0x2265}, {"sum", 0x2211}, {"radic", 0x221A}, {"isin", 0x2208}, {"forall", 0x2200},
    {"exist", 0x2203}, {"cap", 0x2229}, {"cup", 0x222A}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C},
    {"zwj", 0x200D}, {"lrm", 0x200E}, {"rlm", 0x200F}, {"dagger", 0x2020}, {"Dagger", 0x2021}, {"permil", 0x2030}, {"prime", 0x2032},
    {"Prime", 0x2033}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161},
    {"hearts", 0x2665}, {"check", 0x2713}, {"lbrack", '['}, {"rbrack", ']'}, {"vert", '|'}, {"ast", '*'}, {"num", '#'}, {"lowbar", '_'}};
constexpr sv latin[] = {"nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo", "not", "shy",
    "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot", "cedil", "sup1", "ordm", "raquo", "frac14", "frac12",
    "frac34", "iquest", "Agrave", "Aacute", "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml",
    "Igrave", "Iacute", "Icirc", "Iuml", "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave",
    "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil",
    "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml", "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde",
    "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"};
constexpr sv greek[] = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu", "nu", "xi",
    "omicron", "pi", "rho", "sigmaf", "sigma", "tau", "upsilon", "phi", "chi", "psi", "omega"};
char32_t Lookup(sv name) {
    for (const auto& entry : names)
        if (entry.name == name) return entry.value;
    for (std::size_t i = 0; i < std::size(latin); ++i)
        if (latin[i] == name) return static_cast<char32_t>(0xA0 + i);
    for (std::size_t i = 0; i < std::size(greek); ++i) {
        if (greek[i] == name) return static_cast<char32_t>(0x3B1 + i);
        if (name.size() == greek[i].size() && lower(name[0]) == greek[i][0] && name.substr(1) == greek[i].substr(1) && i != 17)
            return static_cast<char32_t>(0x391 + i);
    }
    return 0;
}
}
std::size_t reference(sv s, std::size_t at, std::string& out) {
    const auto end = s.substr(at, 12).find(';');
    if (end == npos || end < 2) return 0;
    const auto name = s.substr(at + 1, end - 1);
    char32_t value = 0;
    if (name[0] == '#') {
        const bool hex = name.size() > 1 && lower(name[1]) == 'x';
        const auto digits = name.substr(hex ? 2 : 1);
        if (digits.empty()) return 0;
        for (const char c : digits) {
            const char l = lower(c);
            const unsigned d = digit(c) ? static_cast<unsigned>(c - '0') : hex && l >= 'a' && l <= 'f' ? static_cast<unsigned>(l - 'a' + 10) : 99;
            if (d == 99) return 0;
            value = value * (hex ? 16 : 10) + d;
            if (value > 0x10FFFF) return 0;
        }
        if (value < 0x20 || (value >= 0x7F && value < 0xA0) || (value >= 0xD800 && value < 0xE000)) return 0;
    } else {
        value = Lookup(name);
        if (!value) return 0;
    }
    appendUtf8(out, value);
    return end + 1;
}
std::string decoded(sv s) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto length = s[i] == '&' ? reference(s, i, out) : 0;
        if (length) i += length;
        else out += s[i++];
    }
    return out;
}
Tag tagAt(sv s, std::size_t at) noexcept {
    Tag tag;
    std::size_t i = at + 1;
    if (i < s.size() && s[i] == '/') {
        tag.closing = true;
        ++i;
    }
    const auto name = i;
    while (i < s.size() && alnum(s[i])) ++i;
    if (i == name || !alpha(s[name]) || i - name > 20) return tag;
    tag.name = s.substr(name, i - name);
    if (i < s.size() && !space(s[i]) && s[i] != '/' && s[i] != '>') return tag;
    const auto attributes = i;
    char quote = 0;
    for (; i < s.size() && i - attributes < 4096; ++i) {
        if (quote) {
            if (s[i] == quote) quote = 0;
        } else if (s[i] == '"' || s[i] == '\'') quote = s[i];
        else if (s[i] == '<') return tag;
        else if (s[i] == '>') {
            tag.selfClosing = s[i - 1] == '/';
            tag.attributes = s.substr(attributes, i - attributes);
            tag.length = i + 1 - at;
            return tag;
        }
    }
    return tag;
}
bool oneOf(sv name, std::initializer_list<sv> names) {
    return std::any_of(names.begin(), names.end(), [&](sv candidate) { return same(name, candidate); });
}
bool htmlName(sv name) {
    return oneOf(name, {"b", "strong", "i", "em", "u", "s", "del", "ins", "strike", "small", "big", "sup", "sub", "span", "div", "center", "font", "code",
        "tt", "kbd", "samp", "var", "cite", "dfn", "abbr", "q", "mark", "bdi", "bdo", "ruby", "rt", "rp", "rb", "time", "data", "wbr", "table", "tr",
        "td", "th", "caption", "tbody", "thead", "tfoot", "ul", "ol", "li", "dl", "dt", "dd", "noinclude", "onlyinclude", "references", "section", "nowiki", "includeonly",
        "poem", "ref", "translate", "languages", "tvar", "img", "a", "templatestyles", "indicator", "categorytree", "inputbox", "pre", "math", "source", "syntaxhighlight"});
}
std::string attribute(sv s, sv name) {
    for (std::size_t at = 0; (at = findCi(s, name, at)) != npos; at += name.size()) {
        if (at && !space(s[at - 1]) && s[at - 1] != ',') continue;
        auto i = at + name.size();
        while (i < s.size() && space(s[i])) ++i;
        if (i >= s.size() || s[i] != '=') continue;
        ++i;
        while (i < s.size() && space(s[i])) ++i;
        if (i >= s.size()) return {};
        if (s[i] == '"' || s[i] == '\'') {
            const auto end = s.find(s[i], i + 1);
            return std::string(s.substr(i + 1, end == npos ? npos : end - i - 1));
        }
        const auto end = s.find_first_of(" \t\n,>", i);
        return std::string(s.substr(i, end == npos ? npos : end - i));
    }
    return {};
}
bool separates(sv name) {
    return oneOf(name, {"td", "th", "tr", "caption", "li", "dt", "dd", "p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote"});
}
std::string imageText(const Tag& tag) {
    auto text = attribute(tag.attributes, "alt");
    if (text.empty()) text = attribute(tag.attributes, "src");
    std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) < ' ' && c != '\n'; }); // private marks of the readers
    return decoded(text);
}
std::size_t number(sv s, std::size_t fallback, std::size_t maximum) noexcept {
    s = trim(s);
    std::size_t value = 0, i = 0;
    for (; i < s.size() && digit(s[i]); ++i) value = std::min(value * 10 + static_cast<std::size_t>(s[i] - '0'), maximum);
    return i ? value : fallback;
}
std::vector<std::vector<std::string>> csv(Builder& builder, sv s, char separator) {
    std::vector<std::vector<std::string>> rows;
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '\n') {
            ++i;
            continue;
        }
        rows.emplace_back();
        for (;;) {
            builder.items();
            while (i < s.size() && s[i] == ' ') ++i;
            std::string value;
            if (i < s.size() && s[i] == '"') {
                for (++i; i < s.size(); ++i) {
                    if (s[i] != '"') value += s[i];
                    else if (i + 1 < s.size() && s[i + 1] == '"') value += s[++i];
                    else break;
                }
                i += i < s.size();
            }
            while (i < s.size() && s[i] != separator && s[i] != '\n') value += s[i++];
            builder.work(value.size() + 1);
            rows.back().push_back(std::move(value));
            if (i >= s.size() || s[i] == '\n') break;
            ++i;
        }
        ++i;
    }
    return rows;
}
} // namespace arken::fmt::markupr::detail
