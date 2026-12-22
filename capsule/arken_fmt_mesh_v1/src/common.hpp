#pragma once
#include "arken_fmt_mesh_v1/mesh.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

// Internal pieces shared by the four codecs.
namespace arken::fmt::mesh::detail {
inline constexpr std::uint32_t absent = 0xffffffffu;
inline constexpr float absentColor = -std::numeric_limits<float>::infinity();

[[nodiscard]] inline ReadResult ReadFailure(std::string code, std::string message) {
    ReadResult r;
    r.failure = Failure{std::move(code), std::move(message)};
    return r;
}
[[nodiscard]] inline std::string_view TextOf(Bytes b) noexcept {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}
[[nodiscard]] inline bool IsBlank(char c) noexcept { return c == ' ' || c == '\t' || c == '\v' || c == '\f'; }
[[nodiscard]] inline bool IsNewline(char c) noexcept { return c == '\n' || c == '\r'; }
[[nodiscard]] inline char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
[[nodiscard]] bool EqualsIgnoreCase(std::string_view, std::string_view) noexcept;

// Line-aware tokenizer over untrusted text. LF, CR and CRLF all end a line.
class Scanner {
public:
    Scanner(std::string_view text, bool comments, bool continuations) noexcept
        : text_(text), comments_(comments), continuations_(continuations) {
        if (text_.starts_with("\xef\xbb\xbf")) at_ = 3;
    }
    // Next token on the current line; false at the end of the line or of the text.
    bool token(std::string_view& out) noexcept {
        for (;;) {
            while (at_ < text_.size() && IsBlank(text_[at_])) ++at_;
            if (!continued()) break;
        }
        if (at_ >= text_.size() || IsNewline(text_[at_])) return false;
        if (comments_ && text_[at_] == '#') { restOfLine(); return false; }
        const auto begin = at_;
        while (at_ < text_.size() && !IsBlank(text_[at_]) && !IsNewline(text_[at_])) {
            if (at_ > begin && text_[at_] == '\\' && continuationAt(at_)) break;
            // OFF has numbers only, so "0#red" is a value and a comment; OBJ names may contain '#'.
            if (at_ > begin && text_[at_] == '#' && comments_ && !continuations_) break;
            ++at_;
        }
        out = text_.substr(begin, at_ - begin);
        return true;
    }
    // Next token on this or a later line; false at the end of the text.
    bool tokenAcrossLines(std::string_view& out) noexcept {
        while (!token(out))
            if (!nextLine()) return false;
        return true;
    }
    std::string_view restOfLine() noexcept {
        const auto begin = at_;
        while (at_ < text_.size() && !IsNewline(text_[at_])) ++at_;
        return text_.substr(begin, at_ - begin);
    }
    // Leaves the current line (skipping what is left of it); false at the end of the text.
    bool nextLine() noexcept {
        restOfLine();
        if (at_ >= text_.size()) return false;
        ++at_;
        return true;
    }
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    void seek(std::size_t at) noexcept { at_ = at; }
    [[nodiscard]] std::size_t remaining() const noexcept { return text_.size() - at_; }

private:
    [[nodiscard]] bool continuationAt(std::size_t at) const noexcept {
        return continuations_ && at + 1 < text_.size() && IsNewline(text_[at + 1]);
    }
    bool continued() noexcept {
        if (at_ >= text_.size() || text_[at_] != '\\' || !continuationAt(at_)) return false;
        at_ += text_[at_ + 1] == '\r' && at_ + 2 < text_.size() && text_[at_ + 2] == '\n' ? 3 : 2;
        return true;
    }
    std::string_view text_;
    std::size_t at_ = 0;
    bool comments_, continuations_;
};

// Decimal text to the nearest float. "nan" and "inf" parse, and a magnitude above the float range
// gives infinity, so that callers decide; false when the token is not a number.
[[nodiscard]] bool ParseFloat(std::string_view, float&) noexcept;
[[nodiscard]] bool ParseInteger(std::string_view, std::int64_t&) noexcept;
// Double to float without undefined behaviour: out-of-range becomes infinity.
[[nodiscard]] float Narrow(double) noexcept;

// Replaces a non-finite attribute component and counts it.
inline float Attribute(float value, std::uint64_t& replaced) noexcept {
    if (std::isfinite(value)) return value;
    ++replaced;
    return 0.0f;
}
// raw: four channels per vertex. A channel in `automatic` holds file values whose scale is decided
// for the whole file: 0..1 when nothing reaches 2 (values just above 1
// are rounding or highlights and are clamped), otherwise 0..255. Other channels are 0..1.
// absentColor reads as 255. Values outside the range are clamped and NaN reads as 255, both counted.
// Returns true when the 0..255 scale was chosen for the automatic channels.
bool FinishColors(const std::vector<float>& raw, const bool (&automatic)[4], std::vector<std::uint8_t>& out,
                  std::uint64_t& replaced);

struct Corner {
    std::uint32_t v = 0, t = absent, n = absent;
    friend auto operator<=>(const Corner&, const Corner&) = default;
};
// Distinct corners ordered by (v, t, n); `corners` becomes one index into the result per corner.
[[nodiscard]] std::vector<Corner> Unify(const std::vector<Corner>& corners, std::vector<std::uint32_t>& indices);

// Control characters become spaces, ends are trimmed, at most 200 bytes, cut at a UTF-8 boundary.
[[nodiscard]] std::string CleanName(std::string_view);

inline void AddCount(Report& report, std::string name, std::uint64_t value) {
    if (value) report.emplace_back(std::move(name), std::to_string(value));
}
// Final checks and the common report entries (first in the report).
[[nodiscard]] ReadResult Finish(ReadResult&&, const Limits&);

class Writer {
public:
    explicit Writer(std::uint64_t limit) noexcept : limit_(limit) {}
    void text(std::string_view s) {
        if (!room(s.size())) return;
        const auto* p = reinterpret_cast<const std::byte*>(s.data());
        bytes_.insert(bytes_.end(), p, p + s.size());
    }
    void number(float value) {
        char buffer[32];
        const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
        text({buffer, static_cast<std::size_t>(end - buffer)});
    }
    void number(std::uint64_t value) {
        char buffer[24];
        const auto end = std::to_chars(buffer, buffer + sizeof buffer, value).ptr;
        text({buffer, static_cast<std::size_t>(end - buffer)});
    }
    void u8(std::uint8_t v) { if (room(1)) bytes_.push_back(std::byte{v}); }
    void u16(std::uint16_t v) { u8(static_cast<std::uint8_t>(v & 0xff)); u8(static_cast<std::uint8_t>(v >> 8)); }
    void u32(std::uint32_t v) {
        if (!room(4)) return;
        for (int shift = 0; shift < 32; shift += 8) bytes_.push_back(static_cast<std::byte>((v >> shift) & 0xff));
    }
    void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
    // Fails the output at once when `bytes` more cannot fit; otherwise reserves them.
    bool reserve(std::uint64_t bytes) {
        if (!room(bytes)) return false;
        bytes_.reserve(bytes_.size() + static_cast<std::size_t>(bytes));
        return true;
    }
    void fail() noexcept { full_ = true; }
    [[nodiscard]] bool full() const noexcept { return full_; }
    [[nodiscard]] WriteResult take(Report report);

private:
    bool room(std::uint64_t n) noexcept {
        if (full_ || n > limit_ - bytes_.size()) full_ = true;
        return !full_;
    }
    std::vector<std::byte> bytes_;
    std::uint64_t limit_;
    bool full_ = false;
};
struct Kept { bool normals, uvs, colors, alpha, name; };
// Encoder report: what the target format cannot carry, plus lossy_output when geometry data was lost.
[[nodiscard]] Report DropReport(const Mesh&, Kept, bool markLossy);
} // namespace arken::fmt::mesh::detail
