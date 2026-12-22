#include "asciidoc.hpp"
#include <algorithm>

namespace arken::fmt::markupr::detail {
std::string Asciidoc::attributes(sv s) {
    std::string out;
    if (s.find('{') == npos) return std::string(s);
    b.work(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '{') {
            const auto end = s.substr(i, 80).find('}');
            if (end != npos && end > 1) {
                const auto it = values_.find(lowered(s.substr(i + 1, end - 1)));
                if (it != values_.end()) {
                    if (!out.empty() && out.back() == '\\') { // escaped reference
                        out.pop_back();
                        out += s.substr(i, end + 1);
                    } else {
                        b.work(it->second.size());
                        if (it->second.size() + out.size() > b.textLeft()) throw Stop{Error::text_limit};
                        out += it->second;
                    }
                    i += end + 1;
                    continue;
                }
            }
        }
        out += s[i++];
    }
    return out;
}
Runs Asciidoc::runs(sv text) {
    Runs out;
    const auto resolved = attributes(text);
    inlineInto(out, resolved, {}, 0);
    return out;
}
namespace {
// End of a macro's "[...]" starting at the bracket; "\]" does not close it.
std::size_t bracket(sv s, std::size_t at) {
    for (auto i = at + 1; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == ']') ++i;
        else if (s[i] == ']') return i;
    }
    return npos;
}
std::string label(sv s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (s[i] != '\\' || i + 1 >= s.size() || s[i + 1] != ']') out += s[i];
    return out;
}
// Link text without named attributes: "Text,window=_blank", "\"a, b\",role=x", "Text^".
std::string linkText(sv s) {
    auto text = label(trim(s));
    if (text.size() > 1 && text.front() == '"') {
        const auto end = text.find('"', 1);
        if (end != std::string::npos) text = text.substr(1, end - 1);
    } else if (const auto equals = text.find('='); equals != std::string::npos) {
        const auto comma = text.rfind(',', equals);
        const auto name = sv(text).substr(comma == std::string::npos ? 0 : comma + 1, equals - (comma == std::string::npos ? 0 : comma + 1));
        const bool named = !trim(name).empty() && std::all_of(trim(name).begin(), trim(name).end(), [](char c) { return alnum(c) || c == '-' || c == '_' || c == '%'; });
        if (named) text.resize(comma == std::string::npos ? 0 : comma);
        if (named)
            if (const auto first = text.find(','); first != std::string::npos && text.find('=') > first && text.find('=') != std::string::npos) text.resize(first);
    }
    while (!text.empty() && text.back() == '^') text.pop_back();
    return text;
}
constexpr sv macros[] = {"link:", "xref:", "image:", "icon:", "kbd:", "btn:", "menu:", "footnote:", "footnoteref:", "pass:", "stem:", "latexmath:", "asciimath:", "anchor:",
    "mailto:", "indexterm:", "indexterm2:", "http://", "https://", "ftp://", "irc://"};
std::size_t macroAt(sv s, std::size_t at) {
    if (at >= s.size() || !alpha(s[at]) || sv("lxikbmfpsahi").find(lower(s[at])) == npos) return 0;
    for (const auto name : macros)
        if (begins(s.substr(at), name)) return name.size();
    return 0;
}
}
bool Asciidoc::macro(Runs& out, sv s, std::size_t& at, const Style& style, unsigned depth, std::size_t& noBracket) {
    const auto length = macroAt(s, at);
    const auto name = s.substr(at, length);
    if (!length || (wordBefore(s, at) && !begins(name, "footnote") && name != "link:")) return false;
    const auto put = [&](sv text, const Style& how) {
        if (depth < maximumDepth) inlineInto(out, text, how, depth + 1);
        else b.put(out, text, how);
    };
    if (name.ends_with("://")) { // address, optionally with a text in brackets
        if (!style.link.empty()) return false;
        auto end = at + length;
        std::size_t open = 0;
        while (end < s.size() && !space(s[end]) && s[end] != '[' && s[end] != '<' && s[end] != '>' && s[end] != '"' && s[end] != '`' && !begins(s.substr(end), "\xE2\x80\x8B")) {
            open += s[end] == '(';
            ++end;
        }
        b.work(end - at);
        if (end == at + length) return false;
        Style inner = style;
        if (end < s.size() && s[end] == '[' && end < noBracket) {
            const auto close = bracket(s, end);
            if (close == npos) {
                b.work(s.size() - end);
                noBracket = end;
            } else {
                b.work(close - end);
                const auto target = decoded(s.substr(at, end - at));
                inner.link = target;
                const auto text = linkText(s.substr(end + 1, close - end - 1));
                ++b.c.links;
                if (text.empty()) b.put(out, target, inner);
                else put(text, inner);
                at = close + 1;
                return true;
            }
        }
        end = addressEnd(s.substr(0, end), at, "[");
        if (end <= at + length) return false;
        const auto target = decoded(s.substr(at, end - at));
        inner.link = target;
        ++b.c.links;
        b.put(out, target, inner);
        at = end;
        return true;
    }
    // name:target[text]
    auto open = at + length;
    if (begins(s.substr(open), "++")) { // passthrough around the target
        const auto end = s.find("++", open + 2);
        open = end == npos ? open : end + 2;
    }
    while (open < s.size() && s[open] != '[' && !space(s[open])) ++open;
    b.work(open - at);
    if (open >= s.size() || s[open] != '[' || open >= noBracket) return false;
    const auto close = bracket(s, open);
    if (close == npos) {
        noBracket = open;
        b.work(s.size() - open);
        return false;
    }
    b.work(close - open);
    auto target = s.substr(at + length, open - at - length);
    const auto inside = s.substr(open + 1, close - open - 1);
    if (begins(target, "++") && target.size() >= 4 && target.ends_with("++")) target = target.substr(2, target.size() - 4);
    if (name == "link:" || name == "mailto:") {
        if (target.empty()) return false;
        const auto address = decoded(name == "mailto:" ? "mailto:" + std::string(target) : std::string(target));
        Style inner = style;
        inner.link = address;
        const auto text = linkText(inside);
        ++b.c.links;
        if (text.empty()) b.put(out, target, inner);
        else put(text, inner);
    } else if (name == "xref:") {
        const auto text = linkText(inside);
        ++b.c.internalLinksFlattened;
        if (text.empty()) b.put(out, target, style);
        else put(text, style);
    } else if (name == "image:") {
        if (target.empty()) return false;
        ++b.c.imagesReplaced;
        auto text = label(inside.substr(0, inside.find(',')));
        if (text.find('=') != std::string::npos && text.find('"') == std::string::npos) text.clear();
        if (const auto alternative = attribute(inside, "alt"); !alternative.empty()) text = alternative;
        if (text.size() > 1 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
        const auto address = attribute(inside, "link");
        Style inner = style;
        std::string full = address;
        if (absolute(address)) { // attribute() ends unquoted values at "/"
            const auto from = inside.find(address);
            if (from != npos && from && inside[from - 1] == '=') full = inside.substr(from, std::min(inside.find_first_of(", ]", from), inside.size()) - from);
        }
        if (!full.empty() && style.link.empty()) {
            inner.link = full;
            ++b.c.links;
        }
        b.put(out, text.empty() ? target : sv(text), inner);
    } else if (name == "icon:" || name == "anchor:" || name == "indexterm:") ++(name == "anchor:" ? b.c.anchorsDropped : b.c.macrosDropped);
    else if (begins(name, "footnote")) {
        ++b.c.footnotesKept;
        b.put(out, " [", style);
        put(label(inside), style);
        b.put(out, "]", style);
    } else if (name == "menu:") {
        ++b.c.stylesDropped;
        b.put(out, target, style);
        if (!inside.empty()) {
            b.put(out, " > ", style);
            b.put(out, inside, style);
        }
    } else if (name == "kbd:" || name == "btn:" || name == "indexterm2:") {
        ++b.c.stylesDropped;
        b.put(out, label(inside), style);
    } else { // pass, stem
        ++(name == "pass:" ? b.c.stylesDropped : b.c.literalConstructs);
        if (name == "pass:" && (target.find('q') != npos || target.find('n') != npos)) put(label(inside), style);
        else b.put(out, label(inside), style);
    }
    at = close + 1;
    return true;
}
void Asciidoc::inlineInto(Runs& out, sv s, const Style& style, unsigned depth) {
    // Closing marks known to be missing from a position on: constrained, then unconstrained.
    std::array<std::size_t, 16> missing;
    missing.fill(npos);
    const sv marks = "*_`#^~+";
    std::size_t noBracket = npos, noReference = npos;
    std::array<std::size_t, 2> noQuote{npos, npos};
    std::array<std::size_t, 8> noMark;
    noMark.fill(npos);
    std::string plain;
    const auto flush = [&] {
        b.put(out, plain, style);
        plain.clear();
    };
    const auto word = [&](std::size_t i) { return wordAt(s, i) || (i < s.size() && s[i] == '_'); };
    // Finds the end of a formatted span opening at i; length is 1 or 2 marks.
    const auto span = [&](std::size_t i, std::size_t kind, std::size_t& length) -> std::size_t {
        const char c = s[i];
        const bool twice = i + 1 < s.size() && s[i + 1] == c;
        if (twice && c != '^' && c != '~' && i < missing[8 + kind]) {
            for (auto end = i + 3; end + 1 < s.size(); ++end) {
                b.work(1);
                if (s[end] == c && s[end + 1] == c) {
                    length = 2;
                    if (c != '+') // the longest run closes: "***x***"
                        while (end + 2 < s.size() && s[end + 2] == c && end - i < 4096) ++end;
                    return end;
                }
            }
            missing[8 + kind] = i;
        }
        if (c == '^' || c == '~') { // no white space inside
            if (i + 1 >= s.size() || space(s[i + 1]) || twice) return npos;
            for (auto end = i + 2; end < s.size() && !space(s[end]); ++end) {
                b.work(1);
                if (s[end] == c) {
                    length = 1;
                    return end;
                }
            }
            return npos;
        }
        const bool fits = i + 1 < s.size() && !space(s[i + 1]) && !(i && (wordBefore(s, i) || s[i - 1] == ';' || s[i - 1] == ':' || s[i - 1] == '}' || s[i - 1] == '\\'));
        if (!fits || i >= missing[kind]) return npos;
        for (auto end = i + 2; end < s.size(); ++end) {
            b.work(1);
            if (s[end] == c && !space(s[end - 1]) && !word(end + 1) && !(end + 1 < s.size() && s[end + 1] == c)) {
                length = 1;
                return end;
            }
        }
        missing[kind] = i;
        return npos;
    };
    std::size_t i = 0;
    while (i < s.size()) {
        b.work(1);
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            const char next = s[i + 1];
            const auto kind = marks.find(next);
            if (kind != npos) {
                const auto run = std::min(s.find_first_not_of(next, i + 1), s.size()) - i - 1;
                // "\*x*": the mark is text only where it would have been markup.
                const auto from = i + 1 + run;
                const auto close = from >= noMark[kind] ? npos : s.find(next, from);
                b.work(close == npos ? 1 : close - from);
                if (close == npos) noMark[kind] = std::min(noMark[kind], from);
                if (close != npos && !space(s[from])) {
                    plain.append(run, next);
                    i += 1 + run;
                    continue;
                }
            } else if (std::string ignored; next == '&' && reference(s, i + 1, ignored)) {
                plain += '&';
                i += 2;
                continue;
            } else if (next == '\'' || next == '<' || (next == '[' && begins(s.substr(i + 1), "[["))) {
                plain += next;
                i += 2;
                continue;
            } else if (next == '{' || macroAt(s, i + 1) || begins(s.substr(i + 1), "(C)") || begins(s.substr(i + 1), "(R)") || begins(s.substr(i + 1), "(TM)")
                || begins(s.substr(i + 1), "...") || begins(s.substr(i + 1), "--") || begins(s.substr(i + 1), "->") || begins(s.substr(i + 1), "=>")) {
                const auto name = macroAt(s, i + 1);
                plain += s.substr(i + 1, std::max<std::size_t>(name, 1));
                i += 1 + std::max<std::size_t>(name, 1);
                continue;
            }
            plain += c;
            ++i;
            continue;
        }
        if (c == '\n') {
            plain += ' ';
            ++i;
            continue;
        }
        if (c == ' ' && i + 1 < s.size() && s[i + 1] == '+' && (i + 2 == s.size() || s[i + 2] == '\n')) {
            plain += '\n';
            i = std::min(i + 3, s.size());
            continue;
        }
        if (c == '&') {
            if (const auto length = reference(s, i, plain)) {
                i += length;
                continue;
            }
        }
        if ((c == '"' || c == '\'') && i + 1 < s.size() && s[i + 1] == '`' && !wordBefore(s, i) && i < noQuote[c == '"']) { // "`quoted`"
            const auto end = s.find(c == '"' ? "`\"" : "`'", i + 2);
            b.work((end == npos ? s.size() : end) - i);
            if (end == npos) noQuote[c == '"'] = i;
            else if (end > i + 2) {
                plain += c == '"' ? "\xE2\x80\x9C" : "\xE2\x80\x98";
                flush();
                if (depth < maximumDepth) inlineInto(out, s.substr(i + 2, end - i - 2), style, depth + 1);
                else b.put(out, s.substr(i + 2, end - i - 2), style);
                plain += c == '"' ? "\xE2\x80\x9D" : "\xE2\x80\x99";
                i = end + 2;
                continue;
            }
        }
        if (c == '`' && i + 1 < s.size() && s[i + 1] == '\'' && wordBefore(s, i)) {
            plain += "\xE2\x80\x99";
            i += 2;
            continue;
        }
        if (c == '+' && begins(s.substr(i), "+++")) {
            const auto end = s.find("+++", i + 3);
            b.work((end == npos ? s.size() : end) - i);
            if (end != npos) {
                ++b.c.stylesDropped;
                plain += s.substr(i + 3, end - i - 3);
                i = end + 3;
                continue;
            }
        }
        if (c == '$' && begins(s.substr(i), "$$")) {
            const auto end = s.find("$$", i + 2);
            b.work((end == npos ? s.size() : end) - i);
            if (end != npos) {
                ++b.c.stylesDropped;
                plain += s.substr(i + 2, end - i - 2);
                i = end + 2;
                continue;
            }
        }
        if (c == '[' && !wordBefore(s, i)) {
            if (begins(s.substr(i), "[[")) { // [[anchor]]
                const auto end = s.substr(i, 200).find("]]");
                if (end != npos && end > 2 && (alpha(s[i + 2]) || s[i + 2] == '_') && s.substr(i + 2, end - 2).find_first_of("[]") == npos) {
                    ++b.c.anchorsDropped;
                    i += end + 2;
                    continue;
                }
            }
            const auto end = s.substr(i, 200).find(']');
            if (end != npos && end > 1 && i + end + 1 < s.size() && s.substr(i + 1, end - 1).find_first_of(" []") == npos) { // [role]#text#
                const auto kind = marks.find(s[i + end + 1]);
                std::size_t length = 0;
                if (kind != npos && s[i + end + 1] != '+' && span(i + end + 1, kind, length) != npos && (sv(".#%").find(s[i + 1]) != npos || s[i + end + 1] == '#')) {
                    ++b.c.attributesDropped;
                    i += end + 1;
                    continue;
                }
            }
        }
        const auto kind = marks.find(c);
        if (kind != npos) {
            std::size_t length = 0;
            const auto end = span(i, kind, length);
            if (end != npos) {
                flush();
                auto content = s.substr(i + length, end - i - length);
                Style inner = style;
                if (c == '*') inner.bold = true;
                else if (c == '_') inner.italic = true;
                else if (c == '`') ++b.c.inlineCodeFlattened;
                else ++b.c.stylesDropped;
                if (c == '`' && content.size() > 2 && content.front() == '+' && content.back() == '+') b.put(out, content.substr(1, content.size() - 2), inner);
                else if (c == '+' || depth >= maximumDepth) b.put(out, content, inner);
                else inlineInto(out, content, inner, depth + 1);
                i = end + length;
                continue;
            }
            if (i + 1 < s.size() && !space(s[i + 1]) && !wordBefore(s, i) && (c == '*' || c == '`')) ++b.c.unclosedMarkup;
            const auto run = std::min(s.find_first_not_of(c, i), s.size()) - i;
            plain.append(run, c);
            i += run;
            continue;
        }
        if (c == '<') {
            if (begins(s.substr(i), "<<") && i < noReference) {
                const auto end = s.find(">>", i + 2);
                b.work((end == npos ? s.size() : end) - i);
                if (end == npos) noReference = i;
                if (end != npos && end > i + 2 && !space(s[i + 2]) && s[i + 2] != '<') {
                    const auto inside = s.substr(i + 2, end - i - 2);
                    const auto comma = inside.find(',');
                    flush();
                    ++b.c.internalLinksFlattened;
                    const auto text = trim(comma == npos ? inside : inside.substr(comma + 1));
                    if (depth < maximumDepth) inlineInto(out, begins(text, "#") ? text.substr(1) : text, style, depth + 1);
                    else b.put(out, text, style);
                    i = end + 2;
                    continue;
                }
            } else if (i + 1 < s.size() && style.link.empty() && scheme(s, i + 1)) {
                const auto end = s.substr(i, 4096).find_first_of("> \n[");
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
        }
        if (alpha(c) && !wordBefore(s, i)) {
            if (macroAt(s, i)) {
                flush();
                if (macro(out, s, i, style, depth, noBracket)) continue;
            }
            auto end = i;
            while (end < s.size() && (alnum(s[end]) || (sv(".-_+%").find(s[end]) != npos && end + 1 < s.size() && alnum(s[end + 1]) && s[end] != '_'))) ++end;
            if (end < s.size() && s[end] == '@' && style.link.empty()) {
                const auto stop = addressEnd(s, end + 1, "@()[]{}/:\\*_+");
                if (stop > end + 3 && alnum(s[end + 1]) && s.substr(end + 1, stop - end - 1).find('.') != npos) {
                    flush();
                    const auto address = "mailto:" + std::string(s.substr(i, stop - i));
                    Style inner = style;
                    inner.link = address;
                    ++b.c.links;
                    b.put(out, s.substr(i, stop - i), inner);
                    i = stop;
                    continue;
                }
            }
            auto plainEnd = i;
            while (plainEnd < end && alnum(s[plainEnd])) ++plainEnd;
            b.work(end - i);
            // Footnotes and "link:" may follow a word directly.
            const auto run = s.substr(i, plainEnd - i);
            const std::size_t tail = !begins(s.substr(plainEnd), ":") ? 0 : run.ends_with("footnote") ? 8 : run.ends_with("link") ? 4 : 0;
            if (tail && run.size() > tail) {
                plain += run.substr(0, run.size() - tail);
                i = plainEnd - tail;
                flush();
                if (macro(out, s, i, style, depth, noBracket)) continue;
            }
            plain += s.substr(i, plainEnd - i);
            i = plainEnd;
            continue;
        }
        plain += c;
        ++i;
    }
    flush();
}
} // namespace arken::fmt::markupr::detail
