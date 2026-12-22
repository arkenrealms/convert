#include "asciidoc.hpp"
#include <algorithm>

namespace arken::fmt::markupr::detail {
namespace {
// Fence of a delimited block: its character, or 0.
char fence(sv line) {
    if (line == "--") return 'o';
    if (begins(line, "```") && line.find('`', 3) == npos) return '`';
    if (line.size() == 4 && line.substr(1) == "===" && sv("|,:!").find(line[0]) != npos) return '|';
    if (line.size() > 4 && sv("|,:!").find(line[0]) != npos && allOf(line.substr(1), '=')) return '|';
    if (line.size() < 4) return 0;
    for (const char c : sv("-._=*+/"))
        if (allOf(line, c)) return c;
    return 0;
}
bool rule(sv line) { return line == "'''" || line == "---" || line == "***" || line == "- - -" || line == "* * *" || (line.size() > 3 && allOf(line, '\'')); }
struct Mark { std::size_t length = 0; std::string key; bool ordered = false; };
Mark marker(sv line) {
    const auto at = indent(line);
    auto i = at;
    if (i >= line.size()) return {};
    const char c = line[i];
    const auto spaced = [&](std::size_t k) { return k < line.size() && (line[k] == ' ' || line[k] == '\t'); };
    if (c == '*' || c == '.') {
        while (i < line.size() && line[i] == c) ++i;
        if (i - at > 9 || !spaced(i)) return {};
        return {i, std::string(i - at, c), c == '.'};
    }
    if (c == '-') return spaced(i + 1) ? Mark{i + 1, "-", false} : Mark{};
    if (begins(line.substr(i), "\xE2\x80\xA2") && spaced(i + 3)) return {i + 3, "\xE2\x80\xA2", false};
    if (c == '<') { // callout
        ++i;
        while (i < line.size() && i - at < 6 && (digit(line[i]) || line[i] == '.')) ++i;
        return i > at + 1 && i < line.size() && line[i] == '>' && spaced(i + 1) ? Mark{i + 1, "<", true} : Mark{};
    }
    while (i < line.size() && i - at < 9 && digit(line[i])) ++i;
    if (i > at) return i < line.size() && line[i] == '.' && spaced(i + 1) ? Mark{i + 1, "1", true} : Mark{};
    if (alpha(c) && i + 1 < line.size() && line[i + 1] == '.' && spaced(i + 2)) return {i + 2, c < 'a' ? "A" : "a", true};
    return {};
}
// "term:: text", "term;;", "term:::": where the mark starts, and its length.
std::size_t definition(sv line, std::size_t& length) {
    for (std::size_t i = 1; i + 1 < line.size(); ++i) {
        if (line[i] != ':' && line[i] != ';') continue;
        auto end = i;
        while (end < line.size() && line[end] == line[i]) ++end;
        length = end - i;
        if ((end == line.size() || line[end] == ' ') && !space(line[i - 1]) && ((line[i] == ':' && length >= 2 && length <= 4) || (line[i] == ';' && length == 2))) return i;
        i = end - 1;
    }
    return npos;
}
constexpr sv admonitionNames[] = {"NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"};
}

Asciidoc::Asciidoc(Builder& builder) : b(builder) {
    const std::pair<sv, sv> known[] = {{"empty", ""}, {"blank", ""}, {"sp", " "}, {"nbsp", "\xC2\xA0"}, {"zwsp", "\xE2\x80\x8B"}, {"wj", "\xE2\x81\xA0"}, {"apos", "&#39;"},
        {"quot", "&#34;"}, {"lsquo", "\xE2\x80\x98"}, {"rsquo", "\xE2\x80\x99"}, {"ldquo", "\xE2\x80\x9C"}, {"rdquo", "\xE2\x80\x9D"}, {"deg", "\xC2\xB0"}, {"plus", "&#43;"},
        {"brvbar", "\xC2\xA6"}, {"vbar", "|"}, {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"startsb", "["}, {"endsb", "]"}, {"caret", "&#94;"}, {"asterisk", "&#42;"},
        {"tilde", "&#126;"}, {"backslash", "\\"}, {"backtick", "&#96;"}, {"two-colons", "::"}, {"two-semicolons", ";;"}, {"cpp", "C&#43;&#43;"}, {"cxx", "C&#43;&#43;"}, {"pp", "&#43;&#43;"}};
    for (const auto& [name, value] : known) values_.emplace(name, value);
}
bool Asciidoc::entryName(sv line, sv& name, sv& value) {
    if (line.size() < 3 || line[0] != ':' || space(line[1]) || line[1] == ':') return false;
    const auto end = line.find(':', 1);
    if (end == npos || (end + 1 < line.size() && line[end + 1] != ' ')) return false;
    name = line.substr(1, end - 1);
    for (const char c : name)
        if (!alnum(c) && c != '-' && c != '_' && c != '!' && c != '@') return false;
    value = trim(line.substr(end + 1));
    return true;
}
bool Asciidoc::entry(sv line) {
    sv name, value;
    if (!entryName(line, name, value)) return false;
    ++b.c.metadataDropped;
    std::string key = lowered(name);
    if (key.front() == '!' || key.back() == '!') {
        std::erase(key, '!');
        values_.erase(key);
        return true;
    }
    std::erase(key, '@');
    if (value.ends_with(" @") || value == "@") value = trim(value.substr(0, value.size() - 1));
    auto resolved = attributes(value);
    if (resolved.size() > 65536 || values_.size() > 100'000) throw Stop{Error::text_limit};
    if (begins(resolved, "pass:")) {
        const auto open = resolved.find('[');
        if (open != std::string::npos && resolved.back() == ']') resolved = resolved.substr(open + 1, resolved.size() - open - 2);
    }
    b.text(key.size() + resolved.size());
    values_.insert_or_assign(std::move(key), std::move(resolved));
    return true;
}
// Conditionals and includes, which act on lines before any block is recognised.
void Asciidoc::preprocess(const Lines& lines, Region& out) {
    struct Condition { bool taken; };
    std::vector<Condition> stack;
    std::size_t skipping = 0;
    char verbatim = 0;
    sv verbatimLine;
    const auto defined = [&](sv names) {
        const bool all = names.find('+') != npos;
        std::size_t at = 0;
        while (at <= names.size()) {
            auto end = names.find_first_of(",+", at);
            if (end == npos) end = names.size();
            const bool found = values_.find(lowered(trim(names.substr(at, end - at)))) != values_.end();
            if (found != all) return found;
            at = end + 1;
        }
        return all;
    };
    const auto saved = values_;
    bool continued = false;
    for (const auto raw : lines) {
        auto line = trimRight(raw);
        b.work(line.size() + 1);
        if (continued) { // ":name: value \\" goes on here
            auto& entry = joined_.back();
            entry.pop_back();
            b.text(line.size());
            entry += trim(line);
            continued = entry.ends_with(" \\") && !line.empty();
            if (continued) continue;
            line = entry;
        } else if (sv name, value; !verbatim && !skipping && line.ends_with(" \\") && entryName(line, name, value)) {
            b.text(line.size());
            joined_.emplace_back(line);
            continued = true;
            continue;
        }
        const bool ifdef = begins(line, "ifdef::"), ifndef = begins(line, "ifndef::"), ifeval = begins(line, "ifeval::");
        if ((ifdef || ifndef || ifeval) && line.back() == ']') {
            const auto open = line.find('[');
            const auto from = line.find("::") + 2;
            const bool taken = ifeval || (open >= from && defined(line.substr(from, open - from)) == ifdef);
            const auto text = open == npos || ifeval ? sv{} : line.substr(open + 1, line.size() - open - 2);
            ++b.c.macrosDropped;
            if (!text.empty()) {
                if (taken && !skipping) out.add(text);
                else ++b.c.conditionalLinesSkipped;
                continue;
            }
            b.items();
            stack.push_back({taken});
            skipping += !taken;
            continue;
        }
        if (begins(line, "endif::") && line.back() == ']') {
            if (!stack.empty()) {
                skipping -= !stack.back().taken;
                stack.pop_back();
            }
            ++b.c.macrosDropped;
            continue;
        }
        if (skipping) {
            ++b.c.conditionalLinesSkipped;
            continue;
        }
        if (begins(line, "include::") && line.back() == ']') { // another file: named, not read
            ++b.c.macrosDropped;
            continue;
        }
        const char kind = fence(line);
        if (verbatim) {
            if (line == verbatimLine) verbatim = 0;
        } else if (kind == '-' || kind == '.' || kind == '+' || kind == '/' || kind == '`') {
            verbatim = kind;
            verbatimLine = kind == '`' ? sv("```") : line;
        } else {
            sv name, value;
            if (entryName(line, name, value)) {
                const auto before = b.c.metadataDropped;
                (void)entry(line);
                b.c.metadataDropped = before; // counted when the blocks are read
            }
        }
        if (begins(line, "\\include::") || begins(line, "\\ifdef::") || begins(line, "\\ifndef::") || begins(line, "\\endif::") || begins(line, "\\ifeval::")) out.add(line.substr(1));
        else out.add(line);
    }
    if (continued) out.add(joined_.back());
    values_ = saved;
}
void Asciidoc::read(sv text) {
    const auto all = split(b, text);
    Region region(b);
    preprocess(all, region);
    const auto& lines = region.lines;
    // Document header: title, author and revision lines, attribute entries.
    std::size_t i = 0;
    while (i < lines.size()) {
        if (lines[i].empty()) ++i;
        else if (begins(lines[i], "//") && fence(lines[i]) != '/') {
            ++b.c.commentsDropped;
            ++i;
        } else if (entry(lines[i])) ++i;
        else break;
    }
    if (i < lines.size() && (begins(lines[i], "= ") || begins(lines[i], "# "))) {
        b.heading(1, runs(trim(lines[i].substr(2))));
        unsigned plain = 0;
        for (++i; i < lines.size() && !lines[i].empty(); ++i) {
            if (begins(lines[i], "//")) ++b.c.commentsDropped;
            else if (entry(lines[i])) continue;
            else if (plain < 2 && (alpha(lines[i][0]) || high(lines[i][0]) || digit(lines[i][0]) || lines[i][0] == '{') && !begins(lines[i], "image:") && lines[i].find("::") == npos) {
                if (++plain == 1) values_.try_emplace("author", trim(lines[i].substr(0, lines[i].find_first_of("<;"))));
                ++b.c.metadataDropped; // author, revision
            } else break;
        }
    }
    Region body(b);
    for (; i < lines.size(); ++i) body.add(lines[i]);
    blocks(body.lines, {});
}
void Asciidoc::parse(sv line, Attributes& attributes) {
    attributes.any = true;
    const auto inside = this->attributes(line.substr(1, line.size() - 2));
    std::vector<std::string> positional;
    const sv s = inside;
    for (std::size_t i = 0; i <= s.size();) {
        std::string value;
        bool quoted = false;
        while (i < s.size() && s[i] == ' ') ++i;
        const auto start = i;
        for (; i < s.size() && (s[i] != ',' || quoted); ++i)
            if (s[i] == '"') quoted = !quoted;
        const auto part = trim(s.substr(start, i - start));
        ++i;
        const auto equals = part.find('=');
        const auto name = equals == npos ? sv{} : trim(part.substr(0, equals));
        const bool named = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) { return alnum(c) || c == '-' || c == '_'; });
        auto text = named ? trim(part.substr(equals + 1)) : part;
        if (text.size() > 1 && (text.front() == '"' || text.front() == '\'') && text.back() == text.front()) text = text.substr(1, text.size() - 2);
        if (!named) positional.emplace_back(text);
        else if (name == "cols") attributes.columns = text;
        else if (name == "options" || name == "opts") attributes.header = attributes.header || text.find("header") != npos;
        else if (name == "format") attributes.format = text;
        else if (name == "separator") attributes.separator = text;
        else if (name == "language") attributes.language = text;
        else if (name == "attribution") attributes.attribution = text;
        else ++b.c.attributesDropped;
    }
    auto first = positional.empty() ? sv{} : sv(positional[0]);
    if (first.find("%header") != npos) attributes.header = true;
    if (begins(first, "[") || begins(first, "#") || begins(first, ".")) {
        ++b.c.attributesDropped;
        return;
    }
    first = first.substr(0, first.find_first_of("#.%"));
    if (!first.empty()) attributes.style = first;
    if (!first.empty() && !oneOf(first, {"source", "listing", "literal", "quote", "verse", "comment", "note", "tip", "important", "warning", "caution", "mermaid", "plantuml"}))
        ++b.c.attributesDropped; // a style without effect here
    if (first.empty() && positional.size() > 1 && !positional[1].empty()) attributes.style = "source";
    if (attributes.style == "source" && positional.size() > 1 && !positional[1].empty()) attributes.language = positional[1];
    if (attributes.style == "quote" || attributes.style == "verse")
        for (std::size_t k = 1; k < positional.size() && k < 3; ++k)
            if (!positional[k].empty()) attributes.attribution += (attributes.attribution.empty() ? "" : ", ") + positional[k];
}
void Asciidoc::titled(Attributes& attributes, const Context& context) {
    if (attributes.title.empty()) return;
    ++b.c.captionsKept;
    b.paragraph(runs(attributes.title), context);
    attributes.title.clear();
}
void Asciidoc::blocks(const Lines& lines, const Context& context) {
    if (context.depth > maximumDepth) {
        ++b.c.deepBlocksFlattened;
        b.code(join(b, lines, 0, lines.size()), {}, context);
        return;
    }
    Attributes pending;
    std::vector<std::string> levels; // list marks from the outermost level on
    Item item;
    bool attached = false; // the next block belongs to the current item
    const auto where = [&] {
        Context place = context;
        if (!levels.empty()) {
            place.item = &item;
            place.level = context.level + static_cast<unsigned>(levels.size());
            place.quote = false;
        }
        return place;
    };
    const auto quoted = [&](const Context& place) {
        Context inner = place;
        if (place.item) b.place(*place.item);
        inner.item = nullptr;
        inner.quote = true;
        ++inner.depth;
        return inner;
    };
    const auto attribution = [&](const Attributes& attributes, const Context& inner) {
        if (!attributes.attribution.empty()) b.paragraph(runs("\xE2\x80\x94 " + attributes.attribution), inner);
    };
    std::size_t i = 0;
    while (i < lines.size()) {
        const auto line = lines[i];
        b.work(line.size() + 1);
        if (line.empty()) {
            ++i;
            continue;
        }
        if (line == "+" && !levels.empty()) {
            attached = true;
            ++i;
            continue;
        }
        const char kind = fence(line);
        if (begins(line, "//") && kind != '/') {
            ++b.c.commentsDropped;
            // "//-" between two lists keeps them apart.
            if (i && lines[i - 1].empty() && !attached) levels.clear();
            ++i;
            continue;
        }
        if (line[0] == '[' && line.back() == ']' && line.size() > 2 && (line[1] != '[' || line.ends_with("]]")) && !space(line[1])
            && (alnum(line[1]) || high(line[1]) || sv("[#.%,\"").find(line[1]) != npos) && (line.find(']') == line.size() - 1 || line[1] == '[' || line.find('"') != npos)) {
            if (line[1] == '[') ++b.c.anchorsDropped;
            else {
                parse(line, pending);
                if (!attached && i && lines[i - 1].empty()) levels.clear();
            }
            ++i;
            continue;
        }
        if (line[0] == '.' && line.size() > 1 && line[1] != '.' && line[1] != ' ' && !kind) {
            pending.title = line.substr(1);
            pending.any = true;
            if (!attached) levels.clear();
            ++i;
            continue;
        }
        if (kind) {
            if (!attached) levels.clear();
            attached = false;
            const auto place = where();
            auto attributes = std::move(pending);
            pending = {};
            auto end = i + 1;
            const auto close = kind == '`' ? sv("```") : line;
            while (end < lines.size() && lines[end] != close) ++end;
            b.work(end - i);
            if (end == lines.size()) ++b.c.unclosedMarkup;
            const auto from = i + 1;
            i = std::min(end + 1, lines.size());
            if (kind == '/' || (kind == 'o' && attributes.style == "comment")) {
                ++b.c.commentsDropped;
                titled(attributes, place);
                continue;
            }
            titled(attributes, place);
            if (kind == '|') {
                table(lines, from, end, close[0], attributes, place);
                continue;
            }
            if (kind == '-' || kind == '.' || kind == '`' || kind == '+' || (kind == 'o' && (attributes.style == "source" || attributes.style == "listing" || attributes.style == "literal"))
                || attributes.style == "mermaid" || attributes.style == "plantuml") {
                if (kind == '+') ++b.c.literalConstructs;
                sv language = attributes.language;
                if (kind == '`' && line.size() > 3) language = trim(line.substr(3)).substr(0, trim(line.substr(3)).find_first_of(" ,{"));
                if (language.empty() && kind == '-' && (attributes.style.empty() || attributes.style == "source"))
                    if (const auto it = values_.find("source-language"); it != values_.end() && attributes.style == "source") language = it->second;
                b.code(join(b, lines, from, end), language, place);
                continue;
            }
            Region region(b);
            for (auto k = from; k < end; ++k) region.add(lines[k]);
            if (attributes.style == "verse") {
                Runs out;
                for (std::size_t k = 0; k < region.lines.size(); ++k) {
                    if (k) b.put(out, "\n", {});
                    const auto resolved = this->attributes(region.lines[k]);
                    inlineInto(out, resolved, {}, 0);
                }
                const auto inner = quoted(place);
                b.paragraph(std::move(out), inner);
                attribution(attributes, inner);
                continue;
            }
            if (kind == '_' || attributes.style == "quote") {
                const auto inner = quoted(place);
                blocks(region.lines, inner);
                attribution(attributes, inner);
                continue;
            }
            auto inner = place;
            ++inner.depth;
            if (std::find(std::begin(admonitionNames), std::end(admonitionNames), sv(attributes.style)) != std::end(admonitionNames)) {
                ++b.c.admonitions;
                Runs label;
                Style bold;
                bold.bold = true;
                b.put(label, attributes.style, bold);
                b.paragraph(std::move(label), place);
            }
            blocks(region.lines, inner);
            continue;
        }
        if (rule(line)) {
            levels.clear();
            titled(pending, context);
            b.rule(context);
            pending = {};
            ++i;
            continue;
        }
        if (line == "<<<") {
            levels.clear();
            ++b.c.macrosDropped;
            ++i;
            continue;
        }
        if (entry(line)) {
            ++i;
            continue;
        }
        // Sections: "== Title", "## Title", or a title with a line of marks below it.
        if (line[0] == '=' || line[0] == '#') {
            const auto level = line.find_first_not_of(line[0]);
            if (level != npos && level <= 6 && line[level] == ' ') {
                levels.clear();
                titled(pending, context);
                pending = {};
                auto text = trim(line.substr(level));
                const auto tail = text.find_last_not_of(line[0]);
                if (tail != npos && text.size() - tail - 1 == level && text[tail] == ' ') text = trim(text.substr(0, tail));
                b.heading(level, runs(text));
                ++i;
                continue;
            }
        }
        if (i + 1 < lines.size() && (alnum(line[0]) || high(line[0]) || line[0] == '{' || line[0] == '`' || line[0] == '_')) {
            const auto under = lines[i + 1];
            const auto level = under.size() >= 2 ? sv("=-~^+").find(under[0]) : npos;
            const auto length = width(line);
            if (level != npos && allOf(under, under[0]) && under.size() + 1 >= length && under.size() <= length + 1 && line.back() != ':') {
                levels.clear();
                titled(pending, context);
                pending = {};
                b.heading(level + 1, runs(line));
                i += 2;
                continue;
            }
        }
        if (const auto colons = line.find("::"); colons != npos && colons > 0 && line.back() == ']') { // block macro
            const auto name = line.substr(0, colons);
            const auto open = line.find('[', colons);
            const auto target = line.substr(colons + 2, open == npos ? 0 : open - colons - 2);
            if (open != npos && std::all_of(name.begin(), name.end(), [](char c) { return alnum(c) || c == '_' || c == '-'; }) && target.find(' ') == npos) {
                if (!attached) levels.clear();
                attached = false;
                const auto place = where();
                titled(pending, place);
                pending = {};
                if (name == "image" && !target.empty()) b.paragraph(runs("image:" + std::string(target) + std::string(line.substr(open))), place);
                else ++b.c.macrosDropped;
                ++i;
                continue;
            }
        }
        if (const auto mark = marker(line); mark.length) {
            auto level = static_cast<std::size_t>(std::find(levels.begin(), levels.end(), mark.key) - levels.begin());
            if (level == levels.size() && level && !item.placed) b.place(item);
            titled(pending, context);
            pending = {};
            if (level < 64) {
                levels.resize(level);
                levels.push_back(mark.key);
            } else level = 63;
            Context place = context;
            place.level = context.level + static_cast<unsigned>(level);
            item = b.item(place, mark.ordered);
            attached = false;
            std::string text(trim(line.substr(mark.length)));
            for (++i; i < lines.size() && !lines[i].empty(); ++i) {
                std::size_t length = 0;
                if (lines[i] == "+" || marker(lines[i]).length || fence(lines[i]) || definition(lines[i], length) != npos || begins(lines[i], "//")
                    || (lines[i][0] == '[' && lines[i].back() == ']' && lines[i].find(' ') == npos) || (lines[i][0] == '.' && lines[i].size() > 1 && alpha(lines[i][1]))) break;
                b.work(lines[i].size() + 1);
                text += '\n';
                text += trim(lines[i]);
            }
            b.paragraph(runs(text), where());
            b.place(item);
            continue;
        }
        std::size_t length = 0;
        if (const auto at = definition(line, length); at != npos) {
            ++b.c.definitionsFlattened;
            if (!attached) levels.clear();
            attached = false;
            titled(pending, context);
            pending = {};
            const auto place = where();
            b.paragraph(runs(trim(line.substr(0, at))), place);
            std::string text(trim(line.substr(at + length)));
            ++i;
            if (text.empty())
                while (i < lines.size() && lines[i].empty()) ++i;
            for (; i < lines.size() && !lines[i].empty(); ++i) {
                std::size_t other = 0;
                if (lines[i] == "+" || marker(lines[i]).length || fence(lines[i]) || definition(lines[i], other) != npos || begins(lines[i], "//") || lines[i][0] == '=' || (lines[i][0] == '[' && lines[i].back() == ']')
                    || (lines[i][0] == '.' && lines[i].size() > 1 && alpha(lines[i][1]))) break;
                b.work(lines[i].size() + 1);
                if (!text.empty()) text += '\n';
                text += trim(lines[i]);
            }
            b.paragraph(runs(text), place);
            if (i < lines.size() && lines[i] == "+") ++i;
            continue;
        }
        // Literal paragraph.
        if (indent(line) && pending.style.empty()) {
            if (!attached && i && !lines[i - 1].empty()) levels.clear();
            const auto place = where();
            attached = false;
            titled(pending, place);
            pending = {};
            Region region(b);
            for (; i < lines.size() && !lines[i].empty(); ++i) region.add(lines[i]);
            region.dedent();
            b.code(join(b, region.lines, 0, region.lines.size()), {}, place);
            continue;
        }
        if (!attached) levels.clear();
        attached = false;
        const auto place = where();
        auto attributes = std::move(pending);
        pending = {};
        const auto start = i;
        for (++i; i < lines.size() && !lines[i].empty() && !(fence(lines[i]) && lines[i] != "--") && !(!levels.empty() && (lines[i] == "+" || marker(lines[i]).length))
             && !(lines[i][0] == '[' && lines[i].back() == ']' && (alpha(lines[i][1]) || lines[i][1] == '[') && lines[i].find(' ') == npos && lines[i].find(']') >= lines[i].size() - 2); ++i) {}
        titled(attributes, place);
        if (attributes.style == "comment") {
            ++b.c.commentsDropped;
            continue;
        }
        if (attributes.style == "source" || attributes.style == "listing" || attributes.style == "literal") {
            b.code(join(b, lines, start, i), attributes.language, place);
            continue;
        }
        std::string text;
        for (auto k = start; k < i; ++k) {
            if (begins(lines[k], "//") && !begins(lines[k], "///")) {
                ++b.c.commentsDropped;
                continue;
            }
            b.work(lines[k].size());
            if (!text.empty()) text += attributes.style == "verse" ? " +\n" : "\n";
            text += trim(lines[k]);
        }
        if (attributes.style == "quote" || attributes.style == "verse") {
            const auto inner = quoted(place);
            b.paragraph(runs(text), inner);
            attribution(attributes, inner);
            continue;
        }
        if (std::find(std::begin(admonitionNames), std::end(admonitionNames), sv(attributes.style)) != std::end(admonitionNames)) {
            ++b.c.admonitions;
            text.insert(0, attributes.style + ": ");
        }
        b.paragraph(runs(text), place);
    }
    titled(pending, context); // a title without its block
}
doc::Cell Asciidoc::cell(sv text) {
    Runs out;
    std::size_t pieces = 0;
    std::string piece;
    const auto flush = [&] {
        if (blank(piece)) {
            piece.clear();
            return;
        }
        if (pieces++) b.put(out, "\n", {});
        const auto resolved = attributes(trim(piece));
        inlineInto(out, resolved, {}, 0);
        piece.clear();
    };
    for (std::size_t at = 0; at < text.size();) {
        auto end = text.find('\n', at);
        if (end == npos) end = text.size();
        const auto line = trim(text.substr(at, end - at));
        at = end + 1;
        if (line.empty() || marker(line).length) flush();
        if (!piece.empty()) piece += '\n';
        piece += line;
    }
    flush();
    if (pieces > 1) ++b.c.cellBlocksFlattened;
    b.tidy(out);
    return out;
}
void Asciidoc::table(const Lines& lines, std::size_t from, std::size_t to, char separator, const Attributes& attributes, const Context& context) {
    Grid grid(b);
    std::size_t columns = 0;
    std::string styles; // per column: 'a' holds blocks, 'l' literal text
    // "1,2,3", "3*", "2*<.>a,1"
    const sv layout = attributes.columns;
    for (std::size_t at = 0; at < layout.size();) {
        auto end = layout.find_first_of(",;", at);
        if (end == npos) end = layout.size();
        const auto part = trim(layout.substr(at, end - at));
        const auto star = part.find('*');
        const auto count = star == npos ? 1 : number(part.substr(0, star), 1, 1000);
        columns += count;
        if (columns > 10'000) throw Stop{Error::item_limit};
        styles.append(count, part.empty() || !alpha(part.back()) ? ' ' : part.back());
        at = end + 1;
    }
    // A separator of several bytes ("\xC2\xA6") is replaced by a control character, which no source holds.
    constexpr char mark = '\x1F';
    auto source = join(b, lines, from, to);
    sv given = attributes.separator;
    if (given == "\\t") given = "\t";
    const char wanted = given.size() > 1 ? mark : given.empty() ? separator : given[0];
    if (given.size() > 1) {
        std::string marked;
        for (std::size_t at = 0; at < source.size();) {
            const auto next = source.find(given, at);
            marked.append(source, at, next == std::string::npos ? next : next - at);
            if (next == std::string::npos) break;
            marked += mark;
            at = next + given.size();
        }
        source = std::move(marked);
    }
    const auto restore = [&](std::string& value) { // marks that did not separate
        for (auto at = value.find(mark); at != std::string::npos; at = value.find(mark, at + given.size())) {
            b.text(given.size());
            value.replace(at, 1, given);
        }
    };
    if (separator == ',' || separator == ':' || attributes.format == "csv" || attributes.format == "tsv" || attributes.format == "dsv") {
        const char delimiter = !attributes.separator.empty() ? wanted : separator == ':' || attributes.format == "dsv" ? ':' : attributes.format == "tsv" ? '\t' : ',';
        for (auto& values : csv(b, source, delimiter)) {
            grid.row();
            for (auto& value : values) {
                restore(value);
                grid.cell(cell(value));
            }
        }
        b.table(grid.finish(), context);
        return;
    }
    separator = wanted;
    const auto& text = source;
    struct Cell { std::string text; std::size_t columns = 1, rows = 1, copies = 1; char style = ' '; };
    std::vector<Cell> cells;
    std::size_t firstLine = 0;
    bool counting = true;
    std::string current;
    Cell next; // specification read in front of the separator
    bool open = false;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        if (i < text.size() && text[i] == '\\' && i + 1 < text.size() && text[i + 1] == separator) {
            current += separator;
            ++i;
            continue;
        }
        if (i < text.size() && text[i] != separator) {
            if (text[i] == '\n' && counting && open) counting = false;
            current += text[i];
            continue;
        }
        // "2+", ".3+", "2.3+", "3*", then alignment and style letters, directly before the mark.
        Cell spec;
        if (i < text.size()) {
            auto start = current.size();
            while (start && current.size() - start < 16 && !space(current[start - 1])) --start;
            if (!start || space(current[start - 1])) {
                const auto word = sv(current).substr(start);
                std::size_t k = 0;
                const auto digits = [&] {
                    const auto first = k;
                    while (k < word.size() && digit(word[k])) ++k;
                    return number(word.substr(first, k - first), 1, 1000);
                };
                const auto columnsSpan = digits();
                std::size_t rowsSpan = 1;
                if (k < word.size() && word[k] == '.' && k + 1 < word.size() && digit(word[k + 1])) {
                    ++k;
                    rowsSpan = digits();
                }
                bool valid = true;
                if (k && (k >= word.size() || (word[k] != '+' && word[k] != '*'))) valid = false;
                else if (k) {
                    if (word[k] == '+') {
                        spec.columns = columnsSpan;
                        spec.rows = rowsSpan;
                    } else spec.copies = columnsSpan;
                    ++k;
                }
                while (k < word.size() && sv("<>^.").find(word[k]) != npos) ++k;
                if (k < word.size() && sv("adehlmsv").find(word[k]) != npos && k + 1 == word.size()) {
                    spec.style = word[k];
                    ++k;
                }
                if (valid && k == word.size() && (word.empty() || start == 0 || k)) current.resize(start);
                else spec = {};
            }
        }
        if (open) {
            next.text = std::move(current);
            restore(next.text);
            for (std::size_t copy = 0; copy < next.copies; ++copy) {
                b.items();
                b.text(next.text.size());
                cells.push_back(next);
            }
        } else if (!blank(current)) b.paragraph(runs(current), context); // text before the first cell
        current.clear();
        if (i < text.size()) {
            if (counting) firstLine += spec.columns * spec.copies;
            next = spec;
            open = true;
        }
    }
    if (!columns) columns = std::max<std::size_t>(firstLine, 1);
    for (auto& part : cells) {
        if (!grid.rowCount()) grid.row();
        grid.fill();
        if (grid.column() >= columns) {
            grid.row();
            grid.fill();
            // A row covered completely from above holds no cell of its own.
            for (std::size_t guard = 0; grid.column() >= columns && guard < 65536; ++guard) {
                grid.row();
                grid.fill();
            }
        }
        const char style = part.style != ' ' || grid.column() >= styles.size() ? part.style : styles[grid.column()];
        if (style == 'a') {
            const auto inner = split(b, part.text);
            b.release(inner.size());
            Region region(b);
            for (const auto line : inner) region.add(trimRight(line));
            Subdocument sub(b);
            Context place;
            place.depth = context.depth + 2;
            if (!region.lines.empty()) region.lines[0] = trim(region.lines[0]);
            blocks(region.lines, place);
            grid.cell(sub.flatten(), part.columns, part.rows);
        } else if (style == 'l') {
            Runs out;
            b.put(out, trim(part.text), {});
            b.tidy(out);
            grid.cell(std::move(out), part.columns, part.rows);
        } else grid.cell(cell(part.text), part.columns, part.rows);
    }
    b.table(grid.finish(), context);
}
void ReadAsciidoc(Builder& builder, sv text) {
    Asciidoc(builder).read(text);
}
} // namespace arken::fmt::markupr::detail
