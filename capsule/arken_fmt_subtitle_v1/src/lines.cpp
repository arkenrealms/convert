#include "detail.hpp"

// SubRip, WebVTT, SBV and SubViewer 2: blocks of a timing line followed by text lines.
namespace arken::fmt::subtitle::detail {
namespace {
struct Timing { std::int64_t start = 0, end = 0; bool settings = false; };

bool ArrowTiming(View line, Timing& timing, bool vtt) {
    std::size_t at = 0;
    const auto skip = [&] { while (at < line.size() && Space(line[at])) ++at; };
    const View marks = vtt ? View(".,") : View(",.:");
    skip();
    if (!ParseClock(line, at, marks, false, false, timing.start)) return false;
    skip();
    if (line.substr(at, 3) == "-->") at += 3;
    else if (!vtt && line.substr(at, 2) == "->") at += 2;
    else return false;
    skip();
    if (!ParseClock(line, at, marks, false, false, timing.end)) return false;
    if (at < line.size() && !Space(line[at])) return false;
    timing.settings = !Trim(line.substr(at)).empty();
    return true;
}
bool Arrow(View line) { return line.find("-->") != View::npos; }

// Collects blocks for the formats whose text may hold blank lines: a cue lasts until the next timing line.
template <class Parse, class Broken, class Convert>
void ReadBlocks(Source& source, bool indices, Parse parse, Broken broken, Convert convert) {
    Lines lines(source.text);
    Timing timing;
    std::string text;
    bool open = false, blank = true;
    std::uint64_t pendingBlank = 0;
    std::size_t blocks = 0;
    const auto flush = [&] { if (open) convert(timing, View(text)); text.clear(); };
    while (!lines.done()) {
        const auto line = lines.next();
        Timing found;
        if (parse(line, found)) {
            flush();
            if (found.settings) source.notes.count("cue_settings_dropped");
            timing = found; open = true; blank = false; pendingBlank = 0; ++blocks;
            continue;
        }
        const auto trimmed = Trim(line);
        if (indices && Digits(trimmed)) {
            auto ahead = lines;
            Timing next;
            const auto following = ahead.done() ? View{} : ahead.next();
            if (parse(following, next)) continue; // the index of the next cue
            if (blank && trimmed == std::to_string(blocks + 1) && Trim(following).empty()) {
                bool index = false; // index and timing line separated by blank lines
                while (!ahead.done()) {
                    const auto candidate = ahead.next();
                    if (Trim(candidate).empty()) continue;
                    index = parse(candidate, next);
                    break;
                }
                if (index) continue;
            }
        }
        if (trimmed.empty()) { ++pendingBlank; blank = true; continue; }
        if (broken(trimmed)) FailLine("invalid_timestamp", "A timing line is malformed", lines.number());
        if (!open) { source.notes.count("stray_lines_dropped"); blank = false; continue; }
        if (pendingBlank && !text.empty()) source.notes.count("text_after_blank_line_kept");
        // One line feed per line; blank lines inside a cue stay in its text.
        if (!text.empty()) text.append(static_cast<std::size_t>(pendingBlank) + 1, '\n');
        pendingBlank = 0; blank = false;
        if (text.size() + line.size() > maximumCueBytes) Fail("cue_limit", "One cue holds more text than this conversion admits.");
        text.append(line);
    }
    flush();
}

struct Tag { View name, attributes; bool closing = false; std::size_t length = 0; };
// "<name ...>" or "</name>" closed before the next '<' or line break.
bool ParseTag(View text, Tag& tag) {
    std::size_t at = 1;
    if (at < text.size() && text[at] == '/') { tag.closing = true; ++at; }
    const auto start = at;
    while (at < text.size() && Alpha(text[at])) ++at;
    if (at == start) return false;
    const auto stop = text.find_first_of("<>\n", at);
    if (stop == View::npos || text[stop] != '>') return false;
    if (at < stop && !Space(text[at]) && text[at] != '/') return false;
    tag.name = text.substr(start, at - start);
    tag.attributes = text.substr(at, stop - at);
    tag.length = stop + 1;
    return true;
}
struct Depths {
    std::uint32_t depth[3] = {};
    [[nodiscard]] unsigned style() const { return (depth[0] ? unsigned(bold) : 0u) | (depth[1] ? unsigned(italic) : 0u) | (depth[2] ? unsigned(underline) : 0u); }
    void apply(int which, bool closing) { if (!closing) ++depth[which]; else if (depth[which]) --depth[which]; }
};
Runs SrtText(View text, Notes& notes) {
    Runs runs;
    Depths depths;
    Override override;
    const StyleLookup none = [](View) { return 0u; };
    std::size_t unclosed = 0; // no '}' closes a brace before this position
    for (std::size_t i = 0; i < text.size();) {
        const auto stop = std::min(text.find_first_of("<{", i), text.size());
        const auto style = [&] { return depths.style() | override.style; };
        if (!override.drawing) Append(runs, text.substr(i, stop - i), style());
        i = stop;
        if (i == text.size()) break;
        const auto rest = text.substr(i);
        if (rest[0] == '{') {
            if (rest.size() > 1 && rest[1] == '\\' && i >= unclosed) {
                const auto close = std::min(rest.find_first_of("}\n"), rest.size());
                if (close < rest.size() && rest[close] == '}') {
                    ApplyOverride(rest.substr(1, close - 1), override, none, notes);
                    i += close + 1;
                    continue;
                }
                unclosed = i + close;
            }
        } else if (Tag tag; ParseTag(rest, tag)) {
            const auto name = Lower(tag.name);
            int which = -1;
            if (name == "b" || name == "strong") which = 0;
            else if (name == "i" || name == "em") which = 1;
            else if (name == "u") which = 2;
            if (which >= 0) { depths.apply(which, tag.closing); i += tag.length; continue; }
            if (name == "br") { Append(runs, "\n", style()); i += tag.length; continue; }
            if (name == "font" || name == "s" || name == "strike" || name == "span" || name == "c" || name == "ruby" || name == "rt") {
                if (!tag.closing) notes.count("tags_dropped");
                i += tag.length;
                continue;
            }
        }
        Append(runs, rest.substr(0, 1), style());
        ++i;
    }
    return runs;
}

// ---- WebVTT ----
struct Entity { View name; std::uint32_t code; };
constexpr Entity entities[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0},
    {"lrm", 0x200E}, {"rlm", 0x200F}, {"shy", 0xAD}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013},
    {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122}, {"deg", 0xB0}, {"eacute", 0xE9},
    {"zwj", 0x200D}, {"zwnj", 0x200C}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}};
// Decodes the reference at text[0] == '&'; returns its length, or 0 when it is literal text.
std::size_t Reference(View text, std::string& out) {
    const auto end = text.substr(0, 34).find(';');
    if (end == View::npos) return 0;
    auto name = text.substr(1, end - 1);
    if (name.starts_with('#')) {
        name.remove_prefix(1);
        const bool hex = name.starts_with('x') || name.starts_with('X');
        if (hex) name.remove_prefix(1);
        std::uint32_t code = 0;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), code, hex ? 16 : 10);
        if (name.empty() || parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size()) return 0;
        if (!code || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0xFFFD;
        AppendUtf8(out, code);
        return end + 1;
    }
    for (const auto& entity : entities)
        if (entity.name == name) { AppendUtf8(out, entity.code); return end + 1; }
    return 0;
}
std::string Unescape(View text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto n = text[i] == '&' ? Reference(text.substr(i), out) : 0;
        if (n) i += n;
        else out.push_back(text[i++]);
    }
    return out;
}
Runs VttText(View text, std::string& speaker, Notes& notes) {
    Runs runs;
    Depths depths;
    const auto last = text.rfind('>');
    for (std::size_t i = 0; i < text.size();) {
        const auto stop = std::min(text.find_first_of("<&", i), text.size());
        Append(runs, text.substr(i, stop - i), depths.style());
        i = stop;
        if (i == text.size()) break;
        if (text[i] == '&') {
            std::string decoded;
            const auto n = Reference(text.substr(i), decoded);
            Append(runs, n ? View(decoded) : View("&"), depths.style());
            i += n ? n : 1;
            continue;
        }
        // '<' that no '>' closes, or that blank space follows, was meant as text.
        if (last == View::npos || last < i || White(text[i + 1])) {
            notes.count("stray_markup_kept");
            Append(runs, "<", depths.style());
            ++i;
            continue;
        }
        const auto close = text.find('>', i);
        auto body = text.substr(i + 1, close - i - 1);
        i = close + 1;
        if (!body.empty() && Digit(body[0])) { notes.count("karaoke_tags_dropped"); continue; }
        const bool closing = body.starts_with('/');
        if (closing) body.remove_prefix(1);
        const auto end = std::min(body.find_first_of(". \t\n"), body.size());
        const auto name = Lower(body.substr(0, end));
        const int which = name == "b" ? 0 : name == "i" ? 1 : name == "u" ? 2 : -1;
        if (which >= 0) {
            depths.apply(which, closing);
            if (end < body.size()) notes.count("tag_classes_dropped");
            continue;
        }
        if (closing) continue;
        if (name == "v") {
            const auto blank = body.find_first_of(" \t\n");
            auto voice = blank == View::npos ? std::string{} : Unescape(Trim(body.substr(blank)));
            for (auto& c : voice) if (White(c)) c = ' ';
            if (speaker.empty()) speaker = voice;
            else if (voice != speaker) notes.count("extra_speakers_dropped");
            if (body.size() > 1 && body[1] == '.') notes.count("tag_classes_dropped");
            continue;
        }
        notes.count("tags_dropped");
    }
    return runs;
}
bool Keyword(View line, View word) { return line.starts_with(word) && (line.size() == word.size() || Space(line[word.size()])); }
} // namespace

void ReadSrt(Source& source) {
    ReadBlocks(source, true, [](View line, Timing& t) { return line.find("->") != View::npos && ArrowTiming(line, t, false); },
        [](View line) { return Arrow(line) && (Digit(line[0]) || line.starts_with("-->")); },
        [&](const Timing& timing, View text) { source.cues.add(timing.start, std::max<std::int64_t>(timing.end, 0), SrtText(text, source.notes), {}, true); });
}

void ReadVtt(Source& source) {
    Lines lines(source.text);
    const auto first = lines.done() ? View{} : lines.next();
    if (!Keyword(first, "WEBVTT")) Fail("missing_header", "The file does not start with the WEBVTT header.");
    if (!Trim(first.substr(6)).empty()) source.notes.count("header_lines_dropped");
    bool header = true;
    while (!lines.done()) {
        auto line = lines.next();
        if (line.empty()) { header = false; continue; }
        if (header && !Arrow(line)) {
            if (StartsWithText(line, "Language:") && LanguageTag(Trim(line.substr(9)))) source.cues.track.language = Trim(line.substr(9));
            else source.notes.count(line.starts_with("X-TIMESTAMP-MAP") ? "timestamp_map_ignored" : "header_lines_dropped");
            continue;
        }
        header = false;
        const auto skipBlock = [&] { while (!lines.done() && !lines.next().empty()) {} };
        if (!Arrow(line)) {
            if (Trim(line).empty()) continue;
            if (Keyword(line, "NOTE")) { source.notes.count("notes_dropped"); skipBlock(); continue; }
            if (Trim(line) == "STYLE") { source.notes.count("style_blocks_dropped"); skipBlock(); continue; }
            if (Trim(line) == "REGION") { source.notes.count("regions_dropped"); skipBlock(); continue; }
            auto ahead = lines;
            const auto next = ahead.done() ? View{} : ahead.next();
            if (!Arrow(next)) { // no timing: not a cue
                source.notes.count("stray_lines_dropped");
                while (!lines.done()) {
                    auto peek = lines;
                    const auto more = peek.next();
                    if (Arrow(more)) break;
                    lines = peek;
                    if (more.empty()) break;
                    source.notes.count("stray_lines_dropped");
                }
                continue;
            }
            source.notes.count("cue_identifiers_dropped");
            line = lines.next();
        }
        Timing timing;
        if (!ArrowTiming(line, timing, true)) FailLine("invalid_timestamp", "A timing line is malformed", lines.number());
        if (timing.settings) source.notes.count("cue_settings_dropped");
        std::string text;
        while (!lines.done()) {
            auto ahead = lines;
            const auto next = ahead.next();
            if (Arrow(next)) break;
            lines = ahead;
            if (next.empty()) break;
            if (text.size() + next.size() > maximumCueBytes) Fail("cue_limit", "One cue holds more text than this conversion admits.");
            if (!text.empty()) text.push_back('\n');
            text.append(next);
        }
        std::string speaker;
        const auto runs = VttText(text, speaker, source.notes);
        source.cues.add(timing.start, std::max<std::int64_t>(timing.end, 0), runs, speaker);
    }
}

bool CommaTiming(View line, std::int64_t& start, std::int64_t& end) {
    std::size_t at = 0;
    if (!ParseClock(line, at, ".", true, false, start)) return false;
    while (at < line.size() && Space(line[at])) ++at;
    if (at == line.size() || line[at++] != ',') return false;
    while (at < line.size() && Space(line[at])) ++at;
    return ParseClock(line, at, ".", true, false, end) && Trim(line.substr(at)).empty();
}
void ReadCommaBlocks(Source& source, bool subViewer) {
    ReadBlocks(source, false, [](View line, Timing& t) { return !line.empty() && (Digit(line[0]) || line[0] == '-' || Space(line[0])) && CommaTiming(line, t.start, t.end); },
        [](View line) { // "0:00:01" followed by something that is not a second time
            std::size_t at = 0;
            std::int64_t ignored = 0;
            if (!Digit(line[0]) || !ParseClock(line, at, "", true, false, ignored)) return false;
            const auto comma = line.find(',', at);
            const auto second = comma == View::npos ? View{} : Trim(line.substr(comma + 1));
            return !second.empty() && Digit(second[0]) && second.find(':') != View::npos;
        },
        [&](const Timing& timing, View text) {
            std::string broken;
            for (std::size_t i = 0; i < text.size();) {
                if (text[i] == '[' && SameText(text.substr(i, 4), "[br]")) { broken.push_back('\n'); i += 4; continue; }
                broken.push_back(subViewer && text[i] == '|' ? '\n' : text[i]);
                ++i;
            }
            source.cues.add(timing.start, std::max<std::int64_t>(timing.end, 0), Runs{{std::move(broken), 0}}, {}, true);
        });
}
void ReadSbv(Source& source) { ReadCommaBlocks(source, false); }

// ---- writers ----
namespace {
void ClockTime(std::string& out, std::int64_t ms, char point, bool twoHours) {
    const auto hours = ms / 3'600'000;
    if (twoHours && hours < 10) out.push_back('0');
    out += std::to_string(hours);
    out.push_back(':'); Two(out, ms / 60'000 % 60);
    out.push_back(':'); Two(out, ms / 1000 % 60);
    out.push_back(point); Three(out, ms % 1000);
}
void TagText(std::string& out, unsigned style, bool open) {
    out += open ? "<" : "</"; out.push_back(style == bold ? 'b' : style == italic ? 'i' : 'u'); out.push_back('>');
}
// Literal text that SubRip readers would take for markup gets a word joiner after its first character.
std::string GuardSrt(View text, Notes& notes) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        out.push_back(text[i]);
        const auto rest = text.substr(i);
        Tag tag;
        if ((rest[0] == '<' && ParseTag(rest, tag)) || (rest[0] == '{' && rest.size() > 1 && rest[1] == '\\') || rest.starts_with("-->")
            || (rest.starts_with("->") && Digit(Trim(rest.substr(2, 8)).substr(0, 1).empty() ? ' ' : Trim(rest.substr(2, 8))[0]))) {
            out += joiner;
            notes.count("literal_markup_guarded");
        }
    }
    return out;
}
}
void WriteSrt(Target& target) {
    DropSpeakers(target); DropLanguage(target);
    std::size_t index = 0;
    for (const auto& cue : target.track.cues) {
        target.out += std::to_string(++index); target.out.push_back('\n');
        ClockTime(target.out, cue.startMilliseconds, ',', true); target.out += " --> ";
        ClockTime(target.out, cue.endMilliseconds, ',', true); target.out.push_back('\n');
        auto runs = WithoutBlankLines(ParseModelText(cue.text), target.notes);
        // Text is guarded across run borders, so a tag split by a style change stays text too.
        Emit(runs, [&](unsigned s, bool open) { TagText(target.out, s, open); },
            [&](View text) { target.out += GuardSrt(text, target.notes); });
        target.out += "\n\n";
        target.check();
    }
}
void WriteVtt(Target& target) {
    const auto escape = [&](View text) {
        for (const char c : text) {
            if (c == '&') target.out += "&amp;";
            else if (c == '<') target.out += "&lt;";
            else if (c == '>') target.out += "&gt;";
            else target.out.push_back(c);
        }
    };
    DropLanguage(target);
    target.out = "WEBVTT\n\n";
    for (const auto& cue : target.track.cues) {
        ClockTime(target.out, cue.startMilliseconds, '.', true); target.out += " --> ";
        ClockTime(target.out, cue.endMilliseconds, '.', true); target.out.push_back('\n');
        if (!cue.speaker.empty()) { target.out += "<v "; escape(cue.speaker); target.out.push_back('>'); }
        Emit(WithoutBlankLines(ParseModelText(cue.text), target.notes), [&](unsigned s, bool open) { TagText(target.out, s, open); }, escape);
        target.out += "\n\n";
        target.check();
    }
}
void WriteSbv(Target& target) {
    DropSpeakers(target); DropLanguage(target);
    for (const auto& cue : target.track.cues) {
        ClockTime(target.out, cue.startMilliseconds, '.', false); target.out.push_back(',');
        ClockTime(target.out, cue.endMilliseconds, '.', false); target.out.push_back('\n');
        const auto text = PlainText(WithoutBlankLines(ParseModelText(cue.text), target.notes), target.notes);
        for (Lines lines(text); !lines.done();) {
            const auto line = lines.next();
            std::int64_t a = 0;
            std::size_t at = std::min(line.find_first_not_of(" \t"), line.size());
            const bool timing = ParseClock(line, at, ".", true, false, a) && line.find(',') != View::npos;
            for (std::size_t i = 0; i < line.size(); ++i) {
                target.out.push_back(line[i]);
                if ((timing && Digit(line[i]) && !target.out.empty() && line.find_first_of("0123456789") == i)
                    || (line[i] == '[' && SameText(line.substr(i, 4), "[br]"))) {
                    target.out += joiner;
                    target.notes.count("literal_markup_guarded");
                }
            }
            target.out.push_back('\n');
        }
        target.out.push_back('\n');
        target.check();
    }
}
} // namespace arken::fmt::subtitle::detail
