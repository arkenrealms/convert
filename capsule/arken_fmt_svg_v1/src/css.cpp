#include "detail.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

// A bounded CSS subset rewriter. The renderer stops at the first construct it cannot parse,
// so stylesheets and style attributes are tokenised here, reduced to rules it understands,
// and everything else is counted.
namespace arken::fmt::svg::detail {
std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}
std::string Lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
bool ReadNumber(std::string_view& text, double& value) {
    std::string_view s = text;
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    std::size_t i = 0;
    if (i < s.size() && s[i] == '-') ++i;
    if (i >= s.size() || !(IsDigit(s[i]) || s[i] == '.')) return false;
    double parsed = 0;
    const auto result = arken::number_text::FromChars(s.data(), s.data() + s.size(), parsed);
    if (result.ec != std::errc{} || !std::isfinite(parsed)) return false;
    value = parsed;
    text = std::string_view(result.ptr, std::size_t(s.data() + s.size() - result.ptr));
    return true;
}

namespace {
bool IsIdentStart(char c) { return IsAlpha(c) || c == '_' || c == '-'; }
bool IsIdent(char c) { return IsIdentStart(c) || IsDigit(c); }

// The properties the renderer implements (text properties are irrelevant: text is not drawn).
constexpr std::array rendered = {
    std::string_view("clip-path"), std::string_view("clip-rule"), std::string_view("color"), std::string_view("display"),
    std::string_view("fill"), std::string_view("fill-opacity"), std::string_view("fill-rule"), std::string_view("font-size"),
    std::string_view("marker-end"), std::string_view("marker-mid"), std::string_view("marker-start"), std::string_view("mask"),
    std::string_view("mask-type"), std::string_view("opacity"), std::string_view("overflow"), std::string_view("stop-color"),
    std::string_view("stop-opacity"), std::string_view("stroke"), std::string_view("stroke-dasharray"), std::string_view("stroke-dashoffset"),
    std::string_view("stroke-linecap"), std::string_view("stroke-linejoin"), std::string_view("stroke-miterlimit"),
    std::string_view("stroke-opacity"), std::string_view("stroke-width"), std::string_view("visibility")};
bool Rendered(std::string_view name) { return std::binary_search(rendered.begin(), rendered.end(), name); }

std::string StripComments(std::string_view css) {
    std::string out;
    out.reserve(css.size());
    char quote = 0;
    for (std::size_t i = 0; i < css.size(); ++i) {
        const char c = css[i];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            const auto end = css.find("*/", i + 2);
            out.push_back(' ');
            if (end == std::string_view::npos) break;
            i = end + 1;
            continue;
        }
        out.push_back(c);
    }
    return out;
}
// End of the token run that starts at `at` and stops at any of `stops` outside quotes and brackets.
std::size_t Scan(std::string_view s, std::size_t at, std::string_view stops) {
    char quote = 0;
    std::size_t depth = 0;
    for (; at < s.size(); ++at) {
        const char c = s[at];
        if (quote) {
            if (c == '\\' && at + 1 < s.size()) ++at;
            else if (c == quote || c == '\n') quote = 0;
        } else if (depth == 0 && stops.find(c) != std::string_view::npos) {
            return at;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(' || c == '[') {
            ++depth;
        } else if ((c == ')' || c == ']') && depth) {
            --depth;
        }
    }
    return at;
}
// End of a balanced {...} block; `at` points at '{'. Returns the index of the matching '}' or npos.
std::size_t BlockEnd(std::string_view s, std::size_t at) {
    char quote = 0;
    std::size_t depth = 0;
    for (; at < s.size(); ++at) {
        const char c = s[at];
        if (quote) {
            if (c == '\\' && at + 1 < s.size()) ++at;
            else if (c == quote || c == '\n') quote = 0;
        } else if (c == '"' || c == '\'') quote = c;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return at;
    }
    return std::string_view::npos;
}
bool IsNoop(std::string_view value) {
    return value.empty() || value == "none" || value == "normal" || value == "auto" || value == "srgb" || value == "optimizequality" || value == "fill" || value == "initial" || value == "inherit" || value == "unset";
}
void EmitDeclaration(std::string& out, std::string_view name, const std::string& value, bool important) {
    out.append(name).append(":").append(value);
    if (important) out.append("!important");
    out.push_back(';');
}
template <class F> void EachDeclaration(std::string_view css, F&& each) {
    std::size_t at = 0;
    while (at < css.size()) {
        const auto end = Scan(css, at, ";");
        const auto item = Trim(css.substr(at, end - at));
        at = end + 1;
        const auto colon = item.find(':');
        if (colon == std::string_view::npos) continue;
        const auto name = Lower(Trim(item.substr(0, colon)));
        auto value = Trim(item.substr(colon + 1));
        bool important = false;
        if (const auto bang = value.rfind('!'); bang != std::string_view::npos && Lower(Trim(value.substr(bang + 1))) == "important") {
            important = true;
            value = Trim(value.substr(0, bang));
        }
        if (name.empty() || !IsIdentStart(name.front()) || !std::all_of(name.begin(), name.end(), IsIdent)) continue;
        each(name, value, important);
    }
}
std::string Rewrite(std::string_view css, Omissions& omissions, bool keepImportant) {
    std::string out;
    EachDeclaration(css, [&](const std::string& name, std::string_view raw, bool important) {
        if (name.starts_with("--")) return;
        std::string value(raw);
        important = important && keepImportant;
        if (name == "marker") {
            for (const auto part : {"marker-start", "marker-mid", "marker-end"}) {
                auto copy = value;
                Omissions once = omissions;
                if (RewriteValue(part, copy, once)) EmitDeclaration(out, part, copy, important);
                if (std::string_view(part) == "marker-end") omissions = once;
            }
            return;
        }
        if (name == "filter" || name == "-webkit-filter" || name == "backdrop-filter") {
            if (!IsNoop(Lower(value))) ++omissions.filters;
            return;
        }
        if (!Rendered(name)) {
            static constexpr std::string_view visible[] = {"mix-blend-mode", "transform", "rotate", "scale", "translate", "paint-order",
                "vector-effect", "transform-origin", "color-interpolation", "image-rendering", "mask-mode", "d", "cx", "cy", "r", "rx", "ry", "x", "y", "width", "height", "clip", "background", "background-color"};
            for (const auto candidate : visible)
                if (name == candidate) CountUnsupported(value, omissions);
            return;
        }
        if (RewriteValue(name, value, omissions)) EmitDeclaration(out, name, value, important);
    });
    return out;
}

// Validates one complex selector against the renderer's selector grammar.
bool SelectorSupported(std::string_view s, bool nested) {
    s = Trim(s);
    if (s.empty()) return false;
    std::size_t i = 0;
    bool compound = false; // something consumed since the last combinator
    const auto ident = [&] {
        if (i >= s.size() || !IsIdentStart(s[i])) return false;
        while (i < s.size() && IsIdent(s[i])) ++i;
        return true;
    };
    const auto spaces = [&] { while (i < s.size() && IsSpace(s[i])) ++i; };
    while (i < s.size()) {
        const char c = s[i];
        if (IsSpace(c) || c == '>' || c == '+' || c == '~') {
            if (!compound) return false;
            spaces();
            if (i < s.size() && (s[i] == '>' || s[i] == '+' || s[i] == '~')) ++i;
            spaces();
            if (i >= s.size()) return false;
            compound = false;
        } else if (c == '*') {
            if (compound) return false;
            ++i;
            compound = true;
        } else if (c == '#' || c == '.') {
            ++i;
            if (!ident()) return false;
            compound = true;
        } else if (c == '[') {
            ++i;
            spaces();
            if (!ident()) return false;
            if (i < s.size() && std::string_view("*~^$|").find(s[i]) != std::string_view::npos) {
                ++i;
                if (i >= s.size() || s[i] != '=') return false;
            }
            if (i < s.size() && s[i] == '=') {
                ++i;
                spaces();
                if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
                    const auto end = s.find(s[i], i + 1);
                    if (end == std::string_view::npos) return false;
                    i = end + 1;
                } else if (!ident()) return false;
            }
            spaces();
            if (i >= s.size() || s[i] != ']') return false;
            ++i;
            compound = true;
        } else if (c == ':') {
            const auto start = ++i;
            if (!ident()) return false;
            const auto name = s.substr(start, i - start);
            if (name == "not") {
                if (nested || i >= s.size() || s[i] != '(') return false;
                const auto end = s.find(')', i);
                if (end == std::string_view::npos) return false;
                const auto inner = s.substr(i + 1, end - i - 1);
                if (inner.find_first_of(" ,>+~\t\r\n\"'") != std::string_view::npos || !SelectorSupported(inner, true)) return false;
                i = end + 1;
            } else if (name != "empty" && name != "root" && name != "first-child" && name != "last-child" && name != "only-child"
                       && name != "first-of-type" && name != "last-of-type" && name != "only-of-type") return false;
            else if (name == "only-of-type") return false; // parsed by the renderer but never matched
            compound = true;
        } else {
            if (compound || !ident()) return false;
            compound = true;
        }
    }
    return compound;
}
bool MediaApplies(std::string_view condition) {
    std::size_t at = 0;
    while (at <= condition.size()) {
        const auto end = std::min(condition.find(',', at), condition.size());
        auto query = Lower(Trim(condition.substr(at, end - at)));
        if (query.starts_with("only ")) query.erase(0, 5);
        if (query.empty() || query == "all" || query == "screen" || query == "(prefers-color-scheme:light)" || query == "(prefers-color-scheme: light)") return true;
        at = end + 1;
    }
    return false;
}
void RewriteRules(std::string_view css, Omissions& omissions, int depth, std::string& out) {
    std::size_t at = 0;
    while (at < css.size()) {
        if (IsSpace(css[at]) || css[at] == '}' || css[at] == ';') { ++at; continue; }
        if (css.substr(at).starts_with("<!--")) { at += 4; continue; }
        if (css.substr(at).starts_with("-->")) { at += 3; continue; }
        const auto stop = Scan(css, at, css[at] == '@' ? ";{" : "{");
        const auto prelude = Trim(css.substr(at, stop - at));
        if (stop >= css.size() || css[stop] == ';') {
            const auto rule = Lower(prelude.substr(0, 10));
            if (rule.starts_with("@import")) ++omissions.externalReferences;
            else if (!rule.starts_with("@charset") && !rule.starts_with("@namespace") && !prelude.empty()) ++omissions.cssRules;
            at = stop + 1;
            continue;
        }
        const auto end = BlockEnd(css, stop);
        const auto body = css.substr(stop + 1, (end == std::string_view::npos ? css.size() : end) - stop - 1);
        at = end == std::string_view::npos ? css.size() : end + 1;
        if (!prelude.empty() && prelude.front() == '@') {
            const auto name = Lower(prelude.substr(0, std::min<std::size_t>(prelude.size(), 32)));
            if (name.starts_with("@media")) {
                if (depth < 4 && MediaApplies(prelude.substr(6))) RewriteRules(body, omissions, depth + 1, out);
                else ++omissions.cssRules;
            } else if (name.starts_with("@keyframes") || name.starts_with("@-webkit-keyframes") || name.starts_with("@-moz-keyframes")) ++omissions.animations;
            else if (name.starts_with("@font-face")) continue; // text is reported separately
            else ++omissions.cssRules;
            continue;
        }
        std::string selectors;
        std::size_t part = 0;
        while (part <= prelude.size()) {
            const auto comma = Scan(prelude, part, ",");
            const auto selector = Trim(prelude.substr(part, comma - part));
            part = comma + 1;
            if (SelectorSupported(selector, false)) {
                if (!selectors.empty()) selectors.push_back(',');
                selectors.append(selector);
            } else ++omissions.cssRules;
        }
        if (selectors.empty()) continue;
        const auto declarations = Rewrite(body, omissions, true);
        if (!declarations.empty()) out.append(selectors).append("{").append(declarations).append("}\n");
    }
}
}

bool RewriteValue(std::string_view name, std::string& value, Omissions& omissions) {
    auto view = Trim(value);
    if (view.empty() || view.find_first_of("{}!<;") != std::string_view::npos) {
        if (!view.empty()) ++omissions.cssProperties;
        return false;
    }
    const auto lowered = view.size() <= 256 ? Lower(view) : std::string();
    if (lowered.find("var(") != std::string::npos || lowered.find("calc(") != std::string::npos) {
        ++omissions.cssProperties;
        return false;
    }
    if (lowered == "currentcolor") { value = "currentColor"; return true; }
    const bool reference = name == "clip-path" || name == "mask" || name.starts_with("marker");
    if (Lower(view.substr(0, std::min<std::size_t>(view.size(), 4))) == "url(") {
        const auto close = Scan(view, 3, " \t\r\n,"); // the bracket balances inside Scan
        auto target = Trim(view.substr(4, view.substr(0, close).rfind(')') == std::string_view::npos ? std::string_view::npos : view.substr(0, close).rfind(')') - 4));
        const auto rest = close < view.size() ? Trim(view.substr(close)) : std::string_view();
        // A paint has one reference and at most a colour after it.
        if (Lower(rest.substr(0, 4)) == "url(") { ++omissions.cssProperties; return false; }
        char quote = 0;
        if (target.size() >= 2 && (target.front() == '"' || target.front() == '\'') && target.back() == target.front()) {
            quote = target.front();
            target = Trim(target.substr(1, target.size() - 2));
        }
        if (target.empty() || target.front() != '#') {
            ++omissions.externalReferences;
            if (reference) return false;
            value = rest.empty() ? std::string("none") : std::string(rest);
            return RewriteValue(name, value, omissions);
        }
        std::string out = "url(";
        if (target.find_first_of("()\"'") != std::string_view::npos && !quote) return false;
        out.append(target).append(")");
        if (target.find(')') != std::string_view::npos) return false;
        if (!reference && !rest.empty()) {
            std::string fallback(rest);
            if (RewriteValue(name, fallback, omissions)) out.append(" ").append(fallback);
        }
        value = std::move(out);
        return true;
    }
    if (reference) {
        // Basic shapes and mask layers are outside the profile; "none" is the default.
        if (IsNoop(lowered)) { value = "none"; return true; }
        ++omissions.cssProperties;
        return false;
    }
    if ((lowered.starts_with("rgb") || lowered.starts_with("hsl")) && lowered.find(',') == std::string::npos) {
        // CSS Color 4 syntax: rgb(r g b / a) -> rgb(r, g, b, a).
        const auto open = lowered.find('('), close = lowered.rfind(')');
        if (open != std::string::npos && close != std::string::npos && close > open) {
            std::string out = lowered.substr(0, open + 1);
            bool gap = false;
            for (const char c : Trim(std::string_view(lowered).substr(open + 1, close - open - 1))) {
                if (IsSpace(c) || c == '/') { gap = true; continue; }
                if (gap) out.push_back(',');
                gap = false;
                out.push_back(c);
            }
            value = out + ")";
            return true;
        }
    }
    if (name == "overflow" && (lowered == "scroll" || lowered == "clip")) { value = "hidden"; return true; }
    if (name == "overflow" && lowered == "auto") { value = "visible"; return true; }
    if (const auto icc = view.find("icc-color("); icc != std::string_view::npos && icc > 0) view = Trim(view.substr(0, icc));
    if (lowered == "initial" || lowered == "unset" || lowered == "revert") return false;
    static constexpr std::string_view unsupported[] = {"context-fill", "context-stroke", "lab(", "lch(", "oklab(", "oklch(", "hwb(", "color(", "color-mix(", "light-dark("};
    for (const auto prefix : unsupported)
        if (lowered.starts_with(prefix)) { ++omissions.cssProperties; return false; }
    value = std::string(view);
    return true;
}
void CountUnsupported(std::string_view value, Omissions& omissions) {
    if (!IsNoop(value.size() < 64 ? Lower(Trim(value)) : std::string("x"))) ++omissions.cssProperties;
}
std::string RewriteDeclarations(std::string_view css, Omissions& omissions) {
    return Rewrite(StripComments(css), omissions, false);
}
std::string RewriteStyleSheet(std::string_view css, Omissions& omissions) {
    std::string out;
    RewriteRules(StripComments(css), omissions, 0, out);
    return out;
}
bool FindDeclaration(std::string_view css, std::string_view wanted, std::string& value) {
    bool found = false;
    EachDeclaration(StripComments(css), [&](const std::string& name, std::string_view text, bool) {
        if (name == wanted) { value = std::string(text); found = true; }
    });
    return found;
}
}
