#include "detail.hpp"

// The text formats that share the .sub extension: MicroDVD "{start}{end}text", MPL2
// "[start][end]text", SubViewer 2 "start,end" blocks and SubViewer 1 "[hh:mm:ss]" marks.
namespace arken::fmt::subtitle::detail {
namespace {
struct Rate { std::int64_t numerator = 23'976, denominator = 1000; };
bool ParseRate(View text, Rate& rate) { // "25", "23.976", "24000/1001"; 1 .. 1000
    text = Trim(text);
    const auto digits = [](View part, std::int64_t& value) {
        value = 0;
        if (part.size() > 7 || !Digits(part)) return false;
        for (const char c : part) value = value * 10 + (c - '0');
        return true;
    };
    std::int64_t whole = 0, other = 0;
    if (const auto slash = text.find('/'); slash != View::npos) {
        if (!digits(text.substr(0, slash), whole) || !digits(text.substr(slash + 1), other) || !other) return false;
        rate = {whole, other};
    } else {
        const auto point = text.find_first_of(".,");
        if (!digits(text.substr(0, point), whole)) return false;
        rate = {whole, 1};
        if (point != View::npos) {
            const auto fraction = text.substr(point + 1, 6);
            if (!Digits(text.substr(point + 1)) || !digits(fraction, other) || whole > 1000) return false;
            for (std::size_t i = 0; i < fraction.size(); ++i) { rate.numerator *= 10; rate.denominator *= 10; }
            rate.numerator += other;
        }
    }
    return rate.numerator >= rate.denominator && rate.numerator <= 1000 * rate.denominator;
}
Rate OptionRate(const std::string& text) {
    Rate rate;
    if (!text.empty() && !ParseRate(text, rate)) Fail("invalid_options", "fps must be a frame rate from 1 to 1000 such as 23.976, 25 or 24000/1001.");
    return rate;
}
// "{123}" or "[123]" at text[at]; an empty pair gives -1.
bool Bracketed(View text, std::size_t& at, char open, char close, std::int64_t& value) {
    auto p = at;
    if (p >= text.size() || text[p++] != open) return false;
    const auto start = p;
    value = 0;
    while (p < text.size() && Digit(text[p]) && p - start < 11) value = value * 10 + (text[p++] - '0');
    if (p >= text.size() || text[p] != close) return false;
    if (p == start) value = -1;
    at = p + 1;
    return true;
}
// "{y:i}" at text[at]: one letter, a colon and no nested brace.
std::size_t ControlCode(View text, std::size_t at) {
    if (at + 3 >= text.size() || text[at] != '{' || !Alpha(text[at + 1]) || text[at + 2] != ':') return 0;
    const auto end = text.find_first_of("{}|", at + 1);
    return end != View::npos && text[end] == '}' ? end + 1 - at : 0;
}
unsigned Styles(View list) {
    unsigned style = 0;
    for (const char c : list) style |= Lower(c) == 'b' ? unsigned(bold) : Lower(c) == 'i' ? unsigned(italic) : Lower(c) == 'u' ? unsigned(underline) : 0u;
    return style;
}
Runs PipeText(View text, bool codes, Notes& notes) {
    Runs runs;
    unsigned cue = 0;
    Override override;
    const StyleLookup none = [](View) { return 0u; };
    for (bool first = true;; first = false) {
        const auto bar = text.find('|');
        auto line = text.substr(0, bar);
        unsigned style = 0;
        if (!first) Append(runs, "\n", cue);
        bool start = true;
        const auto last = line.rfind('}');
        for (std::size_t i = 0; i < line.size();) {
            if (codes && line[i] == '{') {
                if (const auto n = ControlCode(line, i)) {
                    const char code = line[i + 1];
                    const auto value = line.substr(i + 3, n - 4);
                    if (code == 'Y') cue |= Styles(value);
                    else if (code == 'y') style |= Styles(value);
                    else notes.count("format_codes_dropped");
                    i += n;
                    continue;
                }
                if (i + 1 < line.size() && line[i + 1] == '\\' && last != View::npos && last > i) { // SubStation tags in the wild
                    const auto close = line.find('}', i);
                    ApplyOverride(line.substr(i + 1, close - i - 1), override, none, notes);
                    i = close + 1;
                    continue;
                }
            }
            // A slash that opens a line is the MPL2 (and common MicroDVD) mark for italics.
            if (start && line[i] == '/' && i + 1 < line.size() && line.substr(i, 2) != "//" && line.substr(i + 1, joiner.size()) != joiner) {
                style |= italic; ++i; start = false;
                notes.count("slash_italics_applied");
                if (line.ends_with('/') && i + 1 < line.size()) line.remove_suffix(1); // "/text/"
                continue;
            }
            start = false;
            Append(runs, line.substr(i, 1), style | cue | override.style);
            ++i;
        }
        if (bar == View::npos) break;
        text.remove_prefix(bar + 1);
    }
    return runs;
}

void ReadFrames(Source& source) {
    auto rate = OptionRate(source.options.fps);
    View origin = source.options.fps.empty() ? View("default") : View("option");
    auto& notes = source.notes;
    bool first = true;
    std::string shown = source.options.fps.empty() ? "23.976" : source.options.fps;
    for (Lines lines(source.text); !lines.done();) {
        const auto line = Trim(lines.next());
        if (line.empty()) continue;
        std::size_t at = 0;
        std::int64_t start = 0, end = 0;
        if (StartsWithText(line, "{DEFAULT}")) { notes.count("format_codes_dropped"); continue; }
        if (!Bracketed(line, at, '{', '}', start) || start < 0 || !Bracketed(line, at, '{', '}', end)) {
            if (line.size() > 1 && line[0] == '{' && Digit(line[1])) FailLine("invalid_timestamp", "A MicroDVD frame pair is malformed", lines.number());
            notes.count("stray_lines_dropped");
            continue;
        }
        const auto text = line.substr(at);
        Rate declared;
        if (first && start <= 1 && end <= 1 && ParseRate(text, declared)) {
            rate = declared; origin = "declared"; shown = Trim(text); first = false;
            continue;
        }
        first = false;
        const auto time = [&](std::int64_t frame) {
            // Eleven digits of frames times 1e10 stay below 2^127; the result is checked by the collector.
            return MulDiv(frame, 1000 * rate.denominator, rate.numerator);
        };
        source.cues.add(time(start), end < 0 ? unknownEnd : time(end), PipeText(text, true, notes), {}, true);
    }
    notes.text("fps", shown);
    notes.text("fps_source", origin);
}
void ReadTenths(Source& source) { // MPL2
    for (Lines lines(source.text); !lines.done();) {
        const auto line = Trim(lines.next());
        if (line.empty()) continue;
        std::size_t at = 0;
        std::int64_t start = 0, end = 0;
        if (!Bracketed(line, at, '[', ']', start) || start < 0 || !Bracketed(line, at, '[', ']', end)) {
            if (line.size() > 1 && line[0] == '[' && Digit(line[1])) FailLine("invalid_timestamp", "An MPL2 time pair is malformed", lines.number());
            source.notes.count("stray_lines_dropped");
            continue;
        }
        source.cues.add(start * 100, end < 0 ? unknownEnd : end * 100, PipeText(line.substr(at), true, source.notes), {}, true);
    }
}
bool Mark(View line, std::int64_t& ms) { // "[00:00:01]"
    if (line.size() < 7 || line.front() != '[' || line.back() != ']') return false;
    const auto body = line.substr(1, line.size() - 2);
    std::size_t at = 0;
    return Digit(body[0]) && ParseClock(body, at, ".", true, false, ms) && at == body.size();
}
void ReadMarks(Source& source) { // SubViewer 1: each mark replaces what is shown
    std::string text;
    std::int64_t from = 0;
    bool open = false;
    const auto flush = [&](std::int64_t to) {
        if (open && !Trim(text).empty()) source.cues.add(from, to, PipeText(text, false, source.notes), {}, true);
        text.clear();
    };
    for (Lines lines(source.text); !lines.done();) {
        const auto line = Trim(lines.next());
        std::int64_t ms = 0;
        if (Mark(line, ms)) { flush(ms); from = ms; open = true; continue; }
        if (line.empty()) continue;
        if (!open || SameText(line, "[end]") || SameText(line, "[end script]")) { source.notes.count("header_lines_dropped"); continue; }
        if (text.size() + line.size() > maximumCueBytes) Fail("cue_limit", "One cue holds more text than this conversion admits.");
        if (!text.empty()) text.push_back('|');
        text.append(line);
    }
    flush(unknownEnd);
}
} // namespace

void ReadMicroDvd(Source& source) {
    (void)OptionRate(source.options.fps); // a malformed rate is rejected for the variants without frames too
    std::size_t looked = 0;
    for (Lines lines(source.text); !lines.done() && looked < 200; ++looked) {
        const auto line = Trim(lines.next());
        std::size_t at = 0;
        std::int64_t a = 0, b = 0;
        if (StartsWithText(line, "{DEFAULT}") || (Bracketed(line, at, '{', '}', a) && a >= 0 && Bracketed(line, at, '{', '}', b))) {
            source.notes.text("variant", "microdvd");
            return ReadFrames(source);
        }
        at = 0;
        if (Bracketed(line, at, '[', ']', a) && a >= 0 && Bracketed(line, at, '[', ']', b)) { source.notes.text("variant", "mpl2"); return ReadTenths(source); }
        if (CommaTiming(line, a, b)) { source.notes.text("variant", "subviewer2"); return ReadCommaBlocks(source, true); }
        if (Mark(line, a)) { source.notes.text("variant", "subviewer1"); return ReadMarks(source); }
    }
    Fail("missing_header", "The file is neither MicroDVD, MPL2 nor SubViewer text.");
}

void WriteMicroDvd(Target& target) {
    DropSpeakers(target); DropLanguage(target);
    const auto rate = OptionRate(target.options.fps);
    const std::string shown = target.options.fps.empty() ? "23.976" : target.options.fps;
    auto& out = target.out;
    // Players and this reader take the rate from a first cue on frame 1; a ratio is written as a decimal.
    std::string declared = shown;
    if (declared.find('/') != std::string::npos) {
        const auto millionths = MulDiv(rate.numerator, 1'000'000, rate.denominator);
        auto fraction = std::to_string(millionths % 1'000'000);
        fraction.insert(0, 6 - fraction.size(), '0');
        declared = std::to_string(millionths / 1'000'000) + "." + fraction;
    }
    std::replace(declared.begin(), declared.end(), ',', '.');
    Rate written;
    if (!ParseRate(declared, written)) written = rate;
    out = "{1}{1}" + std::string(Trim(declared)) + "\n";
    target.notes.text("fps", declared);
    for (const auto& cue : target.track.cues) {
        const auto frame = [&](std::int64_t ms) { return MulDiv(ms, written.numerator, 1000 * written.denominator); };
        const auto start = frame(cue.startMilliseconds), end = std::max(frame(cue.endMilliseconds), start + 1);
        const auto exact = [&](std::int64_t f) { return MulDiv(f, 1000 * written.denominator, written.numerator); };
        target.notes.count("times_rounded", (exact(start) != cue.startMilliseconds) + (exact(end) != cue.endMilliseconds));
        out += "{" + std::to_string(start) + "}{" + std::to_string(end) + "}";
        const auto lines = SplitLines(WithoutBlankLines(ParseModelText(cue.text), target.notes));
        // Codes apply to whole lines: a style that covers only part of a line is dropped.
        const auto whole = [](const Runs& line) {
            unsigned style = ~0u;
            for (const auto& run : line) if (!Trim(run.text).empty()) style &= run.style;
            return style == ~0u ? 0u : style;
        };
        unsigned every = lines.size() > 1 ? ~0u : 0u;
        bool partial = false;
        for (const auto& line : lines) {
            every &= whole(line);
            for (const auto& run : line) partial = partial || (!Trim(run.text).empty() && run.style != whole(line));
        }
        if (partial) target.notes.count("partial_line_styles_dropped");
        const auto code = [&](char letter, unsigned style) {
            for (const auto& [s, c] : {std::pair{unsigned(bold), 'b'}, std::pair{unsigned(italic), 'i'}, std::pair{unsigned(underline), 'u'}})
                if (style & s) { out.push_back('{'); out.push_back(letter); out.push_back(':'); out.push_back(c); out.push_back('}'); }
        };
        code('Y', every);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (i) out.push_back('|');
            code('y', whole(lines[i]) & ~every);
            std::string text;
            for (const auto& run : lines[i]) text += run.text;
            for (std::size_t k = 0; k < text.size(); ++k) {
                if (text[k] == '|') { out += "\xC2\xA6"; target.notes.count("characters_replaced"); continue; }
                out.push_back(text[k]);
                if ((text[k] == '{' && k + 1 < text.size() && (text[k + 1] == '\\' || Alpha(text[k + 1]))) || (k == 0 && text[k] == '/')) {
                    out += joiner;
                    target.notes.count("literal_markup_guarded");
                }
            }
        }
        out.push_back('\n');
        target.check();
    }
}
} // namespace arken::fmt::subtitle::detail
