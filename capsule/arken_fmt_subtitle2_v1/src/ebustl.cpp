#include "common.hpp"
#include "tables.hpp"
#include <array>
#include <optional>

// EBU Tech 3264 subtitling data exchange: a 1024-byte General Subtitle Information block, then
// 128-byte Text and Timing Information blocks.
namespace arken::fmt::subtitle2 {
namespace {
using namespace detail;
constexpr std::size_t gsiBytes = 1024, ttiBytes = 128, textBytes = 112;
constexpr std::size_t maximumCumulativeGlyphs = 16'384;

enum class Script { latin, cyrillic, arabic, greek, hebrew };

// GSI language codes (EBU Tech 3264 appendix 3) that have a BCP 47 tag.
std::string_view LanguageTag(unsigned code) {
    static constexpr std::string_view european[] = {"", "sq", "br", "ca", "hr", "cy", "cs", "da", "de", "en", "es", "eo", "et", "eu", "fo", "fr",
        "fy", "ga", "gd", "gl", "is", "it", "se", "la", "lv", "lb", "lt", "hu", "mt", "nl", "no", "oc", "pl", "pt", "ro", "rm",
        "sr", "sk", "sl", "fi", "sv", "tr", "nl", "wa"};
    static constexpr std::string_view others[] = { // 0x45..0x7f
        "zu", "vi", "uz", "ur", "uk", "th", "te", "tt", "ta", "tg", "sw", "srn", "so", "si", "sn", "sh", "", "ru", "qu", "ps", "pa", "fa",
        "pap", "or", "ne", "nd", "mr", "mo", "ms", "mg", "mk", "lo", "ko", "km", "kk", "kn", "ja", "id", "hi", "he", "ha", "gn", "gu", "el",
        "ka", "ff", "prs", "cv", "zh", "my", "bg", "bn", "be", "bm", "az", "as", "hy", "ar", "am"};
    static_assert(std::size(european) == 0x2c && std::size(others) == 0x7f - 0x45 + 1);
    if (code < std::size(european)) return european[code];
    if (code >= 0x45 && code <= 0x7f) return others[code - 0x45];
    return {};
}
const std::array<std::uint16_t, 128>* CodePage(std::string_view number) {
    if (number == "437") return &tables::cp437;
    if (number == "850") return &tables::cp850;
    if (number == "860") return &tables::cp860;
    if (number == "863") return &tables::cp863;
    if (number == "865") return &tables::cp865;
    return nullptr;
}
std::optional<std::uint32_t> Number(std::string_view text) {
    text = Trimmed(text);
    if (text.empty() || text.size() > 5) return std::nullopt;
    std::uint32_t value = 0;
    for (const char c : text) {
        if (!IsDigit(c)) return std::nullopt;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return value;
}
std::optional<std::int64_t> Milliseconds(unsigned h, unsigned m, unsigned s, unsigned f, unsigned rate) {
    if (h > 23 || m > 59 || s > 59 || f >= rate) return std::nullopt;
    return (std::int64_t{h} * 3600 + m * 60 + s) * 1000 + (std::int64_t{f} * 1000 + rate / 2) / rate;
}

class TextField {
public:
    TextField(Script script, Counters& counters) : script_(script), counters_(counters) {}
    void reset() { style_ = 0; diacritic_ = 0; }
    void append(Bytes field, Glyphs& out) {
        for (const auto value : field) {
            const auto b = std::to_integer<unsigned>(value);
            if (b == 0x8f) { counters_.add("unfinished_diacritics_dropped", diacritic_ ? 1 : 0); diacritic_ = 0; break; } // unused space
            if (diacritic_) {
                const auto row = diacritic_ - 0xc0;
                const auto mark = tables::iso6937Combining[row];
                diacritic_ = 0;
                const bool upper = b >= 'A' && b <= 'Z', lower = b >= 'a' && b <= 'z';
                if (upper || lower) {
                    const auto composed = tables::iso6937Composed[row * 52 + (upper ? b - 'A' : 26 + b - 'a')];
                    out.push_back({composed ? char32_t{composed} : char32_t{b}, style_});
                    if (!composed) out.push_back({mark, style_});
                    continue;
                }
                if (b == 0x20) { out.push_back({tables::iso6937Spacing[row], style_}); continue; }
                if (b >= 0xa0 && tables::iso6937[b - 0xa0]) { // for example an accented ae
                    out.push_back({tables::iso6937[b - 0xa0], style_});
                    out.push_back({mark, style_});
                    continue;
                }
                counters_.add("unfinished_diacritics_dropped");
            }
            if (b < 0x20) { // teletext colours, boxing, height, graphics: each shows as a blank
                counters_.add("teletext_codes_dropped");
                out.push_back({softSpace, style_});
            } else if (b < 0x7f) {
                out.push_back({b, style_});
            } else if (b < 0xa0) {
                switch (b) {
                    case 0x80: style_ = static_cast<std::uint8_t>(style_ | italic); break;
                    case 0x81: style_ = static_cast<std::uint8_t>(style_ & ~italic); break;
                    case 0x82: style_ = static_cast<std::uint8_t>(style_ | underline); break;
                    case 0x83: style_ = static_cast<std::uint8_t>(style_ & ~underline); break;
                    case 0x84: case 0x85: counters_.add("boxing_codes_dropped"); break;
                    case 0x8a: out.push_back({U'\n', style_}); break;
                    default: counters_.add("reserved_codes_dropped"); break;
                }
            } else {
                upper(b, out);
            }
        }
    }

private:
    void upper(unsigned b, Glyphs& out) {
        char32_t code = 0;
        switch (script_) {
            case Script::latin:
                if (b >= 0xc0 && b < 0xd0 && tables::iso6937Combining[b - 0xc0]) { diacritic_ = b; return; }
                code = tables::iso6937[b - 0xa0];
                break;
            case Script::cyrillic: code = tables::iso8859_5[b - 0xa0]; break;
            case Script::arabic: code = tables::iso8859_6[b - 0xa0]; break;
            case Script::greek: code = tables::iso8859_7[b - 0xa0]; break;
            case Script::hebrew: code = tables::iso8859_8[b - 0xa0]; break;
        }
        if (!code) { counters_.add("undefined_characters"); code = 0xfffd; }
        out.push_back({code, style_});
    }
    Script script_;
    Counters& counters_;
    std::uint8_t style_ = 0;
    unsigned diacritic_ = 0;
};

struct Block {
    std::int64_t start = 0, end = 0;
    unsigned cumulative = 0;
    Glyphs text;
};
}

DecodeResult DecodeEbuStl(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        const auto text = AsText(source);
        if (source.size() < 11) Fail(Error::wrong_magic);
        if (text.substr(3, 3) != "STL" || text.substr(8, 3) != ".01") Fail(Error::wrong_magic);
        if (source.size() < gsiBytes) Fail(Error::truncated);
        const auto rateText = text.substr(6, 2);
        const unsigned rate = rateText == "25" ? 25 : rateText == "30" ? 30 : rateText == "24" ? 24 : rateText == "50" ? 50 : 0;
        if (!rate) Fail(Error::unsupported_variant);
        const auto* page = CodePage(text.substr(0, 3));
        if (!page) Fail(Error::unsupported_encoding);
        const auto table = text.substr(12, 2);
        if (Trimmed(table).size() == 1 || (table != "  " && (table[0] != '0' || table[1] < '0' || table[1] > '4'))) Fail(Error::unsupported_encoding);
        const auto script = table == "  " ? Script::latin : static_cast<Script>(table[1] - '0');

        const auto declared = Number(text.substr(238, 5));
        const std::uint64_t present = (source.size() - gsiBytes) / ttiBytes;
        if (declared && *declared > present) Fail(Error::truncated);
        if ((source.size() - gsiBytes) % ttiBytes) {
            if (!declared) Fail(Error::truncated);
            counters.add("trailing_bytes_dropped", (source.size() - gsiBytes) % ttiBytes);
        }
        const std::uint64_t blocks = declared && *declared ? *declared : present;
        counters.add("blocks_after_declared_total_dropped", present - blocks);

        std::int64_t programme = 0;
        const auto two = [&](std::size_t at) { return Number(text.substr(at, 2)); };
        if (const auto h = two(256), m = two(258), s = two(260), f = two(262); h && m && s && f)
            programme = Milliseconds(*h, *m, *s, *f, rate).value_or(0);

        std::vector<Block> found;
        std::uint64_t glyphs = 0;
        bool extending = false;
        unsigned subtitle = 0;
        Glyphs collected;
        TextField field(script, counters);
        for (std::uint64_t i = 0; i < blocks; ++i) {
            const auto block = source.subspan(gsiBytes + static_cast<std::size_t>(i) * ttiBytes, ttiBytes);
            const auto at = [&](std::size_t p) { return std::to_integer<unsigned>(block[p]); };
            const unsigned extension = at(3);
            if (extension == 0xfe) { counters.add("user_data_blocks_dropped"); continue; }
            if (extension > 0xef && extension != 0xff) { counters.add("reserved_blocks_dropped"); continue; }
            if (at(15) == 1) { counters.add("comment_blocks_dropped"); continue; }
            const unsigned number = at(1) | (at(2) << 8);
            if (extending && number != subtitle) Fail(Error::invalid_syntax);
            if (!extending) {
                collected.clear();
                field.reset();
            }
            subtitle = number;
            field.append(block.subspan(ttiBytes - textBytes), collected);
            if (collected.size() > limits.maximumCueCharacters) Fail(Error::text_limit);
            extending = extension != 0xff;
            if (extending) { counters.add("extension_blocks"); continue; }
            const auto start = Milliseconds(at(5), at(6), at(7), at(8), rate), end = Milliseconds(at(9), at(10), at(11), at(12), rate);
            if (!start || !end) Fail(Error::invalid_timecode);
            if (at(4) > 3) Fail(Error::invalid_syntax);
            if (*start == *end) { counters.add("zero_duration_cues_dropped"); continue; } // slates and markers
            if (found.size() >= limits.maximumCues) Fail(Error::cue_limit);
            glyphs += collected.size();
            if (glyphs > limits.maximumModelBytes / sizeof(Glyph)) Fail(Error::text_limit);
            found.push_back({*start, *end > *start ? *end : openEnd, at(4), collected});
        }
        if (extending) Fail(Error::truncated);
        counters.add("cumulative_blocks", static_cast<std::uint64_t>(std::count_if(found.begin(), found.end(), [](const Block& b) { return b.cumulative != 0; })));
        if (found.empty()) Fail(Error::no_cues);

        const bool relative = options.relativeToProgrammeStart
            && std::all_of(found.begin(), found.end(), [&](const Block& b) { return b.start >= programme; });
        if (programme) {
            counters.set("programme_start_ms", std::to_string(programme));
            counters.set("times_relative_to_programme_start", relative ? "true" : "false");
        }
        Collector cues(limits, counters);
        Glyphs set; // text a cumulative set has built up
        for (std::size_t i = 0; i < found.size(); ++i) {
            const auto& block = found[i];
            auto end = block.end;
            if (block.cumulative == 0) {
                set.clear();
                cues.add(block.start, end, block.text);
                continue;
            }
            // Each member adds to the text on the screen: one cue per state of the screen.
            if (block.cumulative == 1) set.clear();
            if (!set.empty()) set.push_back({U'\n', 0});
            set.insert(set.end(), block.text.begin(), block.text.end());
            if (set.size() > maximumCumulativeGlyphs) Fail(Error::text_limit);
            if (block.cumulative != 3 && i + 1 < found.size() && found[i + 1].cumulative >= 2 && found[i + 1].start > block.start
                && (end == openEnd || found[i + 1].start < end)) end = found[i + 1].start;
            cues.add(block.start, end, set);
        }
        std::string title;
        for (const char c : text.substr(16, 32)) {
            const auto b = static_cast<unsigned char>(c);
            if (b >= 0x20 && b != 0x7f) AppendUtf8(title, b < 0x80 ? b : (*page)[b - 0x80]);
        }
        if (const auto trimmed = Trimmed(title); !trimmed.empty()) counters.set("programme_title", std::string(trimmed));
        counters.set("frame_rate", std::to_string(rate));
        auto track = cues.finish(options.shiftMilliseconds - (relative ? programme : 0));
        unsigned language = 0;
        for (const char c : text.substr(14, 2)) {
            const char l = Lower(c);
            language = language * 16 + (IsDigit(l) ? static_cast<unsigned>(l - '0') : l >= 'a' && l <= 'f' ? static_cast<unsigned>(l - 'a' + 10) : 0x1000u);
        }
        track.language = std::string(LanguageTag(language));
        return track;
    });
}
bool SniffEbuStl(Bytes bytes) noexcept {
    const auto text = AsText(bytes);
    return text.size() >= gsiBytes && text.substr(3, 3) == "STL" && IsDigit(text[6]) && IsDigit(text[7]) && text.substr(8, 3) == ".01" && IsDigit(text[0]);
}
} // namespace arken::fmt::subtitle2
