#include "xml.hpp"

// TTML1/TTML2 timed text content (IMSC text profile, EBU-TT-D, DFXP drafts): the text of every
// paragraph over time. Times are held in nanoseconds, so frame rates such as 30000/1001 do not
// accumulate rounding across nested containers.
namespace arken::fmt::subtitle::detail {
namespace {
constexpr std::int64_t nano = 1'000'000'000, milli = 1'000'000;
constexpr std::int64_t endless = INT64_MAX;
constexpr std::int64_t maximumTime = maximumMilliseconds * milli; // 3.6e17: sums of a few stay inside int64

enum class Space : std::uint8_t { tt, parameter, styling, metadata, xml, unqualified, other };
Space Classify(View uri) {
    const auto hash = uri.find('#');
    const auto base = uri.substr(0, hash);
    if (base != "http://www.w3.org/ns/ttml" && !(base.starts_with("http://www.w3.org/") && base.ends_with("/ttaf1"))) return Space::other;
    if (hash == View::npos) return Space::tt;
    const auto part = uri.substr(hash + 1);
    if (part.empty()) return Space::tt;
    if (part.starts_with("parameter")) return Space::parameter;
    if (part.starts_with("style") || part.starts_with("styling")) return Space::styling;
    if (part.starts_with("metadata")) return Space::metadata;
    return Space::other;
}

struct Face { unsigned set = 0, value = 0; }; // which of b/i/u are specified, and how
Face Over(Face inner, Face outer) { return {inner.set | outer.set, (inner.value & inner.set) | (outer.value & outer.set & ~inner.set)}; }

struct Timebase {
    std::int64_t rate = 30, numerator = 1, denominator = 1, subRate = 1, tickRate = 1;
    enum class Drop { none, ntsc, pal } drop = Drop::none;
    bool smpte = false;
};
struct Segment {
    std::string text; // or a break when empty
    unsigned style = 0;
    bool preserve = false;
    std::int64_t begin = 0, end = 0;
};
struct Context {
    std::int64_t begin = 0, end = endless;
    Face face;
    bool preserve = false;
    std::string_view speaker;
    std::int64_t regionBegin = 0, regionEnd = endless; // when the region is active
};

class Reader {
public:
    Reader(Source& source) : source_(source), notes_(source.notes), document_(xml::Parse(source.text, source.limits)) {
        for (const auto& uri : document_.spaces) spaces_.push_back(uri == "http://www.w3.org/XML/1998/namespace" ? Space::xml : Classify(uri));
    }
    void run() {
        const auto& root = document_.nodes.front();
        rootless_ = root.space == xml::none || document_.spaces[root.space].empty();
        if (root.name != "tt" || (!rootless_ && spaceOf(root) != Space::tt)) Fail("missing_header", "The XML root is not a timed text (tt) element.");
        if (rootless_) notes_.count("missing_namespace");
        parameters(root);
        // Apple Music lyrics nest containers but count every time from the start of the song.
        for (const auto& a : document_.of(root))
            absolute_ = absolute_ || (a.name == "timing" && a.space != xml::none && document_.spaces[a.space].find("music.apple.com") != std::string::npos);
        if (absolute_) notes_.text("time_reference", "absolute");
        Context context;
        context.preserve = attribute(root, Space::xml, "space") == "preserve";
        const auto language = attribute(root, Space::xml, "lang");
        if (LanguageTag(Trim(language))) source_.cues.track.language = Trim(language);
        for (auto i = root.first; i != xml::none; i = document_.nodes[i].next)
            if (is(document_.nodes[i], "head")) head(document_.nodes[i], 0);
        resolveStyles();
        for (auto i = root.first; i != xml::none; i = document_.nodes[i].next)
            if (is(document_.nodes[i], "body")) container(document_.nodes[i], context, false, 0);
        if (source_.cues.size() == 0 && images_) Fail("unsupported_variant", "The timed text holds pictures, not text (image profile).");
    }

private:
    using Node = xml::Node;
    [[nodiscard]] Space spaceOf(const Node& node) const {
        if (node.space != xml::none && !document_.spaces[node.space].empty()) return spaces_[node.space];
        return rootless_ ? Space::tt : Space::other;
    }
    [[nodiscard]] Space spaceOf(const xml::Attribute& a) const {
        if (a.prefix.empty()) return Space::unqualified;
        if (a.space != xml::none) return spaces_[a.space];
        // Undeclared prefixes occur in hand-made files; the customary ones keep their meaning.
        if (a.prefix == "xml") return Space::xml;
        if (a.prefix == "tts") return Space::styling;
        if (a.prefix == "ttp") return Space::parameter;
        if (a.prefix == "ttm") return Space::metadata;
        return Space::other;
    }
    [[nodiscard]] bool is(const Node& node, View name) const { return node.name == name && spaceOf(node) == Space::tt; }
    [[nodiscard]] View attribute(const Node& node, Space space, View name) const {
        for (const auto& a : document_.of(node))
            if (a.name == name && spaceOf(a) == space) return a.value;
        return {};
    }

    // ---- parameters and time expressions ----
    std::int64_t positive(const Node& root, View name, std::int64_t fallback) {
        const auto value = Trim(attribute(root, Space::parameter, name));
        if (value.empty()) return fallback;
        std::int64_t number = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || number <= 0 || number > 1'000'000'000)
            Fail("invalid_parameter", "The timed text parameter " + std::string(name) + " is not a positive number.");
        return number;
    }
    void parameters(const Node& root) {
        const bool rated = !attribute(root, Space::parameter, "frameRate").empty();
        time_.rate = positive(root, "frameRate", 30);
        if (time_.rate > 100'000) Fail("invalid_parameter", "The timed text frame rate is out of range.");
        time_.subRate = positive(root, "subFrameRate", 1);
        if (time_.subRate > 100'000) Fail("invalid_parameter", "The timed text sub-frame rate is out of range.");
        const auto multiplier = Trim(attribute(root, Space::parameter, "frameRateMultiplier"));
        if (!multiplier.empty()) {
            const auto split = multiplier.find_first_of(" :");
            const auto part = [&](View text, std::int64_t& number) {
                text = Trim(text);
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
                return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && number > 0 && number <= 1'000'000;
            };
            if (split == View::npos ? !part(multiplier, time_.numerator)
                : !part(multiplier.substr(0, split), time_.numerator) || !part(multiplier.substr(split + 1), time_.denominator))
                Fail("invalid_parameter", "The timed text frame rate multiplier is malformed.");
        }
        const auto tick = positive(root, "tickRate", 0);
        effectiveTick_ = tick == 0 && rated;
        time_.tickRate = tick ? tick : 1;
        const auto drop = Trim(attribute(root, Space::parameter, "dropMode"));
        time_.drop = drop == "dropNTSC" ? Timebase::Drop::ntsc : drop == "dropPAL" ? Timebase::Drop::pal : Timebase::Drop::none;
        const auto base = Trim(attribute(root, Space::parameter, "timeBase"));
        if (!base.empty() && base != "media") {
            if (base != "smpte" && base != "clock") Fail("invalid_parameter", "The timed text time base is unknown.");
            time_.smpte = base == "smpte";
            notes_.text("time_base", base);
        }
        for (const View unused : {View("cellResolution"), View("pixelAspectRatio"), View("displayAspectRatio")})
            if (!attribute(root, Space::parameter, unused).empty()) notes_.count("layout_parameters_dropped");
    }
    [[noreturn]] static void badTime() { Fail("invalid_timestamp", "A timed text time expression is malformed or out of range."); }
    // count / scale frames -> nanoseconds, rounded to nearest
    std::int64_t frames(std::int64_t count, std::int64_t scale) const {
        __extension__ typedef __int128 Wide;
        const Wide per = Wide(scale) * time_.rate * time_.numerator; // at most 1e6 * 1e5 * 1e5 * 1e6
        const Wide scaled = Wide(count) * time_.denominator;
        const Wide whole = scaled / per;
        if (whole > maximumTime / nano) badTime();
        return static_cast<std::int64_t>(whole * nano + ((scaled % per) * nano + per / 2) / per);
    }
    std::int64_t parseTime(View text) {
        text = Trim(text);
        std::size_t at = 0;
        // A decimal comma, as in SubRip, is outside the grammar but written by some tools.
        if (const auto comma = text.find(','); comma != View::npos && text.find_first_of(".,", comma + 1) == View::npos && text.find('.') == View::npos) {
            notes_.count("loose_time_expressions");
            std::string pointed(text);
            pointed[comma] = '.';
            return parseTime(pointed);
        }
        // Outside the grammar but common in lyrics files: "12.345" (seconds) and "1:02.345".
        if (text.find_first_not_of("0123456789.") == View::npos && Digit(text.empty() ? ' ' : text.back()) && (absolute_ || text.find('.') != View::npos)) {
            notes_.count("loose_time_expressions");
            return parseTime(std::string(text) + "s");
        }
        if (std::count(text.begin(), text.end(), ':') == 1 && text.find_first_not_of("0123456789.:") == View::npos) {
            notes_.count("loose_time_expressions");
            return parseTime("0:" + std::string(text));
        }
        const auto number = [&](std::int64_t& value, std::size_t minimum, std::size_t maximum) {
            const auto start = at;
            value = 0;
            while (at < text.size() && Digit(text[at])) { if (at - start >= maximum) badTime(); value = value * 10 + (text[at++] - '0'); }
            if (at - start < minimum) badTime();
        };
        std::int64_t first = 0;
        const bool hour = text.find(':') != View::npos;
        number(first, 1, hour ? 5 : 15);
        std::int64_t result = 0;
        if (hour) {
            std::int64_t minutes = 0, seconds = 0;
            if (at >= text.size() || text[at++] != ':') badTime();
            number(minutes, 1, 2);
            if (at >= text.size() || text[at++] != ':') badTime();
            number(seconds, 1, 2);
            if (minutes > 59 || seconds > 60) badTime();
            const std::int64_t whole = (first * 60 + minutes) * 60 + seconds;
            std::int64_t count = 0, sub = 0, fraction = 0;
            if (at < text.size() && text[at] == '.') {
                ++at;
                const auto start = at;
                std::int64_t scale = nano / 10;
                while (at < text.size() && Digit(text[at])) { fraction += (text[at++] - '0') * scale; scale /= 10; }
                if (at == start) badTime();
            } else if (at < text.size() && (text[at] == ':' || text[at] == ';')) { // ';' marks drop frame in SMPTE labels
                ++at;
                number(count, 1, 6);
                if (at < text.size() && text[at] == '.') { ++at; number(sub, 1, 6); if (sub >= time_.subRate) badTime(); }
            }
            if (at != text.size()) badTime();
            if (time_.smpte) { // labels count frames
                const auto minute = first * 60 + minutes;
                std::int64_t dropped = 0;
                if (time_.drop == Timebase::Drop::ntsc) dropped = (minute - minute / 10) * 2;
                else if (time_.drop == Timebase::Drop::pal) dropped = (minute / 2 - minute / 20) * 4;
                const auto counted = std::max<std::int64_t>(whole * time_.rate + count - dropped, 0);
                result = frames(counted * time_.subRate + sub, time_.subRate) + fraction;
            } else result = whole * nano + (count || sub ? frames(count * time_.subRate + sub, time_.subRate) : 0) + fraction;
        } else {
            std::int64_t fraction = 0, scale = 1;
            if (at < text.size() && text[at] == '.') {
                ++at;
                const auto start = at;
                while (at < text.size() && Digit(text[at])) { if (scale < nano) { fraction = fraction * 10 + (text[at] - '0'); scale *= 10; } ++at; }
                if (at == start) badTime();
            }
            const auto metric = text.substr(at);
            const std::int64_t unit = metric == "h" ? 3600 * nano : metric == "m" ? 60 * nano : metric == "s" ? nano : metric == "ms" ? milli : 0;
            if (unit) {
                if (first > maximumTime / unit) badTime();
                result = first * unit + MulDiv(fraction, unit, scale);
            } else if (metric == "f" || (metric == "t" && effectiveTick_)) {
                const std::int64_t part = metric == "t" ? time_.subRate : 1;
                if (first > 1'000'000'000'000) badTime();
while (scale > 1'000'000) { fraction /= 10; scale /= 10; }
                result = frames(first, part) + (fraction ? frames(fraction, scale * part) : 0);
            } else if (metric == "t") {
                if (first / time_.tickRate > maximumTime / nano) badTime();
                result = first / time_.tickRate * nano + MulDiv(first % time_.tickRate, nano, time_.tickRate) + MulDiv(fraction, nano, scale) / time_.tickRate;
            } else badTime();
        }
        if (result > maximumTime) badTime();
        return result;
    }

    // ---- head ----
    void face(const Node& node, Face& out, bool count) {
        for (const auto& a : document_.of(node)) {
            if (spaceOf(a) != Space::styling) continue;
            const auto value = Trim(a.value);
            const auto set = [&](unsigned s, bool on) { out.set |= s; out.value = on ? out.value | s : out.value & ~s; };
            if (a.name == "fontWeight" && (value == "bold" || value == "normal")) set(bold, value == "bold");
            else if (a.name == "fontStyle" && (value == "italic" || value == "oblique" || value == "normal")) set(italic, value != "normal");
            else if (a.name == "textDecoration") {
                if (value == "none" || value.find("noUnderline") != View::npos) set(underline, false);
                else if (value.find("underline") != View::npos) set(underline, true);
                if (count && (value.find("lineThrough") != View::npos || value.find("overline") != View::npos)) notes_.count("style_attributes_dropped");
            } else if (count) notes_.count("style_attributes_dropped");
        }
    }
    struct Named { std::string_view id; Face own; std::string_view references; bool region = false; Face resolved; int state = 0; std::uint32_t node = xml::none; };
    void head(const Node& node, std::size_t depth) {
        for (auto i = node.first; i != xml::none; i = document_.nodes[i].next) {
            const auto& child = document_.nodes[i];
            if (child.name.empty()) continue;
            const auto id = attribute(child, Space::xml, "id");
            if (is(child, "style") || is(child, "region")) {
                const bool region = child.name == "region";
                notes_.count(region ? "regions_dropped" : "styles_dropped");
                Named named{id, {}, attribute(child, Space::unqualified, "style"), region, {}, 0, i};
                for (auto k = child.first; k != xml::none; k = document_.nodes[k].next)
                    if (is(document_.nodes[k], "style")) face(document_.nodes[k], named.own, false);
                face(child, named.own, false);
                if (!id.empty()) {
                    if (named_.size() >= 10'000) Fail("item_limit", "The timed text defines more than 10000 styles and regions.");
                    named_.push_back(std::move(named));
                }
            } else if (child.name == "agent" && spaceOf(child) == Space::metadata) {
                std::string name;
                for (auto k = child.first; k != xml::none; k = document_.nodes[k].next) {
                    const auto& part = document_.nodes[k];
                    if (part.name != "name" || !name.empty()) continue;
                    for (auto t = part.first; t != xml::none; t = document_.nodes[t].next) name += document_.nodes[t].text;
                }
                const auto shown = Trim(name);
                if (agents_.size() >= 10'000) Fail("item_limit", "The timed text defines more than 10000 agents.");
                if (!id.empty()) agents_.emplace_back(id, std::string(shown.empty() ? id : shown));
            } else if (child.name == "title" && spaceOf(child) == Space::metadata) {
                if (child.first != xml::none) notes_.text("title", document_.nodes[child.first].text);
            } else if (depth < 8 && (is(child, "styling") || is(child, "layout") || is(child, "metadata"))) head(child, depth + 1);
            else if (is(child, "initial")) notes_.count("style_attributes_dropped", child.attributeCount);
        }
    }
    [[nodiscard]] Named* find(View id, bool region) {
        const auto at = std::lower_bound(named_.begin(), named_.end(), id, [](const Named& a, View b) { return a.id < b; });
        for (auto it = at; it != named_.end() && it->id == id; ++it)
            if (it->region == region) return &*it;
        return nullptr;
    }
    // Later references win; the element's own attributes win over references. Chains are cut at 16.
    Face referenced(View list, int depth) {
        Face face;
        while (!(list = Trim(list)).empty()) {
            const auto end = std::min(list.find(' '), list.size());
            if (auto* style = find(list.substr(0, end), false)) face = Over(resolve(*style, depth), face);
            list.remove_prefix(end);
        }
        return face;
    }
    Face resolve(Named& named, int depth) {
        if (named.state == 2) return named.resolved;
        if (named.state == 1 || depth > 16) return named.own;
        named.state = 1;
        named.resolved = Over(named.own, referenced(named.references, depth + 1));
        named.state = 2;
        return named.resolved;
    }
    void resolveStyles() {
        std::stable_sort(named_.begin(), named_.end(), [](const Named& a, const Named& b) { return a.id != b.id ? a.id < b.id : a.region < b.region; });
        std::stable_sort(agents_.begin(), agents_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        named_.erase(std::unique(named_.begin(), named_.end(), [](const Named& a, const Named& b) { return a.id == b.id && a.region == b.region; }), named_.end());
        for (auto& named : named_) (void)resolve(named, 0);
    }

    // ---- body ----
    struct Interval { std::int64_t begin = 0, end = 0; };
    // Where the element is active. reference: parent begin (par) or previous sibling's end (seq).
    Interval interval(const Node& node, std::int64_t reference, std::int64_t limit, bool sequential, int depth) {
        const auto begin = attribute(node, Space::unqualified, "begin"), end = attribute(node, Space::unqualified, "end"),
            duration = attribute(node, Space::unqualified, "dur");
        if (absolute_) { reference = 0; limit = endless; }
        if (reference >= endless) return {endless, endless};
        Interval out;
        out.begin = reference + (begin.empty() ? 0 : parseTime(begin));
        out.end = endless;
        if (!duration.empty()) out.end = out.begin + parseTime(duration);
        if (!end.empty()) out.end = std::min(out.end, reference + parseTime(end));
        if (duration.empty() && end.empty() && sequential) out.end = contentEnd(node, out.begin, depth);
        out.end = std::min(out.end, limit);
        if (out.begin > maximumTime && out.begin != endless) badTime();
        return out;
    }
    static bool timed(const Node& node) { return node.name == "div" || node.name == "p" || node.name == "span" || node.name == "body"; }
    // Implicit end of an element without dur and end in a sequence: when its timed children end.
    std::int64_t contentEnd(const Node& node, std::int64_t begin, int depth) {
        if (++work_ > 20'000'000) Fail("complexity_limit", "The timed text timing is too deeply nested to resolve.");
        if (depth > static_cast<int>(xml::maximumDepth)) return begin;
        const bool seq = attribute(node, Space::unqualified, "timeContainer") == "seq";
        const bool inlineText = node.name == "p" || node.name == "span";
        std::int64_t latest = begin, reference = begin;
        for (auto i = node.first; i != xml::none; i = document_.nodes[i].next) {
            const auto& child = document_.nodes[i];
            if (child.name.empty()) { if (inlineText && !seq && !Trim(child.text).empty()) return endless; continue; }
            if (spaceOf(child) != Space::tt || !timed(child)) continue;
            const auto when = interval(child, reference, endless, seq, depth + 1);
            if (seq) reference = when.end;
            if (when.end > latest) latest = when.end;
        }
        // A childless paragraph lasts as long as its parent lets it.
        return latest;
    }
    // Style, speaker and white space of an element on top of its parent's. False: not displayed.
    bool enter(const Node& node, Context& context) {
        const auto region = attribute(node, Space::unqualified, "region");
        if (!region.empty()) {
            notes_.count("region_references_dropped");
            if (auto* named = find(region, true)) {
                context.face = Over(context.face, named->resolved);
                const auto active = interval(document_.nodes[named->node], 0, endless, false, 0);
                context.regionBegin = std::max(context.regionBegin, active.begin);
                context.regionEnd = std::min(context.regionEnd, active.end);
            }
        }
        Face own = referenced(attribute(node, Space::unqualified, "style"), 0);
        face(node, own, true);
        context.face = Over(own, context.face);
        const auto space = attribute(node, Space::xml, "space");
        if (!space.empty()) context.preserve = space == "preserve";
        const auto agent = Trim(attribute(node, Space::metadata, "agent"));
        if (!agent.empty()) {
            const auto id = agent.substr(0, agent.find(' '));
            const auto at = std::lower_bound(agents_.begin(), agents_.end(), id, [](const auto& a, View b) { return a.first < b; });
            context.speaker = at != agents_.end() && at->first == id ? View(at->second) : id;
        }
        const auto language = Trim(attribute(node, Space::xml, "lang"));
        if (!language.empty() && LanguageTag(language)) {
            auto& track = source_.cues.track.language;
            if (track.empty()) track = language;
            else if (!SameText(track, language)) notes_.count("other_language_elements");
        }
        if (attribute(node, Space::styling, "display") == "none") {
            // Hidden until a set animation shows it: the text lives as long as the first such set.
            for (auto i = node.first; i != xml::none; i = document_.nodes[i].next) {
                const auto& child = document_.nodes[i];
                if (!is(child, "set") || attribute(child, Space::styling, "display") != "auto") continue;
                const auto when = interval(child, context.begin, context.end, false, 0);
                context.begin = when.begin; context.end = when.end;
                notes_.count("animated_display_applied");
                return true;
            }
            notes_.count("hidden_elements_dropped");
            return false;
        }
        return true;
    }
    void ignored(const Node& child) {
        const auto space = spaceOf(child);
        if (space == Space::tt && child.name == "metadata") return;
        if (space == Space::tt && (child.name == "set" || child.name == "animate")) notes_.count("animations_dropped");
        else if (space == Space::tt && (child.name == "image" || child.name == "audio" || child.name == "chunk" || child.name == "data")) { notes_.count("media_elements_dropped"); images_ = true; }
        else if (space != Space::metadata) notes_.count("foreign_elements_dropped");
    }
    void container(const Node& node, Context context, bool, int depth) { // body, div; the interval of body is resolved here
        if (depth == 0) {
            const auto when = interval(node, 0, endless, false, 0);
            context.begin = when.begin; context.end = when.end;
        }
        if (!enter(node, context)) return;
        for (const auto& a : document_.of(node)) if (a.name == "backgroundImage") images_ = true;
        const bool seq = attribute(node, Space::unqualified, "timeContainer") == "seq";
        std::int64_t reference = context.begin;
        for (auto i = node.first; i != xml::none; i = document_.nodes[i].next) {
            const auto& child = document_.nodes[i];
            if (child.name.empty()) { if (!Trim(child.text).empty()) notes_.count("stray_text_dropped"); continue; }
            const bool paragraphs = is(child, "p");
            if (!paragraphs && !is(child, "div")) { ignored(child); continue; }
            const auto when = interval(child, reference, context.end, seq, depth);
            if (seq) reference = when.end;
            Context inner = context;
            inner.begin = when.begin; inner.end = when.end;
            if (paragraphs) paragraph(child, inner);
            else container(child, inner, seq, depth + 1);
        }
    }
    void collect(const Node& node, const Context& context, int depth) {
        const bool seq = attribute(node, Space::unqualified, "timeContainer") == "seq";
        std::int64_t reference = context.begin;
        for (auto i = node.first; i != xml::none; i = document_.nodes[i].next) {
            const auto& child = document_.nodes[i];
            const bool pause = !child.name.empty() && is(child, "br");
            if (child.name.empty() || pause) {
                if (seq) { if (!Trim(child.text).empty()) notes_.count("untimed_text_dropped"); continue; } // zero duration
                segments_.push_back({child.text, context.face.value & context.face.set, context.preserve,
                    std::max(context.begin, context.regionBegin), std::min(context.end, context.regionEnd)});
                if (pause) segments_.back().text.clear();
                continue;
            }
            if (!is(child, "span")) { ignored(child); continue; }
            Context inner = context;
            if (absolute_) { // word times inside a lyrics line
                if (!attribute(child, Space::unqualified, "begin").empty()) notes_.count("word_times_dropped");
            } else {
                const auto when = interval(child, reference, context.end, seq, depth);
                if (seq) reference = when.end;
                inner.begin = when.begin; inner.end = when.end;
            }
            if (!enter(child, inner)) continue;
            if (!inner.speaker.empty() && speaker_.empty()) speaker_ = inner.speaker;
            else if (!inner.speaker.empty() && inner.speaker != speaker_) notes_.count("extra_speakers_dropped");
            collect(child, inner, depth + 1);
        }
    }
    static std::int64_t round(std::int64_t ns) { return ns == endless ? unknownEnd : (ns + milli / 2) / milli; }
    void paragraph(const Node& node, Context context) {
        if (!enter(node, context)) return;
        for (const auto& a : document_.of(node)) if (a.name == "backgroundImage") images_ = true;
        segments_.clear();
        speaker_ = context.speaker;
        collect(node, context, 0);
        std::vector<std::int64_t> edges;
        bool content = false;
        std::uint64_t cost = segments_.size(); // of composing the paragraph once
        for (const auto& s : segments_) cost += s.text.size() / 16;
        for (const auto& s : segments_) {
            if (s.text.empty() || Trim(s.text).empty()) continue;
            content = true;
            if (s.begin >= s.end) { notes_.count("inactive_text_dropped"); continue; }
            edges.push_back(s.begin); edges.push_back(s.end);
        }
        if (!content) { notes_.count("empty_cues_dropped"); return; }
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        if (edges.size() > 2) notes_.count("timed_span_paragraphs_split");
        Runs pending;
        std::int64_t from = 0, to = 0;
        const auto flush = [&] { if (!pending.empty()) source_.cues.add(round(from), round(to), pending, speaker_); pending.clear(); };
        for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
            work_ += cost;
            if (work_ > 20'000'000) Fail("complexity_limit", "The timed text timing is too finely divided to resolve.");
            auto runs = compose(edges[i], edges[i + 1]);
            if (Blank(runs)) { flush(); continue; }
            if (!pending.empty() && to == edges[i] && ModelText(pending) == ModelText(runs)) { to = edges[i + 1]; continue; }
            flush();
            pending = std::move(runs); from = edges[i]; to = edges[i + 1];
        }
        flush();
    }
    // The paragraph's text while [begin, end) is shown, with default white space collapsed.
    Runs compose(std::int64_t begin, std::int64_t end) const {
        Runs runs;
        bool blank = true; // a blank here would be leading or repeated
        for (const auto& s : segments_) {
            if (s.begin > begin || s.end < end) continue;
            if (s.text.empty()) {
                if (!runs.empty() && !runs.back().text.empty() && runs.back().text.back() == ' ' && !s.preserve) runs.back().text.pop_back();
                Append(runs, "\n", s.style);
                blank = true;
                continue;
            }
            if (s.preserve) {
                Append(runs, s.text, s.style);
                blank = s.text.back() == '\n';
                continue;
            }
            std::string text;
            for (const char c : s.text) {
                if (!White(c)) { text.push_back(c); blank = false; }
                else if (!blank) { text.push_back(' '); blank = true; }
            }
            Append(runs, text, s.style);
        }
        std::erase_if(runs, [](const Run& run) { return run.text.empty(); });
        return runs;
    }

    Source& source_;
    Notes& notes_;
    xml::Document document_;
    std::vector<Space> spaces_;
    std::vector<Named> named_;
    std::vector<std::pair<std::string_view, std::string>> agents_;
    std::vector<Segment> segments_;
    std::string_view speaker_;
    Timebase time_;
    std::uint64_t work_ = 0;
    bool rootless_ = false, effectiveTick_ = false, images_ = false, absolute_ = false;
};
} // namespace

void ReadTtml(Source& source) {
    source.cues.openToTheEnd = true;
    Reader(source).run();
}

namespace {
void XmlText(std::string& out, View text) {
    for (const char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (static_cast<unsigned char>(c) < 0x20) out.push_back(' ');
        else out.push_back(c);
    }
}
void TtmlTime(std::string& out, std::int64_t ms) {
    const auto hours = ms / 3'600'000;
    if (hours < 10) out.push_back('0');
    out += std::to_string(hours);
    out.push_back(':'); Two(out, ms / 60'000 % 60);
    out.push_back(':'); Two(out, ms / 1000 % 60);
    out.push_back('.'); Three(out, ms % 1000);
}
bool KeepsSpaces(const Runs& runs) { // default white space handling would change this text
    char previous = '\n';
    for (const auto& run : runs)
        for (const char c : run.text) {
            if (c == '\t' || (c == ' ' && (previous == ' ' || previous == '\n'))) return true;
            if (c == '\n' && previous == ' ') return true;
            previous = c;
        }
    return previous == ' ';
}
}
void WriteTtml(Target& target) {
    auto& out = target.out;
    const auto& track = target.track;
    const bool tagged = LanguageTag(track.language);
    if (!tagged) DropLanguage(target);
    std::vector<std::string_view> speakers;
    for (const auto& cue : track.cues) if (!cue.speaker.empty()) speakers.push_back(cue.speaker);
    std::sort(speakers.begin(), speakers.end());
    speakers.erase(std::unique(speakers.begin(), speakers.end()), speakers.end());
    out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<tt xmlns=\"http://www.w3.org/ns/ttml\" xmlns:tts=\"http://www.w3.org/ns/ttml#styling\"";
    if (!speakers.empty()) out += " xmlns:ttm=\"http://www.w3.org/ns/ttml#metadata\"";
    out += " xml:lang=\"" + (tagged ? track.language : std::string{}) + "\">\n";
    if (!speakers.empty()) {
        out += "  <head>\n    <metadata>\n";
        for (std::size_t i = 0; i < speakers.size(); ++i) {
            out += "      <ttm:agent xml:id=\"s" + std::to_string(i + 1) + "\" type=\"person\"><ttm:name type=\"full\">";
            XmlText(out, speakers[i]);
            out += "</ttm:name></ttm:agent>\n";
            target.check();
        }
        out += "    </metadata>\n  </head>\n";
    }
    out += "  <body>\n    <div>\n";
    for (const auto& cue : track.cues) {
        const auto runs = ParseModelText(cue.text);
        out += "      <p begin=\""; TtmlTime(out, cue.startMilliseconds); out += "\" end=\""; TtmlTime(out, cue.endMilliseconds); out.push_back('"');
        if (!cue.speaker.empty())
            out += " ttm:agent=\"s" + std::to_string(std::lower_bound(speakers.begin(), speakers.end(), std::string_view(cue.speaker)) - speakers.begin() + 1) + "\"";
        if (KeepsSpaces(runs)) out += " xml:space=\"preserve\"";
        out.push_back('>');
        for (const auto& run : runs) {
            if (run.style) {
                out += "<span";
                if (run.style & bold) out += " tts:fontWeight=\"bold\"";
                if (run.style & italic) out += " tts:fontStyle=\"italic\"";
                if (run.style & underline) out += " tts:textDecoration=\"underline\"";
                out.push_back('>');
            }
            for (View rest = run.text;;) {
                const auto line = rest.find('\n');
                for (View piece = rest.substr(0, line);;) { // XmlText turns control characters into blanks; keep tabs
                    const auto tab = piece.find('\t');
                    XmlText(out, piece.substr(0, tab));
                    if (tab == View::npos) break;
                    out.push_back('\t');
                    piece.remove_prefix(tab + 1);
                }
                if (line == View::npos) break;
                out += "<br/>";
                rest.remove_prefix(line + 1);
            }
            if (run.style) out += "</span>";
        }
        out += "</p>\n";
        target.check();
    }
    out += "    </div>\n  </body>\n</tt>\n";
}
} // namespace arken::fmt::subtitle::detail
