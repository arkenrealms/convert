#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
// Decodes one scalar value; returns 0 length for malformed UTF-8.
std::size_t Decode(std::string_view s, std::size_t at, std::uint32_t& value) {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(s[i]); };
    const std::uint8_t lead = byte(at);
    if (lead < 0x80) { value = lead; return 1; }
    const std::size_t length = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
    if (lead < 0xC2 || lead > 0xF4 || length > s.size() - at) return 0;
    value = lead & (0x7Fu >> length);
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xC0) != 0x80) return 0;
        value = (value << 6) | (byte(at + i) & 0x3Fu);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) || value > 0x10FFFF
        || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    return length;
}
bool WideSpace(std::uint32_t c) {
    return c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) || c == 0x202F || c == 0x205F || c == 0x3000;
}
// Appends s to `out` with every line separator as LF and controls removed.
void Clean(std::string_view s, bool keepTabs, std::string& out, Counts& counts) {
    for (std::size_t i = 0; i < s.size();) {
        std::uint32_t c = 0;
        const auto length = Decode(s, i, c);
        if (!length) throw Abort{Error::invalid_text};
        if (c == '\r') {
            if (i + 1 >= s.size() || s[i + 1] != '\n') out.push_back('\n');
        } else if (c == '\n' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0x2028 || c == 0x2029) out.push_back('\n');
        else if (c == '\t') out.push_back(keepTabs ? '\t' : ' ');
        else if (c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xFEFF) ++counts.controlCharactersDropped;
        else out.append(s.substr(i, length));
        i += length;
    }
}
std::size_t LeadingSpace(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        std::uint32_t c = 0;
        const auto length = Decode(s, i, c);
        if (!length || (c != ' ' && !WideSpace(c))) break;
        i += length;
    }
    return i;
}
std::size_t TrailingSpace(std::string_view s) { // offset where trailing white space starts
    std::size_t end = s.size();
    while (end) {
        std::size_t start = end - 1;
        while (start && (static_cast<std::uint8_t>(s[start]) & 0xC0) == 0x80) --start;
        std::uint32_t c = 0;
        if (!Decode(s, start, c) || (c != ' ' && !WideSpace(c))) break;
        end = start;
    }
    return end;
}

struct Span { std::string text; std::string link; bool bold = false, italic = false; };
using Spans = std::vector<Span>;

void AppendText(Nodes& nodes, std::string_view text) {
    if (text.empty()) return;
    if (nodes.empty() || nodes.back().kind != NodeKind::text) nodes.emplace_back();
    nodes.back().text.append(text);
}
// Removes white space from the edges of `spans`, returning what was removed.
std::pair<std::string, std::string> Hoist(Spans& spans) {
    std::string lead, trail;
    std::size_t first = 0;
    for (; first < spans.size(); ++first) {
        auto& text = spans[first].text;
        const auto count = LeadingSpace(text);
        lead += text.substr(0, count);
        text.erase(0, count);
        if (!text.empty()) break;
    }
    spans.erase(spans.begin(), spans.begin() + static_cast<std::ptrdiff_t>(first));
    auto last = spans.size(); // spans after `last` are white space only
    while (last && TrailingSpace(spans[last - 1].text) == 0) --last;
    if (last) {
        auto& text = spans[last - 1].text;
        const auto end = TrailingSpace(text);
        trail = text.substr(end);
        text.resize(end);
    }
    for (auto i = last; i < spans.size(); ++i) trail += spans[i].text;
    spans.resize(last);
    return {std::move(lead), std::move(trail)};
}
// step 0 groups by link, 1 by bold, 2 by italic, 3 is text.
Nodes Tree(Spans spans, int step, Counts& counts) {
    Nodes result;
    if (step == 3) {
        for (const auto& span : spans) AppendText(result, span.text);
        return result;
    }
    const auto same = [step](const Span& a, const Span& b) {
        return step == 0 ? a.link == b.link : step == 1 ? a.bold == b.bold : a.italic == b.italic;
    };
    for (std::size_t i = 0; i < spans.size();) {
        auto j = i + 1;
        while (j < spans.size() && same(spans[i], spans[j])) ++j;
        Spans group(std::make_move_iterator(spans.begin() + static_cast<std::ptrdiff_t>(i)),
            std::make_move_iterator(spans.begin() + static_cast<std::ptrdiff_t>(j)));
        i = j;
        const bool marked = step == 0 ? !group.front().link.empty() : step == 1 ? group.front().bold : group.front().italic;
        const std::string link = step == 0 ? group.front().link : std::string();
        std::string lead, trail;
        if (marked) std::tie(lead, trail) = Hoist(group);
        AppendText(result, lead);
        if (!group.empty()) {
            auto inner = Tree(std::move(group), step + 1, counts);
            if (marked) {
                Node node;
                node.kind = step == 0 ? NodeKind::link : step == 1 ? NodeKind::bold : NodeKind::italic;
                node.text = link;
                node.children = std::move(inner);
                if (step == 0) ++counts.links;
                result.push_back(std::move(node));
            } else {
                for (auto& node : inner) {
                    if (node.kind == NodeKind::text) AppendText(result, node.text);
                    else result.push_back(std::move(node));
                }
            }
        } else if (marked && step == 0) ++counts.linksDropped; // white space only: no visible text to link
        AppendText(result, trail);
    }
    return result;
}

bool StartsNoCase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const char c = s[i] >= 'A' && s[i] <= 'Z' ? static_cast<char>(s[i] - 'A' + 'a') : s[i];
        if (c != prefix[i]) return false;
    }
    return true;
}
bool Hex(int c) { return Digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
// An admitted target with every character that could end or alter it in some syntax
// percent-encoded; empty when the target must not become a link.
std::string Target(std::string_view url) {
    url.remove_prefix(LeadingSpace(url));
    url = url.substr(0, TrailingSpace(url));
    std::string_view scheme;
    for (const std::string_view candidate : {std::string_view("http://"), std::string_view("https://"),
             std::string_view("ftp://"), std::string_view("mailto:")})
        if (StartsNoCase(url, candidate)) scheme = candidate;
    if (scheme.empty() || url.size() == scheme.size()) return {};
    if (scheme.ends_with("//") && In(static_cast<std::uint8_t>(url[scheme.size()]), "/?#[")) return {}; // no plain host
    static constexpr std::string_view safe = "-._~:/?#@!$&+,;=";
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out(scheme);
    for (std::size_t i = scheme.size(); i < url.size(); ++i) {
        const auto c = static_cast<std::uint8_t>(url[i]);
        if (c < 0x20 || c == 0x7F) return {};
        const bool escape = c == '%' && i + 2 < url.size() && Hex(static_cast<std::uint8_t>(url[i + 1])) && Hex(static_cast<std::uint8_t>(url[i + 2]));
        if (Alnum(c) || In(c, safe) || escape) { out.push_back(static_cast<char>(c)); continue; }
        out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]);
    }
    return out;
}
bool LineBlank(std::string_view line) { return line.find_first_not_of(" \t") == std::string_view::npos; }
}

Inline BuildInline(const std::vector<doc::Run>& runs, Counts& counts) {
    std::vector<Spans> split(1);
    for (std::size_t i = 0; i < runs.size();) {
        auto j = i + 1;
        while (j < runs.size() && runs[j].link == runs[i].link) ++j;
        std::string target;
        if (!runs[i].link.empty()) {
            target = Target(runs[i].link);
            if (target.empty()) ++counts.linksDropped;
        }
        bool visible = false;
        const auto firstLine = split.size() - 1, firstSpan = split.back().size(); // where this link starts
        for (std::size_t k = i; k < j; ++k) {
            std::string text;
            Clean(runs[k].text, false, text, counts);
            for (std::size_t at = 0; at <= text.size();) {
                const auto end = std::min(text.find('\n', at), text.size());
                const std::string_view piece(text.data() + at, end - at);
                if (LeadingSpace(piece) != piece.size()) visible = true;
                if (!piece.empty()) split.back().push_back(Span{std::string(piece), target, runs[k].bold, runs[k].italic});
                if (end < text.size()) split.emplace_back();
                at = end + 1;
            }
        }
        if (!visible && !target.empty()) { // a link without text shows its target
            split.resize(firstLine + 1); // only white space was added since then
            split.back().resize(firstSpan);
            split.back().push_back(Span{target.starts_with("mailto:") ? target.substr(7) : target, target, false, false});
        }
        i = j;
    }
    Inline result;
    for (auto& line : split) {
        (void)Hoist(line);
        if (line.empty()) continue;
        result.push_back(Tree(std::move(line), 0, counts));
    }
    return result;
}

void BuildCode(const doc::Block& block, Counts& counts, Code& code) {
    for (const auto& run : block.runs) Clean(run.text, true, code.text, counts);
    auto& text = code.text;
    // Blank lines at the edges carry nothing and several syntaxes strip them.
    while (!text.empty()) {
        const auto end = text.find('\n');
        if (!LineBlank(std::string_view(text).substr(0, end))) break;
        if (end == std::string::npos) { text.clear(); break; }
        const auto content = text.find_first_not_of(" \t\n");
        if (content == std::string::npos) { text.clear(); break; }
        text.erase(0, text.rfind('\n', content) + 1);
        ++counts.codeLayoutAdjusted;
    }
    bool trimmed = false, adjusted = false;
    while (!text.empty()) {
        const auto start = text.rfind('\n');
        if (start == std::string::npos || !LineBlank(std::string_view(text).substr(start + 1))) break;
        if (trimmed || start + 1 != text.size()) adjusted = true; // more than the line end of the last line
        trimmed = true;
        text.resize(start);
    }
    if (adjusted) ++counts.codeLayoutAdjusted;
    for (std::size_t at = 0; !text.empty() && at <= text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        code.lines.push_back(std::string_view(text).substr(at, end - at));
        at = end + 1;
    }
    if (!block.language.empty()) {
        const bool admitted = block.language.size() <= 32
            && std::all_of(block.language.begin(), block.language.end(), [](char c) {
                   const int u = static_cast<std::uint8_t>(c);
                   return Alnum(u) || In(u, "_+.#-");
               });
        if (admitted) code.language = block.language;
        else ++counts.codeLanguagesDropped;
    }
}

std::string PlainText(const Nodes& nodes) {
    std::string out;
    for (const auto& node : nodes) {
        if (node.kind == NodeKind::text) out += node.text;
        else out += PlainText(node.children);
    }
    return out;
}
bool HasStyle(const Nodes& nodes) {
    return std::any_of(nodes.begin(), nodes.end(), [](const Node& node) {
        return node.kind == NodeKind::bold || node.kind == NodeKind::italic || HasStyle(node.children);
    });
}

std::size_t EnumeratorEnd(std::string_view text, int next) {
    std::size_t i = 0;
    if (i < text.size() && text[i] == '(') ++i;
    const auto first = i;
    if (i < text.size() && text[i] == '#') ++i;
    else while (i < text.size() && Alnum(static_cast<std::uint8_t>(text[i]))) ++i;
    if (i == first || i >= text.size() || (text[i] != '.' && text[i] != ')')) return std::string_view::npos;
    // Letters count alone or as a roman number: "End." is a word, not an enumerator.
    const auto label = text.substr(first, i - first);
    const bool digits = label.find_first_not_of("0123456789") == std::string_view::npos;
    if (label.size() > 1 && !digits && label.find_first_not_of("ivxlcdmIVXLCDM") != std::string_view::npos) return std::string_view::npos;
    const int after = i + 1 < text.size() ? static_cast<std::uint8_t>(text[i + 1]) : next;
    return Blank(after) ? i : std::string_view::npos;
}
bool SchemeColon(std::string_view text, std::size_t at, int next) {
    if (Blank(next)) return false;
    std::size_t start = at;
    while (start && at - start < 32) {
        const int c = static_cast<std::uint8_t>(text[start - 1]);
        if (!Alnum(c) && !In(c, "+.-")) break;
        --start;
    }
    for (; start < at; ++start)
        if (Alpha(static_cast<std::uint8_t>(text[start]))) return true;
    return false;
}
bool ReferenceLike(std::string_view text) {
    for (std::size_t i = 1; i < text.size() && i < 40; ++i) {
        if (text[i] == ';') return i > 1;
        if (!Alnum(static_cast<std::uint8_t>(text[i])) && !(text[i] == '#' && i == 1)) return false;
    }
    return false;
}
std::string Reference(char c) { return "&#" + std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(c))) + ";"; }

void Writer::between(doc::BlockKind previous, doc::BlockKind next, const ListItem*) {
    out.put(previous == doc::BlockKind::list_item && next == previous ? "\n" : "\n\n");
}
void Writer::nodes(const Nodes& list, int previous, int next) {
    if (parent == NodeKind::text) marked = HasStyle(list);
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& node = list[i];
        const int after = i + 1 == list.size() ? next
            : list[i + 1].kind == NodeKind::text ? static_cast<int>(static_cast<std::uint8_t>(list[i + 1].text.front())) : kMarkup;
        if (node.kind == NodeKind::text) {
            escape(node.text, previous, after);
            previous = static_cast<std::uint8_t>(node.text.back());
        } else {
            element(node, previous, after);
            previous = kMarkup;
        }
    }
}
void Writer::lines(const Inline& content, std::string_view separator) {
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (i) out.put(separator);
        nodes(content[i], kEdge, kEdge);
    }
}
void Writer::flat(const Inline& content) {
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (i) { out.put(' '); ++counts.lineBreaksFlattened; }
        nodes(content[i], i ? ' ' : kEdge, i + 1 < content.size() ? ' ' : kEdge);
    }
}
} // namespace arken::fmt::markupw::detail
