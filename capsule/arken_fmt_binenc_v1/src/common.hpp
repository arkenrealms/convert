#pragma once
#include "arken_fmt_binenc_v1/binenc.hpp"
#include <algorithm>

namespace arken::fmt::binenc::detail {
[[nodiscard]] inline Result Fail(std::string code, std::string message) {
    Result result;
    result.failure = Failure{std::move(code), std::move(message), std::nullopt};
    return result;
}
// `message` has no final full stop; the offset completes the sentence.
[[nodiscard]] inline Result FailAt(std::string code, const std::string& message, std::uint64_t offset) {
    Result result;
    result.failure = Failure{std::move(code), message + " at byte offset " + std::to_string(offset) + ".", offset};
    return result;
}
[[nodiscard]] inline Result SourceLimit() { return Fail("source_limit", "The source file is larger than this conversion admits."); }
[[nodiscard]] inline Result OutputLimit() { return Fail("output_limit", "The converted file is larger than this conversion admits."); }
[[nodiscard]] inline Result EmptyPayload() { return Fail("empty_payload", "The source contains no encoded data."); }
[[nodiscard]] inline Result EmptySource() { return Fail("empty_source", "The source file is empty."); }

[[nodiscard]] inline std::uint8_t At(Bytes b, std::size_t i) { return std::to_integer<std::uint8_t>(b[i]); }
[[nodiscard]] constexpr bool IsSpace(std::uint8_t c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// Newlines added to `characters` characters broken every `wrap`, the final one included.
[[nodiscard]] constexpr std::uint64_t LineBreaks(std::uint64_t characters, std::uint32_t wrap) {
    return wrap ? (characters + wrap - 1) / wrap : 0;
}
// Appends characters and breaks lines; the caller has checked and reserved the exact size.
class LineWriter {
public:
    LineWriter(std::vector<std::byte>& out, std::uint32_t wrap) : out_(out), wrap_(wrap) {}
    void put(char c) {
        if (wrap_ && column_ == wrap_) newline();
        out_.push_back(static_cast<std::byte>(c));
        ++column_;
    }
    void newline() {
        out_.push_back(std::byte{'\n'});
        column_ = 0;
    }
    void finish() {
        if (wrap_ && column_) newline();
    }
    [[nodiscard]] std::uint32_t column() const { return column_; }

private:
    std::vector<std::byte>& out_;
    std::uint32_t wrap_;
    std::uint32_t column_ = 0; // only compared with wrap_ or 0; may wrap around when wrap_ is 0
};

// One line [begin, end) without its terminator; next is the start of the following line.
struct Line {
    std::size_t begin = 0, end = 0, next = 0;
};
// LF, CRLF and lone CR all end a line.
[[nodiscard]] inline Line ReadLine(Bytes source, std::size_t begin) {
    Line line{begin, begin, begin};
    while (line.end < source.size() && At(source, line.end) != '\n' && At(source, line.end) != '\r') ++line.end;
    line.next = line.end;
    if (line.next < source.size()) {
        const bool cr = At(source, line.next++) == '\r';
        if (cr && line.next < source.size() && At(source, line.next) == '\n') ++line.next;
    }
    return line;
}
[[nodiscard]] inline std::string_view View(Bytes source, std::size_t begin, std::size_t end) {
    return {reinterpret_cast<const char*>(source.data()) + begin, end - begin};
}
[[nodiscard]] inline std::string_view TrimRight(std::string_view text) {
    while (!text.empty() && IsSpace(static_cast<std::uint8_t>(text.back()))) text.remove_suffix(1);
    return text;
}
inline void Note(Report& report, std::string name, std::uint64_t value) { report.emplace_back(std::move(name), std::to_string(value)); }
inline void Note(Report& report, std::string name, std::string value) { report.emplace_back(std::move(name), std::move(value)); }

// Decodes the Base64 in source[begin, end) into result.bytes and reports what it met.
struct Base64Profile {
    bool urlAlphabet = true;     // accept '-' and '_' as well as '+' and '/'
    bool requirePadding = false; // a missing '=' is a failure
};
void DecodeBase64Range(Result& result, Bytes source, std::size_t begin, std::size_t end, const Base64Profile&, const Limits&);
[[nodiscard]] constexpr std::uint64_t Base64Size(std::uint64_t n) { return n / 3 * 4 + (n % 3 ? 4 : 0); }
void AppendBase64(LineWriter& writer, Bytes source, bool urlSafe, bool padding);
} // namespace arken::fmt::binenc::detail
