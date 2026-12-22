#pragma once
#include "arken_fmt_eml_v1/eml.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::eml::detail {
namespace registry = arken::file_conversion::v1::registry;
// Internal control flow only: caught by every public function.
struct Stop { registry::Failure failure; };
[[noreturn]] void Fail(std::string code, std::string message);

// Budget, counters and policy of one conversion.
struct Context {
    const Options& options;
    const Limits& limits;
    std::map<std::string, std::uint64_t> counts; // ordered, so reports are deterministic
    std::uint64_t used = 0;
    bool repaired = false;
    void charge(std::uint64_t bytes);            // call before the matching allocation
    void count(const char* name, std::uint64_t n = 1) { if (n) counts[name] += n; }
    // A defect the strict profile rejects: fails unless lossy, otherwise counts the repair.
    void defect(const char* counter, std::string code, std::string message);
    void append(registry::Report& report) const;
};

// --- ASCII helpers and transfer encodings (text.cpp) ---
[[nodiscard]] char Lower(char c) noexcept;
[[nodiscard]] std::string Lowered(std::string_view);
[[nodiscard]] bool EqualsNoCase(std::string_view, std::string_view) noexcept;
[[nodiscard]] std::string_view Trim(std::string_view) noexcept; // space, tab, CR, LF
[[nodiscard]] int Hex(char c) noexcept;
struct Base64 {
    std::string bytes;
    std::uint64_t ignored = 0;   // characters outside the alphabet, or after the padding
    std::uint64_t joined = 0;    // further separately padded pieces, decoded as well
    bool missingPadding = false; // the last group has 2 or 3 characters and no '='
    bool dangling = false;       // one character left over: data was lost
};
[[nodiscard]] Base64 DecodeBase64(std::string_view);
struct Quoted {
    std::string bytes;
    std::uint64_t invalidEscapes = 0; // kept literally
    bool cut = false;                 // the text ends inside an escape
};
[[nodiscard]] Quoted DecodeQuotedPrintable(std::string_view);
[[nodiscard]] bool DecodeUuencode(std::string_view, std::string& out);

// --- Charsets (text.cpp) ---
enum class TextStatus { ok, unsupported, corrupt };
struct Text {
    TextStatus status = TextStatus::ok;
    std::string text;            // valid UTF-8 when status is ok (or when lossy was requested)
    bool guessed = false;        // undeclared or US-ASCII text holding 8-bit bytes
    bool relabelled = false;     // ISO-8859-1 text holding Windows-1252 characters
};
[[nodiscard]] Text DecodeCharset(std::string_view bytes, std::string_view label, bool lossy);
[[nodiscard]] std::string CharsetName(std::string_view label); // safe to print in a message
void AppendUtf8(std::string& out, char32_t c);
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
// keepUndecodable: leave encoded words in unsupported charsets as authored instead of failing.
[[nodiscard]] std::string DecodeHeader(Context&, std::string_view raw, bool keepUndecodable);
// LF line ends; drops C0/C1 controls and DEL except tab (counted).
[[nodiscard]] std::string CleanText(Context&, std::string_view);
[[nodiscard]] std::string UnixLines(std::string_view);

// --- MIME structure (mime.cpp) ---
struct Header { std::string name, value; }; // value: unfolded, undecoded, trimmed
struct Parameters {
    std::string value;                       // lowercase main value
    std::map<std::string, std::string> raw;  // lowercase names; undecoded, unquoted values
    std::map<std::string, std::string> text; // names given in RFC 2231 form, decoded to UTF-8
};
[[nodiscard]] Parameters ParseParameters(Context&, std::string_view);
struct Part {
    std::vector<Header> headers;       // root: every field; other parts: Content-* only
    std::string type;                  // "text/plain"
    Parameters contentType;
    std::string name;                  // decoded, not sanitised; may be empty
    bool attachment = false;           // Content-Disposition: attachment
    bool container = false;            // multipart/*
    bool blank = true;                 // text leaf without a visible character
    std::size_t parent = 0, position = 0;
    std::vector<std::size_t> children; // containers
    std::string data;                  // leaves: transfer-decoded bytes
};
struct Message { std::vector<Part> parts; }; // parts[0] is the root; depth-first order
[[nodiscard]] Message ParseMessage(Context&, std::string_view source);
[[nodiscard]] bool KnownHeader(std::string_view name) noexcept;
[[nodiscard]] bool IsFieldLine(std::string_view line) noexcept; // "Name: ..."
struct FromLine { bool valid = false, hasTime = false; std::int64_t unixSeconds = 0; };
[[nodiscard]] FromLine ParseFromLine(std::string_view line) noexcept; // dated "From " line

// --- HTML reduction (html.cpp) ---
void AppendHtml(Context&, std::string_view html, arken::document::v1::Document&);
// Adds a block within the block and model budgets.
void AddBlock(Context&, arken::document::v1::Document&, arken::document::v1::Block);

[[nodiscard]] inline std::string_view View(Bytes b) noexcept {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}
} // namespace arken::fmt::eml::detail
