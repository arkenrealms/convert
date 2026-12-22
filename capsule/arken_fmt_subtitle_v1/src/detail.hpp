#pragma once
#include "arken_fmt_subtitle_v1/subtitle.hpp"
#include <algorithm>

namespace arken::fmt::subtitle::detail {
using View = std::string_view;
struct Problem {
    std::string code, message;
};
[[noreturn]] void Fail(std::string code, std::string message);
[[noreturn]] void FailLine(std::string code, std::string message, std::size_t line);

// Insertion-ordered counters and short texts for the report.
class Notes {
public:
    void count(View name, std::uint64_t n = 1);
    void text(View name, View value); // control characters removed, cut at 200 bytes
    [[nodiscard]] std::uint64_t counted(View name) const;
    [[nodiscard]] registry::Report report() const;
private:
    struct Entry { std::string name, value; std::uint64_t n = 0; };
    std::vector<Entry> entries_;
};

// ---- characters ----
inline bool Digit(char c) { return c >= '0' && c <= '9'; }
inline bool Alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool Space(char c) { return c == ' ' || c == '\t'; }
inline bool White(char c) { return Space(c) || c == '\n' || c == '\r'; }
inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lower(View);
bool SameText(View, View);              // ASCII case-insensitive
bool StartsWithText(View text, View prefix); // ASCII case-insensitive
View Trim(View);                        // space, tab, CR, LF
bool Digits(View);                      // non-empty, digits only
void AppendUtf8(std::string&, std::uint32_t);
inline constexpr View joiner = "\xE2\x81\xA0"; // U+2060, breaks up literal text that would read as markup
bool LanguageTag(View);                 // plausible BCP 47

// Whole file -> UTF-8 without BOM, line breaks LF. Typed failures otherwise.
std::string DecodeText(registry::Bytes, const std::string& encoding, bool xml, Notes&);

class Lines {
public:
    explicit Lines(View text) : text_(text) {}
    [[nodiscard]] bool done() const { return at_ >= text_.size(); }
    View next();                         // precondition: !done()
    [[nodiscard]] std::size_t number() const { return number_; } // of the line last returned
private:
    View text_;
    std::size_t at_ = 0, number_ = 0;
};

// ---- styled text ----
enum Style : unsigned { bold = 1, italic = 2, underline = 4 };
struct Run {
    std::string text; // literal UTF-8, may contain LF
    unsigned style = 0;
};
using Runs = std::vector<Run>;
void Append(Runs&, View text, unsigned style);
using LineRuns = std::vector<Runs>;
LineRuns SplitLines(const Runs&);
Runs JoinLines(const LineRuns&);
bool Blank(const Runs& line);
// Removes invalid characters, trailing blanks of lines and outer blank lines.
Runs Clean(const Runs&, Notes&, bool unguard);
std::string ModelText(const Runs&);
Runs ParseModelText(View);              // Problem invalid_model when malformed

// Properly nested open/close calls around the runs.
template <class Tag, class Text> void Emit(const Runs& runs, Tag tag, Text text) {
    unsigned stack[3] = {}, depth = 0, open = 0;
    const auto settle = [&](unsigned want) {
        while (open & ~want) { const auto top = stack[--depth]; open &= ~top; tag(top, false); }
        for (const unsigned s : {unsigned(bold), unsigned(italic), unsigned(underline)})
            if ((want & s) && !(open & s)) { stack[depth++] = s; open |= s; tag(s, true); }
    };
    for (const auto& run : runs) { settle(run.style); text(View(run.text)); }
    settle(0);
}

// ---- reading ----
inline constexpr std::int64_t unknownEnd = -1;
class Collector {
public:
    Collector(const registry::Limits& limits, Notes& notes) : limits_(limits), notes_(notes) {}
    // Empty text is dropped and counted. end may be unknownEnd: derived in finish().
    void add(std::int64_t start, std::int64_t end, const Runs&, View speaker = {}, bool unguard = false);
    // Forces derived ends to stop at `at` (LRC clear lines).
    void clearAt(std::int64_t at);
    [[nodiscard]] std::size_t size() const { return track.cues.size(); }
    void finish(); // sort, derive and repair ends; fails when there is no cue
    models::SubtitleTrack track;
    // An open end means "until the end of the document" (TTML), not "until the next cue".
    bool openToTheEnd = false;
private:
    const registry::Limits& limits_;
    Notes& notes_;
    std::uint64_t bytes_ = 0;
    std::vector<std::int64_t> clears_;
};
struct Clock { std::int64_t milliseconds = 0; bool negative = false; };
// [[-]H+:]M+:S+[sep fraction] at text[at]. Tolerates blanks around separators.
// Separators of the fraction: any of `fraction`. False leaves `at` unspecified.
bool ParseClock(View text, std::size_t& at, View fraction, bool hoursRequired, bool fractionRequired, std::int64_t& milliseconds);

struct Source {
    View text;
    const ReadOptions& options;
    const registry::Limits& limits;
    Notes& notes;
    Collector& cues;
};
// ASS override block between braces ("\i1\pos(1,2)"), applied to a running state.
struct Override { unsigned base = 0, style = 0; unsigned drawing = 0; };
using StyleLookup = std::function<unsigned(View)>;
void ApplyOverride(View block, Override&, const StyleLookup&, Notes&);

void ReadSrt(Source&);
void ReadVtt(Source&);
void ReadAss(Source&);
void ReadSbv(Source&);
void ReadTtml(Source&);
void ReadLrc(Source&);
void ReadMicroDvd(Source&);
// "start,end" blocks with [br] or | breaks (SubViewer 2), shared with ReadSbv.
void ReadCommaBlocks(Source&, bool subViewer);
bool CommaTiming(View line, std::int64_t& start, std::int64_t& end);

// ---- writing ----
struct Target {
    const models::SubtitleTrack& track;
    const WriteOptions& options;
    const registry::Limits& limits;
    Notes& notes;
    std::string out;
    void check() const { if (out.size() > limits.maximumOutputBytes) Fail("output_limit", "The subtitle output is larger than this conversion admits."); }
};
Runs WithoutBlankLines(const Runs&, Notes&);
void Two(std::string&, std::int64_t);
void Three(std::string&, std::int64_t);
// Rounds to a coarser unit keeping end > start; counts changed times.
void RoundTimes(const models::SubtitleCue&, std::int64_t unit, std::int64_t& start, std::int64_t& end, Notes&);
std::string PlainText(const Runs&, Notes&); // drops styles, counting the cue
void DropSpeakers(const Target&);
void DropLanguage(const Target&);
void WriteSrt(Target&);
void WriteVtt(Target&);
void WriteAss(Target&);
void WriteSbv(Target&);
void WriteTtml(Target&);
void WriteLrc(Target&);
void WriteMicroDvd(Target&);

// a * b / c rounded to nearest, without overflow for the ranges used here (c > 0).
std::int64_t MulDiv(std::int64_t a, std::int64_t b, std::int64_t c);
} // namespace arken::fmt::subtitle::detail
