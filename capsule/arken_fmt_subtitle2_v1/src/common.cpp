#include "common.hpp"
#include "tables.hpp"
#include <charconv>

namespace arken::fmt::subtitle2 {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_variant: return "unsupported_variant";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::invalid_syntax: return "invalid_syntax";
        case Error::invalid_timecode: return "invalid_timecode";
        case Error::invalid_options: return "invalid_options";
        case Error::nesting_limit: return "nesting_limit";
        case Error::cue_limit: return "cue_limit";
        case Error::text_limit: return "text_limit";
        case Error::language_not_found: return "language_not_found";
        case Error::no_cues: return "no_cues";
        case Error::invalid_model: return "invalid_model";
        case Error::unsupported_character: return "unsupported_character";
        case Error::too_many_rows: return "too_many_rows";
        case Error::output_limit: return "output_limit";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Captions converted.";
        case Error::source_limit: return "The caption file is larger than this conversion admits.";
        case Error::truncated: return "The caption file is truncated.";
        case Error::wrong_magic: return "The file is not in the declared caption format.";
        case Error::unsupported_variant: return "This variant of the caption format is not supported.";
        case Error::unsupported_encoding: return "The text or code page encoding of the caption file is not supported.";
        case Error::invalid_encoding: return "The caption file is not valid UTF-8 or UTF-16; for a Western legacy file set the option encoding to windows-1252.";
        case Error::invalid_syntax: return "The caption file is malformed.";
        case Error::invalid_timecode: return "The caption file has an invalid or out-of-order time.";
        case Error::invalid_options: return "A caption option has an invalid value.";
        case Error::nesting_limit: return "The caption file nests elements too deeply.";
        case Error::cue_limit: return "The caption file has more cues than this conversion admits.";
        case Error::text_limit: return "The caption text is larger than this conversion admits.";
        case Error::language_not_found: return "The requested caption language is not in the file.";
        case Error::no_cues: return "The caption file has no visible captions for this selection.";
        case Error::invalid_model: return "The captions have invalid times or text.";
        case Error::unsupported_character: return "The captions use a character that CEA-608 cannot show; set lossy=true to replace such characters.";
        case Error::too_many_rows: return "A caption needs more than the 15 rows of the CEA-608 screen.";
        case Error::output_limit: return "The caption output is larger than this conversion admits.";
    }
    return "Caption conversion failed.";
}

namespace detail {
void Counters::add(std::string_view name, std::uint64_t amount) {
    if (!amount) return;
    const auto found = counts_.find(name);
    if (found == counts_.end()) counts_.emplace(std::string(name), amount);
    else found->second += amount;
}
std::uint64_t Counters::get(std::string_view name) const {
    const auto found = counts_.find(name);
    return found == counts_.end() ? 0 : found->second;
}
Report Counters::take() {
    for (const auto& [name, count] : counts_) entries_.emplace_back(name, std::to_string(count));
    return std::move(entries_);
}

std::string Lowered(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
std::string_view Trimmed(std::string_view text) {
    while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1);
    return text;
}
bool EqualIgnoreCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
void AppendUtf8(std::string& out, char32_t c) {
    if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) c = 0xfffd;
    const auto put = [&](char32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xc0 | (c >> 6)); put(0x80 | (c & 63));
    } else if (c < 0x10000) {
        put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63));
    } else {
        put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 63)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63));
    }
}
bool NextUtf8(std::string_view text, std::size_t& at, char32_t& out) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char first = byte(at);
    if (first < 0x80) { out = first; ++at; return true; }
    std::size_t extra = 0;
    char32_t value = 0, minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) { extra = 1; value = first & 31u; minimum = 0x80; }
    else if (first >= 0xe0 && first <= 0xef) { extra = 2; value = first & 15u; minimum = 0x800; }
    else if (first >= 0xf0 && first <= 0xf4) { extra = 3; value = first & 7u; minimum = 0x10000; }
    else return false;
    if (text.size() - at <= extra) return false;
    for (std::size_t i = 1; i <= extra; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return false;
        value = (value << 6) | (byte(at + i) & 63u);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    out = value;
    at += extra + 1;
    return true;
}
std::string Decimal(std::int64_t value, std::size_t width) {
    auto text = std::to_string(value);
    if (text.size() < width) text.insert(0, width - text.size(), '0');
    return text;
}

std::string LoadText(Bytes source, TextEncoding encoding, Counters& counters) {
    const auto byte = [&](std::size_t i) { return std::to_integer<unsigned>(source[i]); };
    std::string out;
    if (encoding == TextEncoding::windows1252) {
        out.reserve(source.size());
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto b = byte(i);
            if (b < 0x80) { out.push_back(static_cast<char>(b)); continue; }
            const auto c = tables::windows1252[b - 0x80];
            if (!c) counters.add("undefined_characters");
            AppendUtf8(out, c ? c : 0xfffd);
        }
        counters.set("encoding", "windows-1252");
        return out;
    }
    if (encoding == TextEncoding::automatic && source.size() >= 2) {
        const bool littleMark = byte(0) == 0xff && byte(1) == 0xfe, bigMark = byte(0) == 0xfe && byte(1) == 0xff;
        const bool little = littleMark || (byte(0) && byte(0) < 0x80 && !byte(1)), big = bigMark || (!byte(0) && byte(1) && byte(1) < 0x80);
        if (little || big) {
            if (source.size() % 2) Fail(Error::truncated);
            const auto unit = [&](std::size_t i) -> char32_t { return little ? byte(i) | (byte(i + 1) << 8) : (byte(i) << 8) | byte(i + 1); };
            for (std::size_t i = littleMark || bigMark ? 2 : 0; i < source.size(); i += 2) {
                char32_t c = unit(i);
                if (c >= 0xd800 && c <= 0xdbff && i + 3 < source.size() && unit(i + 2) >= 0xdc00 && unit(i + 2) <= 0xdfff) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (unit(i + 2) - 0xdc00);
                    i += 2;
                } else if (c >= 0xd800 && c <= 0xdfff) {
                    Fail(Error::invalid_encoding);
                }
                AppendUtf8(out, c);
            }
            counters.set("encoding", little ? "utf-16le" : "utf-16be");
            return out;
        }
    }
    auto text = AsText(source);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    char32_t ignored = 0;
    for (std::size_t at = 0; at < text.size();)
        if (!NextUtf8(text, at, ignored)) Fail(Error::invalid_encoding);
    counters.set("encoding", "utf-8");
    return std::string(text);
}

namespace {
bool Blank(char32_t c) { return c == U' ' || c == U'\t' || c == softSpace; }
bool Invisible(char32_t c) { return Blank(c) || c == 0xa0 || c == 0x200b || c == 0xfeff; }
}
Glyphs Clean(const Glyphs& raw, Counters& counters) {
    Glyphs out, line;
    out.reserve(raw.size());
    const auto flush = [&] {
        std::size_t first = 0, last = line.size();
        while (first < last && Blank(line[first].code)) ++first;
        while (last > first && Blank(line[last - 1].code)) --last;
        const bool visible = std::any_of(line.begin() + static_cast<std::ptrdiff_t>(first), line.begin() + static_cast<std::ptrdiff_t>(last),
            [](const Glyph& g) { return !Invisible(g.code); });
        if (visible) {
            if (!out.empty()) out.push_back({U'\n', 0});
            for (std::size_t i = first; i < last; ++i) {
                auto g = line[i];
                if (g.code == softSpace) {
                    // Kept only between two visible characters, one per run.
                    if (Blank(line[i - 1].code) || line[i + 1].code == U' ' || line[i + 1].code == U'\t') continue;
                    std::size_t next = i + 1;
                    while (line[next].code == softSpace) ++next;
                    if (Blank(line[next].code)) continue;
                    g.code = U' ';
                }
                out.push_back(g);
            }
        }
        line.clear();
    };
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const auto c = raw[i].code;
        if (c == U'\r') {
            if (i + 1 >= raw.size() || raw[i + 1].code != U'\n') flush();
        } else if (c == U'\n') {
            flush();
        } else if ((c < 0x20 && c != U'\t') || (c >= 0x7f && c < 0xa0) || (c > 0x10ffff && c != softSpace) || (c >= 0xd800 && c <= 0xdfff)) {
            counters.add("control_characters_dropped");
        } else {
            line.push_back(raw[i]);
        }
    }
    flush();
    // A blank keeps only the styles that both neighbours have, so that tags hug words.
    std::uint8_t before = 0;
    for (std::size_t i = 0; i < out.size();) {
        if (out[i].code != U' ' && out[i].code != U'\n' && out[i].code != U'\t') { before = out[i].style; ++i; continue; }
        std::size_t end = i;
        while (end < out.size() && (out[end].code == U' ' || out[end].code == U'\n' || out[end].code == U'\t')) ++end;
        const std::uint8_t shared = end < out.size() ? static_cast<std::uint8_t>(before & out[end].style) : 0;
        for (; i < end; ++i) out[i].style = shared;
    }
    return out;
}
std::string ToModelText(const Glyphs& glyphs) {
    static constexpr std::pair<std::uint8_t, char> tags[] = {{bold, 'b'}, {italic, 'i'}, {underline, 'u'}};
    std::string out;
    out.reserve(glyphs.size() + 16);
    std::vector<std::pair<std::uint8_t, char>> open; // at most three
    std::uint8_t style = 0;
    const auto change = [&](std::uint8_t wanted) {
        while (style & ~wanted) { // close down to the last tag that must go
            const auto [flag, letter] = open.back();
            open.pop_back();
            out += "</"; out += letter; out += '>';
            style = static_cast<std::uint8_t>(style & ~flag);
        }
        for (const auto& tag : tags)
            if ((wanted & tag.first) && !(style & tag.first)) {
                out += '<'; out += tag.second; out += '>';
                open.push_back(tag);
                style = static_cast<std::uint8_t>(style | tag.first);
            }
    };
    for (const auto& g : glyphs) {
        if (g.style != style) change(g.style);
        if (g.code == U'<') out += "&lt;";
        else if (g.code == U'&') out += "&amp;";
        else AppendUtf8(out, g.code);
    }
    change(0);
    return out;
}
Glyphs FromModelText(std::string_view text, std::uint64_t cue, const Limits& limits) {
    Glyphs out;
    std::uint32_t depth[3] = {0, 0, 0};
    std::uint8_t style = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto rest = text.substr(at);
        if (rest[0] == '<') {
            const bool closing = rest.size() > 1 && rest[1] == '/';
            const std::size_t name = closing ? 2 : 1;
            if (rest.size() > name + 1 && rest[name + 1] == '>') {
                const char c = Lower(rest[name]);
                const int index = c == 'b' ? 0 : c == 'i' ? 1 : c == 'u' ? 2 : -1;
                if (index >= 0) {
                    auto& level = depth[index];
                    if (!closing) ++level;
                    else if (level) --level;
                    const auto flag = static_cast<std::uint8_t>(1u << index);
                    style = static_cast<std::uint8_t>(level ? style | flag : style & ~flag);
                    at += name + 2;
                    continue;
                }
            }
        }
        char32_t c = 0;
        if (rest.starts_with("&lt;")) { c = U'<'; at += 4; }
        else if (rest.starts_with("&gt;")) { c = U'>'; at += 4; }
        else if (rest.starts_with("&amp;")) { c = U'&'; at += 5; }
        else if (!NextUtf8(text, at, c)) Fail(Error::invalid_model, cue);
        if (out.size() >= limits.maximumCueCharacters) Fail(Error::text_limit, cue);
        out.push_back({c, style});
    }
    return out;
}

void Collector::add(std::int64_t start, std::int64_t end, const Glyphs& raw, std::string speaker) {
    const auto cleaned = Clean(raw, counters_);
    if (cleaned.empty()) { counters_.add("blank_cues_dropped"); return; }
    addText(start, end, ToModelText(cleaned), std::move(speaker));
}
void Collector::addText(std::int64_t start, std::int64_t end, std::string text, std::string speaker) {
    if (cues_.size() >= limits_.maximumCues) Fail(Error::cue_limit);
    const std::uint64_t bytes = sizeof(Cue) + text.size() + speaker.size();
    if (bytes > limits_.maximumModelBytes || modelBytes_ > limits_.maximumModelBytes - bytes) Fail(Error::text_limit);
    modelBytes_ += bytes;
    Cue cue;
    cue.startMilliseconds = start;
    cue.endMilliseconds = end;
    cue.text = std::move(text);
    cue.speaker = std::move(speaker);
    cues_.push_back(std::move(cue));
}
Track Collector::finish(std::int64_t shift) {
    if (shift < -maximumMilliseconds || shift > maximumMilliseconds) Fail(Error::invalid_options);
    std::stable_sort(cues_.begin(), cues_.end(), [](const Cue& a, const Cue& b) { return a.startMilliseconds < b.startMilliseconds; });
    // Missing or unusable ends: the next later start, at most the default duration away.
    std::int64_t later = 4 * maximumMilliseconds; // first start after the current one
    for (std::size_t i = cues_.size(); i-- > 0;) {
        auto& cue = cues_[i];
        if (i + 1 < cues_.size() && cues_[i + 1].startMilliseconds > cue.startMilliseconds) later = cues_[i + 1].startMilliseconds;
        if (cue.endMilliseconds > cue.startMilliseconds) continue;
        cue.endMilliseconds = std::min(later, cue.startMilliseconds + defaultDuration);
        counters_.add("derived_end_times");
    }
    Track track;
    track.cues.reserve(cues_.size());
    for (auto& cue : cues_) {
        cue.startMilliseconds += shift;
        cue.endMilliseconds += shift;
        if (cue.endMilliseconds <= 0) { counters_.add("cues_before_zero_dropped"); continue; }
        if (cue.startMilliseconds < 0) { cue.startMilliseconds = 0; counters_.add("cues_clipped_at_zero"); }
        track.cues.push_back(std::move(cue));
    }
    if (track.cues.empty()) Fail(Error::no_cues);
    counters_.add("cues", track.cues.size());
    return track;
}

Glyphs CueGlyphs(const Cue& cue, std::uint64_t number, const Limits& limits, Counters& counters) {
    if (cue.startMilliseconds < 0 || cue.endMilliseconds <= cue.startMilliseconds || cue.endMilliseconds > maximumMilliseconds)
        Fail(Error::invalid_model, number);
    auto glyphs = Clean(FromModelText(cue.text, number, limits), counters);
    if (glyphs.empty()) counters.add("blank_cues_dropped");
    return glyphs;
}
std::vector<Segment> Flatten(const Track& track, const Limits& limits, Counters& counters) {
    std::vector<Segment> cues;
    std::uint64_t glyphs = 0;
    const std::uint64_t maximumGlyphs = limits.maximumModelBytes / sizeof(Glyph);
    const auto spend = [&](std::uint64_t amount, std::uint64_t cue) {
        if (amount > maximumGlyphs || glyphs > maximumGlyphs - amount) Fail(Error::text_limit, cue);
        glyphs += amount;
    };
    for (std::size_t i = 0; i < track.cues.size(); ++i) {
        const auto& cue = track.cues[i];
        auto text = CueGlyphs(cue, i + 1, limits, counters);
        if (text.empty()) continue;
        spend(text.size(), i + 1);
        cues.push_back({cue.startMilliseconds, cue.endMilliseconds, std::move(text), cue.speaker, i + 1});
    }
    if (cues.empty()) Fail(Error::no_cues);
    std::stable_sort(cues.begin(), cues.end(), [](const Segment& a, const Segment& b) { return a.start < b.start; });
    glyphs = 0;
    std::vector<Segment> out;
    std::vector<std::size_t> active; // indices into cues; the glyph budget bounds the work per step
    std::size_t next = 0;
    std::int64_t now = 0;
    while (next < cues.size() || !active.empty()) {
        if (active.empty()) now = cues[next].start;
        while (next < cues.size() && cues[next].start <= now) active.push_back(next++);
        std::int64_t until = next < cues.size() ? cues[next].start : cues[active.front()].end;
        for (const auto index : active) until = std::min(until, cues[index].end);
        Segment segment{now, until, {}, cues[active.front()].speaker, cues[active.front()].cue};
        bool mixed = false;
        for (const auto index : active) {
            const auto& text = cues[index].text;
            spend(text.size() + 1, segment.cue);
            if (!segment.text.empty()) segment.text.push_back({U'\n', 0});
            segment.text.insert(segment.text.end(), text.begin(), text.end());
            mixed = mixed || cues[index].speaker != segment.speaker;
        }
        if (segment.text.size() > limits.maximumCueCharacters) Fail(Error::text_limit, segment.cue);
        if (mixed) { segment.speaker.clear(); counters.add("speakers_dropped"); }
        if (active.size() > 1) counters.add("overlapping_cues_merged");
        out.push_back(std::move(segment));
        if (out.size() > 2 * limits.maximumCues) Fail(Error::cue_limit);
        now = until;
        std::erase_if(active, [&](std::size_t index) { return cues[index].end <= now; });
    }
    return out;
}
} // namespace detail
} // namespace arken::fmt::subtitle2
