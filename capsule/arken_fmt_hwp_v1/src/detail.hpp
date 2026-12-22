#pragma once
#include "arken_fmt_hwp_v1/hwp.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace arken::fmt::hwp::detail {
namespace doc = arken::document::v1;

// Internal control flow: thrown by the parsers, turned into a Result at the API boundary.
struct Stop {
    Error error;
    std::string_view detail;
};
[[noreturn]] inline void Fail(Error error, std::string_view detail = {}) { throw Stop{error, detail}; }

inline std::uint32_t U8(Bytes b, std::size_t at) { return std::to_integer<std::uint32_t>(b[at]); }
inline std::uint32_t U16(Bytes b, std::size_t at) { return U8(b, at) | (U8(b, at + 1) << 8); }
inline std::uint32_t U32(Bytes b, std::size_t at) { return U16(b, at) | (U16(b, at + 2) << 16); }

std::uint32_t Crc32(Bytes) noexcept;

// Raw deflate (no zlib header). `consumed` is the number of input bytes the stream used.
struct Inflated {
    std::vector<std::byte> bytes;
    std::size_t consumed = 0;
};
// Expands at most `limit` bytes: expansion_limit beyond that, corrupt_stream for invalid data.
// `expected`: exact size when known (ZIP), otherwise 0.
Inflated InflateRaw(Bytes input, std::uint64_t limit, std::uint64_t expected);

struct Budget {
    std::uint64_t items = 0, bytes = 0;
    void item(std::uint64_t count) {
        if (count > items) Fail(Error::item_limit);
        items -= count;
    }
    void memory(std::uint64_t count) {
        if (count > bytes) Fail(Error::model_limit);
        bytes -= count;
    }
};
struct Context {
    const Limits& limits;
    Statistics& stats;
    Budget budget;
    std::uint32_t depth = 0;
};
// Nesting of paragraph lists (cells, text boxes, captions).
class Nesting {
public:
    explicit Nesting(Context& context) : context_(context) {
        if (context.depth >= context.limits.maximumDepth) Fail(Error::depth_limit);
        ++context.depth;
    }
    ~Nesting() { --context_.depth; }
    Nesting(const Nesting&) = delete;
    Nesting& operator=(const Nesting&) = delete;

private:
    Context& context_;
};

using Blocks = std::vector<doc::Block>;
// Link target in effect, null for none. Shared, so that nested fields and repeated text never copy or
// compare a long target again.
using Link = std::shared_ptr<const std::string>;
inline Link MakeLink(std::string target) { return target.empty() ? Link() : std::make_shared<const std::string>(std::move(target)); }
enum class Head : std::uint8_t { none, outline, number, bullet };
struct ParagraphKind {
    Head head = Head::none;
    std::uint32_t level = 0; // zero-based
};
// "개요 3" / "Outline 3" -> 3; 0 when the style is not an outline style.
std::uint32_t OutlineStyleLevel(std::string_view name) noexcept;

struct CellContent {
    std::uint64_t row = 0, column = 0;
    std::uint64_t rowSpan = 1, columnSpan = 1;
    Blocks blocks;
};

// Collects one paragraph. Tables split it; text boxes follow it.
class Paragraph {
public:
    Paragraph(Context& context, Blocks& sink, ParagraphKind kind) : context_(context), sink_(sink), kind_(kind) {}
    void text(std::string_view value, bool bold, bool italic, const Link& link);
    void table(std::uint64_t rows, std::uint64_t columns, std::vector<CellContent> cells, Blocks caption, bool captionFirst);
    [[nodiscard]] Blocks& following() noexcept { return following_; }
    void end();

private:
    bool flush();
    Context& context_;
    Blocks& sink_;
    ParagraphKind kind_;
    std::vector<doc::Run> runs_;
    Link lastLink_; // of the last run
    Blocks following_;
    bool produced_ = false;
};

void AppendUtf8(std::string& out, char32_t value);
// UTF-16LE code units; unpaired surrogates become U+FFFD and are counted.
class Utf16Decoder {
public:
    Utf16Decoder(std::string& out, Statistics& stats) : out_(out), stats_(stats) {}
    void unit(std::uint32_t value);
    void flush();

private:
    std::string& out_;
    Statistics& stats_;
    std::uint32_t high_ = 0;
};
std::string DecodeUtf16(Bytes, Statistics&);
// First ';'-terminated field of a hyperlink command with its backslash escapes removed.
std::string LinkTarget(std::string_view command);
void AddAutomaticNumber(Paragraph&, Statistics&, std::uint32_t number, std::string_view prefix, std::string_view suffix,
                        bool plainDigits, bool bold, bool italic, const Link& link);

// ---- HWPX ----
struct ZipEntry {
    std::string_view name;
    std::uint64_t offset = 0, compressed = 0, expanded = 0;
    std::uint32_t crc = 0, method = 0;
};
class Zip {
public:
    Zip(Bytes source, std::uint64_t maximumExpanded);
    [[nodiscard]] const std::vector<ZipEntry>& entries() const noexcept { return entries_; }
    [[nodiscard]] const ZipEntry* find(std::string_view name) const; // fails on duplicates
    [[nodiscard]] std::string read(const ZipEntry&);

private:
    Bytes source_;
    std::uint64_t remaining_;
    std::uint64_t unread_; // source bytes members may still occupy: they do not overlap
    std::vector<ZipEntry> entries_;
    std::unordered_map<std::string_view, std::size_t> index_; // noIndex: several members share the name
    static constexpr std::size_t noIndex = ~std::size_t(0);
};

// Pull parser over one complete UTF-8 document: no DTD, five predefined entities and numeric
// references, matched tags, bounded depth and attributes. Copyable (a cheap bookmark).
class Xml {
public:
    enum class Event : std::uint8_t { start, end, text, eof };
    struct Attribute {
        std::string_view qualified, name, raw;
    };
    Xml(std::string_view document, std::uint64_t& nodes);
    Event next();
    [[nodiscard]] std::string_view name() const noexcept { return name_; } // local name of the start or end tag
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] std::string attribute(std::string_view name) const; // decoded, "" when absent
    [[nodiscard]] std::uint64_t number(std::string_view name, std::uint64_t fallback) const; // malformed -> fallback
    void skip(); // after a start event: through the matching end
    void chargeReplay(const Xml& bookmark); // before reading again what lies between the bookmark and here

private:
    std::string_view doc_;
    std::uint64_t* nodes_;
    std::size_t at_ = 0;
    std::vector<std::string_view> stack_;
    std::vector<Attribute> attributes_;
    std::string_view name_;
    std::string text_;
    bool pendingEnd_ = false, rootSeen_ = false;
};
} // namespace arken::fmt::hwp::detail
