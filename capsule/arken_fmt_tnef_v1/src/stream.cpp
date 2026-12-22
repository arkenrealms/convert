#include "stream.hpp"
#include <algorithm>

namespace arken::fmt::tnef {
namespace {
constexpr std::uint32_t signature = 0x223e9f78;
constexpr std::uint8_t messageLevel = 1, attachmentLevel = 2;
constexpr std::uint16_t multipleFlag = 0x1000;

void Spend(std::uint64_t& itemsLeft) {
    if (!itemsLeft) Fail("item_limit", "The message holds more attributes and properties than this conversion admits.");
    --itemsLeft;
}
// Bytes of a fixed-size value before padding; 0 for variable-size types.
std::size_t FixedSize(std::uint16_t kind) {
    switch (kind) {
        case 0x0002: case 0x000b: return 2;                                       // integer16, boolean
        case 0x0003: case 0x0004: case 0x000a: return 4;                          // integer32, float, error
        case 0x0005: case 0x0006: case 0x0007: case 0x0014: case 0x0040: return 8; // double, currency, time, integer64
        case 0x0048: return 16;                                                   // GUID
        case type::string8: case type::unicode: case type::object: case type::binary: return 0;
        default: break;
    }
    Fail("unsupported_property_type", "The message holds a MAPI property of a type that TNEF does not define.");
}
// A variable-size value and its padding to four bytes. The padding of the very last value may be missing.
Bytes Variable(Reader& in) {
    const std::uint64_t size = in.u32();
    const auto value = in.take(size);
    in.take(std::min<std::uint64_t>((4 - size % 4) % 4, in.remaining()));
    return value;
}
void ReadProperties(Reader& in, PropertyList& list, Counts& counts, std::uint64_t& itemsLeft) {
    const std::uint32_t declared = in.u32();
    for (std::uint32_t i = 0; i < declared; ++i) {
        // Outlook writes some lists one property short of the count it declares.
        if (!in.remaining()) {
            counts["properties_declared_but_absent"] += declared - i;
            return;
        }
        Spend(itemsLeft);
        Property item;
        const auto kind = in.u16();
        item.multiple = (kind & multipleFlag) != 0;
        item.type = static_cast<std::uint16_t>(kind & ~multipleFlag);
        item.id = in.u16();
        item.named = item.id >= 0x8000;
        if (item.named) {
            in.take(16); // property set GUID
            const auto nameKind = in.u32();
            if (nameKind == 0) in.u32();
            else if (nameKind == 1) Variable(in);
            else Fail("malformed_properties", "A named MAPI property has an unknown kind of name.");
        }
        const auto size = FixedSize(item.type);
        std::uint32_t values = 1;
        const bool counted = item.multiple || size == 0;
        if (counted) values = in.u32();
        if (!item.multiple && values > 1) Fail("malformed_properties", "A single-value MAPI property declares several values.");
        // Every value takes at least four bytes (the padding of the last may be missing), so this
        // bounds the loop by the source.
        if (counted && values > (std::uint64_t(in.remaining()) + 3) / 4) Fail("truncated", "A MAPI property declares more values than the message holds.");
        for (std::uint32_t v = 0; v < values; ++v) {
            Bytes value;
            if (size == 0) {
                value = Variable(in);
            } else {
                value = in.take(size);
                if (size == 2) in.take(std::min<std::size_t>(2, in.remaining()));
            }
            if (v == 0) item.value = value;
        }
        list.items.push_back(item);
    }
}
void Set(std::optional<Bytes>& slot, Bytes value, Counts& counts) {
    if (slot) ++counts["repeated_attributes_replaced"];
    slot = value;
}
}

const Property* PropertyList::find(std::uint16_t id, std::uint16_t kind) const noexcept {
    for (auto it = items.rbegin(); it != items.rend(); ++it)
        if (it->id == id && it->type == kind && !it->named && !it->multiple) return &*it;
    return nullptr;
}
std::optional<std::uint32_t> PropertyList::integer(std::uint16_t id) const {
    const auto* item = find(id, type::integer32);
    if (!item) return std::nullopt;
    return Reader(item->value).u32();
}

Message ParseMessage(Bytes source, bool verifyChecksums, std::uint64_t& itemsLeft) {
    Reader in(source);
    if (in.remaining() < 4) Fail("truncated", "The file is too short to be a TNEF message.");
    if (in.u32() != signature) Fail("wrong_signature", "The file is not a TNEF message (winmail.dat).");
    in.u16(); // attach key: only relates the stream to its transport message
    Message message;
    auto& counts = message.counts;
    while (in.remaining()) {
        const auto level = in.peek();
        if (level != messageLevel && level != attachmentLevel) {
            // Transports append line ends or padding after the last attribute.
            const auto rest = in.rest();
            const bool blank = std::all_of(rest.begin(), rest.end(), [](std::byte b) {
                return b == std::byte{0} || b == std::byte{' '} || b == std::byte{'\r'} || b == std::byte{'\n'} || b == std::byte{'\t'};
            });
            if (!blank && rest.size() >= 11) Fail("malformed_stream", "The message holds an attribute with an unknown level.");
            counts["trailing_bytes_ignored"] += rest.size();
            break;
        }
        in.u8();
        const auto id = static_cast<std::uint16_t>(in.u32() & 0xffff); // the upper half repeats the type
        const std::uint32_t size = in.u32();
        const auto data = in.take(size);
        std::uint32_t sum = 0;
        for (const auto byte : data) sum += std::to_integer<std::uint32_t>(byte); // wraps harmlessly: only 16 bits count
        if (!verifyChecksums && in.remaining() < 2) {
            in.take(in.remaining());
            ++counts["checksums_missing"];
        } else if (in.u16() != (sum & 0xffff)) {
            if (verifyChecksums)
                Fail("checksum_mismatch", "An attribute does not match its checksum; set verify_checksums=false to read the message anyway.");
            ++counts["checksum_mismatches"];
        }
        Spend(itemsLeft);
        if (level == messageLevel) {
            switch (id) {
                case 0x9006: // attTnefVersion
                    if (Reader(data).u32() != 0x00010000) Fail("unsupported_version", "The TNEF version of this message is not supported.");
                    break;
                case 0x9007: { // attOemCodepage: primary, then secondary
                    const auto page = Reader(data).u32();
                    if (page) message.codePage = page;
                    message.codePageDeclared = page != 0;
                    break;
                }
                case 0x8004: Set(message.subject, data, counts); break;
                case 0x800c: Set(message.body, data, counts); break;
                case 0x9003: { // attMsgProps
                    Reader list(data);
                    ReadProperties(list, message.properties, counts, itemsLeft);
                    counts["property_bytes_ignored"] += list.remaining();
                    break;
                }
                case 0x9004: { // attRecipTable: one property list for each recipient
                    Reader table(data);
                    const auto rows = table.u32();
                    if (rows > table.remaining() / 4) Fail("truncated", "The recipient table declares more rows than the message holds.");
                    for (std::uint32_t row = 0; row < rows; ++row) {
                        PropertyList recipient;
                        ReadProperties(table, recipient, counts, itemsLeft);
                    }
                    counts["recipients_not_carried"] += rows;
                    break;
                }
                default: ++counts["message_attributes_not_carried"]; break;
            }
            continue;
        }
        if (id == 0x9002) { // attAttachRenddata starts the next attachment
            message.attachments.emplace_back();
            continue;
        }
        if (message.attachments.empty())
            Fail("malformed_stream", "The message holds attachment data before the start of the first attachment.");
        auto& attachment = message.attachments.back();
        switch (id) {
            case 0x800f: Set(attachment.data, data, counts); break;
            case 0x8010: Set(attachment.title, data, counts); break;
            case 0x9001: Set(attachment.transportName, data, counts); break;
            case 0x8013: Set(attachment.modified, data, counts); break;
            case 0x8011: ++counts["attachment_icons_not_carried"]; break;
            case 0x9005: {
                Reader list(data);
                ReadProperties(list, attachment.properties, counts, itemsLeft);
                counts["property_bytes_ignored"] += list.remaining();
                attachment.hasProperties = true;
                break;
            }
            default: ++counts["attachment_attributes_not_carried"]; break;
        }
    }
    return message;
}
} // namespace arken::fmt::tnef
