#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::markupr::detail {
namespace {
struct Signature { sv name; std::string language; std::size_t length = 0; bool extended = false; };
// Skips "(class#id)", "{style}", "[lang]" and alignment marks.
std::size_t attributesEnd(sv s, std::size_t at, std::string* className = nullptr) {
    while (at < s.size()) {
        const char c = s[at];
        if (c == '(' || c == '{' || c == '[') {
            const char close = c == '(' ? ')' : c == '{' ? '}' : ']';
            const auto end = s.substr(at, 300).find(close);
            if (end != npos && s.substr(at, end).find('\n') == npos && (c != '(' || (end > 1 && s[at + 1] != '('))) {
                if (c == '(' && className) *className = std::string(s.substr(at + 1, end - 1));
                at += end + 1;
                continue;
            }
            if (c != '(') return at;
            ++at;
        } else if (c == ')' || c == '<' || c == '>' || c == '=') ++at;
        else return at;
    }
    return at;
}
Signature signature(sv line) {
    Signature result;
    std::size_t i = 0;
    if (begins(line, "###")) i = 3;
    else {
        while (i < line.size() && i < 9 && line[i] >= 'a' && line[i] <= 'z') ++i;
        const auto letters = line.substr(0, i);
        const auto digits = i;
        while (i < line.size() && i < 12 && digit(line[i])) ++i;
        const auto name = line.substr(0, i);
        const bool heading = letters == "h" && i == digits + 1 && line[digits] >= '1' && line[digits] <= '6';
        const bool footnote = letters == "fn" && i > digits;
        if (!heading && !footnote && name != "p" && name != "bq" && name != "bc" && name != "pre" && name != "notextile" && name != "table") return result;
    }
    const auto name = line.substr(0, i);
    std::string className;
    i = attributesEnd(line, i, &className);
    if (i >= line.size() || line[i] != '.') return result;
    ++i;
    if (i < line.size() && line[i] == '.') {
        result.extended = true;
        ++i;
    }
    if (name == "bq" && i < line.size() && line[i] == ':') i = std::min(line.find(' ', i), line.size()); // citation address
    if (i < line.size() && line[i] != ' ' && line[i] != '\n') return Signature{};
    if (begins(className, "language-")) className.erase(0, 9);
    if (const auto end = className.find_first_of("# "); end != std::string::npos) className.resize(end);
    result.name = name;
    if (className.find('\x01') == std::string::npos) result.language = className;
    result.length = std::min(i + 1, line.size());
    return result;
}
class Textile {
public:
    explicit Textile(Builder& builder) : b(builder) {}
    void read(sv source) {
        const auto text = strip(source);
        auto lines = split(b, text);
        for (auto& line : lines) {
            line = trimRight(line);
            if (line.size() > 3 && line[0] == '[' && alnum(line[1])) { // "[name]address"
                const auto end = line.find(']');
                if (end != npos && end > 1 && end + 1 < line.size() && (scheme(line, end + 1) || line[end + 1] == '/') && line.find(' ') == npos) {
                    aliases_.try_emplace(std::string(line.substr(1, end - 1)), line.substr(end + 1));
                    ++b.c.metadataDropped;
                    line = {};
                }
            }
        }
        blocks(lines);
    }

private:
    Builder& b;
    std::map<std::string, std::string, std::less<>> aliases_;
    std::vector<std::pair<std::string, std::string>> literals_; // text, "pre" or ""

    // Text with the literals its marks stand for.
    std::string expanded(sv s) {
        std::string out;
        for (std::size_t i = 0; i < s.size();) {
            if (s[i] == '\x01') {
                const auto& literal = literals_[number(s.substr(i + 1, 12), 0, literals_.size() - 1)].first;
                b.text(literal.size());
                out += literal;
                i = std::min(s.find('\x02', i), s.size() - 1) + 1;
            } else out += s[i++];
        }
        return out;
    }
    void put(Runs& out, sv text, const Style& style) {
        if (text.find('\x01') == npos && style.link.find('\x01') == npos) {
            b.put(out, text, style);
            return;
        }
        const auto address = expanded(style.link);
        auto plain = style;
        plain.link = address;
        b.put(out, expanded(text), plain);
    }
    // Comments, <pre> and <notextile> are taken out first; \x01 n \x02 stands for them.
    std::string strip(sv s) {
        std::string out;
        std::map<std::string, std::size_t, std::less<>> missing;
        const auto find = [&](const std::string& needle, std::size_t from) {
            if (const auto known = missing.find(needle); known != missing.end() && from >= known->second) return npos;
            const auto at = findCi(s, needle, from);
            b.work((at == npos ? s.size() : at) - from + 1);
            if (at == npos) missing[needle] = from;
            return at;
        };
        for (std::size_t i = 0; i < s.size();) {
            const auto open = s.find('<', i);
            b.work((open == npos ? s.size() : open) - i + 1);
            out += s.substr(i, open == npos ? npos : open - i);
            if (open == npos) break;
            i = open;
            if (begins(s.substr(i), "<!--")) {
                const auto end = find("-->", i + 4);
                if (end != npos) {
                    ++b.c.commentsDropped;
                    i = end + 3;
                    continue;
                }
            }
            const auto tag = tagAt(s, i);
            if (tag.length && !tag.closing && !tag.selfClosing && oneOf(tag.name, {"pre", "notextile"})) {
                const bool pre = same(tag.name, "pre");
                const auto end = find(pre ? "</pre>" : "</notextile>", i + tag.length);
                if (end != npos) {
                    auto inside = s.substr(i + tag.length, end - i - tag.length);
                    std::string text;
                    for (std::size_t k = 0; k < inside.size();) {
                        const auto inner = pre && inside[k] == '<' ? tagAt(inside, k) : Tag{};
                        const auto length = pre && inside[k] == '&' ? reference(inside, k, text) : 0;
                        if (length) k += length;
                        else if (inner.length && same(inner.name, "code")) k += inner.length;
                        else text += inside[k++];
                    }
                    if (!pre) ++b.c.literalConstructs;
                    b.items();
                    b.text(text.size());
                    literals_.emplace_back(std::move(text), pre ? "pre" : "");
                    out += pre ? "\n\n" : "";
                    out += '\x01' + std::to_string(literals_.size() - 1) + '\x02';
                    out += pre ? "\n\n" : "";
                    i = end + (pre ? 6 : 12);
                    continue;
                }
            }
            out += s[i++];
        }
        return out;
    }
    static bool rule(sv line) {
        if (line.size() >= 3 && (allOf(line, '-') || allOf(line, '*') || allOf(line, '_'))) return true;
        const auto tag = line.empty() || line[0] != '<' ? Tag{} : tagAt(line, 0);
        return tag.length == line.size() && same(tag.name, "hr");
    }
    static std::size_t bullet(sv line) {
        const auto t = line.substr(indent(line));
        const auto marks = std::min(t.find_first_not_of("*#"), t.size());
        if (!marks) return 0;
        auto end = marks;
        while (end < t.size() && (digit(t[end]) || t[end] == '_')) ++end; // "#5", "#_": numbering of the first item
        end = attributesEnd(t, end);
        return end < t.size() && t[end] == ' ' && t.size() > end + 1 ? marks : 0;
    }
    void blocks(const Lines& lines) {
        std::size_t i = 0;
        Item item;
        while (i < lines.size()) {
            b.work(1);
            const auto line = lines[i];
            if (blank(line)) {
                ++i;
                continue;
            }
            if (line[0] == '\x01' && line.back() == '\x02' && line.find('\x02') == line.size() - 1) {
                const auto& literal = literals_[number(line.substr(1), 0, literals_.size() - 1)];
                if (literal.second.empty()) {
                    Runs out;
                    put(out, literal.first, {});
                    b.paragraph(std::move(out), {});
                } else b.code(literal.first, {}, {});
                ++i;
                continue;
            }
            if (rule(line)) {
                b.rule({});
                ++i;
                continue;
            }
            auto head = signature(line);
            if (head.name == "table") {
                ++b.c.attributesDropped;
                const auto rest = trim(line.substr(head.length));
                if (!rest.empty() && rest[0] != '|') {
                    ++b.c.captionsKept;
                    b.paragraph(runs(rest), {});
                }
                ++i;
                continue;
            }
            if (head.length) {
                if (head.name == "bq" && line.substr(0, head.length).find(":") != npos && line.substr(0, head.length).find("{") == npos) ++b.c.attributesDropped; // address of the source
                auto end = i;
                const auto stop = [&] {
                    while (end < lines.size() && !blank(lines[end])) ++end;
                };
                stop();
                if (head.extended) {
                    for (;;) { // up to the next block with a signature
                        auto next = end;
                        while (next < lines.size() && blank(lines[next])) ++next;
                        if (next == lines.size() || signature(lines[next]).length) break;
                        end = next;
                        stop();
                    }
                }
                b.work(end - i);
                Region region(b);
                region.add(line.substr(head.length));
                for (auto k = i + 1; k < end; ++k) region.add(lines[k]);
                i = end;
                signed_(head, region.lines);
                continue;
            }
            if (const auto level = bullet(line)) {
                const auto t = line.substr(indent(line));
                Context where;
                where.level = static_cast<unsigned>(std::min<std::size_t>(level - 1, 100));
                item = b.item(where, t[level - 1] == '#');
                where.item = &item;
                auto start = level;
                while (start < t.size() && (digit(t[start]) || t[start] == '_')) ++start;
                start = attributesEnd(t, start);
                std::string text(trim(t.substr(start)));
                for (++i; i < lines.size() && !blank(lines[i]) && !bullet(lines[i]) && lines[i][0] != '|' && lines[i][0] != '\x01' && !signature(lines[i]).length; ++i) {
                    b.work(lines[i].size());
                    text += '\n';
                    text += trim(lines[i]);
                }
                b.paragraph(runs(text), where);
                b.place(item);
                continue;
            }
            if (line[0] == '|' || (attributesEnd(line, 0) > 0 && begins(line.substr(attributesEnd(line, 0)), ". |"))) {
                if (const auto end = table(lines, i); end > i) {
                    i = end;
                    continue;
                }
            }
            if (begins(line, "- ") && (line.find(" := ") != npos || line.ends_with(" :="))) { // "- term := definition"
                const auto middle = line.find(" :=");
                ++b.c.definitionsFlattened;
                b.paragraph(runs(trim(line.substr(2, middle - 2))), {});
                std::string text(trim(line.substr(middle + 3)));
                // A definition that opens with an empty line runs to "=:", over blank lines too.
                bool open = false;
                if (text.empty())
                    for (auto k = i + 1; k < lines.size() && k < i + 200 && !begins(lines[k], "- ") && !open; ++k) open = lines[k].ends_with("=:");
                for (++i; i < lines.size() && (open || (!blank(lines[i]) && !begins(lines[i], "- "))); ++i) {
                    b.work(lines[i].size() + 1);
                    if (blank(lines[i])) {
                        b.paragraph(runs(text), {});
                        text.clear();
                        continue;
                    }
                    if (!text.empty()) text += '\n';
                    text += trim(lines[i]);
                    if (open && text.ends_with("=:")) {
                        ++i;
                        break;
                    }
                }
                if (text.ends_with("=:")) text.resize(text.size() - 2);
                b.paragraph(runs(text), {});
                continue;
            }
            const auto start = i;
            for (++i; i < lines.size() && !blank(lines[i]) && !bullet(lines[i]) && lines[i][0] != '|' && !signature(lines[i]).length && !rule(lines[i]); ++i) {}
            b.paragraph(runs(join(b, lines, start, i)), {});
        }
    }
    void signed_(const Signature& head, const Lines& lines) {
        if (head.name == "###") {
            ++b.c.commentsDropped;
            return;
        }
        if (head.name == "bc" || head.name == "pre") {
            std::string text;
            const auto raw = join(b, lines, 0, lines.size());
            // Writers and most processors read references here; a bare "&" stays.
            for (std::size_t i = 0; i < raw.size();) {
                if (raw[i] == '\x01') {
                    text += literals_[number(sv(raw).substr(i + 1, 12), 0, literals_.size() - 1)].first;
                    i = raw.find('\x02', i) + 1;
                } else text += raw[i++];
            }
            b.code(std::move(text), head.name == "bc" ? sv(head.language) : sv{}, {});
            return;
        }
        if (head.name == "notextile") {
            ++b.c.literalConstructs;
            Runs out;
            put(out, join(b, lines, 0, lines.size()), {});
            b.paragraph(std::move(out), {});
            return;
        }
        Context where;
        where.quote = head.name == "bq";
        for (std::size_t i = 0; i < lines.size();) {
            auto end = i;
            while (end < lines.size() && !blank(lines[end])) ++end;
            if (end > i) {
                auto text = join(b, lines, i, end);
                if (head.name[0] == 'h') b.heading(static_cast<std::size_t>(head.name[1] - '0'), runs(text));
                else {
                    if (head.name[0] == 'f') {
                        ++b.c.footnotesKept;
                        text.insert(0, "[" + std::string(head.name.substr(2)) + "] ");
                    }
                    b.paragraph(runs(text), where);
                }
            }
            i = end + 1;
        }
    }
    std::size_t table(const Lines& lines, std::size_t i) {
        Grid grid(b);
        const auto start = i;
        while (i < lines.size() && !blank(lines[i])) {
            auto line = std::string(trim(lines[i]));
            auto from = attributesEnd(line, 0);
            if (from && begins(sv(line).substr(from), ". |")) {
                ++b.c.attributesDropped;
                line.erase(0, from + 2);
            }
            if (line.empty() || line[0] != '|') break;
            if (line.size() > 2 && (line[1] == '-' || line[1] == '^' || line[1] == '~' || line[1] == ':') && line.ends_with(".") ) { // "|^." section, "|:\1. 50|" columns
                ++b.c.attributesDropped;
                ++i;
                continue;
            }
            ++i;
            // A row runs until a line that ends with "|".
            while (line.back() != '|' && i < lines.size() && !blank(lines[i])) {
                b.work(lines[i].size());
                line += '\n';
                line += trimRight(lines[i++]);
            }
            grid.row();
            std::size_t at = 1;
            while (at < line.size()) {
                auto end = at;
                while (end < line.size() && line[end] != '|') ++end;
                b.work(end - at + 1);
                auto text = sv(line).substr(at, end - at);
                at = end + 1;
                // "_.", "\2.", "/3.", "(class).", "=." and combinations
                std::size_t k = 0, columns = 1, rows = 1;
                for (;;) {
                    if (k < text.size() && (text[k] == '_' || text[k] == '^' || text[k] == '~' || text[k] == '-')) ++k;
                    else if (k + 1 < text.size() && (text[k] == '\\' || text[k] == '/') && digit(text[k + 1])) {
                        const auto value = number(text.substr(k + 1), 1, 1000);
                        (text[k] == '\\' ? columns : rows) = value;
                        ++k;
                        while (k < text.size() && digit(text[k])) ++k;
                    } else {
                        const auto next = attributesEnd(text, k);
                        if (next == k) break;
                        k = next;
                    }
                }
                if (k && k < text.size() && text[k] == '.' && (k + 1 == text.size() || space(text[k + 1]))) text.remove_prefix(k + 1);
                else columns = rows = 1;
                auto out = runs(trim(text));
                b.tidy(out);
                grid.cell(std::move(out), columns, rows);
            }
        }
        if (i == start) return start;
        b.table(grid.finish(), {});
        return i;
    }

    Runs runs(sv text) {
        Runs out;
        State state;
        inlineInto(out, trim(text), {}, state, 0);
        return out;
    }
    struct State { unsigned bold = 0, italic = 0; }; // open HTML tags
    // Address behind `":`, without closing punctuation; `]` ends it in the bracketed form.
    std::size_t address(sv s, std::size_t at, bool bracketed) const {
        auto end = at;
        if (scheme(s, at)) end = addressEnd(s, at, bracketed ? "]|" : "|");
        else {
            while (end < s.size() && !space(s[end]) && s[end] != '"' && s[end] != '<' && s[end] != '|' && !(bracketed && s[end] == ']')) ++end;
            std::size_t open = 0, close = 0;
            for (const char c : s.substr(at, end - at)) {
                open += c == '(';
                close += c == ')';
            }
            while (end > at && (sv(".,;:!?'").find(s[end - 1]) != npos || (s[end - 1] == ')' && close > open))) {
                close -= s[end - 1] == ')';
                --end;
            }
        }
        return end;
    }
    void inlineInto(Runs& out, sv s, const Style& base, State& state, unsigned depth) {
        std::array<std::size_t, 16> missing;
        missing.fill(npos);
        std::size_t missingQuote = npos;
        const sv marks = "*_-+^~%?@";
        std::string plain;
        const auto style = [&] {
            Style current = base;
            current.bold = current.bold || state.bold;
            current.italic = current.italic || state.italic;
            return current;
        };
        const auto flush = [&] {
            put(out, plain, style());
            plain.clear();
        };
        const auto link = [&](std::size_t i, std::size_t& next, bool bracketed) { // at the opening quote
            if (i + 1 >= s.size() || space(s[i + 1]) || i >= missingQuote || !base.link.empty()) return false;
            auto end = i + 1;
            while (end < s.size() && s[end] != '"') ++end;
            b.work(end - i);
            if (end >= s.size()) {
                missingQuote = i;
                return false;
            }
            if (end == i + 1 || end + 2 >= s.size() || s[end + 1] != ':' || space(s[end + 2])) return false;
            const auto stop = address(s, end + 2, bracketed);
            b.work(stop - end);
            if (stop == end + 2 || (bracketed && (stop >= s.size() || s[stop] != ']'))) return false;
            auto text = s.substr(i + 1, end - i - 1);
            auto target = decoded(s.substr(end + 2, stop - end - 2));
            if (const auto alias = aliases_.find(target); alias != aliases_.end()) target = alias->second;
            if (text[0] == '(' && text.find(')') != npos && text.find(')') + 1 < text.size() && text.find(')') > 1) {
                ++b.c.attributesDropped;
                text.remove_prefix(text.find(')') + 1);
            }
            if (text.back() == ')') // tool tip
                if (const auto open = text.rfind('('); open != npos && open > 0 && !trim(text.substr(0, open)).empty()) {
                    ++b.c.attributesDropped;
                    text = trimRight(text.substr(0, open));
                }
            flush();
            Style inner = style();
            inner.link = target;
            ++b.c.links;
            State none;
            if (text == "$") put(out, target, inner);
            else if (depth < maximumDepth) inlineInto(out, text, inner, none, depth + 1);
            else put(out, text, inner);
            next = stop + (bracketed ? 1 : 0);
            return true;
        };
        // Formatted span at i; `closed` is the character required behind it ("]") or 0.
        const auto span = [&](std::size_t i, std::size_t& next, bool bracketed) {
            const char c = s[i];
            const auto kind = marks.find(c);
            if (kind == npos || i + 1 >= s.size()) return false;
            const bool twice = (c == '*' || c == '_' || c == '?') && s[i + 1] == c;
            if (c == '?' && !twice) return false;
            const std::size_t length = twice ? 2 : 1;
            if (i + length >= s.size() || space(s[i + length]) || s[i + length] == c || i >= missing[kind + (twice && c != '?' ? 9 : 0) + 0]) return false;
            for (auto end = i + length + 1; end + length <= s.size(); ++end) {
                b.work(1);
                if (s[end] != c || (twice && s[end + 1] != c) || space(s[end - 1])) continue;
                const auto after = end + length;
                if (bracketed ? !(after < s.size() && s[after] == ']') : wordAt(s, after) || (after < s.size() && s[after] == c)) continue;
                if (s[end - 1] == c && c != '@') continue;
                flush();
                auto content = s.substr(i + length, end - i - length);
                if (c == '%' || content[0] == '{') {
                    const auto skip = attributesEnd(content, 0);
                    if (skip && skip < content.size()) {
                        ++b.c.attributesDropped;
                        content.remove_prefix(skip);
                    }
                }
                Style inner = style();
                if (c == '*') inner.bold = true;
                else if (c == '_') inner.italic = true;
                else if (c == '@') ++b.c.inlineCodeFlattened;
                else ++b.c.stylesDropped;
                State none;
                if (c == '@' || depth >= maximumDepth) put(out, content, inner);
                else inlineInto(out, content, inner, none, depth + 1);
                next = after + (bracketed ? 1 : 0);
                return true;
            }
            missing[kind + (twice && c != '?' ? 9 : 0)] = bracketed ? npos : i;
            return false;
        };
        std::size_t i = 0;
        while (i < s.size()) {
            b.work(1);
            const char c = s[i];
            std::size_t next = 0;
            if (c == '\x01') {
                plain += literals_[number(s.substr(i + 1, 12), 0, literals_.size() - 1)].first;
                i = s.find('\x02', i) + 1;
                continue;
            }
            if (c == '&') {
                if (const auto length = reference(s, i, plain)) {
                    i += length;
                    continue;
                }
            }
            if (c == '=' && begins(s.substr(i), "==")) {
                const auto end = s.find("==", i + 2);
                b.work((end == npos ? s.size() : end) - i);
                if (end != npos && end > i + 2) {
                    ++b.c.stylesDropped;
                    plain += s.substr(i + 2, end - i - 2);
                    i = end + 2;
                    continue;
                }
            }
            if (c == '<') {
                const auto tag = tagAt(s, i);
                if (tag.length && same(tag.name, "br")) {
                    if (plain.empty() || plain.back() != '\n') plain += '\n';
                    i += tag.length;
                    if (i < s.size() && s[i] == '\n') ++i;
                    continue;
                }
                if (tag.length && same(tag.name, "img")) {
                    ++b.c.imagesReplaced;
                    plain += imageText(tag);
                    i += tag.length;
                    continue;
                }
                if (tag.length && (htmlName(tag.name) || oneOf(tag.name, {"p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "hr", "notextile"}))) {
                    flush();
                    const auto change = [&](unsigned& count) {
                        if (!tag.closing) ++count;
                        else if (count) --count;
                    };
                    if (oneOf(tag.name, {"b", "strong"})) change(state.bold);
                    else if (oneOf(tag.name, {"i", "em"})) change(state.italic);
                    else if (oneOf(tag.name, {"code", "tt", "kbd", "samp"})) b.c.inlineCodeFlattened += !tag.closing;
                    else ++b.c.htmlTagsDropped;
                    if (separates(tag.name)) plain += ' ';
                    i += tag.length;
                    continue;
                }
            }
            if (c == '[' && i + 1 < s.size()) {
                if (s[i + 1] == '"' ? link(i + 1, next, true) : span(i + 1, next, true)) {
                    i = next;
                    continue;
                }
            }
            if (!wordBefore(s, i)) {
                if (c == '"' && link(i, next, false)) {
                    i = next;
                    continue;
                }
                if (marks.find(c) != npos && !(i && s[i - 1] == c) && span(i, next, false)) {
                    i = next;
                    continue;
                }
                if (c == '!') { // !(class)>address(alternative)!:link
                    const auto from = attributesEnd(s, i + 1);
                    auto end = from;
                    while (end < s.size() && !space(s[end]) && s[end] != '!' && s[end] != '(') ++end;
                    b.work(end - i);
                    const auto target = s.substr(from, end - from);
                    sv text;
                    if (end < s.size() && s[end] == '(') {
                        const auto close = s.substr(end, 2000).find(")!");
                        if (close != npos) {
                            text = s.substr(end + 1, close - 1);
                            end += close + 1;
                        }
                    }
                    if (end < s.size() && s[end] == '!' && target.size() > 2 && target.find_first_of("./") != npos) {
                        ++b.c.imagesReplaced;
                        flush();
                        i = end + 1;
                        Style inner = style();
                        if (i + 1 < s.size() && s[i] == ':' && !space(s[i + 1])) {
                            const auto stop = address(s, i + 1, false);
                            inner.link = s.substr(i + 1, stop - i - 1);
                            if (!inner.link.empty()) ++b.c.links;
                            i = stop;
                        }
                        put(out, text.empty() ? target : text, inner);
                        continue;
                    }
                }
                if (alpha(c) && base.link.empty())
                    if (const auto length = scheme(s, i)) {
                        const auto end = addressEnd(s, i, "|[]*");
                        if (end > i + length) {
                            flush();
                            Style inner = style();
                            inner.link = s.substr(i, end - i);
                            ++b.c.links;
                            put(out, inner.link, inner);
                            i = end;
                            continue;
                        }
                    }
            }
            plain += c;
            ++i;
        }
        flush();
    }
};
}
void ReadTextile(Builder& builder, sv text) {
    Textile(builder).read(text);
}
} // namespace arken::fmt::markupr::detail
