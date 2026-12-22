#pragma once
#include "arken_fmt_vcard_v1/vcard.hpp"
#include <set>

// The content-line layer shared by vCard and iCalendar: physical lines, unfolding,
// parameters, transfer encodings, character sets, text escapes, and the folding writer.
namespace arken::fmt::vcard {
// Internal control flow only; the public functions turn it into a typed failure.
struct Stop { registry::Failure failure; };
[[noreturn]] void Fail(std::string code, std::string message);

inline constexpr std::size_t maximumParameters = 64;
inline constexpr std::size_t maximumParameterValues = 1024;
inline constexpr std::size_t maximumPropertiesPerEntry = 100'000;
inline constexpr std::size_t maximumNesting = 32;

[[nodiscard]] std::string Upper(std::string_view);
[[nodiscard]] std::string Lower(std::string_view);
[[nodiscard]] bool EqualsNoCase(std::string_view, std::string_view);
[[nodiscard]] bool StartsNoCase(std::string_view, std::string_view);
[[nodiscard]] std::string_view Trim(std::string_view);
[[nodiscard]] bool ValidUtf8(std::string_view);
[[nodiscard]] bool IsAscii(std::string_view);
[[nodiscard]] bool ToUtf8(std::string_view bytes, Charset, std::string& out); // latin1 or windows1252

// Counters in first-use order; zero counters never appear.
class Counts {
public:
    void add(std::string_view name, std::uint64_t by = 1);
    void dropped(std::string_view property); // counts and names a dropped property
    void name(std::string_view entry, std::string_view value); // one distinct value, at most 64 per entry
    void append(registry::Report&) const;
private:
    std::vector<std::pair<std::string, std::uint64_t>> counters_;
    std::map<std::string, std::set<std::string>, std::less<>> names_;
};

struct Parameter { std::string name; std::vector<std::string> values; }; // upper-case name
struct Line {
    std::string group, name; // name in upper case
    std::vector<Parameter> parameters;
    std::string value;       // raw: transfer encoding and escapes still in place
    [[nodiscard]] const Parameter* find(std::string_view upper) const;
};

struct ReadContext {
    ReadOptions options;
    Counts counts;
    bool transcoded = false;    // the source was UTF-16 and is UTF-8 now
    bool assumeWindows = false; // vCard 2.1: undeclared non-UTF-8 bytes are Windows-1252
    bool caret = false;         // RFC 6868 parameter escapes apply
};

// Splits a source into logical lines, one at a time.
class LineReader {
public:
    LineReader(registry::Bytes, ReadContext&, const registry::Limits&);
    // False at the end of the source. Blank lines are skipped.
    [[nodiscard]] bool next(std::string& logical);
private:
    [[nodiscard]] bool physical(std::string_view& line);
    [[nodiscard]] bool peek(std::string_view& line);
    ReadContext& context_;
    std::string owned_;
    std::string_view rest_;
};
// Parses "group.NAME;PARAM=a,b:value". False when malformed.
[[nodiscard]] bool ParseLine(std::string_view logical, Line& out);
// The value as UTF-8 with QUOTED-PRINTABLE, BASE64 and CHARSET undone and line ends as \n.
[[nodiscard]] std::string DecodedValue(const Line&, ReadContext&);
[[nodiscard]] std::string ParameterText(std::string_view raw, ReadContext&);
[[nodiscard]] bool IsBase64(const Line&);

[[nodiscard]] std::string Unescape(std::string_view);    // \n \, \; \: \\ (text)
[[nodiscard]] std::string UnescapeUri(std::string_view); // \, \; \: only
[[nodiscard]] std::vector<std::string_view> SplitEscaped(std::string_view, char separator);
[[nodiscard]] std::string Escape(std::string_view);      // for text values

class LineWriter {
public:
    explicit LineWriter(std::uint64_t maximumBytes) : maximum_(maximumBytes) {}
    void begin(std::string_view name) { line_ = name; }
    // Quotes when needed. `caret` selects RFC 6868; otherwise quotes and newlines are replaced and counted.
    void parameter(std::string_view name, const std::vector<std::string>& values, bool caret, Counts&);
    void end(std::string_view value); // folds at 75 octets on UTF-8 boundaries, CRLF
    void line(std::string_view name, std::string_view value) { begin(name); end(value); }
    [[nodiscard]] std::string take() { return std::move(out_); }
private:
    std::uint64_t maximum_;
    std::string line_, out_;
};
} // namespace arken::fmt::vcard
