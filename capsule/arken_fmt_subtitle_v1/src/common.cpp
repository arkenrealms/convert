#include "detail.hpp"

namespace arken::fmt::subtitle::detail {
void Fail(std::string code, std::string message) { throw Problem{std::move(code), std::move(message)}; }
void FailLine(std::string code, std::string message, std::size_t line) {
    Fail(std::move(code), std::move(message) + " (line " + std::to_string(line) + ").");
}

void Notes::count(View name, std::uint64_t n) {
    if (!n) return;
    for (auto& entry : entries_)
        if (entry.name == name && entry.value.empty()) { entry.n += n; return; }
    entries_.push_back({std::string(name), {}, n});
}
void Notes::text(View name, View value) {
    std::string clean;
    for (const char c : value.substr(0, 201)) clean.push_back(static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c);
    if (clean.size() > 200) {
        std::size_t cut = 200;
        while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0) == 0x80) --cut;
        clean.resize(cut);
    }
    const auto trimmed = Trim(clean);
    for (const auto& entry : entries_)
        if (entry.name == name && !entry.value.empty()) { count("repeated_metadata_dropped"); return; }
    if (!trimmed.empty()) entries_.push_back({std::string(name), std::string(trimmed), 0});
}
std::uint64_t Notes::counted(View name) const {
    for (const auto& entry : entries_)
        if (entry.name == name && entry.value.empty()) return entry.n;
    return 0;
}
registry::Report Notes::report() const {
    registry::Report report;
    for (const auto& entry : entries_)
        report.emplace_back(entry.name, entry.value.empty() ? std::to_string(entry.n) : entry.value);
    return report;
}

std::string Lower(View text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
bool SameText(View a, View b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
bool StartsWithText(View text, View prefix) { return SameText(text.substr(0, prefix.size()), prefix); }
View Trim(View text) {
    while (!text.empty() && White(text.front())) text.remove_prefix(1);
    while (!text.empty() && White(text.back())) text.remove_suffix(1);
    return text;
}
bool Digits(View text) { return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return Digit(c); }); }
void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) { out.push_back(static_cast<char>(0xC0 | (c >> 6))); out.push_back(static_cast<char>(0x80 | (c & 63))); }
    else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12))); out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18))); out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63))); out.push_back(static_cast<char>(0x80 | (c & 63)));
    }
}
bool LanguageTag(View tag) {
    if (tag.empty() || tag.size() > 64) return false;
    std::size_t part = 0;
    bool first = true;
    for (std::size_t i = 0; i <= tag.size(); ++i) {
        if (i < tag.size() && (Alpha(tag[i]) || (!first && Digit(tag[i])))) { ++part; continue; }
        if (i < tag.size() && tag[i] != '-') return false;
        if (part == 0 || part > 8) return false;
        part = 0; first = false;
    }
    return true;
}

View Lines::next() {
    const auto end = std::min(text_.find('\n', at_), text_.size());
    const auto line = text_.substr(at_, end - at_);
    at_ = end + 1;
    ++number_;
    return line;
}

// ---- styled text ----
void Append(Runs& runs, View text, unsigned style) {
    if (text.empty()) return;
    if (!runs.empty() && runs.back().style == style) runs.back().text.append(text);
    else runs.push_back({std::string(text), style});
}
LineRuns SplitLines(const Runs& runs) {
    LineRuns lines(1);
    for (const auto& run : runs) {
        View rest = run.text;
        for (;;) {
            const auto at = rest.find('\n');
            Append(lines.back(), rest.substr(0, at), run.style);
            if (at == View::npos) break;
            lines.emplace_back();
            rest.remove_prefix(at + 1);
        }
    }
    return lines;
}
Runs JoinLines(const LineRuns& lines) {
    Runs out;
    bool first = true;
    for (const auto& line : lines) {
        // A break belongs to a style only when the text on both sides does.
        if (!first) Append(out, "\n", (out.empty() ? 0 : out.back().style) & (line.empty() ? 0 : line.front().style));
        first = false;
        for (const auto& run : line) Append(out, run.text, run.style);
    }
    return out;
}
bool Blank(const Runs& line) {
    return std::all_of(line.begin(), line.end(), [](const Run& run) { return Trim(run.text).empty(); });
}
namespace {
// Length of a character that no output may carry (C0 controls except tab and LF, DEL, U+FFFE, U+FFFF), else 0.
std::size_t Unusable(View text, std::size_t at) {
    const auto c = static_cast<unsigned char>(text[at]);
    if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7f) return 1;
    if (c == 0xEF && at + 2 < text.size() && text[at + 1] == '\xBF' && (text[at + 2] == '\xBE' || text[at + 2] == '\xBF')) return 3;
    return 0;
}
bool Guarded(char c) { return Digit(c) || c == '<' || c == '{' || c == '\\' || c == '-' || c == '[' || c == '/'; }
}
Runs Clean(const Runs& runs, Notes& notes, bool unguard) {
    Runs filtered;
    char previous = 0;
    for (const auto& run : runs) {
        std::string text;
        text.reserve(run.text.size());
        for (std::size_t i = 0; i < run.text.size();) {
            if (const auto n = Unusable(run.text, i)) { notes.count("control_characters_dropped"); i += n; continue; }
            if (unguard && Guarded(previous) && View(run.text).substr(i, joiner.size()) == joiner) { i += joiner.size(); previous = 0; continue; }
            previous = run.text[i++];
            text.push_back(previous);
        }
        Append(filtered, text, run.style);
    }
    auto lines = SplitLines(filtered);
    for (auto& line : lines)
        while (!line.empty()) {
            auto& last = line.back().text;
            while (!last.empty() && Space(last.back())) last.pop_back();
            if (!last.empty()) break;
            line.pop_back();
        }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    std::size_t lead = 0;
    while (lead < lines.size() && lines[lead].empty()) ++lead;
    lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(lead));
    return JoinLines(lines);
}
std::string ModelText(const Runs& runs) {
    std::string out;
    Emit(runs, [&](unsigned s, bool open) {
        out += open ? "<" : "</"; out.push_back(s == bold ? 'b' : s == italic ? 'i' : 'u'); out.push_back('>');
    }, [&](View text) {
        for (const char c : text) {
            if (c == '<') out += "&lt;";
            else if (c == '&') out += "&amp;";
            else out.push_back(c);
        }
    });
    return out;
}
Runs ParseModelText(View text) {
    const auto bad = [] { Fail("invalid_model", "The cue text breaks the subtitle model's markup rules."); };
    Runs runs;
    unsigned stack[3] = {}, depth = 0, style = 0;
    for (std::size_t i = 0; i < text.size();) {
        const auto stop = std::min(text.find_first_of("<&", i), text.size());
        Append(runs, text.substr(i, stop - i), style);
        i = stop;
        if (i == text.size()) break;
        const auto rest = text.substr(i);
        if (rest.starts_with("&lt;")) { Append(runs, "<", style); i += 4; continue; }
        if (rest.starts_with("&amp;")) { Append(runs, "&", style); i += 5; continue; }
        const bool closing = rest.starts_with("</");
        const auto name = rest.substr(closing ? 2 : 1, 2);
        const unsigned s = name == "b>" ? bold : name == "i>" ? italic : name == "u>" ? underline : 0u;
        if (rest[0] != '<' || !s) bad();
        if (closing) { if (!depth || stack[depth - 1] != s) bad(); --depth; style &= ~s; }
        else { if (style & s) bad(); stack[depth++] = s; style |= s; }
        i += closing ? 4 : 3;
    }
    if (depth) bad();
    return runs;
}

// ---- reading ----
void Collector::add(std::int64_t start, std::int64_t end, const Runs& runs, View speaker, bool unguard) {
    if (start > maximumMilliseconds || end > maximumMilliseconds) Fail("time_limit", "A cue time is beyond 99999 hours.");
    if (start < 0) { notes_.count("negative_times_clamped"); start = 0; }
    if (end != unknownEnd && end < 0) end = 0;
    std::uint64_t size = speaker.size();
    for (const auto& run : runs) size += run.text.size();
    if (size > maximumCueBytes) Fail("cue_limit", "One cue holds more text than this conversion admits.");
    const auto clean = Clean(runs, notes_, unguard);
    if (Blank(clean)) { notes_.count("empty_cues_dropped"); return; }
    models::SubtitleCue cue;
    cue.startMilliseconds = start; cue.endMilliseconds = end;
    cue.text = ModelText(clean);
    for (const char c : speaker) cue.speaker.push_back(static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c);
    cue.speaker = std::string(Trim(cue.speaker));
    bytes_ += sizeof(cue) + cue.text.size() + cue.speaker.size();
    if (bytes_ > limits_.maximumModelBytes) Fail("model_limit", "The subtitles need more memory than this conversion admits.");
    if (track.cues.size() >= limits_.maximumItems) Fail("item_limit", "The file holds more cues than this conversion admits.");
    track.cues.push_back(std::move(cue));
}
void Collector::clearAt(std::int64_t at) {
    if (clears_.size() >= limits_.maximumItems) Fail("item_limit", "The file holds more cues than this conversion admits.");
    clears_.push_back(at);
}
void Collector::finish() {
    auto& cues = track.cues;
    if (cues.empty()) Fail("no_cues", "The file holds no timed subtitle text.");
    const auto before = [](const models::SubtitleCue& a, const models::SubtitleCue& b) { return a.startMilliseconds < b.startMilliseconds; };
    if (!std::is_sorted(cues.begin(), cues.end(), before)) {
        std::uint64_t moved = 0;
        for (std::size_t i = 1; i < cues.size(); ++i) moved += before(cues[i], cues[i - 1]);
        notes_.count("cues_reordered", moved);
        std::stable_sort(cues.begin(), cues.end(), before);
    }
    std::sort(clears_.begin(), clears_.end());
    std::int64_t last = -1; // end of the document, when the file states any end at all
    if (openToTheEnd)
        for (const auto& cue : cues) last = std::max(last, cue.endMilliseconds);
    if (last >= 0) last = std::max(last, cues.back().startMilliseconds + derivedMilliseconds);
    std::int64_t later = -1, group = -1; // the next strictly later start
    std::size_t clear = clears_.size();
    for (std::size_t i = cues.size(); i-- > 0;) {
        auto& cue = cues[i];
        if (cue.startMilliseconds != group) { later = group; group = cue.startMilliseconds; }
        if (cue.endMilliseconds == unknownEnd) {
            while (clear > 0 && clears_[clear - 1] > cue.startMilliseconds) --clear;
            std::int64_t end = clear < clears_.size() ? clears_[clear] : -1;
            if (end >= 0 && (later < 0 || end <= later)) { cue.endMilliseconds = end; continue; }
            cue.endMilliseconds = last >= 0 ? last : later >= 0 ? later : cue.startMilliseconds + derivedMilliseconds;
            notes_.count("end_times_derived");
        } else if (cue.endMilliseconds <= cue.startMilliseconds) {
            cue.endMilliseconds = cue.startMilliseconds + 1;
            notes_.count("end_times_repaired");
        }
    }
}

bool ParseClock(View text, std::size_t& at, View fraction, bool hoursRequired, bool fractionRequired, std::int64_t& milliseconds) {
    const auto skip = [&](std::size_t p) { while (p < text.size() && Space(text[p])) ++p; return p; };
    const bool negative = at < text.size() && text[at] == '-';
    if (negative) ++at;
    std::int64_t part[3] = {};
    int count = 0;
    for (;;) {
        const auto start = at;
        std::int64_t value = 0;
        while (at < text.size() && Digit(text[at]) && at - start < 6) value = value * 10 + (text[at++] - '0');
        if (at == start || (at < text.size() && Digit(text[at])) || count == 3) return false;
        if (count > 0 && at - start > 2) return false;
        part[count++] = value;
        const auto colon = skip(at);
        if (count < 3 && colon < text.size() && text[colon] == ':') { at = skip(colon + 1); continue; }
        break;
    }
    if (count < 2 || (hoursRequired && count < 3)) return false;
    const std::int64_t seconds = count == 3 ? part[0] * 3600 + part[1] * 60 + part[2] : part[0] * 60 + part[1];
    std::int64_t milli = 0;
    const auto point = skip(at);
    std::size_t digit = point < text.size() ? skip(point + 1) : point;
    if (point < text.size() && fraction.find(text[point]) != View::npos && digit < text.size() && Digit(text[digit])) {
        std::int64_t scale = 100;
        while (digit < text.size() && Digit(text[digit])) { milli += (text[digit++] - '0') * scale; scale /= 10; }
        at = digit;
    } else if (fractionRequired) return false;
    milliseconds = seconds * 1000 + milli;
    if (negative) milliseconds = -milliseconds;
    return true;
}

// ---- writing ----
Runs WithoutBlankLines(const Runs& runs, Notes& notes) {
    auto lines = SplitLines(runs);
    const auto before = lines.size();
    std::erase_if(lines, [](const Runs& line) { return Blank(line); });
    notes.count("blank_lines_dropped", before - lines.size());
    return JoinLines(lines);
}
void Two(std::string& out, std::int64_t v) { out.push_back(static_cast<char>('0' + v / 10 % 10)); out.push_back(static_cast<char>('0' + v % 10)); }
void Three(std::string& out, std::int64_t v) { out.push_back(static_cast<char>('0' + v / 100 % 10)); Two(out, v % 100); }
void RoundTimes(const models::SubtitleCue& cue, std::int64_t unit, std::int64_t& start, std::int64_t& end, Notes& notes) {
    start = (cue.startMilliseconds + unit / 2) / unit;
    end = (cue.endMilliseconds + unit / 2) / unit;
    if (end <= start) end = start + 1;
    notes.count("times_rounded", (start * unit != cue.startMilliseconds) + (end * unit != cue.endMilliseconds));
}
std::string PlainText(const Runs& runs, Notes& notes) {
    std::string out;
    bool styled = false;
    for (const auto& run : runs) { out += run.text; styled = styled || run.style; }
    if (styled) notes.count("formatted_cues_flattened");
    return out;
}
void DropSpeakers(const Target& target) {
    for (const auto& cue : target.track.cues)
        if (!cue.speaker.empty()) target.notes.count("speakers_dropped");
}
void DropLanguage(const Target& target) {
    if (!target.track.language.empty()) target.notes.text("language_dropped", target.track.language);
}
std::int64_t MulDiv(std::int64_t a, std::int64_t b, std::int64_t c) {
    __extension__ typedef __int128 Wide;
    const Wide product = Wide(a) * b;
    const Wide half = c / 2;
    return static_cast<std::int64_t>(product >= 0 ? (product + half) / c : -((-product + half) / c));
}
} // namespace arken::fmt::subtitle::detail
