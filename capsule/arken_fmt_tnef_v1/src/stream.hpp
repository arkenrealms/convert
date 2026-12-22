#pragma once
#include "text.hpp"
#include <optional>

// The TNEF attribute stream and its MAPI property lists as views into the source: nothing here
// copies payload bytes.
namespace arken::fmt::tnef {
namespace type {
inline constexpr std::uint16_t integer32 = 0x0003, object = 0x000d, string8 = 0x001e, unicode = 0x001f,
    systime = 0x0040, binary = 0x0102;
}
namespace property {
inline constexpr std::uint16_t subject = 0x0037, subjectPrefix = 0x003d, conversationTopic = 0x0070,
    normalizedSubject = 0x0e1d, body = 0x1000, rtfCompressed = 0x1009, bodyHtml = 0x1013, displayName = 0x3001,
    lastModified = 0x3008, attachData = 0x3701, attachFilename = 0x3704, attachMethod = 0x3705,
    attachLongFilename = 0x3707, attachMimeTag = 0x370e, internetCodePage = 0x3fde;
}
struct Property {
    std::uint16_t type = 0; // without the multi-value flag
    std::uint16_t id = 0;
    bool named = false, multiple = false;
    Bytes value; // the only value of a single-value property, else the first
};
struct PropertyList {
    std::vector<Property> items;
    // The last unnamed single-value property with this id and type (a repeated one replaces it).
    [[nodiscard]] const Property* find(std::uint16_t id, std::uint16_t type) const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> integer(std::uint16_t id) const;
};
struct Attachment {
    std::optional<Bytes> data, title, transportName, modified;
    PropertyList properties;
    bool hasProperties = false;
};
struct Message {
    std::uint32_t codePage = 1252;
    bool codePageDeclared = false;
    std::optional<Bytes> subject, body;
    PropertyList properties;
    std::vector<Attachment> attachments;
    Counts counts;
};
// `itemsLeft` is the shared budget for attributes and properties; it is reduced as they are read.
[[nodiscard]] Message ParseMessage(Bytes, bool verifyChecksums, std::uint64_t& itemsLeft);
} // namespace arken::fmt::tnef
