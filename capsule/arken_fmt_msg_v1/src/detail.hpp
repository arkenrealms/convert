#pragma once
#include "arken_fmt_cfb_v1/cfb.hpp"
#include "arken_fmt_msg_v1/msg.hpp"
#include <array>

namespace arken::fmt::msg::detail {
// Thrown inside the capsule and turned into a result at the public functions.
struct Error {
    std::string_view code, message; // string literals
};
// One budget for everything built from a source; charged before the work.
struct Budget {
    std::uint64_t bytes;
    std::uint64_t items;
    void charge(std::uint64_t count) {
        if (count > bytes) throw Error{"model_limit", "The message content is larger than this conversion admits."};
        bytes -= count;
    }
    void item() {
        if (!items) throw Error{"item_limit", "The message holds more recipients, attachments or paragraphs than this conversion admits."};
        --items;
    }
};

// ---- text.cpp ----
inline constexpr std::uint32_t utf8Page = 65001, utf16Page = 1200;
void AppendUtf8(std::string& out, std::uint32_t scalar);
// Bytes in a Windows code page to UTF-8. Undefined codes become U+FFFD and are counted. A page without
// a table is an error only when the bytes are not plain ASCII.
[[nodiscard]] std::string DecodeText(Bytes, std::uint32_t codePage, std::uint64_t& replaced);
[[nodiscard]] bool IsUtf8(Bytes) noexcept;
[[nodiscard]] std::uint32_t CodePageForLocale(std::uint32_t lcid) noexcept;
[[nodiscard]] std::uint32_t CodePageForCharset(std::string_view name) noexcept; // 0 = unknown
[[nodiscard]] std::string DecodeHeaderWords(std::string_view, std::uint64_t& replaced); // RFC 2047
[[nodiscard]] bool SameText(std::string_view, std::string_view) noexcept; // ASCII case-insensitive
[[nodiscard]] bool Blank(std::string_view) noexcept; // only white space (no-break space included)
inline Bytes AsBytes(std::string_view text) noexcept { return std::as_bytes(std::span(text.data(), text.size())); }

using Blocks = std::vector<arken::document::v1::Block>;
struct Dropped {
    std::uint64_t images = 0, hidden = 0, objects = 0, depth = 0;
};
// ---- html.cpp ---- UTF-8 HTML to blocks.
[[nodiscard]] Blocks HtmlToBlocks(std::string_view, Budget&, Dropped&);
[[nodiscard]] std::uint32_t HtmlDeclaredCodePage(Bytes) noexcept; // <meta charset>, 0 = none

// ---- rtf.cpp ----
struct RtfText {
    std::string text; // UTF-8: plain text, or the original HTML when `html`
    bool html = false;
};
[[nodiscard]] std::string Decompress(Bytes, std::uint64_t maximumBytes);
[[nodiscard]] RtfText RtfToText(std::string_view, Budget&, std::uint64_t& replaced, Dropped&);

// ---- compound_writer.cpp ----
struct Node {
    std::string name; // UTF-8
    bool storage = false;
    std::array<std::uint8_t, 16> classId{};
    std::uint32_t stateBits = 0;
    std::uint64_t created = 0, modified = 0;
    std::vector<std::byte> data;           // streams, unless `source` names one to copy
    std::uint32_t source = cfb::noEntry;
    std::vector<std::uint32_t> children;   // storages: indexes into the node list
};
// Version 3 compound file from nodes[0] (the root). `file` resolves Node::source.
[[nodiscard]] std::vector<std::byte> WriteCompound(const std::vector<Node>&, const cfb::File* file, Budget&);
} // namespace arken::fmt::msg::detail
