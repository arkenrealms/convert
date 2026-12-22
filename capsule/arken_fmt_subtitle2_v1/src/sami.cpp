#include "common.hpp"
#include <charconv>

namespace arken::fmt::subtitle2 {
namespace {
using namespace detail;
constexpr std::size_t maximumClasses = 256;

struct Class {
    std::string key;      // lowercase class name without the dot
    std::string name;     // as first written
    std::string language; // from the style sheet
    std::uint64_t cues = 0;
};
class Classes {
public:
    std::size_t index(std::string_view name) {
        const auto key = Lowered(name);
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].key == key) return i;
        if (items.size() >= maximumClasses) Fail(Error::nesting_limit);
        if (name.size() > 256) Fail(Error::text_limit);
        items.push_back({key, std::string(name), {}, 0});
        return items.size() - 1;
    }
    std::vector<Class> items;
};
bool TagText(std::string_view text) { // BCP 47 shape
    return !text.empty() && text.size() <= 35 && std::all_of(text.begin(), text.end(),
        [](char c) { return IsDigit(c) || c == '-' || (Lower(c) >= 'a' && Lower(c) <= 'z'); });
}
// ".ENUSCC { Name: English; lang: en-US; SAMIType: CC; }"
void ParseStyle(std::string_view css, Classes& classes) {
    for (std::size_t at = 0; (at = css.find('{', at)) != css.npos;) {
        const auto close = css.find('}', at);
        if (close == css.npos) return;
        auto begin = at;
        while (begin > 0 && css[begin - 1] != '}' && css[begin - 1] != '\n' && css[begin - 1] != '.' && css[begin - 1] != ',') --begin;
        const auto selector = Trimmed(css.substr(begin, at - begin));
        if (begin > 0 && css[begin - 1] == '.' && !selector.empty() && selector.size() <= 256) {
            auto& entry = classes.items[classes.index(selector)];
            auto body = css.substr(at + 1, close - at - 1);
            while (!body.empty()) {
                const auto end = std::min(body.find(';'), body.size());
                const auto declaration = body.substr(0, end);
                body.remove_prefix(std::min(end + 1, body.size()));
                const auto colon = declaration.find(':');
                if (colon == declaration.npos || !EqualIgnoreCase(Trimmed(declaration.substr(0, colon)), "lang")) continue;
                const auto value = Trimmed(declaration.substr(colon + 1));
                if (TagText(value)) entry.language = std::string(value);
            }
        }
        at = close + 1;
    }
}
bool ParseTime(std::string_view text, std::int64_t& out) {
    text = Trimmed(text);
    if (text.size() > 2 && EqualIgnoreCase(text.substr(text.size() - 2), "ms")) text.remove_suffix(2);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && out >= 0 && out <= maximumMilliseconds;
}
struct Event {
    std::int64_t start = 0, end = openEnd;
    std::uint32_t group = 0;
    std::string text; // model text; empty clears
    std::string speaker;
};

class Parser {
public:
    Parser(std::string_view text, const Limits& limits, Counters& counters) : text_(text), limits_(limits), counters_(counters), html_(limits, counters, true) {}
    Classes classes;
    std::vector<Event> events;
    bool ended = false;

    void run() {
        std::size_t at = 0;
        while (at < text_.size()) {
            const auto open = text_.find('<', at);
            const auto end = std::min(open, text_.size());
            if (paragraph_ && end > at) html_.text(text_.substr(at, end - at));
            else if (synced_ && !Trimmed(text_.substr(at, end - at)).empty()) { // text directly inside SYNC
                begin(classes.index(""), false);
                html_.text(text_.substr(at, end - at));
            }
            if (open == text_.npos) break;
            const auto rest = text_.substr(open);
            const char next = rest.size() > 1 ? Lower(rest[1]) : ' ';
            if (rest.starts_with("<!--")) {
                const auto close = text_.find("-->", open + 4);
                if (close == text_.npos) Fail(Error::truncated, line(open));
                counters_.add("comments_dropped");
                at = close + 3;
                continue;
            }
            if (!((next >= 'a' && next <= 'z') || next == '/' || next == '!' || next == '?' || next == '-')) { // a literal '<'
                if (paragraph_) html_.text("&lt;");
                at = open + 1;
                continue;
            }
            const auto close = text_.find('>', open);
            if (close == text_.npos) Fail(Error::truncated, line(open));
            const auto inside = text_.substr(open + 1, close - open - 1);
            at = close + 1;
            const auto name = TagName(inside);
            if (name == "sync") {
                finishSync();
                sync(inside, open);
            } else if (name == "/sync" || name == "/body" || name == "/sami") {
                finishSync();
                synced_ = false;
                if (name != "/sync") ended = true;
            } else if (name == "p" && synced_) {
                finishParagraph();
                std::string group, id, language;
                (void)Attribute(inside, "class", group);
                if (!Attribute(inside, "lang", language) || !TagText(Trimmed(language))) language.clear();
                if (Trimmed(group).empty()) group = language;
                const auto index = classes.index(Trimmed(group));
                if (classes.items[index].language.empty()) classes.items[index].language = std::string(Trimmed(language));
                begin(index, Attribute(inside, "id", id) && EqualIgnoreCase(id, "source"));
            } else if (name == "/p") {
                finishParagraph();
            } else if (name == "style" && !synced_) {
                const auto finish = findIgnoreCase("</style", at);
                if (finish == text_.npos) Fail(Error::truncated, line(open));
                ParseStyle(text_.substr(at, finish - at), classes);
                at = finish;
            } else if (paragraph_) {
                html_.tag(inside);
            }
        }
        finishSync();
    }

private:
    std::uint64_t line(std::size_t at) const { return 1 + static_cast<std::uint64_t>(std::count(text_.begin(), text_.begin() + static_cast<std::ptrdiff_t>(at), '\n')); }
    std::size_t findIgnoreCase(std::string_view needle, std::size_t at) const {
        for (; (at = text_.find('<', at)) != text_.npos; ++at)
            if (EqualIgnoreCase(text_.substr(at, needle.size()), needle)) return at;
        return text_.npos;
    }
    void sync(std::string_view inside, std::size_t at) {
        std::string value;
        if (!Attribute(inside, "start", value) || !ParseTime(value, start_)) Fail(Error::invalid_timecode, line(at));
        end_ = openEnd;
        if (Attribute(inside, "end", value)) {
            if (!ParseTime(value, end_)) Fail(Error::invalid_timecode, line(at));
            if (end_ <= start_) end_ = openEnd;
        }
        synced_ = true;
    }
    void begin(std::size_t group, bool source) {
        paragraph_ = true;
        group_ = group;
        source_ = source;
        html_.reset();
    }
    void finishParagraph() {
        if (!paragraph_) return;
        paragraph_ = false;
        const auto cleaned = Clean(html_.glyphs(), counters_);
        if (source_) {
            std::string speaker;
            for (const auto& glyph : cleaned) AppendUtf8(speaker, glyph.code == U'\n' ? U' ' : glyph.code);
            speakers_.emplace_back(group_, std::move(speaker));
            if (speakers_.size() > maximumClasses) Fail(Error::nesting_limit);
            return;
        }
        auto text = ToModelText(cleaned);
        // Several paragraphs of one class in one SYNC are lines of one caption.
        for (std::size_t i = syncFirst_; i < events.size(); ++i)
            if (events[i].group == group_) {
                if (text.empty()) return;
                auto& joined = events[i].text;
                if (joined.size() + text.size() > limits_.maximumCueCharacters * std::uint64_t{4}) Fail(Error::text_limit);
                if (!joined.empty()) joined += '\n';
                joined += text;
                return;
            }
        if (events.size() > 2 * limits_.maximumCues) Fail(Error::cue_limit);
        modelBytes_ += sizeof(Event) + text.size();
        if (modelBytes_ > limits_.maximumModelBytes) Fail(Error::text_limit);
        events.push_back({start_, end_, static_cast<std::uint32_t>(group_), std::move(text), {}});
    }
    void finishSync() {
        finishParagraph();
        for (const auto& [group, speaker] : speakers_)
            for (std::size_t i = syncFirst_; i < events.size(); ++i)
                if (events[i].group == group && events[i].speaker.empty()) events[i].speaker = speaker;
        speakers_.clear();
        syncFirst_ = events.size();
    }

    std::string_view text_;
    const Limits& limits_;
    Counters& counters_;
    HtmlText html_;
    bool synced_ = false, paragraph_ = false, source_ = false;
    std::int64_t start_ = 0, end_ = openEnd;
    std::size_t group_ = 0, syncFirst_ = 0;
    std::uint64_t modelBytes_ = 0;
    std::vector<std::pair<std::size_t, std::string>> speakers_;
};
bool Matches(const Class& group, std::string_view wanted) {
    if (EqualIgnoreCase(group.key, wanted) || EqualIgnoreCase(group.language, wanted)) return true;
    return group.language.size() > wanted.size() && group.language[wanted.size()] == '-'
        && EqualIgnoreCase(std::string_view(group.language).substr(0, wanted.size()), wanted);
}
std::string Escaped(const Glyphs& glyphs) {
    std::string out;
    std::uint8_t style = 0;
    static constexpr std::pair<std::uint8_t, char> tags[] = {{bold, 'b'}, {italic, 'i'}, {underline, 'u'}};
    std::string open;
    const auto change = [&](std::uint8_t wanted) {
        while (style & ~wanted) {
            const char letter = open.back();
            open.pop_back();
            out += "</"; out += letter; out += '>';
            style = static_cast<std::uint8_t>(style & ~(letter == 'b' ? bold : letter == 'i' ? italic : underline));
        }
        for (const auto& [flag, letter] : tags)
            if ((wanted & flag) && !(style & flag)) {
                out += '<'; out += letter; out += '>';
                open += letter;
                style = static_cast<std::uint8_t>(style | flag);
            }
    };
    bool blank = false;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        const auto& glyph = glyphs[i];
        if (glyph.style != style) change(glyph.style);
        const bool space = glyph.code == U' ';
        if (glyph.code == U'\n') out += "<br>";
        else if (glyph.code == U'<') out += "&lt;";
        else if (glyph.code == U'>') out += "&gt;";
        else if (glyph.code == U'&') out += "&amp;";
        else if (glyph.code == 0xa0) out += "&nbsp;";
        else if (glyph.code == U'\t') out += "&#9;";
        else if (space && (blank || (i + 1 < glyphs.size() && glyphs[i + 1].code == U' '))) out += "&#32;"; // plain runs of spaces collapse
        else AppendUtf8(out, glyph.code);
        blank = space;
    }
    change(0);
    return out;
}
}

DecodeResult DecodeSami(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        const auto text = LoadText(source, options.encoding, counters);
        const auto head = Lowered(std::string_view(text).substr(0, 4096));
        if (head.find("<sami") == head.npos) Fail(Error::wrong_magic);
        Parser parser(text, limits, counters);
        parser.run();
        if (!parser.ended) {
            if (!options.allowTruncated) Fail(Error::truncated);
            counters.set("missing_end_tag", "true");
        }
        auto& events = parser.events;
        for (std::size_t i = 1; i < events.size(); ++i)
            if (events[i].start < events[i - 1].start) counters.add("out_of_order_syncs");
        std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.start < b.start; });
        auto& groups = parser.classes.items;
        for (const auto& event : events)
            if (!event.text.empty()) ++groups[event.group].cues;
        std::size_t selected = groups.size();
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (!options.language.empty() && !Matches(groups[i], options.language)) continue;
            if (selected == groups.size() || (!groups[selected].cues && groups[i].cues)) selected = i;
        }
        if (selected == groups.size()) Fail(options.language.empty() ? Error::no_cues : Error::language_not_found);
        std::uint64_t others = 0;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            const auto& name = groups[i].name;
            counters.set("available_class", (name.empty() ? "(none)" : name) + (groups[i].language.empty() ? "" : " " + groups[i].language));
            if (i != selected) others += groups[i].cues;
        }
        counters.set("selected_class", groups[selected].name.empty() ? "(none)" : groups[selected].name);
        counters.add("other_language_cues_dropped", others);

        Collector cues(limits, counters);
        Event* shown = nullptr;
        for (auto& event : events) {
            if (event.group != selected) continue;
            if (shown) {
                auto& previous = *shown;
                const auto end = previous.end != openEnd ? std::min(previous.end, event.start) : event.start;
                if (end > previous.start) cues.addText(previous.start, end, std::move(previous.text), std::move(previous.speaker));
                else counters.add("zero_duration_cues_dropped");
                shown = nullptr;
            }
            if (!event.text.empty()) shown = &event;
        }
        if (shown) {
            auto& last = *shown;
            cues.addText(last.start, last.end, std::move(last.text), std::move(last.speaker));
        }
        auto track = cues.finish(options.shiftMilliseconds);
        track.language = groups[selected].language;
        return track;
    });
}

EncodeResult EncodeSami(const Track& track, const EncodeOptions&, const Limits& limits) noexcept {
    return RunEncoder(track, limits, [&](Counters& counters) {
        const auto segments = Flatten(track, limits, counters);
        const bool known = TagText(track.language);
        std::string group;
        for (const char c : known ? track.language : std::string("und"))
            if (c != '-') group += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        group += "CC";
        if (IsDigit(group[0])) group.insert(0, 1, 'L');
        if (!known && !track.language.empty()) counters.add("language_dropped");
        Writer out(limits);
        out.put("<SAMI>\n<HEAD>\n<TITLE></TITLE>\n<STYLE TYPE=\"text/css\">\n<!--\nP { font-family: Arial; font-weight: normal; color: white; "
                "background-color: black; text-align: center; }\n.");
        out.put(group);
        out.put(" { Name: ");
        out.put(known ? track.language : std::string("Captions"));
        out.put(";");
        if (known) { out.put(" lang: "); out.put(track.language); out.put(";"); }
        out.put(" SAMIType: CC; }\n-->\n</STYLE>\n</HEAD>\n<BODY>\n");
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const auto& segment = segments[i];
            const auto sync = [&](std::int64_t at) { out.put("<SYNC Start=" + std::to_string(at) + ">"); };
            sync(segment.start);
            if (!segment.speaker.empty()) {
                out.put("<P Class=" + group + " ID=Source>");
                Cue speaker;
                speaker.endMilliseconds = 1;
                for (const char c : segment.speaker) // plain text, not markup
                    if (c == '<') speaker.text += "&lt;";
                    else if (c == '&') speaker.text += "&amp;";
                    else speaker.text += c;
                out.put(Escaped(CueGlyphs(speaker, segment.cue, limits, counters)));
                out.put("</P>");
            }
            out.put("<P Class=" + group + ">");
            out.put(Escaped(segment.text));
            out.put("</P></SYNC>\n");
            if (i + 1 == segments.size() || segments[i + 1].start > segment.end) {
                sync(segment.end);
                out.put("<P Class=" + group + ">&nbsp;</P></SYNC>\n");
            }
        }
        out.put("</BODY>\n</SAMI>\n");
        return out.take();
    });
}

bool SniffSami(Bytes bytes) noexcept {
    try {
        std::string head; // drops the zero bytes of UTF-16
        for (const auto b : bytes.first(std::min<std::size_t>(bytes.size(), 1024)))
            if (b != std::byte{0}) head += Lower(static_cast<char>(b));
        const auto at = head.find("<sami");
        return at != head.npos && at + 5 < head.size() && (head[at + 5] == '>' || IsSpace(head[at + 5]));
    } catch (...) { return false; }
}
} // namespace arken::fmt::subtitle2
