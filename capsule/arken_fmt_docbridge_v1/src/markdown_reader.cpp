#include "detail.hpp"
#include <map>
#include <set>

// Markdown -> document through the markup capsule's Markdown -> HTML conversion and the
// HTML mapping. That conversion treats reference links and raw HTML as literal text, so the
// source is prepared first: raw HTML is replaced by unique marker words, and reference
// links become inline links to marker addresses. Afterwards every marker is restored:
// as markup in ordinary text, or as the escaped original inside code. Whether a marker sits
// in code is therefore decided by the real parser, never by the preparation.
namespace arken::fmt::docbridge {
namespace detail {
namespace {
constexpr auto npos = std::string_view::npos;

struct Definition { std::string url; bool used = false; };
struct Marker {
    bool html = false;
    std::string text; // Raw HTML, or the source text a reference link replaced (without its "]").
    std::string url;  // Reference links only.
};
struct Line { std::size_t begin = 0, end = 0; }; // Without the line feed.

bool BlockTag(std::string_view name) {
    return In(name, "address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center", "col", "colgroup",
        "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "frame", "frameset",
        "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hr", "html", "iframe", "legend", "li", "link", "main", "menu", "menuitem",
        "nav", "noframes", "ol", "optgroup", "option", "p", "param", "search", "section", "summary", "table", "tbody", "td", "tfoot",
        "th", "thead", "title", "tr", "track", "ul");
}
// Elements whose content is not markup: unclosed, they would swallow the rest of the file.
bool Swallows(std::string_view name) {
    return In(name, "title", "textarea", "style", "xmp", "iframe", "noembed", "noframes", "noscript", "script", "plaintext");
}
std::string TagName(std::string_view s, std::size_t p) {
    std::string name;
    while (p < s.size() && name.size() < 16 && mk::IsAsciiAlnum(s[p])) name.push_back(mk::AsciiLower(s[p++]));
    return name;
}
std::string Label(std::string_view s) {
    std::string out;
    bool space = false;
    for (const char c : s) {
        if (Space(c)) { space = true; continue; }
        if (space && !out.empty()) out.push_back(' ');
        space = false;
        out.push_back(mk::AsciiLower(c));
    }
    return out;
}
std::string Unescape(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && mk::IsAsciiPunctuation(s[i + 1])) ++i;
        out.push_back(s[i]);
    }
    return out;
}

class Preparer {
public:
    Preparer(std::string_view source, ReadReport& report) : s_(source), report_(report), work_(source.size() * 64ull + (1u << 20)) {
        // A marker prefix that does not occur in the source.
        std::uint64_t highest = 0;
        for (auto p = s_.find("zqk"); p != npos; p = s_.find("zqk", p + 3)) {
            std::uint64_t value = 0;
            auto q = p + 3;
            while (q < s_.size() && q - p < 13 && mk::IsAsciiDigit(s_[q])) value = value * 10 + static_cast<std::uint64_t>(s_[q++] - '0');
            highest = std::max(highest, value + 1);
        }
        prefix_ = "zqk" + std::to_string(highest) + "q";
        for (std::size_t p = 0; p < s_.size();) {
            const auto end = std::min(s_.find('\n', p), s_.size());
            lines_.push_back({p, end});
            p = end + 1;
        }
    }
    std::string Run() {
        const auto first = FrontMatter();
        Definitions(first);
        Blocks(first);
        report_.linkDefinitions = definitions_.size();
        for (const auto& [label, definition] : definitions_) report_.linkDefinitionsUnused += !definition.used;
        return std::move(out_);
    }
    // Restores the markers in the converted HTML.
    std::string Restore(std::string_view html, std::uint64_t limit) {
        std::string out;
        out.reserve(html.size());
        const auto put = [&](std::string_view s) {
            if (s.size() > limit - out.size()) Fail(Error::model_limit);
            out.append(s);
        };
        int code = 0;
        for (std::size_t p = 0; p < html.size();) {
            if (html[p] == '<') {
                // Attribute values are escaped, so '>' always ends the tag.
                const auto end = std::min(html.find('>', p), html.size() - 1) + 1;
                const auto tag = html.substr(p, end - p);
                if (tag.starts_with("<code")) ++code;
                if (tag.starts_with("</code")) --code;
                Substitute(tag, put, [&](const Marker& marker, std::size_t& at) {
                    if (marker.html) return std::string(); // Alternative text and titles are plain text.
                    if (tag.substr(at, 1) == "/") ++at;
                    return EscapeHtml(marker.url);
                }, true);
                p = end;
                continue;
            }
            const auto end = std::min(html.find('<', p), html.size());
            const auto text = html.substr(p, end - p);
            Substitute(text, put, [&](const Marker& marker, std::size_t& at) {
                if (marker.html) {
                    if (out.ends_with(',')) out.pop_back();
                    if (text.substr(at, 1) == ",") ++at;
                    if (code) return EscapeHtml(marker.text);
                    ++report_.rawHtml;
                    return marker.text;
                }
                if (out.ends_with("(https://")) out.resize(out.size() - 9);
                if (text.substr(at, 2) == "/)") at += 2;
                return EscapeHtml(marker.text);
            }, false);
            p = end;
        }
        return out;
    }

private:
    template <class Put, class F> void Substitute(std::string_view s, Put& put, F&& replace, bool attribute) {
        std::size_t p = 0;
        for (auto at = s.find(prefix_); at != npos; at = s.find(prefix_, at)) {
            auto q = at + prefix_.size();
            std::uint64_t index = 0;
            const auto digits = q;
            while (q < s.size() && q - digits < 10 && mk::IsAsciiDigit(s[q])) index = index * 10 + static_cast<std::uint64_t>(s[q++] - '0');
            if (q == digits || q >= s.size() || s[q] != 'e' || index >= markers_.size()) { at += prefix_.size(); continue; }
            ++q;
            auto before = s.substr(p, at - p);
            const auto& marker = markers_[static_cast<std::size_t>(index)];
            if (attribute && !marker.html && before.ends_with("\"https://")) before.remove_suffix(8);
            if (attribute && marker.html) {
                if (before.ends_with(',')) before.remove_suffix(1);
                if (s.substr(q, 1) == ",") ++q;
            }
            put(before);
            const auto value = replace(marker, q);
            put(value);
            p = at = q;
        }
        put(s.substr(p));
    }
    [[nodiscard]] std::string_view Text(std::size_t line) const { return s_.substr(lines_[line].begin, lines_[line].end - lines_[line].begin); }
    static std::size_t Indent(std::string_view line) {
        std::size_t width = 0;
        for (const char c : line) {
            if (c == ' ') ++width;
            else if (c == '\t') width += 4 - width % 4;
            else break;
        }
        return width;
    }
    static bool Blank(std::string_view line) { return mk::TrimAsciiSpace(line).empty(); }
    // Budgeted lookahead: false when the file as a whole has used up its share.
    bool Look(std::size_t bytes) {
        if (bytes > work_) { work_ = 0; return false; }
        work_ -= bytes;
        return true;
    }

    // Leading metadata: "---" ... "---" with YAML keys, or "+++" ... "+++" (TOML).
    std::size_t FrontMatter() {
        if (lines_.empty()) return 0;
        const auto fence = mk::TrimAsciiSpace(Text(0));
        if ((fence != "---" && fence != "+++") || Indent(Text(0))) return 0;
        const char separator = fence == "---" ? ':' : '=';
        bool key = false;
        for (std::size_t i = 1; i < lines_.size() && i < 2000; ++i) {
            const auto line = Text(i);
            const auto trimmed = mk::TrimAsciiSpace(line);
            if (!Indent(line) && (trimmed == fence || (separator == ':' && trimmed == "..."))) {
                if (!key) return 0;
                report_.frontMatterBytes = std::min(lines_[i].end + 1, s_.size());
                return i + 1;
            }
            if (trimmed.empty() || Indent(line) || trimmed.front() == '#') continue;
            if (key && (std::string_view("-[]{}").find(trimmed.front()) != npos)) continue;
            const auto at = trimmed.find(separator);
            if (at == npos || at == 0 || at > 128) return 0;
            for (const char c : trimmed.substr(0, at))
                if (!mk::IsAsciiAlnum(c) && std::string_view("_-. \"'").find(c) == npos) return 0;
            if (separator == ':' && at + 1 < trimmed.size() && !Space(trimmed[at + 1])) return 0;
            key = true;
        }
        return 0;
    }

    // Fenced code, so that its lines are never taken for definitions or HTML blocks.
    struct Fence { char mark = 0; std::size_t length = 0; bool quoted = false; };
    static bool Opens(std::string_view line, Fence& fence) {
        std::size_t p = 0;
        bool quoted = false;
        for (;;) { // Container markers before the fence.
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
            if (p >= line.size()) return false;
            if (line[p] == '>') { quoted = true; ++p; continue; }
            auto q = p;
            while (q < line.size() && q - p < 9 && mk::IsAsciiDigit(line[q])) ++q;
            const bool ordered = q > p && q < line.size() && (line[q] == '.' || line[q] == ')');
            const bool bullet = q == p && (line[p] == '-' || line[p] == '*' || line[p] == '+');
            if ((ordered || bullet) && q + 1 < line.size() && (line[q + 1] == ' ' || line[q + 1] == '\t')) { p = q + 1; continue; }
            break;
        }
        const char mark = line[p];
        if (mark != '`' && mark != '~') return false;
        auto q = p;
        while (q < line.size() && line[q] == mark) ++q;
        if (q - p < 3 || (mark == '`' && line.find('`', q) != npos)) return false;
        fence = {mark, q - p, quoted};
        return true;
    }
    static bool Closes(std::string_view line, const Fence& fence) {
        std::size_t p = 0;
        bool quoted = false;
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t' || line[p] == '>')) quoted = line[p++] == '>' || quoted;
        if (fence.quoted && !quoted) return true; // The quotation around the fence has ended.
        auto q = p;
        while (q < line.size() && line[q] == fence.mark) ++q;
        return q - p >= fence.length && Blank(line.substr(q));
    }

    // [label]: destination "title"  (destination and title may each be on the next line)
    void Definitions(std::size_t first) {
        definition_.assign(lines_.size(), false);
        Fence fence;
        bool paragraph = false; // A definition cannot interrupt a paragraph: there it is text.
        for (std::size_t i = first; i < lines_.size(); ++i) {
            const auto line = Text(i);
            if (fence.mark) {
                if (Closes(line, fence)) fence = {};
                continue;
            }
            const bool inside = std::exchange(paragraph, false);
            if (Opens(line, fence)) continue;
            paragraph = inside ? !EndsParagraph(line) : Indent(line) <= 3 && !EndsParagraph(line) && mk::TrimAsciiSpace(line).front() != '<';
            if (inside || Indent(line) > 3) continue;
            auto rest = mk::TrimAsciiSpace(line);
            if (rest.size() < 4 || rest[0] != '[' || rest[1] == '^') continue;
            const auto close = LabelEnd(rest, 0);
            if (close == npos || rest.substr(close + 1, 1) != ":") continue;
            const auto label = Label(rest.substr(1, close - 1));
            if (label.empty()) continue;
            rest = mk::TrimAsciiSpace(rest.substr(close + 2));
            auto last = i;
            if (rest.empty()) {
                if (i + 1 >= lines_.size()) continue;
                rest = mk::TrimAsciiSpace(Text(++last));
                if (rest.empty()) continue;
            }
            std::string_view url;
            if (rest.front() == '<') {
                const auto end = rest.find('>');
                if (end == npos) continue;
                url = rest.substr(1, end - 1);
                rest.remove_prefix(end + 1);
                if (!rest.empty() && !Space(rest.front())) continue;
            } else {
                std::size_t end = 0;
                while (end < rest.size() && !Space(rest[end])) ++end;
                url = rest.substr(0, end);
                rest.remove_prefix(end);
            }
            rest = mk::TrimAsciiSpace(rest);
            if (!rest.empty() && !Title(rest)) continue;
            if (rest.empty() && last + 1 < lines_.size() && Title(mk::TrimAsciiSpace(Text(last + 1)))) ++last;
            for (auto k = i; k <= last; ++k) definition_[k] = true;
            i = last;
            paragraph = false;
            definitions_.try_emplace(label, Definition{Unescape(url)}); // The first definition wins.
        }
    }
    // Blank lines, headings, setext underlines and thematic breaks.
    static bool EndsParagraph(std::string_view line) {
        const auto s = mk::TrimAsciiSpace(line);
        if (s.empty()) return true;
        if (Indent(line) > 3) return false;
        const auto level = std::min(s.find_first_not_of('#'), s.size());
        if (level) return level <= 6 && (level == s.size() || Space(s[level]));
        return std::string_view("=-*_").find(s[0]) != npos
            && std::all_of(s.begin(), s.end(), [&](char c) { return c == s[0] || c == ' ' || c == '\t'; });
    }
    static bool Title(std::string_view s) {
        if (s.size() < 2) return false;
        const char close = s.front() == '(' ? ')' : s.front();
        return (close == '"' || close == '\'' || close == ')') && s.back() == close && s.find(close, 1) == s.size() - 1;
    }
    // Position of the "]" that ends the label starting at s[p] == '['.
    static std::size_t LabelEnd(std::string_view s, std::size_t p) {
        for (auto q = p + 1; q < s.size() && q - p < 1001; ++q) {
            if (s[q] == '\\') { ++q; continue; }
            if (s[q] == '[') return npos;
            if (s[q] == ']') return q;
        }
        return npos;
    }

    void Blocks(std::size_t first) {
        Fence fence;
        std::size_t begin = npos; // First line of the pending paragraph-like segment.
        const auto flush = [&](std::size_t end) {
            if (begin != npos) Inline(s_.substr(lines_[begin].begin, lines_[end - 1].end - lines_[begin].begin));
            if (begin != npos) out_.push_back('\n');
            begin = npos;
        };
        for (std::size_t i = first; i < lines_.size(); ++i) {
            const auto line = Text(i);
            if (fence.mark) {
                out_.append(line).push_back('\n');
                if (Closes(line, fence)) fence = {};
                continue;
            }
            if (definition_[i] || Blank(line) || Opens(line, fence)) {
                flush(i);
                if (!definition_[i]) out_.append(line);
                out_.push_back('\n');
                continue;
            }
            if (Indent(line) <= 3) {
                std::string raw;
                if (const auto next = HtmlBlock(i, begin != npos, raw); next > i) {
                    flush(i);
                    out_.append("\n").append(line.substr(0, line.find('<')));
                    Mark({true, std::move(raw), {}});
                    out_ += "\n\n";
                    i = next - 1;
                    continue;
                }
            }
            if (begin == npos) begin = i;
        }
        flush(lines_.size());
    }
    void Mark(Marker&& marker) {
        const auto name = prefix_ + std::to_string(markers_.size()) + "e";
        // Punctuation around a tag marker keeps emphasis next to it working as it does next to '<'.
        out_ += marker.html ? "," + name + "," : "(https://" + name + "/)";
        markers_.push_back(std::move(marker));
    }
    // The line after the HTML block that starts on line i, or i when there is none.
    std::size_t HtmlBlock(std::size_t i, bool inParagraph, std::string& raw) {
        const auto line = Text(i);
        const auto at = line.find_first_not_of(" \t");
        if (at == npos || line[at] != '<' || at + 1 >= line.size()) return i;
        const auto start = lines_[i].begin + at;
        const auto rest = s_.substr(start);
        // Blocks with an explicit end run across blank lines to the end of its line.
        const auto through = [&](std::size_t end) {
            if (end == npos) return i;
            auto k = i;
            while (k < lines_.size() && lines_[k].end < start + end) ++k;
            if (k >= lines_.size()) k = lines_.size() - 1;
            raw = Clean(s_.substr(start, lines_[k].end - start));
            return k + 1;
        };
        if (rest.starts_with("<!--")) return through(Find("-->", start + 4, start));
        if (rest.starts_with("<?")) return through(Find("?>", start + 2, start));
        if (rest.starts_with("<![CDATA[")) return through(Find("]]>", start + 9, start));
        if (rest[1] == '!' && rest.size() > 2 && mk::IsAsciiAlpha(rest[2])) return through(Find(">", start + 2, start));
        const bool closing = rest[1] == '/';
        const auto name = TagName(rest, closing ? 2 : 1);
        if (name.empty()) return i;
        if (!closing && In(name, "script", "pre", "style", "textarea")) {
            const auto end = EndTag(name, start, s_.size());
            if (end != npos) return through(end - start);
            if (name != "pre") return i;
        }
        const auto after = rest.substr((closing ? 2 : 1) + name.size(), 2);
        bool block = BlockTag(name) && (after.empty() || Space(after[0]) || after[0] == '>' || after == "/>");
        if (!block && !inParagraph) {
            const auto tag = Tag(s_.substr(0, lines_[i].end), start);
            block = tag && Blank(s_.substr(start + tag, lines_[i].end - start - tag));
        }
        if (!block) return i;
        auto k = i + 1;
        for (;;) {
            while (k < lines_.size() && !Blank(Text(k))) ++k;
            // A comment that is still open belongs to the block with its closing line.
            const auto body = s_.substr(start, lines_[k - 1].end - start);
            const auto comment = body.rfind("<!--");
            if (comment == npos || body.find("-->", comment + 4) != npos) break;
            const auto end = Find("-->", start + comment + 4, 0);
            if (end == npos) break;
            while (k < lines_.size() && lines_[k].end < end) ++k;
            ++k;
        }
        raw = Clean(s_.substr(start, lines_[k - 1].end - start));
        return k;
    }
    // Offset from `origin` just after the next `needle`, or npos.
    std::size_t Find(std::string_view needle, std::size_t from, std::size_t origin) {
        if (missing_.contains(needle)) return npos;
        const auto at = s_.find(needle, from);
        if (at == npos) { missing_.emplace(needle); return npos; }
        return at + needle.size() - origin;
    }
    // Position after "</name ... >" in s_[from, to), or npos.
    std::size_t EndTag(std::string_view name, std::size_t from, std::size_t to) {
        if (!work_) return npos;
        for (auto p = s_.find("</", from); p != npos && p < to; p = s_.find("</", p + 2)) {
            if (!mk::EqualsNoCase(s_.substr(p + 2, name.size()), name)) continue;
            const auto close = s_.find('>', p);
            if (!Look(p - from)) return npos;
            return close == npos || close >= to ? npos : close + 1;
        }
        return Look(std::min(to, s_.size()) - from), npos;
    }
    // Length of the complete tag, comment or declaration at s[p] == '<' (0: literal text).
    std::size_t Tag(std::string_view s, std::size_t p) {
        const auto fail = [&](std::size_t end) { return Look(end - p) ? std::size_t(0) : std::size_t(0); };
        if (!work_) return 0;
        auto q = p + 1;
        if (q >= s.size()) return 0;
        if (s[q] == '!' || s[q] == '?') {
            const auto needle = s.substr(q, 3) == "!--" ? "-->" : s.substr(q, 8) == "![CDATA[" ? "]]>" : s[q] == '?' ? "?>" : ">";
            if (s[q] == '!' && needle[0] == '>' && (q + 1 >= s.size() || !mk::IsAsciiAlpha(s[q + 1]))) return 0;
            const auto end = s.find(needle, q + (needle[0] == '-' ? 3 : 1));
            return end == npos ? fail(s.size()) : end + std::string_view(needle).size() - p;
        }
        const bool closing = s[q] == '/';
        if (closing) ++q;
        if (q >= s.size() || !mk::IsAsciiAlpha(s[q])) return 0;
        while (q < s.size() && (mk::IsAsciiAlnum(s[q]) || s[q] == '-')) ++q;
        for (;;) {
            const auto space = q;
            while (q < s.size() && Space(s[q])) ++q;
            if (q >= s.size()) return fail(q);
            if (s[q] == '>') return q + 1 - p;
            if (closing) return 0;
            if (s[q] == '/') return q + 1 < s.size() && s[q + 1] == '>' ? q + 2 - p : 0;
            if (q == space || !(mk::IsAsciiAlpha(s[q]) || s[q] == '_' || s[q] == ':' || s[q] == '@')) return 0;
            while (q < s.size() && (mk::IsAsciiAlnum(s[q]) || std::string_view("_:.-@").find(s[q]) != npos)) ++q;
            auto r = q;
            while (r < s.size() && Space(s[r])) ++r;
            if (r >= s.size() || s[r] != '=') continue;
            ++r;
            while (r < s.size() && Space(s[r])) ++r;
            if (r >= s.size()) return fail(r);
            if (s[r] == '"' || s[r] == '\'') {
                const auto close = s.find(s[r], r + 1);
                if (close == npos) return fail(s.size());
                q = close + 1;
            } else {
                q = r;
                while (q < s.size() && !Space(s[q]) && std::string_view("\"'=<>`").find(s[q]) == npos) ++q;
                if (q == r) return 0;
            }
        }
    }
    // Raw HTML whose incomplete tags, and elements that would swallow what follows, are text.
    std::string Clean(std::string_view raw) {
        std::string out;
        const auto base = static_cast<std::size_t>(raw.data() - s_.data());
        for (std::size_t p = 0; p < raw.size();) {
            if (raw[p] != '<') {
                const auto end = std::min(raw.find('<', p), raw.size());
                out.append(raw.substr(p, end - p));
                p = end;
                continue;
            }
            auto length = Tag(raw, p);
            if (length && raw[p + 1] != '/') {
                const auto name = TagName(raw, p + 1);
                if (Swallows(name)) {
                    const auto end = EndTag(name, base + p, base + raw.size());
                    length = end == npos ? 0 : end - base - p;
                }
            }
            if (!length) { out += "&lt;"; ++p; continue; }
            out.append(raw.substr(p, length));
            p += length;
        }
        return out;
    }

    struct Bracket { std::size_t source; bool image; };
    // One run of nonblank lines outside fences: raw tags and reference links.
    void Inline(std::string_view s) {
        std::map<std::size_t, std::vector<std::size_t>> ticks; // Backtick runs by length, last first.
        for (auto p = s.find('`'); p != npos; p = s.find('`', p)) {
            const auto start = p;
            while (p < s.size() && s[p] == '`') ++p;
            ticks[p - start].push_back(start);
        }
        for (auto& [length, starts] : ticks) std::reverse(starts.begin(), starts.end());
        std::vector<Bracket> brackets;
        std::size_t inactive = 0; // No links inside links: "[" below this depth no longer opens one.
        const auto copy = [&](std::size_t& p, std::size_t length) { out_.append(s.substr(p, length)); p += length; };
        for (std::size_t p = 0; p < s.size();) {
            const char c = s[p];
            if (c == '\\') { copy(p, 2); p = std::min(p, s.size()); continue; }
            if (c == '`') {
                auto q = p;
                while (q < s.size() && s[q] == '`') ++q;
                auto& starts = ticks[q - p];
                while (!starts.empty() && starts.back() <= p) starts.pop_back();
                copy(p, starts.empty() ? q - p : starts.back() + (q - p) - p);
                continue;
            }
            if (c == '<') {
                const auto length = Tag(s, p);
                const auto name = length ? TagName(s, p + (s[p + 1] == '/' ? 2 : 1)) : std::string();
                auto whole = length;
                if (length && s[p + 1] != '/' && Swallows(name)) {
                    const auto base = static_cast<std::size_t>(s.data() - s_.data());
                    const auto end = EndTag(name, base + p, base + s.size());
                    whole = end == npos ? 0 : end - base - p;
                }
                if (!whole) { copy(p, 1); continue; }
                Mark({true, std::string(s.substr(p, whole)), {}});
                p += whole;
                continue;
            }
            if (c == '[') {
                brackets.push_back({p + 1, p && s[p - 1] == '!' && !(p > 1 && s[p - 2] == '\\')});
                copy(p, 1);
                continue;
            }
            if (c != ']' || brackets.empty()) {
                const auto end = std::min(s.find_first_of("\\`<[]", p + 1), s.size());
                copy(p, end - p);
                continue;
            }
            const auto open = brackets.back();
            brackets.pop_back();
            const bool active = open.image || brackets.size() >= inactive;
            inactive = std::min(inactive, brackets.size());
            const auto content = s.substr(open.source, p - open.source);
            copy(p, 1);
            if (!active) continue;
            const auto linked = [&] {
                if (!open.image) inactive = brackets.size();
            };
            if (p < s.size() && s[p] == '(') {
                if (const auto end = Destination(s, p); end != npos) {
                    copy(p, end - p);
                    linked();
                    continue;
                }
            }
            std::size_t suffix = 0;
            Definition* definition = nullptr;
            if (p < s.size() && s[p] == '[') {
                const auto end = LabelEnd(s, p);
                if (end == p + 1) { definition = Lookup(content); suffix = 2; }
                else if (end != npos) { definition = Lookup(s.substr(p + 1, end - p - 1)); suffix = end + 1 - p; }
            } else if (!TaskBox(s, open.source - 1, p)) {
                definition = Lookup(content);
            }
            if (!definition) continue;
            definition->used = true;
            Mark({false, std::string(s.substr(p, suffix)), definition->url});
            p += suffix;
            linked();
        }
    }
    // "[x]" at s[open, end) that starts a list item is a task box, even when a definition is named x.
    static bool TaskBox(std::string_view s, std::size_t open, std::size_t end) {
        if (end - open != 3 || mk::AsciiLower(s[open + 1]) != 'x' || end >= s.size() || !Space(s[end])) return false;
        auto p = open;
        while (p && (s[p - 1] == ' ' || s[p - 1] == '\t')) --p;
        if (!p || p == open) return false;
        const char mark = s[p - 1];
        auto q = p - 1;
        if (mark == '.' || mark == ')') {
            while (q && mk::IsAsciiDigit(s[q - 1])) --q;
            if (q == p - 1) return false;
        } else if (mark != '-' && mark != '*' && mark != '+') {
            return false;
        }
        while (q && (s[q - 1] == ' ' || s[q - 1] == '\t' || s[q - 1] == '>')) --q;
        return !q || s[q - 1] == '\n';
    }
    Definition* Lookup(std::string_view label) {
        if (definitions_.empty() || label.size() > 999) return nullptr;
        const auto it = definitions_.find(Label(label));
        return it == definitions_.end() ? nullptr : &it->second;
    }
    // Position after the ")" of an inline link destination and title starting at s[p] == '('.
    std::size_t Destination(std::string_view s, std::size_t p) {
        if (!work_) return npos;
        std::size_t depth = 0;
        for (auto q = p; q < s.size(); ++q) {
            if (s[q] == '\\') { ++q; continue; }
            if (s[q] == '(') ++depth;
            if (s[q] == ')' && !--depth) return q + 1;
        }
        Look(s.size() - p);
        return npos;
    }

    std::string_view s_;
    ReadReport& report_;
    std::uint64_t work_;
    std::string prefix_, out_;
    std::vector<Line> lines_;
    std::vector<bool> definition_; // Lines that belong to a link reference definition.
    std::map<std::string, Definition> definitions_;
    std::vector<Marker> markers_;
    std::set<std::string, std::less<>> missing_; // Terminators known not to occur any more.
};
// The shared inline parser has two quadratic searches: at every link it visits all image
// brackets that are still open (up to 20 ns each), and an emphasis run may look back over all
// runs before it (about 0.5 ns each). Bound both products per paragraph, taking any text
// without a blank line as one paragraph.
void BoundInline(std::string_view text) {
    std::uint64_t images = 0, links = 0, runs = 0, active = 0, work = 0;
    for (std::size_t p = 0, line = 0; p < text.size(); ++p) {
        const char c = text[p], next = p + 1 < text.size() ? text[p + 1] : '\n', last = p ? text[p - 1] : '\n';
        images += c == '!' && next == '[';
        links += c == ']' && next == '(';
        if ((c == '*' || c == '_' || c == '~') && c != last) {
            ++runs;
            active += c != '_' || !mk::IsAsciiAlnum(last) || !mk::IsAsciiAlnum(next); // As in snake_case: never emphasis.
        }
        if (c != '\n' && p + 1 < text.size()) continue;
        if (mk::TrimAsciiSpace(text.substr(line, p + 1 - line)).empty() || p + 1 == text.size()) {
            work += images * links * 20 + active * runs / 2;
            if (work > 8'000'000'000ull) Fail(Error::work_limit);
            images = links = runs = active = 0;
        }
        line = p + 1;
    }
}
} // namespace
} // namespace detail

using namespace detail;
ReadResult ReadMarkdown(Bytes source, const Limits& limits) noexcept {
    return Guarded<ReadResult>([&](ReadResult& result) {
        if (!Valid(limits)) Fail(Error::invalid_options);
        if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
        const auto text = mk::PrepareText(source);
        Preparer preparer(text, result.report);
        const auto prepared = preparer.Run();
        BoundInline(prepared);
        const std::uint64_t budget = std::min<std::uint64_t>(limits.maximumModelBytes, 256ull * 1024 * 1024);
        markup::MarkdownToHtmlOptions options;
        options.maximumSourceBytes = std::max<std::uint64_t>(prepared.size(), 1);
        options.maximumOutputBytes = budget;
        const auto converted = markup::MarkdownToHtml(std::as_bytes(std::span(prepared.data(), prepared.size())), options);
        if (!converted) Fail(FromMarkup(converted.error));
        result.report.unknownEntities = converted.report.unknownEntities;
        result.report.linksAsText = converted.report.unsafeLinks;
        result.report.imagesAsText = converted.report.unsafeImages;
        const auto html = preparer.Restore(converted.html, budget);
        MapHtml(std::as_bytes(std::span(html.data(), html.size())), {}, limits, true, result.document, result.report);
    });
}
} // namespace arken::fmt::docbridge
