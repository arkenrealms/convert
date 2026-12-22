#pragma once
#include "arken_fmt_playlist_v1/playlist.hpp"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::playlist::detail {
using registry::Decoded;
using registry::Encoded;
using registry::Failure;
using Problem = std::optional<Failure>;
[[nodiscard]] inline Problem Fail(std::string code, std::string message) { return Failure{std::move(code), std::move(message)}; }

// ---- ASCII text helpers ----
[[nodiscard]] char Lower(char) noexcept;
[[nodiscard]] std::string Lowered(std::string_view);
[[nodiscard]] bool Same(std::string_view, std::string_view lowercase) noexcept;      // case-insensitive
[[nodiscard]] bool Begins(std::string_view, std::string_view lowercase) noexcept;    // case-insensitive prefix
[[nodiscard]] std::string_view Trim(std::string_view) noexcept;                      // space, tab, CR, LF
[[nodiscard]] bool Digits(std::string_view) noexcept;                                // one or more
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
void AppendUtf8(std::string&, std::uint32_t scalar);
// Next line without its terminator (LF, CRLF or a lone CR); false at the end.
[[nodiscard]] bool NextLine(std::string_view& rest, std::string_view& line) noexcept;

// ---- Source text ----
struct SourceText {
    std::string text; // valid UTF-8 without NUL or control characters other than TAB, LF, CR
    std::string encoding;
    bool byteOrderMark = false;
};
enum class TextRule : std::uint32_t {
    lines,  // UTF-8, UTF-16 with a byte order mark, else Windows-1252
    markup, // an XML declaration decides; UTF-8 without one
    loose   // like lines, but a supported XML declaration decides when the bytes are not UTF-8
};
[[nodiscard]] Problem ReadText(std::span<const std::byte>, TextRule, Encoding, SourceText&);

// ---- Durations: canonical plain decimals ("0", "12", "12.345"), at most 9 + 9 digits ----
struct Duration {
    enum class State : std::uint32_t { known, unknown, invalid } state = State::invalid;
    std::string value;
    bool shortened = false; // fraction digits beyond the ninth were cut
};
[[nodiscard]] Duration Seconds(std::string_view); // decimal seconds; a negative number means unknown
[[nodiscard]] Duration Clock(std::string_view);   // [[h:]m:]s[.fraction]
[[nodiscard]] Duration Milliseconds(std::string_view);
// Canonical seconds to whole units (1 or 1000 per second), rounding halves up.
[[nodiscard]] std::uint64_t Units(std::string_view canonical, std::uint32_t perSecond, bool& rounded) noexcept;

// CUE time mm:ss:ff in frames of 1/75 s.
[[nodiscard]] bool CueFrames(std::string_view, std::uint64_t& frames) noexcept;
[[nodiscard]] std::string CueTime(std::uint64_t frames);

// ---- "artist - title" display names ----
struct Display { std::string_view artist, title; };
[[nodiscard]] Display SplitDisplay(std::string_view) noexcept;
[[nodiscard]] std::string JoinDisplay(std::string_view artist, std::string_view title);

// ---- Entries and report ----
struct Entry {
    std::string location, title, artist, album, duration, track, index, file;
};
class Tally {
public:
    void add(std::string_view name, std::uint64_t count = 1);
    void text(std::string_view name, std::string_view value); // clipped to 256 bytes
    void into(registry::Report&) const;
private:
    std::vector<std::pair<std::string, std::uint64_t>> counts_;
    registry::Report texts_;
};
class Collector {
public:
    Collector(const Limits& limits, bool cue) : limits_(limits), cue_(cue) {}
    [[nodiscard]] Problem add(Entry&&);
    [[nodiscard]] Problem charge(std::uint64_t bytes); // counts memory against the model limit before it is used
    [[nodiscard]] Problem field(std::string& target, std::string_view value) const; // trimmed and bounded
    void duration(Entry&, const Duration&);
    [[nodiscard]] Decoded finish(const SourceText&);
    std::vector<Entry> entries;
    Tally tally;
private:
    const Limits& limits_;
    bool cue_;
    std::uint64_t bytes_ = 0;
};
[[nodiscard]] Decoded Refuse(Problem);

[[nodiscard]] Decoded DecodeM3u(const SourceText&, const DecodeOptions&, const Limits&);
[[nodiscard]] Decoded DecodePls(const SourceText&, const DecodeOptions&, const Limits&);
[[nodiscard]] Decoded DecodeCue(const SourceText&, const Limits&);
[[nodiscard]] Decoded DecodeXspf(const SourceText&, const Limits&);
[[nodiscard]] Decoded DecodeWpl(const SourceText&, const Limits&);
[[nodiscard]] Decoded DecodeAsx(const SourceText&, const Limits&);
[[nodiscard]] bool CueCommand(std::string_view lowercase) noexcept;
} // namespace arken::fmt::playlist::detail
