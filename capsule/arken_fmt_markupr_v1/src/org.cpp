#include "detail.hpp"
#include <algorithm>
#include <array>
#include <set>

namespace arken::fmt::markupr::detail {
namespace {
class Org {
public:
    explicit Org(Builder& builder) : b(builder) {}
    void read(sv text) {
        const auto lines = split(b, text);
        for (const auto line : lines)
            for (const sv key : {sv("#+todo:"), sv("#+seq_todo:"), sv("#+typ_todo:")})
                if (starts(line, key)) {
                    auto rest = line.substr(key.size());
                    while (!(rest = trim(rest)).empty()) {
                        const auto word = rest.substr(0, rest.find_first_of(" \t"));
                        rest.remove_prefix(word.size());
                        const auto name = word.substr(0, word.find('('));
                        if (name != "|" && !name.empty() && todo_.size() < 256) todo_.emplace(name);
                    }
                }
        blocks(lines, {});
    }

private:
    Builder& b;
    std::set<std::string, std::less<>> todo_{"TODO", "DONE"};

    static std::size_t stars(sv line) {
        const auto n = std::min(line.find_first_not_of('*'), line.size());
        return n && n < line.size() && line[n] == ' ' ? n : 0;
    }
    // "- ", "+ ", " * ", "1. ", "1) ": length up to the text.
    static std::size_t bullet(sv line, bool& ordered) {
        const auto at = indent(line);
        auto i = at;
        if (i >= line.size()) return 0;
        ordered = false;
        if (line[i] == '-' || line[i] == '+' || (line[i] == '*' && at)) ++i;
        else {
            while (i < line.size() && i - at < 10 && digit(line[i])) ++i;
            if (i == at || i >= line.size() || (line[i] != '.' && line[i] != ')')) return 0;
            ++i;
            ordered = true;
        }
        if (i < line.size() && line[i] != ' ' && line[i] != '\t') return 0;
        return i;
    }
    static bool rule(sv line) { return allOf(trim(line), '-') && trim(line).size() >= 5; }
    static bool drawerName(sv line) {
        line = trim(line);
        if (line.size() < 3 || line.front() != ':' || line.back() != ':') return false;
        for (const char c : line.substr(1, line.size() - 2))
            if (!alnum(c) && c != '-' && c != '_') return false;
        return true;
    }
    // Is this line the start of something other than paragraph text?
    static bool special(sv line) {
        const auto t = trim(line);
        bool ordered = false;
        return t.empty() || stars(line) || t[0] == '|' || starts(t, "#+") || t == "#" || begins(t, "# ") || t == ":" || begins(t, ": ") || rule(line)
            || bullet(line, ordered) || begins(line, "[fn:");
    }
    void headline(sv line, std::size_t level) {
        auto text = trim(line.substr(level));
        const auto word = text.substr(0, text.find(' '));
        if (todo_.find(word) != todo_.end()) {
            ++b.c.todoKeywordsDropped;
            text = trim(text.substr(word.size()));
        }
        if (text.size() >= 4 && begins(text, "[#") && text[3] == ']' && alnum(text[2])) {
            ++b.c.prioritiesDropped;
            text = trim(text.substr(4));
        }
        if (!text.empty() && text.back() == ':') {
            const auto start = text.find_last_of(" \t");
            const auto tags = text.substr(start == npos ? 0 : start + 1);
            bool valid = tags.size() > 2 && tags.front() == ':' && tags.find("::") == npos;
            for (const char c : tags) valid = valid && (alnum(c) || high(c) || sv(":_@#%").find(c) != npos);
            if (valid) {
                b.c.tagsDropped += static_cast<std::uint64_t>(std::count(tags.begin(), tags.end(), ':')) - 1;
                text = trimRight(text.substr(0, text.size() - tags.size()));
            }
        }
        b.heading(level, runs(text));
    }
    std::string unescape(const Lines& lines, std::size_t from, std::size_t to, bool keepIndentation) {
        Region region(b);
        for (auto i = from; i < to; ++i) region.add(lines[i]);
        if (!keepIndentation) region.dedent();
        std::string out;
        for (std::size_t i = 0; i < region.lines.size(); ++i) {
            const auto line = region.lines[i];
            b.work(line.size() + 1);
            if (i) out += '\n';
            // A comma protects "*" and "#+" at the start of a line.
            const auto at = indent(line);
            const auto comma = std::min(line.find_first_not_of(',', at), line.size());
            if (comma > at && comma < line.size() && (line[comma] == '*' || begins(line.substr(comma), "#+"))) {
                out += line.substr(0, at);
                out += line.substr(at + 1);
            } else out += line;
        }
        return out;
    }
    void blocks(const Lines& lines, const Context& context) {
        if (context.depth > maximumDepth) {
            ++b.c.deepBlocksFlattened;
            b.code(join(b, lines, 0, lines.size()), {}, context);
            return;
        }
        std::set<std::string, std::less<>> open; // block names without an end from here on
        const auto endOf = [&](std::size_t i, sv name) -> std::size_t {
            if (open.find(name) != open.end()) return npos;
            const auto mark = "#+end_" + std::string(name);
            for (++i; i < lines.size(); ++i) {
                b.work(1);
                const auto t = trim(lines[i]);
                if (starts(t, mark) && (t.size() == mark.size() || space(t[mark.size()]))) return i;
            }
            open.emplace(name);
            return npos;
        };
        const auto blockName = [&](sv line) {
            const auto t = trim(line);
            if (!starts(t, "#+begin_")) return std::string{};
            const auto name = t.substr(8);
            return lowered(name.substr(0, name.find_first_of(" \t")));
        };
        std::size_t i = 0;
        bool noDrawerEnd = false;
        while (i < lines.size()) {
            b.work(1);
            const auto line = lines[i];
            const auto t = trim(line);
            if (t.empty()) {
                ++i;
                continue;
            }
            if (const auto level = context.depth == 0 ? stars(line) : 0) { // "- * a" is an item
                headline(line, level);
                ++i;
                continue;
            }
            if (allOf(line, '*') && context.depth == 0) { // headline without text
                ++i;
                continue;
            }
            if (starts(t, "#+")) {
                const auto name = blockName(line);
                if (!name.empty()) {
                    const auto end = endOf(i, name);
                    if (end != npos) {
                        block(name, trim(t.substr(8 + name.size())), lines, i + 1, end, context);
                        i = end + 1;
                        continue;
                    }
                    ++b.c.unclosedMarkup;
                } else {
                    const auto colon = t.find(':');
                    if (colon != npos && t.substr(0, colon).find_first_of(" \t") == npos) {
                        const auto key = t.substr(2, colon - 2);
                        const auto value = trim(t.substr(colon + 1));
                        if (same(key, "title") && !value.empty()) b.heading(1, runs(value));
                        else if (starts(key, "caption") && !value.empty()) {
                            ++b.c.captionsKept;
                            b.paragraph(runs(value), context);
                        } else ++b.c.metadataDropped;
                        ++i;
                        continue;
                    }
                }
            }
            if (t == "#" || begins(t, "# ")) {
                ++b.c.commentsDropped;
                ++i;
                continue;
            }
            if (t == ":" || begins(t, ": ")) {
                std::string code;
                for (bool first = true; i < lines.size(); ++i, first = false) {
                    const auto fixed = trim(lines[i]);
                    if (fixed != ":" && !begins(fixed, ": ")) break;
                    if (!first) code += '\n';
                    const auto at = indent(lines[i]);
                    code += trimRight(lines[i].substr(std::min(at + 2, lines[i].size())));
                    b.work(lines[i].size());
                }
                b.code(std::move(code), {}, context);
                continue;
            }
            if (drawerName(line) && !noDrawerEnd) {
                auto end = i + 1;
                while (end < lines.size() && !same(trim(lines[end]), ":end:") && !stars(lines[end])) ++end;
                b.work(end - i);
                if (end < lines.size() && !stars(lines[end])) {
                    ++b.c.drawersDropped;
                    i = end + 1;
                    continue;
                }
                noDrawerEnd = end == lines.size();
            }
            if (begins(t, "SCHEDULED: ") || begins(t, "DEADLINE: ") || begins(t, "CLOSED: ") || begins(t, "CLOCK: ")) {
                ++b.c.drawersDropped;
                ++i;
                continue;
            }
            if (t[0] == '|') {
                i = table(lines, i, context);
                continue;
            }
            if (rule(line)) {
                b.rule(context);
                ++i;
                continue;
            }
            bool ordered = false;
            if (const auto length = bullet(line, ordered)) {
                const auto column = indent(line);
                auto item = b.item(context, ordered);
                Region region(b);
                auto text = trim(line.substr(length));
                if (begins(text, "[@") && text.find(']') != npos && text.find(']') < 12) {
                    ++b.c.attributesDropped;
                    text = trim(text.substr(text.find(']') + 1));
                }
                region.add(text);
                std::size_t blanks = 0;
                for (++i; i < lines.size(); ++i) {
                    if (blank(lines[i])) {
                        if (++blanks == 2) break;
                        region.add({});
                        continue;
                    }
                    if (indent(lines[i]) <= column) break;
                    blanks = 0;
                    // A block belongs to the item as a whole.
                    const auto name = blockName(lines[i]);
                    const auto end = name.empty() ? npos : endOf(i, name);
                    if (end != npos)
                        while (i < end) region.add(lines[i++]);
                    region.add(lines[i]);
                }
                region.trimEnd();
                if (const auto term = text.find(" :: "); term != npos) ++b.c.definitionsFlattened;
                blocks(region.lines, Builder::inside(item, context));
                b.place(item);
                continue;
            }
            const auto start = i;
            for (++i; i < lines.size() && !special(lines[i]) && !drawerName(lines[i]); ++i) {}
            if (begins(t, "[fn:")) ++b.c.footnotesKept;
            b.paragraph(runs(join(b, lines, start, i)), context);
        }
    }
    void block(sv name, sv arguments, const Lines& lines, std::size_t from, std::size_t to, const Context& context) {
        if (name == "src" || name == "example" || name == "export") {
            const bool keep = (" " + std::string(arguments) + " ").find(" -i ") != std::string::npos;
            auto language = arguments.substr(0, arguments.find_first_of(" \t"));
            if (name == "example" || begins(language, "-") || begins(language, ":")) language = {};
            if (name == "export") ++b.c.literalConstructs;
            else if (arguments.size() > language.size() && !keep) ++b.c.attributesDropped;
            b.code(unescape(lines, from, to, keep), language, context);
            return;
        }
        if (name == "comment") {
            ++b.c.commentsDropped;
            return;
        }
        Region region(b);
        for (auto i = from; i < to; ++i) region.add(lines[i]);
        Context inner = context;
        ++inner.depth;
        if (name == "quote" || name == "verse") {
            if (context.item) b.place(*context.item);
            inner.item = nullptr;
            inner.quote = true;
        } else if (name != "center") ++b.c.stylesDropped;
        if (name == "verse") {
            Runs out;
            for (std::size_t i = 0; i < region.lines.size(); ++i) {
                if (i) b.put(out, "\n", {});
                inlineInto(out, trim(region.lines[i]), {}, 0);
            }
            b.paragraph(std::move(out), inner);
            return;
        }
        blocks(region.lines, inner);
    }
    std::size_t table(const Lines& lines, std::size_t i, const Context& context) {
        Grid grid(b);
        for (; i < lines.size(); ++i) {
            const auto line = trim(lines[i]);
            if (line.empty() || line[0] != '|') break;
            if (begins(line, "|-")) continue;
            std::vector<sv> cells;
            for (std::size_t at = 1; at < line.size();) {
                auto end = line.find('|', at);
                if (end == npos) end = line.size();
                b.items();
                cells.push_back(trim(line.substr(at, end - at)));
                at = end + 1;
            }
            // "<l>", "<10>": column settings, not data.
            bool settings = false, other = false;
            for (const auto cell : cells) {
                const bool cookie = cell.size() >= 3 && cell.size() <= 6 && cell.front() == '<' && cell.back() == '>'
                    && cell.substr(1, cell.size() - 2).find_first_not_of("lrc0123456789") == npos;
                settings = settings || cookie;
                other = other || (!cookie && !cell.empty() && cell != "/");
            }
            if (settings && !other) {
                ++b.c.attributesDropped;
                continue;
            }
            grid.row();
            for (const auto cell : cells) {
                auto out = runs(cell);
                b.tidy(out);
                grid.cell(std::move(out));
            }
        }
        b.table(grid.finish(), context);
        return i;
    }

    Runs runs(sv text) {
        // Zero width spaces next to markup are Org's escape character.
        std::string clean;
        const sv zero = "\xE2\x80\x8B";
        if (text.find(zero) != npos) {
            for (std::size_t i = 0; i < text.size();) {
                if (begins(text.substr(i), zero)) {
                    const auto after = i + zero.size();
                    const bool edge = i == 0 || after == text.size() || punct(text[i - 1]) || punct(text[after]) || space(text[i - 1]) || space(text[after])
                        || begins(text.substr(after), zero);
                    if (edge) ++b.c.zeroWidthSpacesDropped;
                    clean += edge ? sv("\x01") : zero;
                    i = after;
                } else clean += text[i++];
            }
            text = clean;
        }
        Runs out;
        inlineInto(out, text, {}, 0);
        return out;
    }
    static bool dash(char32_t c) { return c == 0x2013 || c == 0x2014; }
    static bool before(sv s, std::size_t i) {
        return !i || space(s[i - 1]) || sv("-({'\"\x01").find(s[i - 1]) != npos || dash(decodeBefore(s, i));
    }
    static bool after(sv s, std::size_t i) { return i >= s.size() || space(s[i]) || sv("-.,:!?;'\")}\\[\x01").find(s[i]) != npos || begins(s.substr(i), "\xE2\x80\x93") || begins(s.substr(i), "\xE2\x80\x94"); }
    void inlineInto(Runs& out, sv s, const Style& style, unsigned depth) {
        std::array<std::size_t, 6> missing;
        missing.fill(npos);
        std::size_t linkEnd = 0;
        std::string plain;
        const auto flush = [&] {
            b.put(out, plain, style);
            plain.clear();
        };
        const sv marks = "*/_+=~";
        std::size_t i = 0;
        while (i < s.size()) {
            b.work(1);
            const char c = s[i];
            if (c == '\x01') {
                ++i;
                continue;
            }
            const auto kind = marks.find(c);
            if (kind != npos && before(s, i) && i + 1 < s.size() && !space(s[i + 1]) && s[i + 1] != '\x01' && i < missing[kind]) {
                std::size_t end = i + 2;
                for (; end < s.size(); ++end) {
                    b.work(1);
                    if (s[end] == c && !space(s[end - 1]) && s[end - 1] != '\x01' && after(s, end + 1)) break;
                }
                if (end < s.size()) {
                    flush();
                    const auto content = s.substr(i + 1, end - i - 1);
                    if (c == '=' || c == '~') {
                        ++b.c.inlineCodeFlattened;
                        std::string clean(content);
                        std::erase(clean, '\x01');
                        b.put(out, clean, style);
                    } else {
                        Style inner = style;
                        if (c == '*') inner.bold = true;
                        else if (c == '/') inner.italic = true;
                        else ++b.c.stylesDropped;
                        if (depth < maximumDepth) inlineInto(out, content, inner, depth + 1);
                        else b.put(out, content, inner);
                    }
                    i = end + 1;
                    continue;
                }
                missing[kind] = i;
                ++b.c.unclosedMarkup;
            }
            if (c == '[' && begins(s.substr(i), "[[")) {
                if (linkEnd < i + 2) { // next "]]", looked up once
                    linkEnd = s.find("]]", i + 2);
                    b.work(std::min(linkEnd, s.size()) - i);
                }
                const auto end = linkEnd;
                if (end != npos && end - i < 16384) {
                    const auto inside = s.substr(i + 2, end - i - 2);
                    const auto middle = inside.find("][");
                    const auto rawTarget = middle == npos ? inside : inside.substr(0, middle);
                    if (!inside.empty() && !rawTarget.empty() && rawTarget.find_first_of("[]") == npos) {
                        flush();
                        std::string target;
                        for (const char t : rawTarget)
                            if (t != '\x01') target += t == '\n' ? ' ' : t;
                        link(out, target, middle == npos ? sv{} : inside.substr(middle + 2), style, depth);
                        i = end + 2;
                        continue;
                    }
                }
            }
            if (c == '<' && i + 1 < s.size() && scheme(s, i + 1)) {
                const auto end = s.substr(i, 4096).find_first_of("> \n");
                if (end != npos && s[i + end] == '>') {
                    flush();
                    Style inner = style;
                    inner.link = s.substr(i + 1, end - 1);
                    ++b.c.links;
                    b.put(out, inner.link, inner);
                    i += end + 1;
                    continue;
                }
            }
            if (style.link.empty() && alpha(c))
                if (const auto length = scheme(s, i)) {
                    const auto end = addressEnd(s, i, "[]\x01");
                    if (end > i + length) {
                        flush();
                        Style inner = style;
                        inner.link = s.substr(i, end - i);
                        ++b.c.links;
                        b.put(out, inner.link, inner);
                        i = end;
                        continue;
                    }
                }
            if (c == '\\' && i + 1 < s.size()) {
                if (s[i + 1] == '\\') {
                    auto end = i + 2;
                    while (end < s.size() && (s[end] == ' ' || s[end] == '\t')) ++end;
                    if (end == s.size() || s[end] == '\n') {
                        plain += '\n';
                        i = std::min(end + 1, s.size());
                        continue;
                    }
                }
                auto end = i + 1;
                while (end < s.size() && end - i < 12 && alnum(s[end])) ++end;
                const auto name = s.substr(i + 1, end - i - 1);
                const bool braces = begins(s.substr(end), "{}");
                if (!name.empty() && (braces || end == s.size() || !alnum(s[end]))) {
                    std::string text;
                    if (name == "dollar") text = "$";
                    else if (name == "to" || name == "rightarrow") text = "\xE2\x86\x92";
                    else if (name == "leftarrow") text = "\xE2\x86\x90";
                    else if (name == "dots") text = "\xE2\x80\xA6";
                    else if (name == "under") text = "_";
                    else if (!reference("&" + std::string(name) + ";", 0, text)) text.clear();
                    if (!text.empty()) {
                        plain += text;
                        i = end + (braces ? 2 : 0);
                        continue;
                    }
                }
            }
            if (c == '@' && begins(s.substr(i), "@@")) { // export snippet
                const auto end = s.substr(i, 4096).find("@@", 2);
                const auto colon = s.substr(i, 40).find(':');
                if (end != npos && colon != npos && colon < end) {
                    ++b.c.hiddenTextDropped;
                    i += end + 2;
                    continue;
                }
            }
            if (c == '<' && begins(s.substr(i), "<<")) { // <<target>>
                const auto end = s.substr(i, 256).find(">>");
                if (end != npos && end > 2) {
                    const bool radio = i + 2 < s.size() && s[i + 2] == '<' && begins(s.substr(i + end), ">>>");
                    ++b.c.anchorsDropped;
                    if (radio) plain += s.substr(i + 3, end - 3);
                    i += end + (radio ? 3 : 2);
                    continue;
                }
            }
            plain += c == '\n' ? ' ' : c;
            ++i;
        }
        flush();
    }
    void link(Runs& out, const std::string& target, sv text, const Style& style, unsigned depth) {
        const auto lower = lowered(target);
        const bool picture = lower.ends_with(".png") || lower.ends_with(".jpg") || lower.ends_with(".jpeg") || lower.ends_with(".gif") || lower.ends_with(".svg");
        std::string address = target;
        const bool file = starts(target, "file:");
        const bool external = file || absolute(target) || begins(target, "/") || begins(target, "./") || begins(target, "../");
        if (file) address = target.substr(5);
        if (begins(address, "//")) address = address.substr(2);
        if (file && address.find("::") != npos) address.resize(address.find("::"));
        Style inner = style;
        if (external && !address.empty()) {
            inner.link = address;
            ++b.c.links;
        } else ++b.c.internalLinksFlattened;
        if (text.empty()) {
            if (picture) ++b.c.imagesReplaced;
            b.put(out, external ? sv(target).substr(file ? 5 : 0) : !target.empty() && (target[0] == '*' || target[0] == '#') ? sv(target).substr(1) : sv(target), inner);
        } else if (depth < maximumDepth) inlineInto(out, text, inner, depth + 1);
        else b.put(out, text, inner);
    }
};
}
void ReadOrg(Builder& builder, sv text) {
    Org(builder).read(text);
}
} // namespace arken::fmt::markupr::detail
