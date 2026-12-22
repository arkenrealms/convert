#include "common.hpp"
#include <array>
#include <bit>

// Scenarist SCC: lines of "time code <tab> hex byte pairs", one pair per 29.97 Hz frame, carrying
// CEA-608 (line 21) captions.
namespace arken::fmt::subtitle2 {
namespace {
using namespace detail;
constexpr int rows = 15, columns = 32;
constexpr std::string_view signature = "Scenarist_SCC V1.0";

// 0x20..0x7f: ASCII except for ten positions.
constexpr std::array<char16_t, 96> MakeBasic() {
    std::array<char16_t, 96> table{};
    for (std::size_t i = 0; i < table.size(); ++i) table[i] = static_cast<char16_t>(0x20 + i);
    table[0x2a - 0x20] = 0xe1; table[0x5c - 0x20] = 0xe9; table[0x5e - 0x20] = 0xed; table[0x5f - 0x20] = 0xf3;
    table[0x60 - 0x20] = 0xfa; table[0x7b - 0x20] = 0xe7; table[0x7c - 0x20] = 0xf7; table[0x7d - 0x20] = 0xd1;
    table[0x7e - 0x20] = 0xf1; table[0x7f - 0x20] = 0x2588;
    return table;
}
constexpr auto basic = MakeBasic();
constexpr char16_t special[16] = { // 0x11 0x30..0x3f; 0x39 is the transparent space
    0xae, 0xb0, 0xbd, 0xbf, 0x2122, 0xa2, 0xa3, 0x266a, 0xe0, 0x20, 0xe8, 0xe2, 0xea, 0xee, 0xf4, 0xfb};
struct Extended { char16_t code; char fallback; }; // fallback: basic character sent first for old decoders
constexpr Extended extended[2][32] = {
    {{0xc1, 'A'}, {0xc9, 'E'}, {0xd3, 'O'}, {0xda, 'U'}, {0xdc, 'U'}, {0xfc, 'u'}, {0x2018, '\''}, {0xa1, '!'},
     {0x2a, '.'}, {0x27, '\''}, {0x2014, '-'}, {0xa9, 'c'}, {0x2120, 's'}, {0x2022, '.'}, {0x201c, '"'}, {0x201d, '"'},
     {0xc0, 'A'}, {0xc2, 'A'}, {0xc7, 'C'}, {0xc8, 'E'}, {0xca, 'E'}, {0xcb, 'E'}, {0xeb, 'e'}, {0xce, 'I'},
     {0xcf, 'I'}, {0xef, 'i'}, {0xd4, 'O'}, {0xd9, 'U'}, {0xf9, 'u'}, {0xdb, 'U'}, {0xab, '"'}, {0xbb, '"'}},
    {{0xc3, 'A'}, {0xe3, 'a'}, {0xcd, 'I'}, {0xcc, 'I'}, {0xec, 'i'}, {0xd2, 'O'}, {0xf2, 'o'}, {0xd5, 'O'},
     {0xf5, 'o'}, {0x7b, '('}, {0x7d, ')'}, {0x5c, '/'}, {0x5e, ' '}, {0x5f, '-'}, {0x7c, 'l'}, {0x7e, '-'},
     {0xc4, 'A'}, {0xe4, 'a'}, {0xd6, 'O'}, {0xf6, 'o'}, {0xdf, 's'}, {0xa5, 'Y'}, {0xa4, 'o'}, {0x2502, 'l'},
     {0xc5, 'A'}, {0xe5, 'a'}, {0xd8, 'O'}, {0xf8, 'o'}, {0x250c, '+'}, {0x2510, '+'}, {0x2514, '+'}, {0x2518, '+'}}};
// Preamble address codes: row (1..15) by low three bits of the first byte and bit 5 of the second.
constexpr int preambleRow[8][2] = {{11, 0}, {1, 2}, {3, 4}, {12, 13}, {14, 15}, {5, 6}, {7, 8}, {9, 10}};

using Row = std::array<Glyph, columns>; // code 0: empty cell; softSpace: mid-row code
struct Screen {
    std::array<Row, rows> cells{};
    std::uint32_t used = 0; // rows that may hold text
    void clear() { cells = {}; used = 0; }
};
void AppendRow(const Row& row, Glyphs& out) {
    int last = columns;
    while (last > 0 && !row[static_cast<std::size_t>(last - 1)].code) --last;
    bool any = false;
    for (int i = 0; i < last; ++i) {
        const auto& cell = row[static_cast<std::size_t>(i)];
        if (!cell.code && !any) continue;
        any = true;
        out.push_back(cell.code ? cell : Glyph{softSpace, cell.style});
    }
}
bool Visible(const Row& row) {
    return std::any_of(row.begin(), row.end(), [](const Glyph& g) { return g.code && g.code != U' ' && g.code != softSpace; });
}

class Decoder608 {
public:
    Decoder608(std::uint32_t channel, Collector& cues, Counters& counters) : channel_(channel), cues_(cues), counters_(counters) {}
    void pair(std::int64_t frame, unsigned first, unsigned second) {
        if (frame != nextFrame_) lastControl_ = 0; // a gap: not the second half of a doubled command
        nextFrame_ = frame + 1;
        now_ = std::max(now_, frame);
        first &= 0x7f;
        second &= 0x7f;
        if (!first && !second) { lastControl_ = 0; return; }
        if (first >= 0x10 && first < 0x20) {
            const unsigned code = (first << 8) | second;
            if (code == lastControl_) { lastControl_ = 0; return; } // redundant transmission
            lastControl_ = code;
            xds_ = false;
            selected_ = ((first & 8) ? 2u : 1u) == channel_;
            if (!selected_) { counters_.add("other_channel_pairs_dropped"); return; }
            control(first & 7, second);
            return;
        }
        lastControl_ = 0;
        if (first && first < 0x10) { // extended data services: 0x01..0x0e start or continue, 0x0f ends
            xds_ = first != 0x0f;
            counters_.add("xds_pairs_dropped");
            return;
        }
        if (xds_) { counters_.add("xds_pairs_dropped"); return; }
        if (!selected_) { counters_.add("other_channel_pairs_dropped"); return; }
        for (const auto c : {first, second})
            if (c >= 0x20) character(basic[c - 0x20], false);
    }
    void finish() {
        flushRoll(openEnd);
        close(openEnd);
        dropHidden();
    }

private:
    enum class Mode { none, popOn, rollUp, paintOn };

    static std::int64_t milliseconds(std::int64_t frame) { return frame == openEnd ? openEnd : (frame * 1001 + 15) / 30; }
    Row& row() { return mode_ == Mode::rollUp ? roll_ : (mode_ == Mode::paintOn ? shown_ : hidden_).cells[static_cast<std::size_t>(row_ - 1)]; }
    void emit(const Glyphs& text, std::int64_t start, std::int64_t end) {
        // The commands that change the screen are a frame apart, except after time codes that overlap.
        const auto first = milliseconds(start);
        cues_.add(first, end == openEnd ? openEnd : std::max(milliseconds(end), first + 1), text);
    }
    void close(std::int64_t end) {
        if (!open_) return;
        open_ = false;
        Glyphs text;
        for (int i = 0; i < rows; ++i) {
            if (!(shown_.used & (1u << i))) continue;
            if (!text.empty()) text.push_back({U'\n', 0});
            AppendRow(shown_.cells[static_cast<std::size_t>(i)], text);
        }
        if (std::any_of(text.begin(), text.end(), [](const Glyph& g) { return g.code != U' ' && g.code != softSpace && g.code != U'\n'; }))
            emit(text, start_, end);
    }
    void dropHidden() {
        if (loaded_ && std::any_of(hidden_.cells.begin(), hidden_.cells.end(), [](const Row& r) { return Visible(r); }))
            counters_.add("captions_never_displayed");
        hidden_.clear();
        loaded_ = false;
    }
    void flushRoll(std::int64_t end) {
        if (rollPending_) { emit(rollText_, rollTextStart_, end); rollPending_ = false; }
        if (rollOpen_) {
            Glyphs text;
            AppendRow(roll_, text);
            if (Visible(roll_)) emit(text, rollStart_, end);
            rollOpen_ = false;
        }
        roll_ = {};
    }
    void character(char32_t code, bool replace) {
        if (textMode_ || mode_ == Mode::none) { counters_.add(textMode_ ? "text_mode_characters_dropped" : "characters_before_mode_dropped"); return; }
        if (replace) backspace();
        if (mode_ == Mode::rollUp) {
            if (!rollOpen_ && code != U' ' && code != softSpace) {
                if (rollPending_) { emit(rollText_, rollTextStart_, now_); rollPending_ = false; }
                rollOpen_ = true;
                rollStart_ = now_;
            }
        } else if (mode_ == Mode::paintOn) {
            if (paintStart_ && open_) close(now_);
            paintStart_ = false;
            if (!open_) { open_ = true; start_ = now_; }
        }
        const auto column = std::min(column_, columns - 1); // the cursor stays on the last column
        auto& cell = row()[static_cast<std::size_t>(column)];
        if (cell.code && cell.code != U' ' && cell.code != softSpace) counters_.add("characters_overwritten");
        cell = {code, style_};
        if (mode_ == Mode::popOn) { hidden_.used |= 1u << (row_ - 1); loaded_ = true; }
        if (mode_ == Mode::paintOn) shown_.used |= 1u << (row_ - 1);
        column_ = column + 1;
    }
    void backspace() {
        if (column_ > 0) row()[static_cast<std::size_t>(--column_)] = {};
    }
    void control(unsigned first, unsigned second) {
        // Text mode has its own cursor; only the commands that leave it or change the screen matter here.
        if (textMode_ && !((first == 4 || first == 5) && second >= 0x20 && second < 0x30)) {
            const bool shows = (first == 1 && second >= 0x30 && second < 0x40) || ((first == 2 || first == 3) && second >= 0x20 && second < 0x40);
            counters_.add(shows ? "text_mode_characters_dropped" : "text_mode_codes_dropped");
            return;
        }
        if (second >= 0x40) { preamble(first, second); return; }
        if (first == 1 && second >= 0x20 && second < 0x30) { // mid-row: takes one column, sets the style
            const auto style = second >= 0x2e ? italic : std::uint8_t{0};
            style_ = 0; // the column itself is unstyled blank space
            character(softSpace, false);
            style_ = static_cast<std::uint8_t>(style | ((second & 1) ? underline : 0));
            return;
        }
        if (first == 1 && second >= 0x30) { character(special[second - 0x30], false); return; }
        if ((first == 2 || first == 3) && second >= 0x20) { character(extended[first - 2][second - 0x20].code, true); return; }
        if (first == 7 && second >= 0x21 && second <= 0x23) { // tab offsets
            column_ = std::min(column_ + static_cast<int>(second - 0x20), columns - 1);
            return;
        }
        if ((first == 4 || first == 5) && second >= 0x20 && second < 0x30) { command(second); return; }
        if ((first == 0 && second >= 0x20 && second < 0x30) || (first == 7 && second >= 0x24 && second < 0x30)) {
            counters_.add("background_and_font_codes_dropped"); // background colours, character set selection
            return;
        }
        counters_.add("unknown_codes_dropped");
    }
    void preamble(unsigned first, unsigned second) {
        const int row = preambleRow[first][(second >> 5) & 1];
        if (!row) { counters_.add("unknown_codes_dropped"); return; }
        counters_.add("position_codes_dropped");
        row_ = row;
        const unsigned attribute = (second >> 1) & 15;
        column_ = attribute >= 8 ? static_cast<int>(attribute - 8) * 4 : 0;
        style_ = static_cast<std::uint8_t>((attribute == 7 ? italic : 0) | ((second & 1) ? underline : 0));
    }
    void command(unsigned second) {
        switch (second) {
            case 0x20: mode_ = Mode::popOn; textMode_ = false; break;
            case 0x21: if (mode_ != Mode::none && !textMode_) backspace(); break;
            case 0x24:
                if (mode_ == Mode::none || textMode_) break;
                for (int i = std::min(column_, columns - 1); i < columns; ++i) row()[static_cast<std::size_t>(i)] = {};
                break;
            case 0x25: case 0x26: case 0x27:
                textMode_ = false; // roll-up captions resume where text mode interrupted them
                if (mode_ != Mode::rollUp) { // entering roll-up erases both memories
                    flushRoll(now_);
                    if (mode_ != Mode::none || open_) { close(now_); shown_.clear(); dropHidden(); }
                    mode_ = Mode::rollUp;
                    row_ = rows;
                    column_ = 0;
                    style_ = 0;
                    counters_.add("roll_up_sections");
                }
                break;
            case 0x28: counters_.add("flash_codes_dropped"); break;
            case 0x29:
                flushRoll(now_);
                mode_ = Mode::paintOn;
                textMode_ = false;
                paintStart_ = true;
                break;
            case 0x2a: case 0x2b: textMode_ = true; break;
            case 0x2c:
                flushRoll(now_);
                close(now_);
                shown_.clear();
                break;
            case 0x2d:
                if (mode_ != Mode::rollUp || textMode_) break;
                if (rollOpen_) {
                    rollText_.clear();
                    AppendRow(roll_, rollText_);
                    rollTextStart_ = rollStart_;
                    rollPending_ = Visible(roll_);
                    rollOpen_ = false;
                }
                roll_ = {};
                column_ = 0;
                style_ = 0;
                break;
            case 0x2e: dropHidden(); break;
            case 0x2f:
                flushRoll(now_);
                close(now_);
                std::swap(shown_, hidden_);
                mode_ = Mode::popOn;
                textMode_ = loaded_ = false;
                open_ = shown_.used != 0;
                start_ = now_;
                break;
            default: counters_.add("unknown_codes_dropped"); break; // 0x22, 0x23: reserved
        }
    }

    std::uint32_t channel_;
    Collector& cues_;
    Counters& counters_;
    Mode mode_ = Mode::none;
    Screen shown_, hidden_;
    bool open_ = false, paintStart_ = false, selected_ = false, xds_ = false;
    bool textMode_ = false, loaded_ = false; // loaded_: hidden text that no command has shown yet
    std::int64_t start_ = 0, now_ = 0, nextFrame_ = -1;
    int row_ = rows, column_ = 0;
    std::uint8_t style_ = 0;
    unsigned lastControl_ = 0;
    // Roll-up: each row becomes one cue, shown until the next row starts or the screen is erased.
    Row roll_{};
    Glyphs rollText_;
    bool rollOpen_ = false, rollPending_ = false;
    std::int64_t rollStart_ = 0, rollTextStart_ = 0;
};

int HexDigit(char c) {
    if (IsDigit(c)) return c - '0';
    c = Lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
// "HH:MM:SS:FF" or "HH:MM:SS;FF"; ';', '.' and ',' before the frames mean drop-frame.
bool ParseTimecode(std::string_view text, std::int64_t& frame, bool& drop) {
    if (text.size() != 11) return false;
    int field[4];
    for (int i = 0; i < 4; ++i) {
        const auto at = static_cast<std::size_t>(i * 3);
        if (!IsDigit(text[at]) || !IsDigit(text[at + 1])) return false;
        field[i] = (text[at] - '0') * 10 + (text[at + 1] - '0');
        if (i < 2 && text[at + 2] != ':' && text[at + 2] != ';') return false;
    }
    if (field[1] > 59 || field[2] > 59 || field[3] > 29) return false;
    const char separator = text[8];
    if (separator != ':' && separator != ';' && separator != '.' && separator != ',') return false;
    drop = separator != ':';
    const std::int64_t minutes = field[0] * 60 + field[1];
    frame = (minutes * 60 + field[2]) * 30 + field[3];
    if (drop) frame -= 2 * (minutes - minutes / 10);
    return true;
}
std::string Timecode(std::int64_t frame, bool drop) {
    if (drop) { // put back the two labels skipped every minute except each tenth
        const auto tens = frame / 17982, rest = frame % 17982;
        frame += 18 * tens + (rest >= 1800 ? 2 * ((rest - 1800) / 1798 + 1) : 0);
    }
    return Decimal(frame / 108000, 2) + ":" + Decimal(frame / 1800 % 60, 2) + ":" + Decimal(frame / 30 % 60, 2) + (drop ? ";" : ":") + Decimal(frame % 30, 2);
}

// ---- Encoder ----
struct Code { std::uint8_t lead = 0, value = 0; char fallback = 0; }; // lead 0: basic character
bool Find(char32_t c, Code& out) {
    if (c == U'\'') { out = {0, 0x27, 0}; return true; }
    for (std::size_t i = 0; i < basic.size(); ++i)
        if (static_cast<char32_t>(basic[i]) == c) { out = {0, static_cast<std::uint8_t>(0x20 + i), 0}; return true; }
    for (std::size_t i = 0; i < std::size(special); ++i)
        if (static_cast<char32_t>(special[i]) == c) { out = {0x11, static_cast<std::uint8_t>(0x30 + i), 0}; return true; }
    for (std::size_t set = 0; set < 2; ++set)
        for (std::size_t i = 0; i < 32; ++i)
            if (static_cast<char32_t>(extended[set][i].code) == c) {
                out = {static_cast<std::uint8_t>(0x12 + set), static_cast<std::uint8_t>(0x20 + i), extended[set][i].fallback};
                return true;
            }
    return false;
}
// Replacement for a character outside the CEA-608 sets when lossy output is allowed.
std::string_view Replacement(char32_t c) {
    struct Entry { char32_t from; std::string_view to; };
    static constexpr Entry entries[] = {
        {0x2010, "-"}, {0x2011, "-"}, {0x2012, "-"}, {0x2013, "-"}, {0x2015, "-"}, {0x2212, "-"}, {0x2026, "..."}, {0x201a, ","}, {0x201e, "\""},
        {0x2032, "'"}, {0x2033, "\""}, {0x2039, "'"}, {0x203a, "'"}, {0xb4, "'"}, {0x20ac, "EUR"}, {0xd7, "x"}, {0xb7, "."}, {0xbc, "1/4"}, {0xbe, "3/4"},
        {0xb2, "2"}, {0xb3, "3"}, {0xb9, "1"}, {0xc6, "AE"}, {0xe6, "ae"}, {0x152, "OE"}, {0x153, "oe"}, {0xd0, "D"}, {0xf0, "d"}, {0xde, "Th"},
        {0xfe, "th"}, {0xdd, "Y"}, {0xfd, "y"}, {0xff, "y"}, {0x178, "Y"}, {0x266b, "\xe2\x99\xaa"}, {0x2669, "\xe2\x99\xaa"}, {0x266c, "\xe2\x99\xaa"},
        {0x200b, ""}, {0x200c, ""}, {0x200d, ""}, {0x200e, ""}, {0x200f, ""}, {0x2060, ""}, {0xfeff, ""}, {0xad, ""}, {0x3000, " "}};
    for (const auto& entry : entries)
        if (entry.from == c) return entry.to;
    if (c >= 0x2000 && c <= 0x200a) return " ";
    // Latin Extended-A in code order, without its accents.
    static constexpr std::string_view latinA =
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    static_assert(latinA.size() == 128);
    if (c >= 0x100 && c < 0x180) return latinA.substr(c - 0x100, 1);
    return "?";
}

struct Load {
    std::vector<std::uint16_t> pairs;
    std::vector<bool> boundary; // whether other commands may be inserted before the pair
    int pending = -1;           // first character of an unfinished pair
    void push(unsigned a, unsigned b, bool splittable) {
        const auto parity = [](unsigned v) { return (std::popcount(v) & 1) ? v : v | 0x80u; };
        pairs.push_back(static_cast<std::uint16_t>((parity(a) << 8) | parity(b)));
        boundary.push_back(splittable);
    }
    void align() {
        if (pending < 0) return;
        push(static_cast<unsigned>(pending), 0, true);
        pending = -1;
    }
    void control(unsigned a, unsigned b) { align(); push(a, b, true); push(a, b, false); }
    void character(unsigned c) {
        if (pending < 0) { pending = static_cast<int>(c); return; }
        push(static_cast<unsigned>(pending), c, true);
        pending = -1;
    }
};
void Position(Load& load, int row, int column, unsigned underlined) {
    for (unsigned first = 0; first < 8; ++first)
        for (unsigned half = 0; half < 2; ++half)
            if (preambleRow[first][half] == row)
                load.control(0x10 | first, 0x40 | (half << 5) | 0x10 | (static_cast<unsigned>(column / 4) << 1) | underlined);
    if (column % 4) load.control(0x17, 0x20 | static_cast<unsigned>(column % 4));
}
void WriteRow(Load& load, int row, const Glyphs& line, Counters& counters) {
    const int column = (columns - static_cast<int>(line.size())) / 2;
    const auto wanted = [](const Glyph& g) { return static_cast<std::uint8_t>(g.style & (italic | underline)); };
    std::uint8_t style = wanted(line.front());
    const auto midRow = [&](std::uint8_t value) { load.control(0x11, ((value & italic) ? 0x2eu : 0x20u) | ((value & underline) ? 1u : 0u)); };
    if (!(style & italic)) {
        Position(load, row, column, style ? 1 : 0);
    } else if (column == 0) { // the italic preamble has no indent
        for (unsigned first = 0; first < 8; ++first)
            for (unsigned half = 0; half < 2; ++half)
                if (preambleRow[first][half] == row) load.control(0x10 | first, 0x40 | (half << 5) | 0x0e | ((style & underline) ? 1u : 0u));
    } else {
        Position(load, row, column - 1, 0);
        midRow(style);
    }
    for (std::size_t i = 0; i < line.size(); ++i) {
        const auto& glyph = line[i];
        if (glyph.code == U' ') {
            // A mid-row code shows as a blank, so a style change takes the place of a space.
            if (i + 1 < line.size() && line[i + 1].code != U' ' && wanted(line[i + 1]) != style) {
                style = wanted(line[i + 1]);
                midRow(style);
            } else {
                load.character(0x20);
            }
            continue;
        }
        if (wanted(glyph) != style && (i == 0 || line[i - 1].code != U' ') && (i == 0 || wanted(line[i - 1]) != wanted(glyph)))
            counters.add("style_changes_inside_words_dropped");
        Code code;
        (void)Find(glyph.code, code); // callers replaced everything else
        if (code.lead == 0) { load.character(code.value); continue; }
        if (code.fallback) load.character(static_cast<unsigned char>(code.fallback == ' ' ? 0x20 : code.fallback));
        load.control(code.lead, code.value);
    }
    load.align();
}
std::vector<Glyphs> Wrap(const Glyphs& text, std::uint64_t cue, Counters& counters) {
    std::vector<Glyphs> lines;
    const auto add = [&](Glyphs line) {
        while (!line.empty() && line.back().code == U' ') line.pop_back();
        while (!line.empty() && line.front().code == U' ') line.erase(line.begin());
        if (line.empty()) return;
        if (lines.size() >= static_cast<std::size_t>(rows)) Fail(Error::too_many_rows, cue);
        lines.push_back(std::move(line));
    };
    const auto width = static_cast<std::ptrdiff_t>(columns);
    for (auto at = text.begin(); at != text.end();) {
        const auto end = std::find_if(at, text.end(), [](const Glyph& g) { return g.code == U'\n'; });
        while (end - at > width) {
            counters.add("lines_wrapped");
            auto cut = at + width;
            while (cut > at && cut->code != U' ') --cut;
            if (cut == at) { cut = at + width; counters.add("words_split"); }
            add(Glyphs(at, cut));
            at = cut;
            while (at < end && at->code == U' ') ++at;
        }
        add(Glyphs(at, end));
        at = end == text.end() ? end : end + 1;
    }
    return lines;
}
Glyphs Representable(const Glyphs& text, bool lossy, std::uint64_t cue, Counters& counters) {
    Glyphs out;
    out.reserve(text.size());
    for (auto glyph : text) {
        Code code;
        if (glyph.style & bold) counters.add("bold_characters_unstyled");
        if (glyph.code == U'\t' || glyph.code == 0xa0) glyph.code = U' ';
        if (glyph.code == 0x2019) { glyph.code = U'\''; counters.add("curly_apostrophes_straightened"); }
        if (glyph.code == U'\n' || Find(glyph.code, code)) { out.push_back(glyph); continue; }
        if (!lossy) Fail(Error::unsupported_character, cue);
        counters.add("characters_replaced");
        const auto replacement = Replacement(glyph.code);
        for (std::size_t at = 0; at < replacement.size();) {
            Glyph next{0, glyph.style};
            if (!NextUtf8(replacement, at, next.code)) break;
            out.push_back(next);
        }
    }
    return out;
}
}

DecodeResult DecodeScc(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        if (options.channel != 1 && options.channel != 2) Fail(Error::invalid_options);
        auto text = AsText(source);
        if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
        if (text.size() < signature.size() && signature.starts_with(text)) Fail(Error::truncated);
        if (!text.starts_with(signature)) Fail(text.starts_with("Scenarist_SCC") ? Error::unsupported_variant : Error::wrong_magic);
        Collector cues(limits, counters);
        Decoder608 decoder(options.channel, cues, counters);
        std::uint64_t line = 1, parityErrors = 0;
        std::int64_t previous = -1;
        std::uint64_t dropLines = 0, wholeLines = 0;
        text.remove_prefix(signature.size());
        const auto nextLine = [&] {
            const auto end = std::min(text.find_first_of("\r\n"), text.size());
            const auto content = text.substr(0, end);
            text.remove_prefix(end);
            if (text.starts_with("\r\n")) text.remove_prefix(2);
            else if (!text.empty()) text.remove_prefix(1);
            return content;
        };
        if (!Trimmed(nextLine()).empty()) Fail(Error::unsupported_variant, 1);
        std::string first;
        while (!text.empty()) {
            ++line;
            auto content = Trimmed(nextLine());
            if (content.empty()) continue;
            if (content.size() < 11) Fail(text.empty() ? Error::truncated : Error::invalid_syntax, line);
            std::int64_t frame = 0;
            bool drop = false;
            if (!ParseTimecode(content.substr(0, 11), frame, drop)) Fail(Error::invalid_timecode, line);
            if (frame < previous) Fail(Error::invalid_timecode, line);
            previous = frame;
            ++(drop ? dropLines : wholeLines);
            if (first.empty()) first = std::string(content.substr(0, 11));
            content.remove_prefix(11);
            if (!content.empty() && !IsSpace(content.front())) Fail(Error::invalid_syntax, line);
            std::size_t at = 0;
            while (at < content.size()) {
                if (IsSpace(content[at])) { ++at; continue; }
                const auto group = content.substr(at, std::min<std::size_t>(content.find_first_of(" \t", at), content.size()) - at);
                if (group.size() < 4 && text.empty() && at + group.size() == content.size()) Fail(Error::truncated, line);
                if (group.size() != 4 && group.size() != 2) Fail(Error::invalid_syntax, line);
                unsigned value = 0;
                for (const char c : group) {
                    const int digit = HexDigit(c);
                    if (digit < 0) Fail(Error::invalid_syntax, line);
                    value = (value << 4) | static_cast<unsigned>(digit);
                }
                at += group.size();
                if (group.size() == 2) { value = (value << 8) | 0x80; counters.add("single_bytes_padded"); }
                for (const unsigned byte : {value >> 8, value & 0xffu})
                    if (!(std::popcount(byte) & 1)) ++parityErrors;
                decoder.pair(frame++, value >> 8, value & 0xff);
            }
        }
        decoder.finish();
        if (!first.empty()) counters.set("first_time_code", first);
        counters.set("frame_counting", dropLines && wholeLines ? "mixed" : dropLines ? "drop-frame" : "non-drop");
        counters.add("parity_errors", parityErrors);
        return cues.finish(options.shiftMilliseconds);
    });
}

EncodeResult EncodeScc(const Track& track, const EncodeOptions& options, const Limits& limits) noexcept {
    return RunEncoder(track, limits, [&](Counters& counters) {
        const auto segments = Flatten(track, limits, counters);
        const auto toFrame = [](std::int64_t ms) { return (ms * 30 + 500) / 1001; };
        constexpr std::int64_t day = 24 * 60 * 60 * 1000;
        Writer out(limits);
        out.put(signature);
        out.put("\n\n");
        std::int64_t cursor = 0;  // first free frame
        std::int64_t lineEnd = -1; // frame after the last pair of the open line
        // fresh: start a new line even when the pair follows directly. Every command that changes the
        // screen gets its own time code, because many readers time a whole line by its first frame.
        const auto send = [&](std::int64_t frame, std::uint16_t pair, bool fresh) {
            static constexpr char digits[] = "0123456789abcdef";
            std::string item;
            if (fresh || frame != lineEnd) {
                if (lineEnd >= 0) item += "\n\n";
                if (frame >= (options.dropFrame ? 24 * 107892 : 24 * 108000)) Fail(Error::invalid_model);
                item += Timecode(frame, options.dropFrame) + '\t';
            } else {
                item += ' ';
            }
            for (int shift = 12; shift >= 0; shift -= 4) item += digits[(pair >> shift) & 15];
            out.put(item);
            lineEnd = cursor = frame + 1;
        };
        constexpr std::uint16_t erase = 0x942c, flip = 0x942f;
        std::int64_t eraseAt = -1; // pending end of the caption on the screen
        std::int64_t delayedMost = 0;
        std::uint64_t delayed = 0, count = 0;
        for (const auto& segment : segments) {
            if (segment.end > day) Fail(Error::invalid_model, segment.cue);
            const auto lines = Wrap(Representable(segment.text, options.lossy, segment.cue, counters), segment.cue, counters);
            if (!segment.speaker.empty()) counters.add("speakers_dropped");
            if (lines.empty()) { counters.add("blank_cues_dropped"); continue; }
            Load load;
            load.control(0x14, 0x2e); // erase the hidden memory, then pop-on mode
            load.control(0x14, 0x20);
            for (std::size_t i = 0; i < lines.size(); ++i) WriteRow(load, rows - static_cast<int>(lines.size() - 1 - i), lines[i], counters);
            if (lines.size() > 4) counters.add("captions_over_four_rows");
            const auto length = static_cast<std::int64_t>(load.pairs.size());
            const auto start = toFrame(segment.start);
            if (eraseAt >= 0 && eraseAt >= start) eraseAt = -1; // the new caption replaces the old one
            if (eraseAt >= 0) eraseAt = std::max(eraseAt, cursor);
            if (eraseAt >= 0 && eraseAt + 2 <= start - length) {
                send(eraseAt, erase, true);
                send(cursor, erase, false);
                eraseAt = -1;
            }
            auto at = std::max(cursor, start - length - (eraseAt >= 0 ? 2 : 0));
            bool fresh = true;
            for (std::size_t i = 0; i < load.pairs.size(); ++i) {
                if (eraseAt >= 0 && at >= eraseAt && load.boundary[i]) {
                    send(at, erase, true);
                    send(at + 1, erase, false);
                    at += 2;
                    fresh = true;
                    eraseAt = -1;
                }
                send(at++, load.pairs[i], fresh);
                fresh = false;
            }
            const auto shown = std::max(at, start);
            if (eraseAt >= 0 && eraseAt + 2 <= shown) { // ends between the load and the next caption
                send(std::max(eraseAt, cursor), erase, true);
                send(cursor, erase, false);
            }
            eraseAt = -1;
            const auto display = std::max(shown, cursor);
            send(display, flip, true);
            send(display + 1, flip, false);
            if (display > start) {
                ++delayed;
                delayedMost = std::max(delayedMost, ((display - start) * 1001 + 15) / 30);
            }
            eraseAt = std::max(toFrame(segment.end), display + 2);
            ++count;
        }
        if (!count) Fail(Error::no_cues);
        send(std::max(eraseAt, cursor), erase, true);
        send(cursor, erase, false);
        out.put("\n");
        counters.add("captions", count);
        counters.add("captions_delayed", delayed);
        counters.add("maximum_delay_ms", static_cast<std::uint64_t>(delayedMost));
        if (!track.language.empty()) counters.add("language_dropped");
        return out.take();
    });
}

bool SniffScc(Bytes bytes) noexcept {
    auto text = AsText(bytes);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    return text.starts_with(signature);
}
} // namespace arken::fmt::subtitle2
