#include "detail.hpp"
#include <algorithm>
#include <utility>

namespace arken::fmt::markupr::detail {
namespace {
// Private marks inside the prepared text; the source holds no control characters.
constexpr char literalMark = '\x01', markEnd = '\x02', blockMark = '\x03', quoteOpen = '\x04', quoteClose = '\x05', hardBreak = '\x06';

class Wiki {
public:
    explicit Wiki(Builder& builder) : b(builder) {}
    void read(sv source) {
        const auto text = templates(protect(source));
        const auto lines = split(b, text);
        blocks(lines);
    }

private:
    struct Literal { std::string text, language; };
    struct Quote { const char* at; std::size_t letters; unsigned kind; std::size_t length; }; // literal apostrophes, then 0, 2, 3 or 5
    struct State { bool bold = false, italic = false; };
    Builder& b;
    std::vector<Literal> literals_;
    std::vector<Quote> quotes_;
    unsigned quoteDepth_ = 0;

    std::string mark(char kind, std::string text, sv language = {}) {
        b.items();
        b.text(text.size() + language.size());
        literals_.push_back({std::move(text), std::string(language)});
        return kind + std::to_string(literals_.size() - 1) + markEnd;
    }
    // Comments, references and everything whose content is not wikitext.
    std::string protect(sv s) {
        std::string out;
        std::map<std::string, std::size_t, std::less<>> missing;
        const auto closing = [&](sv name, std::size_t from, std::size_t& next) -> std::size_t {
            const auto known = missing.find(name);
            if (known != missing.end() && from >= known->second) return npos;
            const auto needle = "</" + std::string(name);
            for (auto at = from;; ++at) {
                const auto start = at;
                at = findCi(s, needle, at);
                b.work((at == npos ? s.size() : at) - start + 1);
                if (at == npos) break;
                auto end = at + needle.size();
                while (end < s.size() && space(s[end])) ++end;
                if (end < s.size() && s[end] == '>') {
                    next = end + 1;
                    return at;
                }
            }
            missing[std::string(name)] = from;
            return npos;
        };
        const auto dropLine = [&](std::size_t& i) { // a line that held only what was dropped goes with it
            auto end = i;
            while (end < s.size() && (s[end] == ' ' || s[end] == '\t')) ++end;
            auto start = out.size();
            while (start && (out[start - 1] == ' ' || out[start - 1] == '\t')) --start;
            b.work(out.size() - start + 1);
            if (start && out[start - 1] != '\n') return;
            if (end < s.size() && s[end] != '\n') return;
            out.resize(start);
            i = std::min(end + 1, s.size());
        };
        std::size_t i = 0;
        while (i < s.size()) {
            const auto open = s.find('<', i);
            b.work((open == npos ? s.size() : open) - i + 1);
            out += s.substr(i, open == npos ? npos : open - i);
            if (open == npos) break;
            i = open;
            if (begins(s.substr(i), "<!--")) {
                const auto end = s.find("-->", i + 4);
                ++b.c.commentsDropped;
                i = end == npos ? s.size() : end + 3;
                dropLine(i);
                continue;
            }
            const auto tag = tagAt(s, i);
            if (!tag.length) {
                out += s[i++];
                continue;
            }
            const auto name = lowered(tag.name);
            const auto inside = i + tag.length;
            std::size_t next = inside;
            const auto raw = [&](std::initializer_list<sv> names) {
                return !tag.closing && oneOf(name, names);
            };
            if (raw({"nowiki", "pre", "syntaxhighlight", "source", "math", "chem", "ref", "gallery", "score", "timeline", "templatedata", "includeonly", "graph", "mapframe"})) {
                const auto end = tag.selfClosing ? inside : closing(name, inside, next);
                if (end != npos) {
                    const auto content = s.substr(inside, end - inside);
                    if (name == "ref") ++b.c.referencesDropped;
                    else if (name == "includeonly") ++b.c.hiddenTextDropped;
                    else if (name == "nowiki") {
                        auto text = decoded(content);
                        std::replace(text.begin(), text.end(), '\n', ' ');
                        out += mark(literalMark, std::move(text));
                    } else if (name == "math" || name == "chem") {
                        ++b.c.literalConstructs;
                        out += mark(literalMark, std::string(trim(content)));
                    } else if (name == "syntaxhighlight" || name == "source") {
                        const bool inlineCode = findCi(tag.attributes, " inline", 0) != npos;
                        if (inlineCode) {
                            ++b.c.inlineCodeFlattened;
                            out += mark(literalMark, std::string(content));
                        } else out += "\n" + mark(blockMark, std::string(content), attribute(tag.attributes, "lang")) + "\n";
                    } else {
                        if (name != "pre") ++b.c.literalConstructs;
                        std::string text(content);
                        if (name == "pre") {
                            text.clear();
                            for (std::size_t k = 0; k < content.size();) {
                                const auto inner = content[k] == '<' ? tagAt(content, k) : Tag{};
                                if (inner.length && same(inner.name, "nowiki")) k += inner.length;
                                else text += content[k++];
                            }
                            text = decoded(text);
                        }
                        out += "\n" + mark(blockMark, std::move(text)) + "\n";
                    }
                    i = next;
                    if (name == "ref") continue;
                    if (name == "includeonly") dropLine(i);
                    continue;
                }
            }
            i = inside;
            if (name == "blockquote") {
                out += '\n';
                out += tag.closing ? quoteClose : quoteOpen;
                out += '\n';
            } else if (name == "br") out += hardBreak;
            else if (name == "hr") out += "\n----\n";
            else if (name == "p") {
                ++b.c.htmlTagsDropped;
                out += "\n\n";
            } else if (name == "li" && !tag.closing) {
                ++b.c.htmlTagsDropped;
                out += "\n* ";
            } else if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
                ++b.c.htmlTagsDropped;
                const std::string level(static_cast<std::size_t>(name[1] - '0'), '=');
                out += tag.closing ? level + "\n" : "\n" + level;
            } else out += s.substr(open, tag.length);
        }
        return out;
    }
    // Removes {{templates}} and {{{parameters}}} with everything nested in them.
    std::string templates(const std::string& s) {
        struct Open { std::size_t at, count; };
        std::vector<Open> stack;
        std::vector<std::pair<std::size_t, std::size_t>> cuts;
        b.work(s.size() * 2);
        for (std::size_t i = 0; i < s.size();) {
            if (s[i] != '{' && s[i] != '}') {
                ++i;
                continue;
            }
            auto end = i;
            while (end < s.size() && s[end] == s[i]) ++end;
            auto count = end - i;
            if (s[i] == '{') {
                if (count >= 2) stack.push_back({i, count});
            } else {
                auto at = i;
                while (count >= 2 && !stack.empty()) {
                    auto& top = stack.back();
                    const std::size_t taken = top.count >= 3 && count >= 3 ? 3 : 2;
                    const auto start = top.at + top.count - taken;
                    at += taken;
                    count -= taken;
                    top.count -= taken;
                    while (!cuts.empty() && cuts.back().first >= start) cuts.pop_back();
                    cuts.emplace_back(start, at);
                    ++b.c.templatesDropped;
                    if (top.count < 2) stack.pop_back();
                }
            }
            i = end;
        }
        std::string out;
        std::size_t at = 0;
        for (const auto& [from, to] : cuts) {
            out.append(s, at, from - at);
            at = to;
        }
        out.append(s, at, npos);
        return out;
    }

    Runs runs(sv text) {
        findQuotes(text);
        Runs out;
        State state;
        inlineInto(out, text, state, {}, 0);
        return out;
    }
    // MediaWiki's apostrophe rules, line by line.
    void findQuotes(sv s) {
        quotes_.clear();
        std::size_t start = 0;
        while (start <= s.size()) {
            auto end = s.find('\n', start);
            if (end == npos) end = s.size();
            const auto first = quotes_.size();
            std::size_t bold = 0, italic = 0;
            for (auto i = start; i < end;) {
                b.work(1);
                if (s[i] != '\'') {
                    ++i;
                    continue;
                }
                auto stop = i;
                while (stop < end && s[stop] == '\'') ++stop;
                const auto count = stop - i;
                if (count >= 2) {
                    const unsigned kind = count >= 5 ? 5 : count >= 3 ? 3 : 2;
                    quotes_.push_back({s.data() + i, count == 4 ? 1 : count - kind, kind, count});
                    bold += kind != 2;
                    italic += kind != 3;
                }
                i = stop;
            }
            if (bold % 2 && italic % 2) {
                std::size_t single = npos, multi = npos, gap = npos;
                for (auto k = first; k < quotes_.size(); ++k) {
                    if (quotes_[k].kind != 3) continue;
                    const auto at = static_cast<std::size_t>(quotes_[k].at - s.data()) + quotes_[k].letters;
                    const char one = at > start ? s[at - 1] : ' ';
                    const char two = at > start + 1 ? s[at - 2] : ' ';
                    if (one == ' ') {
                        if (gap == npos) gap = k;
                    } else if (two == ' ') {
                        if (single == npos) single = k;
                    } else if (multi == npos) multi = k;
                }
                const auto chosen = single != npos ? single : multi != npos ? multi : gap;
                if (chosen != npos) {
                    quotes_[chosen].kind = 2;
                    ++quotes_[chosen].letters;
                }
            }
            start = end + 1;
        }
    }
    void inlineInto(Runs& out, sv s, State& state, sv address, unsigned depth) {
        std::string plain;
        std::size_t noBracket = 0; // no "]" between here and this position
        const auto flush = [&] {
            Style style;
            style.bold = state.bold;
            style.italic = state.italic;
            style.link = address;
            b.put(out, plain, style);
            plain.clear();
        };
        std::size_t i = 0;
        while (i < s.size()) {
            b.work(1);
            const char c = s[i];
            if (c == '\n') {
                flush();
                if (depth == 0) state = {};
                plain += ' ';
                ++i;
                continue;
            }
            if (c == hardBreak) {
                plain += '\n';
                ++i;
                continue;
            }
            if (c == literalMark || c == blockMark) {
                const auto& literal = literals_[number(s.substr(i + 1, 12), 0, literals_.size() - 1)];
                if (c == blockMark) {
                    ++b.c.cellBlocksFlattened;
                    plain += '\n' + literal.text + '\n';
                } else plain += literal.text;
                i = s.find(markEnd, i) + 1;
                continue;
            }
            if (c == quoteOpen || c == quoteClose) {
                ++i;
                continue;
            }
            if (c == '\'' && i + 1 < s.size() && s[i + 1] == '\'') {
                const auto quote = std::lower_bound(quotes_.begin(), quotes_.end(), s.data() + i, [](const Quote& q, const char* at) { return q.at < at; });
                if (quote != quotes_.end() && quote->at == s.data() + i) {
                    plain.append(quote->letters, '\'');
                    flush();
                    if (quote->kind != 2) state.bold = !state.bold;
                    if (quote->kind != 3) state.italic = !state.italic;
                    i += quote->length;
                    continue;
                }
            }
            if (c == '&') {
                if (const auto length = reference(s, i, plain)) {
                    i += length;
                    continue;
                }
            }
            if (c == '<') {
                const auto tag = tagAt(s, i);
                if (tag.length && same(tag.name, "img")) {
                    ++b.c.imagesReplaced;
                    plain += imageText(tag);
                    i += tag.length;
                    continue;
                }
                if (tag.length && htmlName(tag.name)) {
                    flush();
                    if (oneOf(tag.name, {"b", "strong"})) state.bold = !tag.closing;
                    else if (oneOf(tag.name, {"i", "em"})) state.italic = !tag.closing;
                    else if (oneOf(tag.name, {"code", "tt", "kbd", "samp"})) b.c.inlineCodeFlattened += !tag.closing;
                    else ++b.c.htmlTagsDropped;
                    if (separates(tag.name)) plain += ' ';
                    i += tag.length;
                    continue;
                }
            }
            if (c == '[' && begins(s.substr(i), "[[") && depth < 8) {
                std::size_t level = 1, end = i + 2;
                const bool nested = picture(s.substr(i + 2, 24));
                while (end + 1 < s.size()) {
                    b.work(1);
                    if (s[end] == ']' && s[end + 1] == ']') {
                        if (--level == 0) break;
                        end += 2;
                    } else if (s[end] == '[' && s[end + 1] == '[') {
                        if (!nested) {
                            level = 0;
                            end = s.size();
                            break;
                        }
                        ++level;
                        end += 2;
                    } else if (s[end] == '\n' && !nested && s.substr(i, end - i).find('|') == npos) {
                        end = s.size();
                        break;
                    } else ++end;
                }
                if (end + 1 < s.size() && end > i + 2) {
                    flush();
                    internal(out, s.substr(i + 2, end - i - 2), state, address, depth);
                    i = end + 2;
                    continue;
                }
                plain += "[[";
                i += 2;
                continue;
            }
            if (c == '[' && i >= noBracket && i + 1 < s.size() && (scheme(s, i + 1) || (begins(s.substr(i), "[//") && i + 3 < s.size() && alnum(s[i + 3])))) {
                auto end = i + 1;
                while (end < s.size() && s[end] != ']' && s[end] != '\n') ++end;
                b.work(end - i);
                if (end == s.size() || s[end] != ']') noBracket = end;
                else {
                    flush();
                    auto stop = i + 1;
                    while (stop < end && static_cast<unsigned char>(s[stop]) > ' ' && s[stop] != '<' && s[stop] != '"' && !begins(s.substr(stop), "''")) ++stop;
                    const auto target = decoded(s.substr(i + 1, stop - i - 1));
                    const auto text = trim(s.substr(stop, end - stop));
                    ++b.c.links;
                    if (text.empty()) {
                        Style style;
                        style.bold = state.bold;
                        style.italic = state.italic;
                        style.link = target;
                        b.put(out, target, style);
                    } else if (depth < 8) inlineInto(out, text, state, target, depth + 1);
                    i = end + 1;
                    continue;
                }
            }
            if (address.empty())
                if (const auto length = scheme(s, i)) {
                    auto end = addressEnd(s, i, "[]|{}");
                    end = std::min(end, i + std::min(s.substr(i, end - i).find("''"), end - i));
                    if (end > i + length) {
                        flush();
                        const auto target = decoded(s.substr(i, end - i));
                        Style style;
                        style.bold = state.bold;
                        style.italic = state.italic;
                        style.link = target;
                        ++b.c.links;
                        b.put(out, target, style);
                        i = end;
                        continue;
                    }
                }
            if (c == '_' && begins(s.substr(i), "__")) {
                auto end = i + 2;
                while (end < s.size() && end - i < 32 && s[end] >= 'A' && s[end] <= 'Z') ++end;
                if (end > i + 4 && begins(s.substr(end), "__")) {
                    ++b.c.metadataDropped;
                    i = end + 2;
                    continue;
                }
            }
            plain += c;
            ++i;
        }
        flush();
    }
    static bool picture(sv target) {
        target = trim(target);
        for (const sv space : {sv("file:"), sv("image:"), sv("datei:"), sv("bild:"), sv("fichier:"), sv("archivo:"), sv("imagen:"), sv("bestand:"), sv("arquivo:")})
            if (starts(target, space)) return true;
        return false;
    }
    void internal(Runs& out, sv inside, State& state, sv address, unsigned depth) {
        auto pipe = inside.find('|');
        auto target = trim(inside.substr(0, pipe));
        for (const sv space : {sv("category:"), sv("kategorie:"), sv("cat\xC3\xA9gorie:"), sv("categor\xC3\xAD" "a:"), sv("categoria:")})
            if (starts(target, space)) {
                ++b.c.metadataDropped;
                return;
            }
        if (picture(target)) {
            // The caption is the last part that is not a display option.
            ++b.c.imagesReplaced;
            sv caption, alternative;
            std::size_t start = pipe == npos ? inside.size() : pipe + 1, level = 0;
            for (auto i = start; i <= inside.size() && pipe != npos; ++i) {
                b.work(1);
                if (i < inside.size() && begins(inside.substr(i), "[[")) ++level;
                else if (i < inside.size() && begins(inside.substr(i), "]]") && level) --level;
                if (i < inside.size() && (inside[i] != '|' || level)) continue;
                const auto part = trim(inside.substr(start, i - start));
                start = i + 1;
                if (starts(part, "alt=")) alternative = part.substr(4);
                else if (!part.empty() && !oneOf(part, {"thumb", "thumbnail", "frame", "framed", "frameless", "border", "left", "right", "center", "none", "upright",
                    "baseline", "middle", "sub", "super", "top", "text-top", "bottom", "text-bottom", "mini", "hochkant", "links", "rechts", "gauche", "droite", "vignette"})
                    && !(part.size() > 2 && part.ends_with("px") && (digit(part[0]) || part[0] == 'x')) && !starts(part, "upright=") && !starts(part, "link=")
                    && !starts(part, "class=") && !starts(part, "page=") && !starts(part, "lang=") && !starts(part, "thumb=")) caption = part;
            }
            if (caption.empty()) caption = alternative.empty() ? target.substr(target.find(':') + 1) : alternative;
            State inner = state;
            b.put(out, " ", {});
            inlineInto(out, caption, inner, address, depth + 1);
            b.put(out, " ", {});
            return;
        }
        ++b.c.internalLinksFlattened;
        if (begins(target, ":")) target.remove_prefix(1);
        auto text = pipe == npos ? target : inside.substr(pipe + 1);
        if (trim(text).empty()) { // "[[Help:Page (x)|]]" shows "Page"
            text = target.substr(target.find(':') == npos ? 0 : target.find(':') + 1);
            if (const auto paren = text.rfind(" ("); paren != npos) text = text.substr(0, paren);
        }
        inlineInto(out, text, state, address, depth + 1);
    }

    [[nodiscard]] Context context() const {
        Context result;
        result.quote = quoteDepth_ > 0;
        return result;
    }
    void blocks(const Lines& lines) {
        std::string text;
        Item item;
        bool open = false; // `item` may take continuation lines
        const auto flush = [&] {
            if (!text.empty()) b.paragraph(runs(text), context());
            text.clear();
        };
        for (std::size_t i = 0; i < lines.size();) {
            b.work(1);
            const auto line = lines[i];
            const auto t = trim(line);
            if (t.empty()) {
                flush();
                open = false;
                ++i;
                continue;
            }
            if (t[0] == quoteOpen || t[0] == quoteClose) {
                flush();
                if (t[0] == quoteOpen) ++quoteDepth_;
                else if (quoteDepth_) --quoteDepth_;
                ++i;
                continue;
            }
            if (t[0] == blockMark && t.back() == markEnd && t.find(markEnd) == t.size() - 1) {
                flush();
                const auto& literal = literals_[number(t.substr(1), 0, literals_.size() - 1)];
                Context where = context();
                if (open) where.item = &item;
                b.code(literal.text, literal.language, where);
                ++i;
                continue;
            }
            const auto table = t.find_first_not_of(':');
            if (table != npos && begins(t.substr(table), "{|")) {
                flush();
                open = false;
                i = readTable(lines, i);
                continue;
            }
            if (line[0] == '=' && t.size() >= 3 && t.back() == '=' && !allOf(t, '=')) {
                flush();
                open = false;
                const auto left = t.find_first_not_of('=');
                const auto right = t.size() - 1 - t.find_last_not_of('=');
                const auto level = std::min({left, right, std::size_t(6)});
                b.heading(level, runs(trim(t.substr(level, t.size() - 2 * level))));
                ++i;
                continue;
            }
            if (begins(line, "----")) {
                flush();
                open = false;
                b.rule(context());
                const auto rest = trim(line.substr(std::min(line.find_first_not_of('-'), line.size())));
                if (!rest.empty()) text = rest;
                ++i;
                continue;
            }
            if (starts(line, "#redirect")) {
                flush();
                b.paragraph(runs(t), context());
                ++i;
                continue;
            }
            const auto prefix = std::min(line.find_first_not_of("*#:;"), line.size());
            if (prefix) {
                flush();
                const auto marks = line.substr(0, prefix);
                const auto body = trim(line.substr(prefix));
                const auto level = static_cast<std::size_t>(std::count_if(marks.begin(), marks.end(), [](char c) { return c == '*' || c == '#'; }));
                const char kind = marks.back();
                if (kind == '*' || kind == '#') {
                    Context where = context();
                    where.level = static_cast<unsigned>(std::min<std::size_t>(level - 1, 100));
                    item = b.item(where, kind == '#');
                    where.item = &item;
                    open = true;
                    b.paragraph(runs(body), where);
                    b.place(item);
                } else {
                    Context where = context();
                    if (level && open) where.item = &item;
                    else {
                        open = false;
                        ++(marks.find(';') != npos ? b.c.definitionsFlattened : b.c.indentsFlattened);
                    }
                    auto term = body;
                    sv definition;
                    if (kind == ';') { // "; term : definition"
                        std::size_t depth = 0;
                        for (std::size_t k = 0; k < body.size(); ++k) {
                            depth += body[k] == '[' || body[k] == '<';
                            if ((body[k] == ']' || body[k] == '>') && depth) --depth;
                            if (body[k] != ':' || depth || begins(body.substr(k), "://")) continue;
                            term = trim(body.substr(0, k));
                            definition = trim(body.substr(k + 1));
                            break;
                        }
                    }
                    b.paragraph(runs(term), where);
                    if (!definition.empty()) b.paragraph(runs(definition), where);
                }
                ++i;
                continue;
            }
            if (line[0] == ' ' && text.empty()) { // preformatted, with inline markup
                std::string code;
                const auto start = i;
                for (; i < lines.size() && lines[i].size() > 1 && lines[i][0] == ' ' && lines[i].find(blockMark) == npos; ++i) {
                    if (!code.empty()) code += '\n';
                    Runs out = runs(lines[i].substr(1));
                    for (const auto& run : out) code += run.text;
                }
                if (blank(code)) {
                    if (i == start) {
                        text = t;
                        ++i;
                    }
                    continue;
                }
                b.code(std::move(code), {}, context());
                open = false;
                continue;
            }
            open = false;
            if (!text.empty()) text += '\n';
            text += t;
            ++i;
        }
        flush();
    }
    Runs cell(sv text) {
        Runs out;
        std::string piece;
        std::size_t pieces = 0;
        const auto flush = [&] {
            if (blank(piece)) {
                piece.clear();
                return;
            }
            if (pieces++) b.put(out, "\n", {});
            auto part = runs(trim(piece));
            for (const auto& run : part) {
                Style style;
                style.bold = run.bold;
                style.italic = run.italic;
                style.link = run.link;
                b.put(out, run.text, style);
            }
            piece.clear();
        };
        std::size_t at = 0;
        while (at < text.size()) {
            auto end = text.find('\n', at);
            if (end == npos) end = text.size();
            const auto line = trim(text.substr(at, end - at));
            at = end + 1;
            if (line.empty() || line[0] == '*' || line[0] == '#' || line[0] == ':' || line[0] == ';') flush();
            if (!piece.empty()) piece += '\n';
            piece += line;
        }
        flush();
        if (pieces > 1) ++b.c.cellBlocksFlattened;
        b.tidy(out);
        return out;
    }
    std::size_t readTable(const Lines& lines, std::size_t i) {
        Grid grid(b);
        std::string text;
        sv attributes;
        bool open = false, caption = false, fresh = true;
        const auto flush = [&] {
            if (caption) {
                ++b.c.captionsKept;
                b.paragraph(cell(text), context());
            } else if (open) {
                const auto columns = number(attribute(attributes, "colspan"), 1, 1000);
                const auto rows = number(attribute(attributes, "rowspan"), 1, 65535);
                if (std::exchange(fresh, false)) grid.row();
                grid.cell(cell(text), columns, rows);
            }
            open = caption = false;
            text.clear();
            attributes = {};
        };
        const auto begin = [&](sv part) {
            flush();
            open = true;
            const auto pipe = part.find('|');
            const auto link = part.find("[[");
            if (pipe != npos && (link == npos || pipe < link) && part.substr(0, pipe).find(literalMark) == npos) {
                attributes = part.substr(0, pipe);
                part = part.substr(pipe + 1);
            }
            text = trim(part);
        };
        std::size_t nested = 0;
        for (++i; i < lines.size(); ++i) {
            const auto line = trim(lines[i]);
            b.work(line.size() + 1);
            if (begins(line, "{|")) {
                ++nested;
                ++b.c.cellBlocksFlattened;
                continue;
            }
            if (begins(line, "|}")) {
                if (!nested) {
                    ++i;
                    break;
                }
                --nested;
                continue;
            }
            if (nested) { // contents of an inner table as lines of the cell
                if (begins(line, "|-")) continue;
                auto rest = line;
                if (!rest.empty() && (rest[0] == '|' || rest[0] == '!')) rest.remove_prefix(1);
                if (const auto pipe = rest.find('|'); pipe != npos && pipe + 1 < rest.size() && rest[pipe + 1] != '|' && rest.find("[[") > pipe && rest.find('=') < pipe)
                    rest.remove_prefix(pipe + 1);
                text += "\n\n" + std::string(rest);
                continue;
            }
            if (begins(line, "|-")) {
                flush();
                fresh = true; // rows without cells do not exist
                continue;
            }
            if (begins(line, "|+")) {
                flush();
                caption = true;
                auto part = line.substr(2);
                if (const auto pipe = part.find('|'); pipe != npos && part.find("[[") > pipe && part.find('=') < pipe) part.remove_prefix(pipe + 1);
                text = trim(part);
                continue;
            }
            if (!line.empty() && (line[0] == '|' || line[0] == '!')) {
                const bool header = line[0] == '!';
                auto rest = line.substr(1);
                std::size_t at = 0, bars = rest.find("||"), marks = header ? rest.find("!!") : npos;
                for (;;) {
                    if (bars != npos && bars < at) bars = rest.find("||", at);
                    if (marks != npos && marks < at) marks = rest.find("!!", at);
                    const auto next = std::min(bars, marks);
                    begin(rest.substr(at, next == npos ? npos : next - at));
                    if (next == npos) break;
                    at = next + 2;
                }
                continue;
            }
            if (open || caption) {
                text += '\n';
                text += line;
            } else if (!line.empty()) b.paragraph(runs(line), context());
        }
        flush();
        b.table(grid.finish(), context());
        return i;
    }
};
}
void ReadMediawiki(Builder& builder, sv text) {
    Wiki(builder).read(text);
}
} // namespace arken::fmt::markupr::detail
