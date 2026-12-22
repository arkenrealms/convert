#include "detail.hpp"

// LRC lyrics: "[mm:ss.xx]text", several tags per line, ID tags, enhanced "<mm:ss.xx>" word times.
namespace arken::fmt::subtitle::detail {
namespace {
constexpr std::size_t maximumTags = 10'000; // per line
// "[mm:ss]", "[mm:ss.xx]", "[mm:ss:xx]", "[hh:mm:ss.xx]" at text[at] with the given brackets.
bool TimeTag(View text, std::size_t& at, char open, char close, std::int64_t& ms) {
    if (at >= text.size() || text[at] != open) return false;
    const auto end = text.substr(at, 40).find(close);
    if (end == View::npos) return false;
    const auto body = Trim(text.substr(at + 1, end - 1));
    if (body.empty() || (!Digit(body[0]) && body[0] != '-')) return false;
    std::size_t p = 0;
    bool ok = ParseClock(body, p, ".,", false, false, ms) && p == body.size();
    if (!ok) return false;
    // Three groups without a point are minutes, seconds and hundredths.
    if (body.find_first_of(".,") == View::npos) {
        const auto first = body.find(':'), second = body.find(':', first + 1);
        if (second != View::npos) {
            p = 0;
            if (!ParseClock(body.substr(0, second), p, "", false, false, ms)) return false;
            std::int64_t hundredths = 0;
            for (const char c : Trim(body.substr(second + 1))) if (Digit(c)) hundredths = hundredths * 10 + (c - '0');
            ms += ms < 0 || body[0] == '-' ? -hundredths * 10 : hundredths * 10;
        }
    }
    at += end + 1;
    return true;
}
bool IdTag(View line, View& key, View& value) {
    if (line.size() < 3 || line[0] != '[' || line.back() != ']') return false;
    const auto colon = line.find(':');
    if (colon == View::npos || colon < 2) return false;
    key = Trim(line.substr(1, colon - 1));
    value = Trim(line.substr(colon + 1, line.size() - colon - 2));
    return !key.empty() && key.size() <= 32 && std::all_of(key.begin(), key.end(), [](char c) { return Alpha(c) || Digit(c) || c == '_' || c == '-' || c == '#'; }) && !Digits(key);
}
}
void ReadLrc(Source& source) {
    auto& notes = source.notes;
    std::int64_t offset = 0;
    // The offset applies to the whole file wherever it stands, so it is read first.
    for (Lines lines(source.text); !lines.done();) {
        View key, value;
        const auto line = Trim(lines.next());
        if (!IdTag(line, key, value) || !SameText(key, "offset")) continue;
        if (value.starts_with('+')) value.remove_prefix(1);
        std::int64_t parsed = 0;
        const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
        if (result.ec == std::errc{} && Trim(value.substr(static_cast<std::size_t>(result.ptr - value.data()))).empty() && parsed > -86'400'000 && parsed < 86'400'000) offset = parsed;
        else notes.count("invalid_offset_ignored");
    }
    if (offset) notes.text("offset_ms_applied", std::to_string(offset));
    std::vector<std::int64_t> times;
    std::size_t metadata = 0;
    for (Lines lines(source.text); !lines.done();) {
        const auto line = Trim(lines.next());
        if (line.empty()) continue;
        times.clear();
        std::size_t at = 0;
        std::int64_t ms = 0;
        while (TimeTag(line, at, '[', ']', ms)) {
            if (times.size() >= maximumTags) Fail("item_limit", "A lyrics line has more time tags than this conversion admits.");
            times.push_back(ms - offset);
            while (at < line.size() && Space(line[at])) ++at;
        }
        if (times.empty()) {
            View key, value;
            if (IdTag(line, key, value)) {
                if (SameText(key, "offset")) continue;
                if ((SameText(key, "la") || SameText(key, "lang") || SameText(key, "language")) && LanguageTag(value)) { source.cues.track.language = value; continue; }
                if (value.empty()) continue;
                if (++metadata <= 32) notes.text("lrc_" + Lower(key), value);
                else notes.count("metadata_tags_dropped");
                continue;
            }
            if (line[0] == '[' && line.size() > 1 && Digit(line[1]) && line.substr(0, 40).find(':') != View::npos && line.substr(0, 40).find(']') != View::npos)
                FailLine("invalid_timestamp", "A lyrics time tag is malformed", lines.number());
            notes.count(line[0] == '#' ? "comment_lines_dropped" : "untimed_lines_dropped");
            continue;
        }
        std::string text;
        while (at < line.size()) {
            const char c = line[at];
            if ((c == '<' && TimeTag(line, at, '<', '>', ms)) || (c == '[' && TimeTag(line, at, '[', ']', ms))) {
                notes.count("word_times_dropped");
                // Tools write "<00:01.00> word": the blank belongs to the tag when one is already there.
                if ((text.empty() || Space(text.back())) && at < line.size() && line[at] == ' ') ++at;
                continue;
            }
            text.push_back(line[at++]);
        }
        const bool clear = Trim(text).empty();
        if (times.size() > 1 && !clear) notes.count("repeated_lines_expanded");
        const Runs runs{{text, 0}};
        for (const auto time : times) {
            if (clear) { source.cues.clearAt(time); notes.count("clear_lines_applied"); }
            else source.cues.add(time, unknownEnd, runs, {}, true);
        }
    }
}

void WriteLrc(Target& target) {
    DropSpeakers(target);
    if (LanguageTag(target.track.language)) target.out += "[la:" + target.track.language + "]\n";
    else DropLanguage(target);
    const auto stamp = [&](std::int64_t cs) {
        target.out.push_back('[');
        if (cs / 6000 < 100) Two(target.out, cs / 6000); else target.out += std::to_string(cs / 6000);
        target.out.push_back(':'); Two(target.out, cs / 100 % 60);
        target.out.push_back('.'); Two(target.out, cs % 100);
        target.out.push_back(']');
    };
    const auto& cues = target.track.cues;
    std::size_t next = 0; // first cue that starts later than the current one, in hundredths
    std::int64_t groupEnd = 0;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        std::int64_t start = 0, end = 0;
        RoundTimes(cues[i], 10, start, end, target.notes);
        if (start >= 1'000'000ll * 6000) Fail("time_limit", "LRC times stop at 999999 minutes.");
        const auto text = PlainText(WithoutBlankLines(ParseModelText(cues[i].text), target.notes), target.notes);
        std::size_t count = 0;
        for (Lines lines(text); !lines.done(); ++count) {
            const auto line = Trim(lines.next());
            stamp(start);
            for (std::size_t k = 0; k < line.size(); ++k) {
                target.out.push_back(line[k]);
                std::size_t at = k;
                std::int64_t ignored = 0;
                if (TimeTag(line, at, '[', ']', ignored) || TimeTag(line, at, '<', '>', ignored)) { target.out += joiner; target.notes.count("literal_markup_guarded"); }
            }
            target.out.push_back('\n');
        }
        if (count > 1) target.notes.count("line_breaks_split", count - 1);
        if (next <= i) {
            next = i + 1; groupEnd = end;
            while (next < cues.size() && (cues[next].startMilliseconds + 5) / 10 <= start) {
                groupEnd = std::max(groupEnd, std::max((cues[next].endMilliseconds + 5) / 10, start + 1));
                ++next;
            }
        }
        // A bare time tag ends the text on screen; the next line's start does it otherwise.
        const auto following = next < cues.size() ? (cues[next].startMilliseconds + 5) / 10 : INT64_MAX;
        if (end > following || end != groupEnd) target.notes.count("overlapping_ends_dropped");
        if (i + 1 == next && groupEnd < following) { stamp(groupEnd); target.out.push_back('\n'); }
        target.check();
    }
}
} // namespace arken::fmt::subtitle::detail
