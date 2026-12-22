#pragma once
#include "arken_fmt_subtitle2_v1/subtitle2.hpp"
#include <algorithm>
#include <map>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace arken::fmt::subtitle2::detail {
using Cue = arken::file_conversion::v1::models::SubtitleCue;

// Internal failure; every public entry point turns it into a typed result.
struct Fault {
    Error error;
    std::uint64_t where = 0; // source line (readers) or cue number (writers)
};
[[noreturn]] inline void Fail(Error error, std::uint64_t where = 0) { throw Fault{error, where}; }

// Upper bound for every parsed time, far beyond any caption file.
inline constexpr std::int64_t maximumMilliseconds = 1'000'000'000'000;
inline constexpr std::int64_t defaultDuration = 4000;      // a cue whose end the source never states
inline constexpr std::int64_t openEnd = -maximumMilliseconds * 4; // "end unknown" marker for Collector::add

inline constexpr std::uint8_t bold = 1, italic = 2, underline = 4;
// A blank that separates words only when no real space does (tags, control codes, collapsed whitespace).
inline constexpr char32_t softSpace = 0x110000;
struct Glyph {
    char32_t code = 0;
    std::uint8_t style = 0;
    bool operator==(const Glyph&) const = default;
};
using Glyphs = std::vector<Glyph>;

// Ordered counters that become Report entries.
class Counters {
public:
    void add(std::string_view name, std::uint64_t amount = 1);
    void set(std::string name, std::string value) { entries_.emplace_back(std::move(name), std::move(value)); }
    [[nodiscard]] std::uint64_t get(std::string_view name) const;
    [[nodiscard]] Report take();
private:
    Report entries_;
    std::map<std::string, std::uint64_t, std::less<>> counts_;
};

[[nodiscard]] inline std::string_view AsText(Bytes bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
[[nodiscard]] inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
[[nodiscard]] std::string Lowered(std::string_view);
[[nodiscard]] std::string_view Trimmed(std::string_view); // ASCII whitespace
[[nodiscard]] inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
[[nodiscard]] inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
[[nodiscard]] bool EqualIgnoreCase(std::string_view, std::string_view);
void AppendUtf8(std::string&, char32_t);
// Decodes one scalar value at `at` and advances; false when the sequence is malformed.
[[nodiscard]] bool NextUtf8(std::string_view, std::size_t& at, char32_t& out);
[[nodiscard]] std::string Decimal(std::int64_t value, std::size_t width = 1); // value >= 0 is zero padded

// Whole source as valid UTF-8 without a byte order mark: UTF-8, UTF-16 with a byte order mark or
// an ASCII first character, or Windows-1252 when asked for. Reports the detected encoding.
[[nodiscard]] std::string LoadText(Bytes, TextEncoding, Counters&);

// Removes soft spaces next to blanks, trims lines, drops blank lines and control characters.
[[nodiscard]] Glyphs Clean(const Glyphs&, Counters&);
// Model text for cleaned glyphs: UTF-8 with nested <b>, <i>, <u> and escaped & and <.
[[nodiscard]] std::string ToModelText(const Glyphs&);
// The reverse; malformed UTF-8 fails with invalid_model. Unknown markup stays literal text.
[[nodiscard]] Glyphs FromModelText(std::string_view, std::uint64_t cue, const Limits&);

// Gathers cues within the limits, then sorts, derives missing ends and shifts.
class Collector {
public:
    Collector(const Limits& limits, Counters& counters) : limits_(limits), counters_(counters) {}
    void add(std::int64_t start, std::int64_t end, const Glyphs& raw, std::string speaker = {});
    void addText(std::int64_t start, std::int64_t end, std::string text, std::string speaker = {});
    [[nodiscard]] bool empty() const { return cues_.empty(); }
    [[nodiscard]] Track finish(std::int64_t shift);
private:
    const Limits& limits_;
    Counters& counters_;
    std::vector<Cue> cues_;
    std::uint64_t modelBytes_ = 0;
};

// A stretch of time with one text: writers of formats that show one caption at a time.
struct Segment {
    std::int64_t start = 0, end = 0;
    Glyphs text;
    std::string speaker;
    std::uint64_t cue = 0; // first contributing cue, 1-based
};
// Splits overlapping cues into consecutive segments that join the active texts line by line.
[[nodiscard]] std::vector<Segment> Flatten(const Track&, const Limits&, Counters&);
// Writers call this for each cue: validates its times and returns the cleaned text.
[[nodiscard]] Glyphs CueGlyphs(const Cue&, std::uint64_t number, const Limits&, Counters&);

class Writer {
public:
    explicit Writer(const Limits& limits) : limit_(limits.maximumOutputBytes) {}
    void put(std::string_view text) {
        if (text.size() > limit_ - out_.size()) Fail(Error::output_limit);
        out_.append(text);
    }
    [[nodiscard]] std::vector<std::byte> take() const {
        const auto* first = reinterpret_cast<const std::byte*>(out_.data());
        return {first, first + out_.size()};
    }
private:
    std::uint64_t limit_;
    std::string out_;
};

template <class F> DecodeResult RunDecoder(Bytes source, const Limits& limits, F&& body) noexcept {
    DecodeResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
        Counters counters;
        result.track = body(counters);
        result.report = counters.take();
    } catch (const Fault& fault) {
        result = {};
        result.error = fault.error;
        result.line = fault.where;
    } catch (...) { // allocation failure
        result = {};
        result.error = Error::text_limit;
    }
    return result;
}
template <class F> EncodeResult RunEncoder(const Track& track, const Limits& limits, F&& body) noexcept {
    EncodeResult result;
    try {
        if (track.cues.empty()) Fail(Error::no_cues);
        if (track.cues.size() > limits.maximumCues) Fail(Error::cue_limit);
        Counters counters;
        result.bytes = body(counters);
        result.report = counters.take();
    } catch (const Fault& fault) {
        result = {};
        result.error = fault.error;
        result.cue = fault.where;
    } catch (...) {
        result = {};
        result.error = Error::output_limit;
    }
    return result;
}

// HTML-style inline text (SAMI paragraphs, escaped srv1 text): entities, <br>, b/i/u and the CSS
// equivalents on any element; every other tag is dropped and counted.
class HtmlText {
public:
    HtmlText(const Limits& limits, Counters& counters, bool collapse) : limits_(limits), counters_(counters), collapse_(collapse) {}
    void reset() { glyphs_.clear(); stack_.clear(); style_ = 0; }
    void text(std::string_view);
    void tag(std::string_view inside); // the characters between < and >
    void fragment(std::string_view);   // text and tags mixed
    void newline() { push(U'\n'); }
    [[nodiscard]] const Glyphs& glyphs() const { return glyphs_; }
private:
    struct Open { std::string name; std::uint8_t previous; };
    void push(char32_t);
    const Limits& limits_;
    Counters& counters_;
    bool collapse_;
    Glyphs glyphs_;
    std::vector<Open> stack_;
    std::uint8_t style_ = 0;
};
// Value of an attribute inside a tag (case-insensitive name, optional quotes); false when absent.
[[nodiscard]] bool Attribute(std::string_view inside, std::string_view name, std::string& value);
[[nodiscard]] std::string TagName(std::string_view inside); // lowercase, with a leading '/' for end tags
// Decodes the reference at `at` (which holds '&') and advances past it; 0 when it is not one.
[[nodiscard]] char32_t Entity(std::string_view, std::size_t& at);
} // namespace arken::fmt::subtitle2::detail
