#pragma once
#include "arken_fmt_mobi_v1/mobi.hpp"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::mobi::detail {
using Report = arken::file_conversion::v1::registry::Report;
// Internal failure signal; Decode() is the only catch site.
struct Failure { Error error; };
[[noreturn]] inline void Fail(Error error) { throw Failure{error}; }

inline std::uint32_t U8(std::string_view s, std::size_t p) { return static_cast<unsigned char>(s[p]); }
// Checked big-endian reads: a field outside the record is `error`.
inline std::uint32_t Be16(std::string_view s, std::size_t p, Error error) {
    if (s.size() < 2 || p > s.size() - 2) Fail(error);
    return (U8(s, p) << 8) | U8(s, p + 1);
}
inline std::uint32_t Be32(std::string_view s, std::size_t p, Error error) {
    if (s.size() < 4 || p > s.size() - 4) Fail(error);
    return (U8(s, p) << 24) | (U8(s, p + 1) << 16) | (U8(s, p + 2) << 8) | U8(s, p + 3);
}
inline std::string_view Slice(std::string_view s, std::uint64_t from, std::uint64_t length, Error error) {
    if (from > s.size() || length > s.size() - from) Fail(error);
    return s.substr(static_cast<std::size_t>(from), static_cast<std::size_t>(length));
}
inline bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool EqualsNoCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

// ---- container.cpp ----
inline constexpr std::uint32_t none32 = 0xffffffffu;
struct Database {
    std::string_view type;                  // Eight bytes: type and creator.
    std::string name;                       // Raw bytes up to the first NUL.
    std::vector<std::string_view> records;  // Views into the source.
};
[[nodiscard]] Database ReadDatabase(std::string_view source);

enum class Compression { stored, lz77, huff };
struct Metadata { std::vector<std::pair<std::uint32_t, std::string>> entries; }; // Raw EXTH strings by type.
struct Header {
    std::size_t base = 0;                   // Record that holds this header; every index below is relative to it.
    bool mobi = false;                      // A MOBI header follows the PalmDOC header.
    Compression compression = Compression::stored;
    std::uint32_t textLength = 0, textRecords = 0;
    std::uint32_t codepage = 1252, version = 0, type = 0;
    std::string fullName;                   // Raw bytes.
    std::uint32_t huffRecord = none32, huffCount = 0;
    std::uint32_t extraFlags = 0;
    std::uint32_t fdst = none32, skeleton = none32, fragment = none32, flows = 0; // KF8 only.
    std::uint32_t orthographic = none32;    // Dictionary index.
    bool hasExth = false;
    Metadata exth;
};
[[nodiscard]] Header ReadHeader(const Database&, std::size_t base);

// UTF-8 output from CP1252 or UTF-8 input. Invalid sequences and undefined bytes become
// U+FFFD (counted); C0 controls other than tab, LF and CR are removed (counted).
struct CharacterCounts { std::uint64_t replaced = 0, controls = 0; };
[[nodiscard]] std::string ToUtf8(std::string_view raw, std::uint32_t codepage, CharacterCounts&);
void AppendUtf8(std::string& out, std::uint32_t scalar);

// ---- compression.cpp ----
// The complete text of one book part, trailing entries removed.
[[nodiscard]] std::string ReadText(const Database&, const Header&, const Limits&);

// ---- kf8.cpp ----
struct Kf8Text {
    std::vector<std::string> parts;         // One XHTML file each, raw encoding.
    bool reassembled = false;               // false: no skeleton table, the flow is read in order.
    std::uint64_t fragments = 0, relocated = 0, unreferencedBytes = 0, otherFlows = 0;
};
[[nodiscard]] Kf8Text ReassembleKf8(const Database&, const Header&, const std::string& text, const Limits&);

// ---- markup.cpp ----
struct MarkupCounts {
    std::uint64_t images = 0, internalLinks = 0, otherLinks = 0, scripts = 0, vector = 0, math = 0, media = 0;
    std::uint64_t pageBreaks = 0, rules = 0, dictionaryEntries = 0, unknownEntities = 0, malformedTags = 0;
    std::uint64_t nestedTables = 0, spannedCells = 0, formControls = 0, fontHeadings = 0, layoutQuotations = 0;
};
// Feeds UTF-8 markup or plain text into the document model.
class ModelWriter {
public:
    ModelWriter(arken::document::v1::Document& document, const Limits& limits) : document_(document), limits_(limits) {}
    void Markup(std::string_view text);     // One HTML-like stream or XHTML file; all containers close at its end.
    void Plain(std::string_view text);      // PalmDOC text without markup.
    void FlattenLayoutQuotations();         // MOBI 6: quotations used as indentation become paragraphs.
    void Title(const std::string& title);   // Call last: leading level 1 heading unless the book starts with it.
    [[nodiscard]] bool HasContent() const;
    [[nodiscard]] const MarkupCounts& Counts() const noexcept { return counts_; }

private:
    class Parser;
    using Block = arken::document::v1::Block;
    using Run = arken::document::v1::Run;
    void Charge(std::uint64_t bytes);
    void ChargeItems(std::uint64_t items);
    void Append(std::vector<Run>& runs, std::string_view text, bool bold, bool italic, const std::string& link);
    void Push(Block&& block);
    void Rule();
    arken::document::v1::Document& document_;
    const Limits& limits_;
    MarkupCounts counts_;
    std::uint64_t used_ = 0, items_ = 0;
};
// Decodes character references in a short attribute-like string.
[[nodiscard]] std::string DecodeReferences(std::string_view text);
[[nodiscard]] std::string CollapseSpace(std::string_view text);
} // namespace arken::fmt::mobi::detail
