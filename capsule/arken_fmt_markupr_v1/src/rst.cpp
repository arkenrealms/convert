#include "rst.hpp"
#include <algorithm>

namespace arken::fmt::markupr::detail {
namespace {
constexpr sv bullets[] = {"-", "*", "+", "\xE2\x80\xA2", "\xE2\x80\xA3", "\xE2\x81\x83"};
bool roman(sv s) {
    if (s.empty() || s.size() > 12) return false;
    const bool upper = s[0] < 'a';
    return s.find_first_not_of(upper ? "IVXLCDM" : "ivxlcdm") == npos;
}
bool labelled(sv name) {
    for (const sv known : {sv("note"), sv("warning"), sv("tip"), sv("important"), sv("caution"), sv("danger"), sv("attention"), sv("hint"),
             sv("error"), sv("admonition"), sv("seealso"), sv("versionadded"), sv("versionchanged"), sv("deprecated"), sv("todo"), sv("topic"),
             sv("sidebar"), sv("rubric"), sv("tab"), sv("tab-item"), sv("dropdown"), sv("centered")})
        if (name == known) return true;
    return false;
}
bool container(sv name) {
    for (const sv known : {sv("container"), sv("compound"), sv("only"), sv("ifconfig"), sv("highlights"), sv("epigraph"), sv("pull-quote"), sv("class"),
             sv("rst-class"), sv("tabs"), sv("tab-set"), sv("grid"), sv("header"), sv("footer")})
        if (name == known) return true;
    return false;
}
// "name::" or "name ::" at the start: length of the name, and where the argument begins.
std::size_t directiveName(sv s, std::size_t& argument) {
    std::size_t i = 0;
    while (i < s.size() && (alnum(s[i]) || (i && sv("-_+.:").find(s[i]) != npos && i + 1 < s.size() && alnum(s[i + 1])))) ++i;
    if (!i) return 0;
    auto colon = i;
    if (colon < s.size() && s[colon] == ' ') ++colon;
    if (s.substr(colon, 2) != "::") return 0;
    if (colon + 2 < s.size() && !space(s[colon + 2])) return 0;
    argument = colon + 2;
    return i;
}
}

Rst::Marker Rst::bullet(sv line) {
    for (const auto mark : bullets) {
        if (!begins(line, mark)) continue;
        if (line.size() == mark.size()) return {mark.size(), mark.size() + 1, '-'};
        if (line[mark.size()] != ' ') return {};
        auto at = mark.size();
        while (at < line.size() && line[at] == ' ') ++at;
        return {mark.size(), at, '-'};
    }
    return {};
}
Rst::Marker Rst::enumerator(sv line) {
    std::size_t i = 0;
    const bool parens = !line.empty() && line[0] == '(';
    if (parens) ++i;
    const auto start = i;
    while (i < line.size() && i - start < 13 && (alnum(line[i]) || line[i] == '#')) ++i;
    const auto text = line.substr(start, i - start);
    if (text.empty() || i >= line.size()) return {};
    char kind = 0;
    if (text == "#") kind = '#';
    else if (text.size() <= 9 && text.find_first_not_of("0123456789") == npos) kind = '1';
    else if (text.size() == 1 && alpha(text[0])) kind = 'a';
    else if (roman(text)) kind = 'i';
    else return {};
    if (line[i] != ')' && (parens || line[i] != '.')) return {};
    ++i;
    if (i < line.size() && line[i] != ' ') return {};
    const auto length = i;
    while (i < line.size() && line[i] == ' ') ++i;
    return {length, i == length ? length + 1 : i, kind};
}
bool Rst::field(sv line, std::size_t& nameEnd, std::size_t& bodyStart) {
    if (line.size() < 3 || line[0] != ':' || line[1] == ':' || line[1] == ' ') return false;
    for (std::size_t i = 1; i < line.size() && i < 200; ++i) {
        if (line[i] == '\\') {
            ++i;
            continue;
        }
        if (line[i] == '`' && line[i - 1] == ':' && i > 1) return false;
        if (line[i] != ':' || line[i - 1] == ' ' || (i + 1 < line.size() && line[i + 1] != ' ')) continue;
        nameEnd = i;
        bodyStart = i + 1;
        return true;
    }
    return false;
}
// "-a", "-f FILE", "--long=ARG", "/V", comma separated, then two spaces or the end of the line.
std::size_t Rst::option(sv line) {
    std::size_t i = 0;
    for (;;) {
        const auto start = i;
        if (begins(line.substr(i), "--")) i += 2;
        else if (i < line.size() && (line[i] == '-' || line[i] == '+' || line[i] == '/')) ++i;
        else return 0;
        const auto dashes = i - start;
        if (i >= line.size() || !alnum(line[i])) return 0;
        if (dashes == 1 && line[start] != '/') ++i;
        else
            while (i < line.size() && (alnum(line[i]) || line[i] == '-' || line[i] == '_')) ++i;
        if (i < line.size() && (line[i] == '=' || (line[i] == ' ' && i + 1 < line.size() && (alpha(line[i + 1]) || line[i + 1] == '<')) || (dashes == 1 && alpha(line[i])))) {
            if (!alpha(line[i])) ++i;
            if (i < line.size() && line[i] == '<') {
                const auto close = line.find('>', i);
                if (close == npos) return 0;
                i = close + 1;
            } else {
                const auto first = i;
                while (i < line.size() && (alnum(line[i]) || line[i] == '-' || line[i] == '_')) ++i;
                if (i == first) return 0;
            }
        }
        if (begins(line.substr(i), ", ")) {
            i += 2;
            continue;
        }
        return i == line.size() || begins(line.substr(i), "  ") ? i : 0;
    }
}
bool Rst::adornment(sv line) { return !line.empty() && punct(line[0]) && allOf(line, line[0]); }

void Rst::read(sv source) {
    // Tabs become spaces (eight columns), lines lose trailing white space.
    std::string text;
    std::size_t column = 0;
    for (const char c : source) {
        if (c == '\t') {
            const auto spaces = 8 - column % 8;
            if (text.size() + spaces > b.textLeft()) throw Stop{Error::text_limit};
            text.append(spaces, ' ');
            column += spaces;
        } else {
            if (c == '\n') {
                while (!text.empty() && text.back() == ' ') text.pop_back();
                column = 0;
            } else if (!high(c) || (static_cast<unsigned char>(c) & 0xC0) == 0xC0) ++column;
            text += c;
        }
    }
    auto lines = split(b, text);
    for (auto& line : lines) {
        line = trimRight(line);
        while (!line.empty() && high(line.back())) { // non-ASCII white space ends a line as well
            const auto c = decodeBefore(line, line.size());
            if (c != 0xA0 && c != 0x3000 && c != 0x202F && c != 0x205F && !(c >= 0x2000 && c <= 0x200A)) break;
            line = trimRight(line.substr(0, line.size() - (c == 0xA0 ? 2 : 3)));
        }
    }
    collect(lines);
    blocks(lines, {});
}
// Hyperlink targets and substitutions may be used before their definition.
void Rst::collect(const Lines& lines) {
    std::vector<std::string> pending;
    const auto define = [&](const std::string& address) {
        for (const auto& name : pending) {
            b.text(address.size()); // every name holds a copy
            targets_.try_emplace(name, address);
        }
        pending.clear();
    };
    for (std::size_t i = 0; i < lines.size(); ++i) {
        b.work(1);
        const auto depth = indent(lines[i]);
        const auto line = lines[i].substr(depth);
        if (line.empty()) continue;
        if (begins(line, "__ ") && line.size() > 3) {
            auto address = std::string(trim(line.substr(3)));
            for (auto k = i + 1; k < lines.size() && !lines[k].empty() && indent(lines[k]) > depth; ++k) {
                b.work(lines[k].size() + 1);
                address += trim(lines[k]);
            }
            if (address.size() > 3 && address.front() == '`' && address.back() == '_') address = address.substr(1, address.size() - 3) + "_";
            b.text(address.size());
            anonymous_.push_back(std::move(address));
            continue;
        }
        if (!begins(line, ".. ")) {
            pending.clear();
            continue;
        }
        const auto body = trim(line.substr(3));
        if (begins(body, "|")) {
            const auto end = body.find('|', 1);
            if (end == npos || end < 2) continue;
            std::size_t argument = 0;
            const auto rest = trim(body.substr(end + 1));
            const auto name = rest.substr(0, directiveName(rest, argument));
            if (name.empty()) continue;
            Substitution value;
            std::string alternative;
            value.text = std::string(trim(rest.substr(argument)));
            for (auto k = i + 1; k < lines.size() && !lines[k].empty() && indent(lines[k]) > depth; ++k) {
                b.work(1);
                const auto more = trim(lines[k]);
                if (begins(more, ":alt:")) alternative = std::string(trim(more.substr(5)));
                else if (begins(more, ":target:")) value.link = std::string(trim(more.substr(8)));
                else if (more[0] != ':' && name == "replace") value.text += " " + std::string(more);
            }
            b.text(value.text.size() + value.link.size());
            if (same(name, "image")) {
                value.image = true;
                value.text = alternative.empty() ? std::string(body.substr(1, end - 1)) : alternative;
            }
            else if (!same(name, "replace") && !same(name, "unicode")) continue;
            if (same(name, "unicode")) {
                std::string decoded;
                const sv codes = value.text;
                for (std::size_t at = 0; at < codes.size();) {
                    auto stop = codes.find(' ', at);
                    if (stop == npos) stop = codes.size();
                    auto word = codes.substr(at, stop - at);
                    at = stop + 1;
                    if (word == "..") break;
                    std::string out;
                    if (starts(word, "0x") || starts(word, "u+") || starts(word, "\\u")) out = "&#x" + std::string(word.substr(2)) + ";";
                    else if (!word.empty() && word.size() < 8 && word.find_first_not_of("0123456789") == npos) out = "&#" + std::string(word) + ";";
                    if (out.empty() || !reference(out, 0, decoded)) decoded += word;
                }
                value.text = decoded;
            }
            substitutions_.try_emplace(normalized(body.substr(1, end - 1)), std::move(value));
            continue;
        }
        if (!begins(body, "_")) {
            pending.clear();
            continue;
        }
        // ".. _name: address", ".. _`a: b`: address", ".. __: address"
        std::size_t colon = 1;
        std::string name;
        if (begins(body, "__:")) colon = 2;
        else if (begins(body, "_`")) {
            const auto end = body.find('`', 2);
            if (end == npos || end + 1 >= body.size() || body[end + 1] != ':') continue;
            name = normalized(body.substr(2, end - 2));
            colon = end + 1;
        } else {
            while (colon < body.size() && !(body[colon] == ':' && (colon + 1 == body.size() || body[colon + 1] == ' '))) colon += body[colon] == '\\' ? 2 : 1;
            if (colon >= body.size()) continue;
            name = normalized(body.substr(1, colon - 1));
        }
        std::string address;
        for (const char c : body.substr(colon + 1))
            if (!space(c)) address += c;
        for (auto k = i + 1; k < lines.size() && !lines[k].empty() && indent(lines[k]) > depth; ++k) {
            for (const char c : lines[k])
                if (!space(c)) address += c;
            b.work(lines[k].size() + 1);
        }
        // Escaped characters, "\_" above all.
        std::string clean;
        for (std::size_t k = 0; k < address.size(); ++k) {
            if (address[k] == '\\' && k + 1 < address.size()) ++k;
            clean += address[k];
        }
        address = std::move(clean);
        if (address.size() > 3 && address.front() == '`' && address.back() == '_') address = address.substr(1, address.size() - 3) + "_";
        b.text(address.size() + name.size());
        if (body[1] == '_' && colon == 2) {
            anonymous_.push_back(address);
            continue;
        }
        pending.push_back(std::move(name));
        if (!address.empty()) define(address);
    }
}

void Rst::heading(const std::string& style, sv text) {
    auto it = std::find(styles_.begin(), styles_.end(), style);
    if (it == styles_.end()) {
        styles_.push_back(style);
        it = styles_.end() - 1;
    }
    b.heading(static_cast<std::size_t>(it - styles_.begin()) + 1, inlineRuns(trim(text)));
}
// Section title at line i: number of lines it takes, or 0.
std::size_t Rst::title(const Lines& lines, std::size_t i) {
    const auto line = lines[i];
    if (adornment(line)) {
        if (i + 2 < lines.size() && !lines[i + 1].empty() && lines[i + 2] == line && !adornment(lines[i + 1])) {
            if (line.size() < 4 && width(trimRight(lines[i + 1])) > line.size()) return 0;
            heading(std::string(2, line[0]), lines[i + 1]);
            return 3;
        }
        if (line.size() >= 4) return 0;
    }
    if (i + 1 >= lines.size() || indent(line) || !adornment(lines[i + 1])) return 0;
    const auto under = lines[i + 1];
    if (under.size() < 4 && width(line) > under.size()) return 0;
    if (under == "::") return 0;
    heading(std::string(1, under[0]), line);
    return 2;
}
std::size_t Rst::literal(const Lines& lines, std::size_t i, const Context& context) {
    auto at = i;
    while (at < lines.size() && lines[at].empty()) ++at;
    if (at == lines.size()) return i;
    Region region(b);
    if (indent(lines[at])) {
        for (; at < lines.size() && (lines[at].empty() || indent(lines[at])); ++at) region.add(lines[at]);
        region.trimEnd();
        region.dedent();
    } else if (at > i && punct(lines[at][0])) {
        const char quote = lines[at][0];
        for (; at < lines.size() && !lines[at].empty() && lines[at][0] == quote; ++at) region.add(lines[at]);
    } else return i;
    b.code(join(b, region.lines, 0, region.lines.size()), {}, context);
    return at;
}

void Rst::blocks(const Lines& lines, const Context& context) {
    if (context.depth > maximumDepth) {
        ++b.c.deepBlocksFlattened;
        b.code(join(b, lines, 0, lines.size()), {}, context);
        return;
    }
    // Lines after `from` that belong to a block: indented by at least `need`, or blank.
    const auto gather = [&](Region& region, std::size_t from, std::size_t need) {
        for (; from < lines.size() && (lines[from].empty() || indent(lines[from]) >= need); ++from) region.add(lines[from]);
        const auto before = region.lines.size();
        region.trimEnd();
        return from - (before - region.lines.size());
    };
    std::size_t i = 0;
    while (i < lines.size()) {
        b.work(1);
        const auto line = lines[i];
        if (line.empty()) {
            ++i;
            continue;
        }
        if (indent(line)) { // block quote
            Region region(b);
            i = gather(region, i, 1);
            region.dedent();
            Context inner = context;
            inner.item = nullptr;
            if (context.item) b.place(*context.item);
            inner.quote = true;
            ++inner.depth;
            blocks(region.lines, inner);
            continue;
        }
        if (context.depth == 0) {
            if (const auto used = title(lines, i)) {
                i += used;
                continue;
            }
        }
        const auto next = i + 1 < lines.size() ? lines[i + 1] : sv{};
        const auto dot = bullet(line);
        auto mark = dot.kind ? dot : enumerator(line);
        if (!dot.kind && mark.kind && !next.empty() && !indent(next) && !enumerator(next).kind) mark = {};
        if (mark.kind) {
            auto item = b.item(context, !dot.kind);
            {
                Region region(b);
                region.add(line.substr(std::min(line.size(), mark.indentation)));
                const auto end = gather(region, i + 1, mark.indentation);
                for (std::size_t k = 1; k < region.lines.size(); ++k) region.lines[k].remove_prefix(std::min(region.lines[k].size(), mark.indentation));
                i = std::max(end, i + 1);
                blocks(region.lines, Builder::inside(item, context));
            }
            b.place(item);
            continue;
        }
        std::size_t nameEnd = 0, bodyStart = 0;
        if (field(line, nameEnd, bodyStart)) {
            ++b.c.fieldsKept;
            Region region(b);
            region.add(trim(line.substr(bodyStart)));
            i = std::max(gather(region, i + 1, 1), i + 1);
            region.dedent(1);
            std::size_t begin = 0;
            while (begin + 1 < region.lines.size() && region.lines[begin].empty()) ++begin;
            // First paragraph on the line of the name, anything else as blocks of its own.
            auto stop = begin;
            while (!enumerator(region.lines[begin]).kind && stop < region.lines.size() && !region.lines[stop].empty() && !field(region.lines[stop], nameEnd, bodyStart) && !bullet(region.lines[stop]).kind && !begins(region.lines[stop], ".. ")) ++stop;
            Runs runs;
            b.put(runs, ":", {});
            inlineInto(runs, line.substr(1, nameEnd - 1), 0);
            b.put(runs, ": ", {});
            inlineInto(runs, join(b, region.lines, begin, stop, ' '), 0);
            Context inner = context;
            b.paragraph(std::move(runs), inner);
            if (stop < region.lines.size()) {
                ++inner.depth;
                Region rest(b);
                for (auto k = stop; k < region.lines.size(); ++k) rest.add(region.lines[k]);
                blocks(rest.lines, inner);
            }
            continue;
        }
        if (const auto length = option(line)) {
            ++b.c.fieldsKept;
            Region region(b);
            region.add(trim(line.substr(length)));
            i = std::max(gather(region, i + 1, 1), i + 1);
            Runs runs;
            b.put(runs, line.substr(0, length), {});
            b.put(runs, "\n", {});
            inlineInto(runs, join(b, region.lines, 0, region.lines.size(), ' '), 0);
            b.paragraph(std::move(runs), context);
            continue;
        }
        if (begins(line, ">>> ") || line == ">>>") {
            const auto start = i;
            while (i < lines.size() && !lines[i].empty()) ++i;
            b.code(join(b, lines, start, i), {}, context);
            continue;
        }
        if (line[0] == '|' && (line.size() == 1 || line[1] == ' ')) { // line block
            Runs runs;
            for (bool first = true; i < lines.size() && !lines[i].empty(); ++i) {
                const bool fresh = lines[i][0] == '|' && (lines[i].size() == 1 || lines[i][1] == ' ');
                if (!fresh && !indent(lines[i])) break;
                if (!first) b.put(runs, fresh ? "\n" : " ", {});
                first = false;
                inlineInto(runs, trim(lines[i].substr(fresh ? 1 : 0)), 0);
            }
            b.paragraph(std::move(runs), context);
            continue;
        }
        if (begins(line, "+-") || begins(line, "+=")) {
            if (const auto end = gridTable(lines, i, context); end > i) {
                i = end;
                continue;
            }
        }
        if (line.size() > 2 && line[0] == '=' && line.find_first_not_of("= ") == npos && line.find(' ') != npos) {
            if (const auto end = simpleTable(lines, i, context); end > i) {
                i = end;
                continue;
            }
        }
        if (begins(line, "..") && (line.size() == 2 || line[2] == ' ')) {
            i = explicitMarkup(lines, i, context);
            continue;
        }
        if (begins(line, "__ ")) {
            ++b.c.anchorsDropped;
            for (++i; i < lines.size() && !lines[i].empty() && indent(lines[i]); ++i) {}
            continue;
        }
        if (line.size() >= 4 && adornment(line) && next.empty()) {
            b.rule(context);
            ++i;
            continue;
        }
        if (!next.empty() && indent(next)) { // definition list item
            if (line == "::") {
                i = literal(lines, i + 1, context);
                continue;
            }
            ++b.c.definitionsFlattened;
            b.paragraph(inlineRuns(line), context);
            Region region(b);
            i = gather(region, i + 1, 1);
            region.dedent();
            Context inner = context;
            ++inner.depth;
            blocks(region.lines, inner);
            continue;
        }
        const auto start = i;
        while (i < lines.size() && !lines[i].empty() && !indent(lines[i])) ++i;
        auto text = join(b, lines, start, i, ' ');
        bool code = false;
        if (text.size() >= 2 && text.ends_with("::") && !text.ends_with("\\::")) {
            code = true;
            text.resize(text.size() - (text.size() == 2 || text[text.size() - 3] == ' ' ? 2 : 1));
        }
        b.paragraph(inlineRuns(trim(text)), context);
        if (code) i = literal(lines, i, context);
    }
}

std::size_t Rst::explicitMarkup(const Lines& lines, std::size_t i, const Context& context) {
    const auto line = lines[i];
    const auto text = trim(line.substr(2));
    if (text.empty() && (i + 1 >= lines.size() || lines[i + 1].empty())) {
        ++b.c.commentsDropped;
        return i + 1;
    }
    Region region(b);
    region.add(text);
    auto end = i + 1;
    for (; end < lines.size() && (lines[end].empty() || indent(lines[end])); ++end) region.add(lines[end]);
    const auto before = region.lines.size();
    region.trimEnd();
    end = std::max(end - (before - region.lines.size()), i + 1);
    region.dedent(1);
    if (text.size() > 1 && text[0] == '[') { // footnote or citation
        const auto close = text.find(']');
        if (close != npos && close > 1 && (close + 1 == text.size() || text[close + 1] == ' ')) {
            ++b.c.footnotesKept;
            Runs runs;
            b.put(runs, text.substr(0, close + 1), {});
            b.put(runs, " ", {});
            std::size_t stop = 1;
            while (stop < region.lines.size() && !region.lines[stop].empty()) ++stop;
            region.lines[0] = trim(text.substr(close + 1));
            inlineInto(runs, join(b, region.lines, 0, stop, ' '), 0);
            b.paragraph(std::move(runs), context);
            Region rest(b);
            for (; stop < region.lines.size(); ++stop) rest.add(region.lines[stop]);
            Context inner = context;
            ++inner.depth;
            blocks(rest.lines, inner);
            return end;
        }
    }
    if (text.size() > 1 && text[0] == '_' && text.find(':') != npos) {
        ++b.c.anchorsDropped;
        return end;
    }
    std::size_t argument = 0;
    if (text.size() > 1 && text[0] == '|') {
        const auto close = text.find('|', 1);
        if (close != npos) {
            const auto rest = trim(text.substr(close + 1));
            const auto name = rest.substr(0, directiveName(rest, argument));
            if (same(name, "replace") || same(name, "image") || same(name, "unicode")) {
                ++b.c.metadataDropped; // its text appears where it is used
                return end;
            }
            if (!name.empty()) {
                ++b.c.literalConstructs;
                b.code(join(b, lines, i, end), {}, context);
                return end;
            }
        }
    }
    if (const auto length = directiveName(text, argument)) {
        directive(lowered(text.substr(0, length)), trim(text.substr(argument)), region, lines, i, end, context);
        return end;
    }
    ++b.c.commentsDropped;
    return end;
}
void Rst::image(sv address, const Lines& options, const Context& context) {
    sv alternative, target;
    for (const auto line : options) {
        if (begins(line, ":alt:")) alternative = trim(line.substr(5));
        else if (begins(line, ":target:")) target = trim(line.substr(8));
        else if (!line.empty()) ++b.c.attributesDropped;
    }
    ++b.c.imagesReplaced;
    std::string link(target);
    if (link.size() > 1 && link.back() == '_') {
        const auto name = link.front() == '`' && link.size() > 3 ? link.substr(1, link.size() - 3) : link.substr(0, link.size() - 1);
        link.clear();
        if (!resolve(name, link)) ++b.c.internalLinksFlattened;
    }
    Style style;
    style.link = link;
    if (!link.empty()) ++b.c.links;
    Runs runs;
    b.put(runs, alternative.empty() ? address : alternative, style);
    b.paragraph(std::move(runs), context);
}
void Rst::directive(sv name, sv argument, const Region& body, const Lines& all, std::size_t from, std::size_t to, const Context& context) {
    // Options follow directly; content comes after them.
    const auto& lines = body.lines;
    std::size_t content = 1;
    Lines options;
    if (name != "note" || argument.empty())
        while (content < lines.size() && !lines[content].empty()) {
            std::size_t x = 0, y = 0;
            const bool option = field(lines[content], x, y);
            if (!option && (options.empty() || !indent(lines[content]))) break;
            options.push_back(lines[content++]);
        }
    while (content < lines.size() && lines[content].empty()) ++content;
    Region rest(b);
    for (auto i = content; i < lines.size(); ++i) rest.add(lines[i]);
    Context inner = context;
    ++inner.depth;
    if (name == "code" || name == "code-block" || name == "sourcecode" || name == "highlight-block" || name == "parsed-literal" || name == "math"
        || name == "prompt" || name == "ipython") {
        for (const auto option : options)
            if (!begins(option, ":class: code")) ++b.c.attributesDropped;
        auto code = join(b, rest.lines, 0, rest.lines.size());
        auto language = name == "math" ? sv("latex") : argument;
        if ((name == "math" || name == "parsed-literal") && !argument.empty()) code.insert(0, std::string(argument) + "\n");
        if (name == "parsed-literal") {
            language = {};
            std::string plain;
            for (const auto& run : inlineRuns(code)) plain += run.text;
            code = std::move(plain);
        }
        if (language.find(' ') != npos) language = language.substr(0, language.find(' '));
        b.code(std::move(code), language, context);
        return;
    }
    if (name == "image" || name == "figure") {
        image(argument, options, context);
        blocks(rest.lines, inner);
        return;
    }
    if (name == "list-table" || name == "csv-table" || name == "table") {
        bool done = false;
        if (name == "list-table") {
            const auto before = b.document.blocks.size();
            if (!argument.empty()) {
                ++b.c.captionsKept;
                b.paragraph(inlineRuns(argument), context);
            }
            done = listTable(rest.lines, context);
            if (done) b.c.attributesDropped += options.size();
            if (!done && b.document.blocks.size() > before) argument = {};
        } else if (name == "table") {
            if (!argument.empty()) {
                ++b.c.captionsKept;
                b.paragraph(inlineRuns(argument), context);
            }
            b.c.attributesDropped += options.size();
            blocks(rest.lines, inner);
            done = true;
        } else {
            std::string header;
            bool plain = true;
            for (const auto option : options) {
                if (begins(option, ":header:")) header = std::string(trim(option.substr(8))) + "\n";
                else if (begins(option, ":file:") || begins(option, ":url:") || begins(option, ":delim:") || begins(option, ":quote:") || begins(option, ":escape:")) plain = false;
                else ++b.c.attributesDropped;
            }
            if (plain) {
                if (!argument.empty()) {
                    ++b.c.captionsKept;
                    b.paragraph(inlineRuns(argument), context);
                }
                Grid grid(b);
                for (const auto& values : csv(b, header + join(b, rest.lines, 0, rest.lines.size()), ',')) {
                    grid.row();
                    for (const auto& value : values) {
                        auto runs = inlineRuns(value);
                        b.tidy(runs);
                        grid.cell(std::move(runs));
                    }
                }
                b.table(grid.finish(), context);
                done = true;
            }
        }
        if (done) return;
    }
    if (labelled(name)) {
        ++b.c.admonitions;
        b.c.attributesDropped += options.size();
        std::string label(name);
        if (!label.empty() && label[0] >= 'a') label[0] = static_cast<char>(label[0] - 32);
        const bool titled = name == "admonition" || name == "topic" || name == "sidebar" || name == "rubric" || name == "tab" || name == "tab-item"
            || name == "dropdown" || name == "centered";
        if (name == "seealso") label = "See also";
        else if (name == "versionadded") label = "New in version";
        else if (name == "versionchanged") label = "Changed in version";
        else if (name == "deprecated") label = "Deprecated since version";
        Runs runs;
        Style bold;
        bold.bold = true;
        if (titled && !argument.empty()) inlineInto(runs, argument, 0);
        else b.put(runs, label, bold);
        if (name.substr(0, 7) == "version" || name == "deprecated") {
            const auto cut = std::min(argument.find(' '), argument.size());
            b.put(runs, " ", bold);
            b.put(runs, argument.substr(0, cut), bold);
            argument = trim(argument.substr(cut));
        }
        b.paragraph(std::move(runs), context);
        if (!titled && options.empty()) { // the text may start on the line of the name
            Region whole(b);
            whole.add(trim(argument));
            for (std::size_t i = 1; i < lines.size(); ++i) whole.add(lines[i]);
            blocks(whole.lines, inner);
            return;
        }
        if (!titled && !trim(argument).empty()) b.paragraph(inlineRuns(trim(argument)), context);
        blocks(rest.lines, inner);
        return;
    }
    if (container(name)) {
        b.c.attributesDropped += options.size() + !argument.empty();
        if ((name == "header" || name == "footer" || name == "highlights" || name == "epigraph" || name == "pull-quote") && !argument.empty())
            b.paragraph(inlineRuns(argument), context);
        blocks(rest.lines, inner);
        return;
    }
    ++b.c.literalConstructs;
    b.code(join(b, all, from, to), {}, context);
}

// A cell is a small document of its own, flattened to lines.
doc::Cell Rst::cell(const Lines& lines, unsigned depth) {
    std::size_t first = 0, last = lines.size();
    while (first < last && lines[first].empty()) ++first;
    while (last > first && lines[last - 1].empty()) --last;
    if (first == last) return {};
    Region region(b);
    for (auto i = first; i < last; ++i) region.add(lines[i]);
    region.dedent();
    Subdocument part(b);
    Context context;
    context.depth = depth + 2;
    blocks(region.lines, context);
    return part.flatten();
}
bool Rst::listTable(const Lines& lines, const Context& context) {
    Grid grid(b);
    std::size_t i = 0;
    while (i < lines.size()) {
        if (lines[i].empty()) {
            ++i;
            continue;
        }
        const auto mark = bullet(lines[i]);
        if (!mark.kind) return false;
        Region row(b);
        row.add(lines[i].substr(std::min(lines[i].size(), mark.indentation)));
        for (++i; i < lines.size() && (lines[i].empty() || indent(lines[i])); ++i) row.add(lines[i].substr(std::min(lines[i].size(), mark.indentation)));
        grid.row();
        std::size_t k = 0;
        while (k < row.lines.size()) {
            if (row.lines[k].empty()) {
                ++k;
                continue;
            }
            const auto inner = bullet(row.lines[k]);
            if (!inner.kind) return false;
            Region part(b);
            part.add(row.lines[k].substr(std::min(row.lines[k].size(), inner.indentation)));
            for (++k; k < row.lines.size() && (row.lines[k].empty() || indent(row.lines[k])); ++k) part.add(row.lines[k].substr(std::min(indent(row.lines[k]), inner.indentation)));
            grid.cell(cell(part.lines, context.depth));
        }
    }
    if (!grid.rowCount()) return false;
    b.table(grid.finish(), context);
    return true;
}

namespace {
constexpr char32_t filler = 0xFFFFFFFF; // second column of a wide character
constexpr char32_t cluster = 0x40000000; // plus an index: a base character with its combining marks
using Clusters = std::vector<std::string>;
std::u32string cells(sv line, Clusters& clusters) {
    std::u32string out;
    for (std::size_t i = 0, length = 0; i < line.size(); i += length) {
        const auto c = decodeAt(line, i, length);
        const auto taken = columns(c);
        if (taken || out.empty()) {
            out += c;
            if (taken == 2) out += filler;
            continue;
        }
        auto& base = out[out.size() - (out.back() == filler && out.size() > 1 ? 2 : 1)];
        if (base < cluster) {
            std::string text;
            appendUtf8(text, base);
            clusters.push_back(std::move(text));
            base = cluster + static_cast<char32_t>(clusters.size() - 1);
        }
        appendUtf8(clusters[base - cluster], c);
    }
    return out;
}
std::string bytes(std::u32string_view s, const Clusters& clusters) {
    std::string out;
    for (const auto c : s) {
        if (c == filler) continue;
        if (c >= cluster) out += clusters[c - cluster];
        else appendUtf8(out, c);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
}
std::size_t Rst::gridTable(const Lines& lines, std::size_t start, const Context& context) {
    auto end = start;
    while (end < lines.size() && !lines[end].empty() && (lines[end][0] == '+' || lines[end][0] == '|')) ++end;
    while (end > start && lines[end - 1][0] != '+') --end;
    if (end < start + 3) return start;
    std::vector<std::u32string> grid;
    Clusters clusters;
    std::size_t columnsTotal = 0;
    for (auto i = start; i < end; ++i) {
        b.text(lines[i].size() * 4);
        b.work(lines[i].size());
        auto row = cells(lines[i], clusters);
        columnsTotal = std::max(columnsTotal, row.size());
        grid.push_back(std::move(row));
    }
    const auto height = grid.size();
    b.text(static_cast<std::uint64_t>(columnsTotal) * height * sizeof(char32_t)); // padding of short rows
    b.work(static_cast<std::uint64_t>(columnsTotal) * height);
    for (auto& row : grid) row.resize(columnsTotal, U' ');
    if (columnsTotal < 3) return start;
    // The "=" separator is an ordinary rule once the header is known to be the first row.
    for (std::size_t y = 1; y + 1 < height; ++y)
        if (grid[y].find_first_not_of(U"+=") == npos)
            std::replace(grid[y].begin(), grid[y].end(), U'=', U'-');
    if (grid[0].find_first_not_of(U"+-") != npos && grid[0].find_first_not_of(U"+=") != npos) return start;
    std::replace(grid[0].begin(), grid[0].end(), U'=', U'-');
    struct Box { std::size_t top, left, bottom, right; };
    std::vector<Box> boxes;
    std::vector<std::size_t> done(columnsTotal, 0); // per column: first row not covered yet
    std::vector<std::size_t> tops{0};
    const auto bottomLeft = [&](std::size_t top, std::size_t left, std::size_t right, std::size_t y) {
        for (auto x = left + 1; x < right; ++x) {
            b.work(1);
            if (grid[y][x] != U'-' && grid[y][x] != U'+') return false;
        }
        for (auto k = top + 1; k <= y; ++k) {
            b.work(1);
            if (grid[k][left] != U'|' && grid[k][left] != U'+') return false;
        }
        return grid[y][left] == U'+';
    };
    // Scans in reading order of upper left corners.
    for (std::size_t top = 0; top + 1 < height; ++top) {
        for (std::size_t left = 0; left + 1 < columnsTotal; ++left) {
            b.work(1);
            if (grid[top][left] != U'+' || done[left] > top) continue;
            bool found = false;
            for (auto right = left + 1; right < columnsTotal && !found; ++right) {
                b.work(1);
                const auto mark = grid[top][right];
                if (mark != U'+' && mark != U'-') break;
                if (mark != U'+') continue;
                for (auto y = top + 1; y < height; ++y) {
                    b.work(1);
                    const auto side = grid[y][right];
                    if (side == U'+' && bottomLeft(top, left, right, y)) {
                        boxes.push_back({top, left, y, right});
                        b.items();
                        for (auto x = left; x < right; ++x) done[x] = y;
                        found = true;
                        break;
                    }
                    if (side != U'+' && side != U'|') break;
                }
            }
            if (found) left = boxes.back().right - 1;
        }
    }
    // Every position must be covered, otherwise the drawing is not a table.
    for (std::size_t x = 0; x + 1 < columnsTotal; ++x)
        if (done[x] + 1 != height) return start;
    std::vector<std::size_t> xs, ys;
    for (const auto& box : boxes) {
        xs.push_back(box.left);
        ys.push_back(box.top);
    }
    const auto unique = [](std::vector<std::size_t>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    unique(xs);
    unique(ys);
    const auto span = [](const std::vector<std::size_t>& values, std::size_t from, std::size_t to) {
        return static_cast<std::size_t>(std::lower_bound(values.begin(), values.end(), to) - std::lower_bound(values.begin(), values.end(), from));
    };
    Grid table(b);
    std::size_t row = npos;
    for (const auto& box : boxes) {
        if (box.top != row) {
            table.row();
            row = box.top;
        }
        std::vector<std::string> text;
        for (auto y = box.top + 1; y < box.bottom; ++y) {
            b.work(box.right - box.left);
            text.push_back(bytes(std::u32string_view(grid[y]).substr(box.left + 1, box.right - box.left - 1), clusters));
        }
        table.cell(cell(Lines(text.begin(), text.end()), context.depth), span(xs, box.left, box.right), span(ys, box.top, box.bottom));
    }
    b.table(table.finish(), context);
    return end;
}
std::size_t Rst::simpleTable(const Lines& lines, std::size_t start, const Context& context) {
    const auto border = [](sv line) { return !line.empty() && line[0] == '=' && line.find_first_not_of("= ") == npos; };
    std::size_t end = npos, seen = 0;
    for (auto i = start + 1; i < lines.size(); ++i) {
        b.work(1);
        if (!border(lines[i])) continue;
        if (++seen == 2 || i + 1 == lines.size() || lines[i + 1].empty()) {
            end = i;
            break;
        }
    }
    if (end == npos) return start;
    std::vector<std::pair<std::size_t, std::size_t>> columns; // start and end, in character columns
    const auto top = lines[start];
    for (std::size_t x = 0; x < top.size();) {
        const auto from = top.find('=', x);
        if (from == npos) break;
        auto to = top.find(' ', from);
        if (to == npos) to = top.size();
        b.items();
        columns.emplace_back(from, to);
        x = to;
    }
    struct Part { std::size_t first, count; std::vector<std::string> text; };
    Grid table(b);
    std::vector<Part> row;
    std::vector<std::pair<std::size_t, std::size_t>> pending; // column spans given by an underline, for the row above
    const auto flush = [&] {
        if (row.empty()) return;
        table.row();
        for (auto& part : row) table.cell(cell(Lines(part.text.begin(), part.text.end()), context.depth), part.count);
        row.clear();
    };
    bool fresh = true;
    Clusters clusters;
    std::vector<std::u32string> block; // lines of the current row
    const auto finishRow = [&] {
        if (block.empty()) return;
        auto layout = pending;
        if (layout.empty())
            for (std::size_t k = 0; k < columns.size(); ++k) layout.emplace_back(k, 1);
        // Text that crosses a column gap joins the columns.
        for (std::size_t k = 0; k + 1 < layout.size();) {
            const auto gap = columns[layout[k + 1].first].first;
            const bool crossed = std::any_of(block.begin(), block.end(), [&](const std::u32string& line) {
                return gap < line.size() && line[gap - 1] != U' ' && line[gap] != U' ';
            });
            b.work(block.size());
            if (crossed) {
                layout[k].second += layout[k + 1].second;
                layout.erase(layout.begin() + static_cast<std::ptrdiff_t>(k) + 1);
            } else ++k;
        }
        for (std::size_t k = 0; k < layout.size(); ++k) {
            Part part{layout[k].first, layout[k].second, {}};
            const auto from = columns[part.first].first;
            const auto to = k + 1 < layout.size() ? columns[layout[k + 1].first].first : npos;
            for (const auto& line : block)
                part.text.push_back(from < line.size() ? bytes(std::u32string_view(line).substr(from, to == npos ? npos : to - from), clusters) : std::string{});
            row.push_back(std::move(part));
        }
        flush();
        block.clear();
        pending.clear();
    };
    for (auto i = start + 1; i < end; ++i) {
        const auto line = lines[i];
        b.work(line.size() + 1);
        if (border(line)) {
            finishRow();
            fresh = true;
            continue;
        }
        if (line.empty()) {
            if (!block.empty()) block.emplace_back();
            fresh = false;
            continue;
        }
        if (line[0] == '-' && line.find_first_not_of("- ") == npos && line.size() >= 3 && !block.empty()) {
            for (std::size_t x = 0; x < line.size();) {
                const auto from = line.find('-', x);
                if (from == npos) break;
                auto to = line.find(' ', from);
                if (to == npos) to = line.size();
                std::size_t first = columns.size(), count = 0;
                for (std::size_t k = 0; k < columns.size(); ++k)
                    if (columns[k].first >= from && columns[k].first < to) {
                        first = std::min(first, k);
                        ++count;
                    }
                b.work(columns.size());
                if (count) pending.emplace_back(first, count);
                x = to;
            }
            finishRow();
            fresh = true;
            continue;
        }
        auto wide = cells(line, clusters);
        b.text(wide.size() * 4);
        const auto first = columns[0];
        const bool filled = std::any_of(wide.begin() + static_cast<std::ptrdiff_t>(std::min(first.first, wide.size())),
            wide.begin() + static_cast<std::ptrdiff_t>(std::min(first.second, wide.size())), [](char32_t c) { return c != U' '; });
        if (filled || fresh) finishRow();
        fresh = false;
        block.push_back(std::move(wide));
    }
    finishRow();
    if (!table.rowCount()) return start;
    b.table(table.finish(), context);
    return end + 1;
}
void ReadRst(Builder& builder, sv text) {
    Rst(builder).read(text);
}
} // namespace arken::fmt::markupr::detail
