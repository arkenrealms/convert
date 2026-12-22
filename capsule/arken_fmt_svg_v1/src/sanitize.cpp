#include "detail.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <vector>

// Bounded, iterative XML tokenizer. It checks well-formedness, resolves namespaces, removes
// what must never reach the renderer (external references, scripts, text, unknown elements)
// and writes a plain UTF-8 document that only uses constructs the renderer implements.
namespace arken::fmt::svg::detail {
namespace {
constexpr std::string_view svgNamespace = "http://www.w3.org/2000/svg";
constexpr std::string_view xlinkNamespace = "http://www.w3.org/1999/xlink";
constexpr std::size_t maximumBindings = 256; // namespace declarations in scope
constexpr std::string_view xmlNamespace = "http://www.w3.org/XML/1998/namespace";

void AppendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) out.push_back(char(cp));
    else if (cp < 0x800) { out.push_back(char(0xc0 | (cp >> 6))); out.push_back(char(0x80 | (cp & 0x3f))); }
    else if (cp < 0x10000) {
        out.push_back(char(0xe0 | (cp >> 12))); out.push_back(char(0x80 | ((cp >> 6) & 0x3f))); out.push_back(char(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(char(0xf0 | (cp >> 18))); out.push_back(char(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3f))); out.push_back(char(0x80 | (cp & 0x3f)));
    }
}
bool ValidUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<std::uint8_t>(s[i]);
        if (c < 0x80) {
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') return false;
            ++i;
            continue;
        }
        const std::size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        if (c < 0xc2 || c > 0xf4 || i + n > s.size()) return false;
        std::uint32_t cp = c & (0xffu >> (n + 1));
        for (std::size_t k = 1; k < n; ++k) {
            const auto next = static_cast<std::uint8_t>(s[i + k]);
            if ((next & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (next & 0x3f);
        }
        if ((n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp < 0xe000)) return false;
        i += n;
    }
    return true;
}
bool IsNameStart(char c) { return IsAlpha(c) || c == '_' || c == ':' || static_cast<std::uint8_t>(c) >= 0x80; }
bool IsName(char c) { return IsNameStart(c) || IsDigit(c) || c == '-' || c == '.'; }

// Decodes the five predefined entities and character references.
std::string DecodeEntities(std::string_view raw) {
    if (raw.find('&') == std::string_view::npos) return std::string(raw);
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        if (raw[i] != '&') { out.push_back(raw[i++]); continue; }
        const auto end = raw.substr(i, 16).find(';');
        if (end == std::string_view::npos) throw Failure{Error::undefined_entity};
        const auto name = raw.substr(i + 1, end - 1);
        i += end + 1;
        if (name == "amp") out.push_back('&');
        else if (name == "lt") out.push_back('<');
        else if (name == "gt") out.push_back('>');
        else if (name == "quot") out.push_back('"');
        else if (name == "apos") out.push_back('\'');
        else if (name.size() >= 2 && name[0] == '#') {
            const bool hex = name[1] == 'x';
            const auto digits = name.substr(hex ? 2 : 1);
            std::uint32_t cp = 0;
            const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (digits.empty() || result.ec != std::errc{} || result.ptr != digits.data() + digits.size() || cp > 0x10ffff
                || (cp >= 0xd800 && cp < 0xe000) || (cp < 0x20 && cp != 9 && cp != 10 && cp != 13)) throw Failure{Error::malformed_xml};
            AppendUtf8(out, cp);
        } else throw Failure{Error::undefined_entity};
    }
    return out;
}
void AppendEscaped(std::string& out, std::string_view text) {
    for (const char c : text) {
        if (c == '&') out.append("&amp;");
        else if (c == '<') out.append("&lt;");
        else if (c == '>') out.append("&gt;");
        else if (c == '"') out.append("&quot;");
        else out.push_back(c);
    }
}
void AppendAttribute(std::string& out, std::string_view name, std::string_view value) {
    out.push_back(' ');
    out.append(name).append("=\"");
    AppendEscaped(out, value);
    out.push_back('"');
}

enum class Kind { emit, text, foreignObject, script, animation, style, change, silent, unsupported };
Kind Classify(std::string_view name) {
    static constexpr std::string_view emitted[] = {"a", "circle", "clipPath", "defs", "ellipse", "g", "image", "line", "linearGradient",
        "marker", "mask", "path", "pattern", "polygon", "polyline", "radialGradient", "rect", "stop", "svg", "symbol", "use"};
    static constexpr std::string_view silent[] = {"title", "desc", "metadata", "filter", "view", "cursor", "font", "font-face", "color-profile"};
    if (std::find(std::begin(emitted), std::end(emitted), name) != std::end(emitted)) return Kind::emit;
    if (std::find(std::begin(silent), std::end(silent), name) != std::end(silent)) return Kind::silent;
    if (name == "text") return Kind::text;
    if (name == "foreignObject") return Kind::foreignObject;
    if (name == "script") return Kind::script;
    if (name == "style") return Kind::style;
    if (name == "switch") return Kind::change;
    if (name.starts_with("animate") || name == "set" || name == "mpath") return Kind::animation;
    return Kind::unsupported;
}

struct Attribute { std::string_view name; std::string_view raw; };
struct Binding { std::string_view prefix; std::string uri; };
struct Open {
    std::string_view name;      // qualified name as written, for matching the end tag
    std::string_view emitted;   // element name written to the output, empty when none
    std::size_t bindings = 0;   // namespace bindings to restore
    bool skip = false;          // inside a removed subtree
    bool isSwitch = false;
    bool selected = false;      // switch: a branch has been taken
    bool style = false;
};

struct RootSize {
    // Absolute pixels, a percentage, or absent.
    bool present = false, percent = false;
    double value = 0;
};
RootSize ParseSize(std::string_view text) {
    RootSize size;
    auto s = Trim(text);
    double value = 0;
    if (s.empty() || s == "auto") return size;
    if (!ReadNumber(s, value)) throw Failure{Error::invalid_size};
    const auto unit = Lower(Trim(s));
    double factor = 1;
    if (unit.empty() || unit == "px") factor = 1;
    else if (unit == "in") factor = 96;
    else if (unit == "cm") factor = 96 / 2.54;
    else if (unit == "mm") factor = 96 / 25.4;
    else if (unit == "q") factor = 96 / 101.6;
    else if (unit == "pt") factor = 96.0 / 72;
    else if (unit == "pc") factor = 16;
    else if (unit == "em" || unit == "rem") factor = 16; // the initial font size
    else if (unit == "ex") factor = 8;
    else if (unit == "%") size.percent = true;
    else throw Failure{Error::invalid_size};
    size.present = true;
    size.value = value * factor;
    if (!std::isfinite(size.value) || size.value < 0) throw Failure{Error::invalid_size};
    return size;
}

class Sanitizer {
public:
    Sanitizer(std::string_view input, const Limits& limits) : in_(input), limits_(limits) {}
    Document run() {
        out_.xml.reserve(in_.size() + in_.size() / 8 + 256);
        while (at_ < in_.size()) {
            if (in_[at_] != '<') { text(); continue; }
            if (startsWith("<?")) processing();
            else if (startsWith("<!--")) comment();
            else if (startsWith("<![CDATA[")) cdata();
            else if (startsWith("<!DOCTYPE")) doctype();
            else if (startsWith("<!")) throw Failure{at_ + 9 >= in_.size() ? Error::truncated : Error::malformed_xml};
            else if (startsWith("</")) endTag();
            else startTag();
        }
        if (!seenRoot_) throw Failure{Error::truncated};
        if (!open_.empty()) throw Failure{Error::truncated};
        return std::move(out_);
    }

private:
    bool startsWith(std::string_view s) const { return in_.substr(at_, s.size()) == s; }
    void spaces() { while (at_ < in_.size() && IsSpace(in_[at_])) ++at_; }
    char need() const {
        if (at_ >= in_.size()) throw Failure{Error::truncated};
        return in_[at_];
    }
    std::string_view name() {
        const auto start = at_;
        if (!IsNameStart(need())) throw Failure{seenRoot_ || started_ ? Error::malformed_xml : Error::not_svg};
        while (at_ < in_.size() && IsName(in_[at_])) ++at_;
        need();
        return in_.substr(start, at_ - start);
    }
    std::size_t find(std::string_view token) const {
        const auto end = in_.find(token, at_);
        if (end == std::string_view::npos) throw Failure{Error::truncated};
        return end;
    }
    void processing() {
        const auto end = find("?>");
        if (in_.substr(at_, end - at_).starts_with("<?xml-stylesheet")) ++out_.omissions.externalReferences;
        at_ = end + 2;
    }
    void comment() {
        at_ += 4;
        at_ = find("-->") + 3;
    }
    void cdata() {
        if (open_.empty()) throw Failure{Error::malformed_xml};
        const auto end = find("]]>");
        if (open_.back().style) styles_.append(in_.substr(at_ + 9, end - at_ - 9));
        at_ = end + 3;
    }
    void doctype() {
        if (seenRoot_ || started_) throw Failure{Error::malformed_xml};
        at_ += 9;
        char quote = 0;
        for (;; ++at_) {
            const char c = need();
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '[') throw Failure{Error::dtd_internal_subset};
            else if (c == '<') throw Failure{Error::malformed_xml};
            else if (c == '>') break;
        }
        ++at_;
    }
    void text() {
        const auto end = std::min(in_.find('<', at_), in_.size());
        const auto raw = in_.substr(at_, end - at_);
        at_ = end;
        if (open_.empty()) {
            if (!Trim(raw).empty()) throw Failure{started_ ? Error::malformed_xml : Error::not_svg};
            return;
        }
        if (open_.back().style) styles_.append(DecodeEntities(raw));
        else if (raw.find('&') != std::string_view::npos) (void)DecodeEntities(raw); // must be well formed
    }
    std::string_view resolve(std::string_view prefix, bool& bound) const {
        for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it)
            if (it->prefix == prefix) { bound = true; return it->uri; }
        bound = false;
        if (prefix == "xml") { bound = true; return xmlNamespace; }
        return {};
    }
    // Every name lookup walks the live bindings, so their number is bounded; repeating one is free.
    void bind(std::string_view prefix, std::string uri) {
        bool bound = false;
        if (resolve(prefix, bound) == uri && bound) return;
        if (bindings_.size() >= maximumBindings) throw Failure{Error::attribute_limit};
        bindings_.push_back({prefix, std::move(uri)});
    }
    void endTag() {
        at_ += 2;
        const auto tag = name();
        spaces();
        if (need() != '>') throw Failure{Error::malformed_xml};
        ++at_;
        if (open_.empty() || open_.back().name != tag) throw Failure{Error::malformed_xml};
        close();
    }
    void close() {
        const auto top = open_.back();
        if (!top.emitted.empty()) {
            if (open_.size() == 1) writeStyles();
            out_.xml.append("</").append(top.emitted).append(">");
        }
        if (top.style) styles_.push_back('\n');
        bindings_.resize(top.bindings);
        open_.pop_back();
        if (open_.empty()) seenRoot_ = true;
    }
    void writeStyles() {
        const auto css = RewriteStyleSheet(styles_, out_.omissions);
        if (css.empty()) return;
        out_.xml.append("<style>");
        AppendEscaped(out_.xml, css);
        out_.xml.append("</style>");
    }
    const Attribute* attribute(std::string_view wanted) const {
        for (const auto& item : attributes_)
            if (item.name == wanted) return &item;
        return nullptr;
    }
    bool conditionsHold() const {
        // Lists of extensions we never implement fail; the user language is English.
        if (attribute("requiredExtensions")) return false;
        const auto* language = attribute("systemLanguage");
        if (!language) return true;
        const auto list = DecodeEntities(language->raw);
        std::size_t at = 0;
        while (at <= list.size()) {
            const auto end = std::min(list.find(',', at), list.size());
            const auto item = Lower(Trim(std::string_view(list).substr(at, end - at)));
            if (item == "en" || item.starts_with("en-")) return true;
            at = end + 1;
        }
        return false;
    }
    void readAttributes() {
        attributes_.clear();
        for (;;) {
            const auto before = at_;
            spaces();
            const char c = need();
            if (c == '>' || c == '/') break;
            if (before == at_) throw Failure{Error::malformed_xml};
            const auto key = name();
            spaces();
            if (need() != '=') throw Failure{Error::malformed_xml};
            ++at_;
            spaces();
            const char quote = need();
            if (quote != '"' && quote != '\'') throw Failure{Error::malformed_xml};
            ++at_;
            const auto end = in_.find(quote, at_);
            if (end == std::string_view::npos) throw Failure{Error::truncated};
            const auto raw = in_.substr(at_, end - at_);
            if (raw.find('<') != std::string_view::npos) throw Failure{Error::malformed_xml};
            at_ = end + 1;
            if (attributes_.size() >= limits_.maximumAttributes) throw Failure{Error::attribute_limit};
            attributes_.push_back({key, raw});
        }
        std::vector<std::string_view> names;
        names.reserve(attributes_.size());
        for (const auto& item : attributes_) names.push_back(item.name);
        std::sort(names.begin(), names.end());
        if (std::adjacent_find(names.begin(), names.end()) != names.end()) throw Failure{Error::malformed_xml};
    }
    void startTag() {
        ++at_;
        const auto tag = name();
        const bool root = !started_;
        if (seenRoot_) throw Failure{Error::malformed_xml};
        if (++out_.elements > limits_.maximumElements) throw Failure{Error::element_limit};
        if (open_.size() >= limits_.maximumDepth) throw Failure{Error::depth_limit};
        readAttributes();
        bool selfClosing = false;
        if (in_[at_] == '/') {
            ++at_;
            if (need() != '>') throw Failure{Error::malformed_xml};
            selfClosing = true;
        }
        ++at_;

        Open frame;
        frame.name = tag;
        frame.bindings = bindings_.size();
        for (const auto& item : attributes_) {
            if (item.name == "xmlns") bind({}, DecodeEntities(item.raw));
            else if (item.name.starts_with("xmlns:")) bind(item.name.substr(6), DecodeEntities(item.raw));
        }
        const auto colon = tag.find(':');
        const auto prefix = colon == std::string_view::npos ? std::string_view() : tag.substr(0, colon);
        const auto local = colon == std::string_view::npos ? tag : tag.substr(colon + 1);
        bool bound = false;
        const auto uri = resolve(prefix, bound);
        // Documents without any namespace declaration are common; an unprefixed name is then SVG.
        const bool isSvg = bound ? uri == svgNamespace || (uri.empty() && prefix.empty()) : prefix.empty() || prefix == "svg";
        if (root && (!isSvg || local != "svg")) throw Failure{Error::not_svg};
        started_ = true;

        const bool parentSkipped = !open_.empty() && open_.back().skip;
        const bool parentStyle = !open_.empty() && open_.back().style;
        if (parentSkipped || parentStyle) {
            for (const auto& item : attributes_)
                if (item.raw.find('&') != std::string_view::npos) (void)DecodeEntities(item.raw);
            frame.skip = true;
        }
        else if (!isSvg) { frame.skip = true; ++out_.omissions.foreignElements; }
        else element(local, frame, root);

        open_.push_back(frame);
        if (selfClosing) close();
    }
    void element(std::string_view local, Open& frame, bool root) {
        auto& omissions = out_.omissions;
        const auto kind = Classify(local);
        const bool inSwitch = !open_.empty() && open_.back().isSwitch;
        // Conditional attributes only apply to elements that are drawn themselves.
        static constexpr std::string_view resources[] = {"clipPath", "defs", "linearGradient", "marker", "mask", "pattern", "radialGradient", "stop", "symbol"};
        const bool resource = std::find(std::begin(resources), std::end(resources), local) != std::end(resources);
        const bool drawable = (kind == Kind::emit && !resource) || kind == Kind::change || kind == Kind::text || kind == Kind::foreignObject;
        if (!root && drawable && (!conditionsHold() || (inSwitch && open_.back().selected))) {
            ++omissions.conditional;
            frame.skip = true;
            return;
        }
        switch (kind) {
            case Kind::silent: frame.skip = true; return;
            case Kind::text: ++omissions.textElements; frame.skip = true; if (inSwitch) open_.back().selected = true; return;
            // A switch falls through to its next branch: a foreignObject cannot be drawn here.
            case Kind::foreignObject: ++omissions.foreignObjects; frame.skip = true; return;
            case Kind::script: ++omissions.scripts; frame.skip = true; return;
            case Kind::animation: ++omissions.animations; frame.skip = true; return;
            case Kind::unsupported: ++omissions.unsupportedElements; frame.skip = true; return;
            case Kind::style: {
                const auto* type = attribute("type");
                const auto* media = attribute("media");
                const auto language = type ? Lower(Trim(type->raw)) : std::string();
                if (type && !language.empty() && language != "text/css") { ++omissions.cssRules; frame.skip = true; return; }
                frame.style = true;
                if (media) {
                    const auto query = Lower(Trim(media->raw));
                    if (!query.empty() && query != "all" && query != "screen") { ++omissions.cssRules; frame.style = false; frame.skip = true; }
                }
                return;
            }
            case Kind::change: frame.isSwitch = true; break;
            case Kind::emit: break;
        }
        if (inSwitch && !resource) open_.back().selected = true;
        frame.emitted = kind == Kind::change ? std::string_view("g") : local;
        writeElement(frame.emitted, root);
    }
    void writeElement(std::string_view tag, bool root) {
        auto& xml = out_.xml;
        auto& omissions = out_.omissions;
        xml.append("<").append(tag);
        std::string href, style, viewBox;
        bool hasHref = false, plainHref = false;
        RootSize width, height;
        for (const auto& item : attributes_) {
            const auto colon = item.name.find(':');
            if (colon != std::string_view::npos) {
                bool bound = false;
                const auto uri = resolve(item.name.substr(0, colon), bound);
                const auto name = item.name.substr(colon + 1);
                if (name == "href" && (uri == xlinkNamespace || (!bound && item.name == "xlink:href")) && !plainHref) {
                    href = DecodeEntities(item.raw);
                    hasHref = true;
                } else if (item.raw.find('&') != std::string_view::npos) (void)DecodeEntities(item.raw);
                continue;
            }
            auto value = DecodeEntities(item.raw);
            const auto name = item.name;
            if (name == "xmlns" || name.starts_with("on")) continue;
            if (name == "href") { href = std::move(value); hasHref = plainHref = true; continue; }
            if (name == "style") { style = std::move(value); continue; }
            if (root && name == "width") { width = ParseSize(value); continue; }
            if (root && name == "height") { height = ParseSize(value); continue; }
            if (root && name == "viewBox") { viewBox = std::move(value); continue; }
            if (name == "pathLength" || (name == "transform" && (root || tag == "symbol"))) { CountUnsupported(value, omissions); continue; }
            if (name == "filter") { if (Trim(value) != "none") ++omissions.filters; continue; }
            if (name == "vector-effect" || name == "paint-order" || name == "mix-blend-mode" || name == "transform-origin"
                || name == "color-interpolation" || name == "image-rendering" || name == "mask-mode" || name == "fr") {
                CountUnsupported(name == "fr" && Trim(value) == "0" ? std::string_view() : std::string_view(value), omissions);
                continue;
            }
            if (!std::all_of(name.begin(), name.end(), [](char c) { return static_cast<std::uint8_t>(c) < 0x80; })) continue;
            if (IsPaintProperty(name)) {
                if (!RewriteValue(name, value, omissions)) continue;
            }
            AppendAttribute(xml, name, value);
        }
        if (!style.empty()) {
            if (root) {
                std::string text;
                if (FindDeclaration(style, "width", text)) cssSize(text, width);
                if (FindDeclaration(style, "height", text)) cssSize(text, height);
                std::string kept;
                // The two sizes are honoured here, so they are not reported as dropped.
                kept = dropSizes(style);
                style = std::move(kept);
            }
            const auto rewritten = RewriteDeclarations(style, omissions);
            if (!rewritten.empty()) AppendAttribute(xml, "style", rewritten);
        }
        if (hasHref) writeHref(tag, Trim(href));
        else if (tag == "image") ++omissions.images;
        if (root) rootSize(width, height, viewBox);
        xml.push_back('>');
    }
    static bool IsPaintProperty(std::string_view name) {
        static constexpr std::string_view names[] = {"fill", "stroke", "clip-path", "mask", "marker-start", "marker-mid", "marker-end",
            "color", "stop-color", "overflow"};
        return std::find(std::begin(names), std::end(names), name) != std::end(names);
    }
    static std::string dropSizes(std::string_view style) {
        std::string out;
        std::size_t at = 0;
        while (at < style.size()) {
            const auto end = std::min(style.find(';', at), style.size());
            const auto item = style.substr(at, end - at);
            const auto name = Lower(Trim(item.substr(0, std::min(item.find(':'), item.size()))));
            if (name != "width" && name != "height" && name != "background" && name != "background-color") out.append(item).push_back(';');
            else if (name.starts_with("background")) out.append("background:x;"); // reported as unsupported
            at = end + 1;
        }
        return out;
    }
    static void cssSize(std::string_view text, RootSize& size) {
        try {
            const auto parsed = ParseSize(text);
            if (parsed.present) size = parsed;
        } catch (const Failure&) {} // an unusable declaration leaves the attribute in force
    }
    void writeHref(std::string_view tag, std::string_view href) {
        auto& omissions = out_.omissions;
        if (tag == "image") {
            if (Lower(href.substr(0, 5)) != "data:") {
                ++omissions.images;
                if (!href.empty()) ++omissions.externalReferences;
                return;
            }
            const auto comma = href.find(',');
            const auto header = comma == std::string_view::npos ? std::string() : Lower(href.substr(0, std::min<std::size_t>(comma, 256)));
            if (!header.ends_with(";base64")) { ++omissions.images; return; }
            const auto payload = href.substr(comma + 1);
            std::string value = "data:;base64,";
            for (std::size_t i = 0; i < payload.size(); ++i) {
                char c = payload[i];
                if (c == '%' && i + 2 < payload.size()) {
                    unsigned code = 0;
                    const auto result = std::from_chars(payload.data() + i + 1, payload.data() + i + 3, code, 16);
                    if (result.ec == std::errc{} && result.ptr == payload.data() + i + 3) { c = char(code); i += 2; }
                }
                if (!IsSpace(c)) value.push_back(c);
            }
            AppendAttribute(out_.xml, "href", value);
            return;
        }
        if (tag == "a") return; // a hyperlink, not a resource
        if (href.empty()) return;
        if (href.front() != '#') { ++omissions.externalReferences; return; }
        AppendAttribute(out_.xml, "href", href);
    }
    void rootSize(const RootSize& width, const RootSize& height, std::string_view box) {
        double view[4] = {0, 0, 0, 0};
        bool hasBox = !Trim(box).empty();
        if (hasBox) {
            auto s = Trim(box);
            for (auto& value : view) {
                if (!ReadNumber(s, value)) throw Failure{Error::invalid_size};
                s = Trim(s);
                if (!s.empty() && s.front() == ',') s = Trim(s.substr(1));
            }
            if (!s.empty() || view[2] < 0 || view[3] < 0) throw Failure{Error::invalid_size};
            for (const auto value : view)
                if (std::abs(value) > 1e9) throw Failure{Error::invalid_size};
            hasBox = view[2] > 0 && view[3] > 0;
        }
        const auto absolute = [&](const RootSize& size, double base) {
            if (!size.present) return 0.0;
            return size.percent ? (hasBox ? size.value * base / 100 : 0.0) : size.value;
        };
        double w = absolute(width, view[2]), h = absolute(height, view[3]);
        const bool zeroWidth = width.present && width.value == 0, zeroHeight = height.present && height.value == 0;
        if (zeroWidth || zeroHeight) throw Failure{Error::invalid_size};
        if (hasBox) {
            if (w <= 0 && h <= 0) { w = view[2]; h = view[3]; }
            else if (w <= 0) w = h * view[2] / view[3];
            else if (h <= 0) h = w * view[3] / view[2];
        }
        if (w <= 0 || h <= 0) throw Failure{Error::missing_size};
        if (!std::isfinite(w) || !std::isfinite(h) || w > 1e9 || h > 1e9 || w < 1e-6 || h < 1e-6) throw Failure{Error::invalid_size};
        out_.width = w;
        out_.height = h;
        number("width", w);
        number("height", h);
        if (!hasBox) return;
        std::string value;
        for (const auto v : view) {
            if (!value.empty()) value.push_back(' ');
            value.append(format(v));
        }
        AppendAttribute(out_.xml, "viewBox", value);
    }
    static std::string format(double v) {
        char buffer[64];
        const auto result = arken::number_text::ToChars(buffer, buffer + sizeof buffer, float(v), std::chars_format::general, 9);
        return std::string(buffer, result.ptr);
    }
    void number(std::string_view name, double v) { AppendAttribute(out_.xml, name, format(v)); }

    std::string_view in_;
    const Limits& limits_;
    std::size_t at_ = 0;
    bool started_ = false, seenRoot_ = false; // root opened, root closed
    std::vector<Open> open_;
    std::vector<Binding> bindings_;
    std::vector<Attribute> attributes_;
    std::string styles_;
    Document out_;
};

// Windows-1252 code points for 0x80-0x9f; zero marks an unassigned byte.
constexpr std::uint16_t cp1252[32] = {0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
    0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};
std::string Utf16(Bytes b, bool big, std::size_t at, std::uint64_t limit, bool strict) {
    std::string out;
    if (strict && (b.size() - at) % 2) throw Failure{Error::truncated};
    const auto unit = [&](std::size_t i) {
        const auto first = std::to_integer<std::uint32_t>(b[i]), second = std::to_integer<std::uint32_t>(b[i + 1]);
        return big ? (first << 8) | second : (second << 8) | first;
    };
    for (; at + 1 < b.size(); at += 2) {
        std::uint32_t cp = unit(at);
        if (cp >= 0xd800 && cp < 0xdc00 && at + 3 < b.size() && unit(at + 2) >= 0xdc00 && unit(at + 2) < 0xe000) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + (unit(at + 2) - 0xdc00);
            at += 2;
        } else if (cp >= 0xd800 && cp < 0xe000) {
            if (!strict) return out;
            throw Failure{Error::invalid_encoding};
        }
        AppendUtf8(out, cp);
        if (out.size() > limit) throw Failure{Error::source_limit};
    }
    return out;
}
std::uint8_t Byte(Bytes b, std::size_t i) { return i < b.size() ? std::to_integer<std::uint8_t>(b[i]) : 0; }
// 1: little endian, 2: big endian, 0: not UTF-16. `skip` receives the BOM length.
int Utf16Kind(Bytes b, std::size_t& skip) {
    skip = 0;
    if (Byte(b, 0) == 0xff && Byte(b, 1) == 0xfe) { skip = 2; return 1; }
    if (Byte(b, 0) == 0xfe && Byte(b, 1) == 0xff) { skip = 2; return 2; }
    if (Byte(b, 0) == '<' && Byte(b, 1) == 0 && Byte(b, 2) != 0) return 1;
    if (b.size() > 1 && Byte(b, 0) == 0 && Byte(b, 1) == '<') return 2;
    return 0;
}
std::string DeclaredEncoding(std::string_view text) {
    if (!text.starts_with("<?xml") || text.size() < 6 || !IsSpace(text[5])) return {};
    const auto declaration = text.substr(0, std::min(text.find("?>"), std::size_t(512)));
    const auto at = declaration.find("encoding");
    if (at == std::string_view::npos) return {};
    const auto open = declaration.find_first_of("\"'", at);
    if (open == std::string_view::npos) return {};
    const auto end = declaration.find(declaration[open], open + 1);
    return end == std::string_view::npos ? std::string() : Lower(declaration.substr(open + 1, end - open - 1));
}
}

std::string ToUtf8(Bytes source, std::uint64_t limit) {
    if (source.size() > limit) throw Failure{Error::source_limit};
    std::size_t skip = 0;
    std::string text;
    if (const int utf16 = Utf16Kind(source, skip)) text = Utf16(source, utf16 == 2, skip, limit, true);
    else {
        if (Byte(source, 0) == 0xef && Byte(source, 1) == 0xbb && Byte(source, 2) == 0xbf) skip = 3;
        text.assign(reinterpret_cast<const char*>(source.data()) + skip, source.size() - skip);
        const auto encoding = skip ? std::string("utf-8") : DeclaredEncoding(text);
        const bool latin = encoding == "iso-8859-1" || encoding == "latin1" || encoding == "windows-1252" || encoding == "cp1252";
        if (latin) {
            std::string wide;
            wide.reserve(text.size() + 16);
            for (const char c : text) {
                const auto byte = static_cast<std::uint8_t>(c);
                const std::uint32_t cp = byte >= 0x80 && byte < 0xa0 ? cp1252[byte - 0x80] : byte;
                if (byte >= 0x80 && cp == 0) throw Failure{Error::invalid_encoding};
                AppendUtf8(wide, cp);
            }
            if (wide.size() > limit) throw Failure{Error::source_limit};
            text = std::move(wide);
        } else if (!encoding.empty() && encoding != "utf-8" && encoding != "utf8" && encoding != "us-ascii" && encoding != "ascii") {
            // Every remaining declared encoding is acceptable only while the bytes stay ASCII.
            if (std::any_of(text.begin(), text.end(), [](char c) { return static_cast<std::uint8_t>(c) >= 0x80; }))
                throw Failure{Error::unsupported_encoding};
        }
    }
    if (!ValidUtf8(text)) throw Failure{Error::invalid_encoding};
    return text;
}
Document Sanitize(std::string_view text, const Limits& limits) { return Sanitizer(text, limits).run(); }

bool RootIsSvg(std::string_view s) {
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    for (;;) {
        while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
        std::string_view end;
        if (s.starts_with("<?")) end = "?>";
        else if (s.starts_with("<!--")) end = "-->";
        else if (s.starts_with("<!DOCTYPE")) end = s.substr(0, s.find('>')).find('[') == std::string_view::npos ? ">" : "]>";
        else break;
        const auto at = s.find(end);
        if (at == std::string_view::npos) {
            // An internal subset may close with "] >".
            return false;
        }
        s.remove_prefix(at + end.size());
    }
    if (s.empty() || s.front() != '<') return false;
    s.remove_prefix(1);
    std::size_t n = 0;
    while (n < s.size() && IsName(s[n])) ++n;
    auto name = s.substr(0, n);
    if (const auto colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
    return name == "svg";
}
bool LooksLikeText(Bytes source) {
    const auto window = source.first(std::min<std::size_t>(source.size(), 65536));
    std::size_t skip = 0;
    if (const int utf16 = Utf16Kind(window, skip)) return RootIsSvg(Utf16(window, utf16 == 2, skip, 1u << 20, false));
    return RootIsSvg(std::string_view(reinterpret_cast<const char*>(window.data()), window.size()));
}
}

namespace arken::fmt::svg {
bool LooksLikeSvg(std::span<const std::byte> source) noexcept {
    try { return !source.empty() && detail::LooksLikeText(source); }
    catch (...) { return false; }
}
bool LooksLikeSvgz(std::span<const std::byte> source) noexcept {
    try {
        const auto text = detail::InflatePrefix(source, 4096);
        return !text.empty() && detail::LooksLikeText(std::as_bytes(std::span(text)));
    } catch (...) { return false; }
}
}
