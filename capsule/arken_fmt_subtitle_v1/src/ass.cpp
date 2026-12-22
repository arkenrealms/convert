#include "detail.hpp"

// Advanced SubStation Alpha (v4.00+, v4.00++) and SubStation Alpha v4.
namespace arken::fmt::subtitle::detail {
namespace {
struct NamedStyle { std::string name; unsigned style = 0; };
struct Columns { // positions of the named fields of a Format line
    std::vector<std::string> names;
    [[nodiscard]] std::size_t find(View name) const {
        for (std::size_t i = 0; i < names.size(); ++i)
            if (names[i] == name) return i;
        return names.size();
    }
};
Columns ParseColumns(View list) {
    Columns columns;
    for (;;) {
        const auto comma = list.find(',');
        if (columns.names.size() >= 64) Fail("invalid_format_line", "A Format line names more than 64 fields.");
        columns.names.push_back(Lower(Trim(list.substr(0, comma))));
        if (comma == View::npos) break;
        list.remove_prefix(comma + 1);
    }
    return columns;
}
// Splits into `count` fields, the last one taking the rest of the line. False when there are fewer.
bool Split(View line, std::size_t count, std::vector<View>& fields) {
    fields.clear();
    for (std::size_t i = 0; i + 1 < count; ++i) {
        const auto comma = line.find(',');
        if (comma == View::npos) return false;
        fields.push_back(line.substr(0, comma));
        line.remove_prefix(comma + 1);
    }
    fields.push_back(line);
    return true;
}
bool ParseInteger(View text, long& value) {
    text = Trim(text);
    if (text.starts_with('+')) text.remove_prefix(1);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr != text.data();
}
View StyleName(View name) {
    name = Trim(name);
    while (name.starts_with('*')) name.remove_prefix(1);
    return name;
}
bool BoldWeight(long value) { return value == 1 || value == -1 || value >= 600; }

Runs AssText(View text, unsigned base, const StyleLookup& lookup, Notes& notes) {
    Runs runs;
    Override state{base, base, 0};
    bool drawn = false;
    for (std::size_t i = 0; i < text.size();) {
        const auto stop = std::min(text.find_first_of("\\{", i), text.size());
        const auto put = [&](View piece) {
            if (state.drawing) { drawn = drawn || !Trim(piece).empty(); return; }
            Append(runs, piece, state.style);
        };
        put(text.substr(i, stop - i));
        i = stop;
        if (i == text.size()) break;
        if (text[i] == '{') {
            const auto close = text.find('}', i);
            if (close == View::npos) { put(text.substr(i)); break; } // never closed: literal, as renderers do
            if (drawn) { notes.count("drawings_dropped"); drawn = false; }
            ApplyOverride(text.substr(i + 1, close - i - 1), state, lookup, notes);
            i = close + 1;
            continue;
        }
        const char next = i + 1 < text.size() ? text[i + 1] : '\0';
        if (next == 'N' || next == 'n') { put("\n"); i += 2; }
        else if (next == 'h') { put("\xC2\xA0"); i += 2; }
        else if (next == '{' || next == '}') { put(text.substr(i + 1, 1)); i += 2; }
        else { put("\\"); ++i; }
    }
    if (drawn) notes.count("drawings_dropped");
    return runs;
}
} // namespace

void ApplyOverride(View block, Override& state, const StyleLookup& lookup, Notes& notes) {
    auto at = block.find('\\');
    if (!Trim(block.substr(0, at)).empty()) notes.count("inline_comments_dropped");
    while (at != View::npos) {
        ++at;
        while (at < block.size() && Space(block[at])) ++at;
        // The tag runs to the next backslash outside parentheses.
        std::size_t end = at, depth = 0;
        for (; end < block.size(); ++end) {
            if (block[end] == '(') ++depth;
            else if (block[end] == ')') { if (depth) --depth; }
            else if (block[end] == '\\' && !depth) break;
        }
        const auto tag = Trim(block.substr(at, end - at));
        at = end < block.size() ? end : View::npos;
        if (tag.empty()) continue;
        const auto value = tag.substr(1);
        const bool plain = value.empty() || Digit(value[0]) || value[0] == '-' || value[0] == '+' || Space(value[0]);
        long number = 0;
        const bool numeric = ParseInteger(value, number);
        const auto set = [&](unsigned s, bool on) { state.style = !numeric ? (state.style & ~s) | (state.base & s) : on ? state.style | s : state.style & ~s; };
        if (tag[0] == 'b' && plain) set(bold, BoldWeight(number));
        else if (tag[0] == 'i' && plain) set(italic, number != 0);
        else if (tag[0] == 'u' && plain) set(underline, number != 0);
        else if (tag[0] == 'r') state.style = value.empty() ? state.base : lookup(value);
        else if (tag[0] == 'p' && plain) state.drawing = numeric && number > 0 ? 1u : 0u;
        else if (tag[0] == 'k' || tag[0] == 'K') notes.count("karaoke_tags_dropped");
        else notes.count("override_tags_dropped");
    }
}

void ReadAss(Source& source) {
    enum class Section { none, info, styles, events, files, other } section = Section::none;
    Columns styleColumns, eventColumns;
    bool version4 = false, known = false, defaultStyleColumns = true;
    std::vector<NamedStyle> styles;
    auto& notes = source.notes;
    const StyleLookup lookup = [&](View name) {
        name = StyleName(name);
        const NamedStyle* fallback = nullptr;
        for (auto it = styles.rbegin(); it != styles.rend(); ++it) {
            if (it->name == name) return it->style;
            if (!fallback && it->name == "Default") fallback = &*it;
        }
        return fallback ? fallback->style : 0u;
    };
    std::vector<View> fields;
    std::uint64_t styled = 0;
    std::string cachedName;
    unsigned cachedStyle = 0;
    bool cached = false;
    for (Lines lines(source.text); !lines.done();) {
        const auto raw = lines.next();
        const auto line = Trim(raw);
        if (line.empty()) continue;
        if (line[0] == '[' && line.back() == ']' && (section != Section::files || !Digit(line[1]))) {
            const auto name = Lower(line);
            if (name == "[script info]") { section = Section::info; known = true; }
            else if (name == "[v4+ styles]" || name == "[v4++ styles]" || name == "[v4 styles+]") { section = Section::styles; known = true; if (defaultStyleColumns) styleColumns = {}; }
            else if (name == "[v4 styles]" || name == "[v3 styles]") { section = Section::styles; known = true; version4 = true; }
            else if (name == "[events]") { section = Section::events; known = true; }
            else if (name == "[fonts]" || name == "[graphics]") section = Section::files;
            else section = Section::other;
            continue;
        }
        if (line[0] == ';' || line.starts_with("!:")) { if (section == Section::info) notes.count("comment_lines_dropped"); continue; }
        const auto colon = line.find(':');
        const auto key = colon == View::npos ? View{} : Trim(line.substr(0, colon));
        // Text keeps its own leading blanks; only one blank after "Dialogue:" is syntax.
        const auto value = colon == View::npos ? View{} : line.substr(colon + 1);
        if (section == Section::none) { notes.count("stray_lines_dropped"); continue; }
        if (section == Section::files) {
            if (SameText(key, "fontname") || SameText(key, "filename")) notes.count("embedded_files_dropped");
            continue;
        }
        if (section == Section::other) { notes.count("other_section_lines_dropped"); continue; }
        if (section == Section::info) {
            if (SameText(key, "Title")) notes.text("title", value);
            else if (SameText(key, "ScriptType")) { notes.text("script_type", value); if (SameText(Trim(value), "v4.00")) version4 = true; }
            else if (SameText(key, "Language") && LanguageTag(Trim(value))) source.cues.track.language = Trim(value);
            else if (SameText(key, "Timer")) {
                const auto speed = Trim(value);
                if (!speed.empty() && !speed.starts_with("100") && speed != "0" && !speed.starts_with("0.0") && !speed.starts_with("0,0")) notes.text("timer_ignored", speed);
            }
            continue;
        }
        if (section == Section::styles) {
            if (SameText(key, "Format")) { styleColumns = ParseColumns(value); defaultStyleColumns = false; continue; }
            if (!SameText(key, "Style")) { notes.count("stray_lines_dropped"); continue; }
            notes.count("styles_dropped");
            if (styleColumns.names.empty())
                styleColumns = ParseColumns(version4
                    ? "name,fontname,fontsize,primarycolour,secondarycolour,tertiarycolour,backcolour,bold,italic,borderstyle"
                    : "name,fontname,fontsize,primarycolour,secondarycolour,outlinecolour,backcolour,bold,italic,underline,strikeout");
            if (styles.size() >= 10'000) Fail("item_limit", "The script defines more than 10000 styles.");
            fields.clear();
            auto rest = value;
            while (fields.size() < styleColumns.names.size()) {
                const auto comma = rest.find(',');
                fields.push_back(Trim(rest.substr(0, comma)));
                if (comma == View::npos) break;
                rest.remove_prefix(comma + 1);
            }
            const auto field = [&](View name) { const auto i = styleColumns.find(name); return i < fields.size() ? fields[i] : View{}; };
            long number = 0;
            NamedStyle style{std::string(StyleName(field("name"))), 0};
            if (ParseInteger(field("bold"), number) && BoldWeight(number)) style.style |= bold;
            if (ParseInteger(field("italic"), number) && number) style.style |= italic;
            if (ParseInteger(field("underline"), number) && number) style.style |= underline;
            styles.push_back(std::move(style));
            cached = false;
            continue;
        }
        // Events
        if (SameText(key, "Format")) {
            eventColumns = ParseColumns(value);
            if (eventColumns.find("start") == eventColumns.names.size() || eventColumns.find("end") == eventColumns.names.size()
                || eventColumns.names.back() != "text")
                FailLine("invalid_format_line", "The Events Format line must name Start and End and finish with Text", lines.number());
            continue;
        }
        if (SameText(key, "Comment")) { notes.count("comment_events_dropped"); continue; }
        if (!SameText(key, "Dialogue")) {
            notes.count(SameText(key, "Picture") || SameText(key, "Sound") || SameText(key, "Movie") || SameText(key, "Command")
                ? "media_events_dropped" : "stray_lines_dropped");
            continue;
        }
        if (eventColumns.names.empty())
            eventColumns = ParseColumns(version4 ? "marked,start,end,style,name,marginl,marginr,marginv,effect,text"
                : "layer,start,end,style,name,marginl,marginr,marginv,effect,text");
        if (!Split(value, eventColumns.names.size(), fields)) FailLine("truncated", "A Dialogue line has fewer fields than its Format line names", lines.number());
        const auto field = [&](View name) { const auto i = eventColumns.find(name); return i < fields.size() ? Trim(fields[i]) : View{}; };
        std::int64_t start = 0, end = 0;
        const auto clock = [&](View text, std::int64_t& ms) {
            std::size_t at = 0;
            return ParseClock(text, at, ".,:", true, false, ms) && at == text.size();
        };
        if (!clock(field("start"), start) || !clock(field("end"), end)) FailLine("invalid_timestamp", "A Dialogue time is malformed", lines.number());
        const auto name = field("style");
        if (!cached || cachedName != name) { cachedStyle = lookup(name); cachedName = name; cached = true; }
        if (cachedStyle) ++styled;
        if (!field("effect").empty()) notes.count("effects_dropped");
        long number = 0;
        for (const View margin : {View("marginl"), View("marginr"), View("marginv")})
            if (ParseInteger(field(margin), number) && number) { notes.count("cue_margins_dropped"); break; }
        if (ParseInteger(field("layer"), number) && number) notes.count("layers_dropped");
        auto speaker = field("name");
        if (speaker.empty()) speaker = field("actor");
        source.cues.add(start, std::max<std::int64_t>(end, 0), AssText(fields.back(), cachedStyle, lookup, notes), speaker, true);
    }
    if (!known) Fail("missing_header", "The file has none of the SubStation Alpha sections.");
    notes.count("style_formatted_cues", styled);
}

namespace {
void AssTime(std::string& out, std::int64_t cs) {
    out += std::to_string(cs / 360'000);
    out.push_back(':'); Two(out, cs / 6000 % 60);
    out.push_back(':'); Two(out, cs / 100 % 60);
    out.push_back('.'); Two(out, cs % 100);
}
}
void WriteAss(Target& target) {
    auto& out = target.out;
    out = "[Script Info]\nScriptType: v4.00+\nPlayResX: 384\nPlayResY: 288\nWrapStyle: 0\nScaledBorderAndShadow: yes\n";
    if (!target.track.language.empty()) {
        if (LanguageTag(target.track.language)) out += "Language: " + target.track.language + "\n";
        else DropLanguage(target);
    }
    out += "\n[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, "
        "ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,Arial,16,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,1,0,2,10,10,10,1\n"
        "\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    for (const auto& cue : target.track.cues) {
        std::int64_t start = 0, end = 0;
        RoundTimes(cue, 10, start, end, target.notes);
        out += "Dialogue: 0,"; AssTime(out, start); out.push_back(','); AssTime(out, end); out += ",Default,";
        for (const char c : cue.speaker) {
            if (c == ',') target.notes.count("speaker_commas_replaced");
            out.push_back(c == ',' ? ';' : c);
        }
        out += ",0,0,0,,";
        Emit(ParseModelText(cue.text), [&](unsigned s, bool open) {
            out += s == bold ? "{\\b" : s == italic ? "{\\i" : "{\\u"; out += open ? "1}" : "0}";
        }, [&](View text) {
            for (std::size_t i = 0; i < text.size(); ++i) {
                const char c = text[i];
                if (c == '\n') out += "\\N";
                else if (c == '{' || c == '}') { out.push_back('\\'); out.push_back(c); }
                else if (c == '\\') {
                    out.push_back(c);
                    // A joiner keeps "\N" and the like, also when made by the next run, literal.
                    const char next = i + 1 < text.size() ? text[i + 1] : 'N';
                    if (next == 'N' || next == 'n' || next == 'h' || next == '{' || next == '}' || next == '\n') { out += joiner; target.notes.count("literal_markup_guarded"); }
                } else if (static_cast<unsigned char>(c) == 0xC2 && i + 1 < text.size() && text[i + 1] == '\xA0') { out += "\\h"; ++i; }
                else out.push_back(c);
            }
        });
        out.push_back('\n');
        target.check();
    }
}
} // namespace arken::fmt::subtitle::detail
