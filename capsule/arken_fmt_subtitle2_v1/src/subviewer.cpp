#include "common.hpp"

namespace arken::fmt::subtitle2 {
namespace {
using namespace detail;
// "HH:MM:SS.cc" at `at`; returns its length, 0 when absent. digits: fraction digits seen.
std::size_t Time(std::string_view text, std::int64_t& ms, std::size_t& digits) {
    std::size_t p = 0;
    std::int64_t field[3];
    for (int i = 0; i < 3; ++i) {
        const auto first = p;
        std::int64_t value = 0;
        while (p < text.size() && IsDigit(text[p]) && p - first < 3) value = value * 10 + (text[p++] - '0');
        if (p == first || p - first > (i ? 2u : 3u)) return 0;
        field[i] = value;
        if (p >= text.size() || text[p] != (i < 2 ? ':' : '.')) return 0;
        ++p;
    }
    if (field[1] > 59 || field[2] > 59) return 0;
    std::int64_t fraction = 0;
    const auto first = p;
    while (p < text.size() && IsDigit(text[p]) && p - first < 4) fraction = fraction * 10 + (text[p++] - '0');
    digits = p - first;
    if (digits == 0 || digits > 3) return 0;
    for (std::size_t i = digits; i < 3; ++i) fraction *= 10;
    ms = ((field[0] * 60 + field[1]) * 60 + field[2]) * 1000 + fraction;
    return p;
}
// A line of the form "time,time". digits: the larger number of fraction digits.
bool Timing(std::string_view line, std::int64_t& start, std::int64_t& end, std::size_t& digits) {
    line = Trimmed(line);
    std::size_t first = 0, second = 0;
    const auto a = Time(line, start, first);
    if (!a || a >= line.size() || line[a] != ',') return false;
    line = Trimmed(line.substr(a + 1));
    const auto b = Time(line, end, second);
    digits = std::max(first, second);
    return b && b == line.size();
}
std::string Centiseconds(std::int64_t cs) {
    return Decimal(cs / 360000, 2) + ":" + Decimal(cs / 6000 % 60, 2) + ":" + Decimal(cs / 100 % 60, 2) + "." + Decimal(cs % 100, 2);
}
// "[br]" line breaks and the {\b1}, {\i1}, {\u1} style codes some editors write.
void Text(std::string_view line, Glyphs& out, std::uint8_t& style, const Limits& limits, std::uint64_t number) {
    for (std::size_t at = 0; at < line.size();) {
        const auto rest = line.substr(at);
        if (EqualIgnoreCase(rest.substr(0, 4), "[br]")) {
            out.push_back({U'\n', style});
            at += 4;
            continue;
        }
        if (rest.size() >= 4 && rest[0] == '{' && rest[1] == '\\') {
            const auto flag = rest[2] == 'b' ? bold : rest[2] == 'i' ? italic : rest[2] == 'u' ? underline : std::uint8_t{0};
            const bool on = rest.size() >= 5 && rest[3] == '1' && rest[4] == '}', off = rest[3] == '}' || (rest.size() >= 5 && rest[3] == '0' && rest[4] == '}');
            if (flag && (on || off)) {
                style = static_cast<std::uint8_t>(on ? style | flag : style & ~flag);
                at += rest[3] == '}' ? 4 : 5;
                continue;
            }
        }
        char32_t c = 0;
        if (!NextUtf8(line, at, c)) Fail(Error::invalid_encoding, number);
        if (out.size() >= limits.maximumCueCharacters) Fail(Error::text_limit, number);
        out.push_back({c, style});
    }
}
}

DecodeResult DecodeSubViewer(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        const auto content = LoadText(source, options.encoding, counters);
        std::string_view text = content;
        Collector cues(limits, counters);
        Glyphs glyphs;
        std::uint8_t style = 0;
        std::int64_t start = 0, end = 0;
        bool inCue = false, any = false, header = false;
        std::uint64_t number = 0, blankLines = 0;
        const auto flush = [&] {
            if (inCue) cues.add(start, end, glyphs);
            inCue = false;
            glyphs.clear();
            style = 0;
        };
        while (!text.empty()) {
            const auto stop = std::min(text.find('\n'), text.size());
            const auto line = Trimmed(text.substr(0, stop));
            text.remove_prefix(std::min(stop + 1, text.size()));
            ++number;
            if (line.empty()) { ++blankLines; continue; }
            std::int64_t from = 0, to = 0;
            std::size_t digits = 0;
            if (Timing(line, from, to, digits)) {
                if (digits > 2) Fail(Error::unsupported_variant, number); // SBV (milliseconds) or another dialect
                if (to < from) Fail(Error::invalid_timecode, number);
                flush();
                start = from;
                end = to;
                inCue = any = true;
            } else if (inCue) {
                if (blankLines && !glyphs.empty()) counters.add("blank_lines_inside_cues_dropped", blankLines);
                if (!glyphs.empty()) glyphs.push_back({U'\n', style});
                Text(line, glyphs, style, limits, number);
            } else if (line.front() == '[' || header) {
                header = !EqualIgnoreCase(line, "[SUBTITLE]") && (header || EqualIgnoreCase(line, "[INFORMATION]"));
                counters.add("header_lines_dropped");
            } else {
                Fail(any || number > 1 ? Error::invalid_syntax : Error::wrong_magic, number);
            }
            blankLines = 0;
        }
        flush();
        if (!any) Fail(Error::wrong_magic);
        return cues.finish(options.shiftMilliseconds);
    });
}

EncodeResult EncodeSubViewer(const Track& track, const EncodeOptions&, const Limits& limits) noexcept {
    return RunEncoder(track, limits, [&](Counters& counters) {
        Writer out(limits);
        out.put("[INFORMATION]\n[TITLE]\n[AUTHOR]\n[SOURCE]\n[PRG]\n[FILEPATH]\n[DELAY]0\n[CD TRACK]0\n[COMMENT]\n[END INFORMATION]\n"
                "[SUBTITLE]\n[COLF]&HFFFFFF,[STYLE]bd,[SIZE]18,[FONT]Arial\n");
        std::uint64_t written = 0;
        for (std::size_t i = 0; i < track.cues.size(); ++i) {
            const auto& cue = track.cues[i];
            const auto glyphs = CueGlyphs(cue, i + 1, limits, counters);
            if (glyphs.empty()) continue;
            if (!cue.speaker.empty()) counters.add("speakers_dropped");
            const auto start = (cue.startMilliseconds + 5) / 10, end = std::max((cue.endMilliseconds + 5) / 10, start + 1);
            if (end >= 100 * 360000) Fail(Error::invalid_model, i + 1); // two hour digits
            if (cue.startMilliseconds % 10 || cue.endMilliseconds % 10) counters.add("cues_rounded_to_centiseconds");
            std::string line;
            std::uint8_t style = 0;
            for (std::size_t g = 0; g < glyphs.size(); ++g) {
                const auto& glyph = glyphs[g];
                for (const auto& [flag, letter] : {std::pair{bold, 'b'}, std::pair{italic, 'i'}, std::pair{underline, 'u'}})
                    if ((glyph.style ^ style) & flag) {
                        line += "{\\"; line += letter; line += (glyph.style & flag) ? "1}" : "0}";
                    }
                style = glyph.style;
                if (glyph.code == U'\n') line += "[br]";
                else AppendUtf8(line, glyph.code);
                if (glyph.code == U'[' && g + 3 < glyphs.size() && Lower(static_cast<char>(glyphs[g + 1].code & 0x7f)) == 'b'
                    && glyphs[g + 3].code == U']') counters.add("literal_break_markers");
            }
            for (const auto& [flag, letter] : {std::pair{bold, 'b'}, std::pair{italic, 'i'}, std::pair{underline, 'u'}})
                if (style & flag) { line += "{\\"; line += letter; line += "0}"; }
            out.put("\n" + Centiseconds(start) + "," + Centiseconds(end) + "\n");
            out.put(line);
            out.put("\n");
            ++written;
        }
        if (!written) Fail(Error::no_cues);
        if (!track.language.empty()) counters.add("language_dropped");
        return out.take();
    });
}

bool SniffSubViewer(Bytes bytes) noexcept {
    auto text = AsText(bytes.first(std::min<std::size_t>(bytes.size(), 4096)));
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    bool header = false;
    while (!text.empty()) {
        const auto stop = std::min(text.find('\n'), text.size());
        const auto line = Trimmed(text.substr(0, stop));
        text.remove_prefix(std::min(stop + 1, text.size()));
        if (line.empty()) continue;
        std::int64_t start = 0, end = 0;
        std::size_t digits = 0;
        if (Timing(line, start, end, digits)) return digits <= 2;
        if (EqualIgnoreCase(line, "[INFORMATION]")) header = true;
        if (EqualIgnoreCase(line, "[SUBTITLE]") && header) return true;
        if (!header && line.front() != '[') return false;
    }
    return header;
}
} // namespace arken::fmt::subtitle2
