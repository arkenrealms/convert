#include "text.hpp"

namespace arken::fmt::tnef {
void Fail(std::string code, std::string message) { throw Reject{{std::move(code), std::move(message)}}; }

Bytes Reader::take(std::uint64_t count) {
    if (count > remaining()) Fail("truncated", "The message ends inside a field that declares more bytes.");
    const auto part = bytes_.subspan(at_, static_cast<std::size_t>(count));
    at_ += static_cast<std::size_t>(count);
    return part;
}
std::uint64_t Reader::little(std::size_t count) {
    const auto part = take(count);
    std::uint64_t value = 0;
    for (std::size_t i = count; i-- > 0;) value = (value << 8) | std::to_integer<std::uint8_t>(part[i]);
    return value;
}

void AppendUtf8(std::string& out, char32_t c) {
    const auto put = [&](std::uint32_t value) { out.push_back(static_cast<char>(static_cast<unsigned char>(value))); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xc0 | (c >> 6));
        put(0x80 | (c & 0x3f));
    } else if (c < 0x10000) {
        put(0xe0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3f));
        put(0x80 | (c & 0x3f));
    } else {
        put(0xf0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3f));
        put(0x80 | ((c >> 6) & 0x3f));
        put(0x80 | (c & 0x3f));
    }
}
std::size_t Utf8Step(std::string_view text, std::size_t at, char32_t* codePoint) noexcept {
    const auto byte = [&](std::size_t i) { return std::uint32_t(static_cast<unsigned char>(text[i])); };
    const std::uint32_t lead = byte(at);
    if (lead < 0x80) {
        if (codePoint) *codePoint = lead;
        return 1;
    }
    const std::size_t length = lead >= 0xf0 && lead <= 0xf4 ? 4 : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xc2 && lead < 0xe0 ? 2 : 0;
    if (!length || text.size() - at < length) return 0;
    std::uint32_t value = lead & (0xffu >> (length + 1));
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
        value = (value << 6) | (byte(at + i) & 0x3f);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) || value > 0x10ffff
        || (value >= 0xd800 && value < 0xe000))
        return 0;
    if (codePoint) *codePoint = value;
    return length;
}

namespace {
constexpr char32_t replacement = 0xfffd;
void Undecodable(std::string& out, bool lossy, Counts& counts) {
    if (!lossy)
        Fail("invalid_text", "A text field holds bytes that are not valid in its code page; set lossy=true to replace them.");
    AppendUtf8(out, replacement);
    ++counts["characters_replaced"];
}
// Multi-byte pages whose bytes below 0x80 outside a pair are ASCII.
bool AsciiCompatibleMultiByte(std::uint32_t page) {
    switch (page) {
        case 932: case 936: case 949: case 950: case 1361: case 51932: case 51936: case 51949: case 54936: return true;
        default: return false;
    }
}
}

std::string DecodeText(Bytes bytes, std::uint32_t page, bool lossy, Counts& counts) {
    const auto text = AsText(bytes);
    std::string out;
    out.reserve(text.size());
    if (page == 1200) return DecodeUtf16(bytes, lossy, counts);
    if (page == 65001) {
        for (std::size_t at = 0; at < text.size();) {
            if (const auto length = Utf8Step(text, at)) {
                out.append(text, at, length);
                at += length;
            } else {
                Undecodable(out, lossy, counts);
                ++at;
            }
        }
        return out;
    }
    const auto* upper = UpperHalf(page);
    const bool ascii = page == 20127;
    const bool pairs = AsciiCompatibleMultiByte(page);
    const auto unsupported = [&] {
        if (!lossy)
            Fail("unsupported_code_page", "Text in this message uses code page " + std::to_string(page)
                + ", which is not supported; set lossy=true to replace the characters it cannot decode.");
    };
    if (!upper && !ascii && !pairs && !text.empty()) {
        unsupported();
        ++counts["texts_in_unsupported_code_page"];
    }
    for (std::size_t at = 0; at < text.size(); ++at) {
        const auto byte = static_cast<unsigned char>(text[at]);
        if (byte < 0x80) {
            out.push_back(text[at]);
        } else if (upper && upper[byte - 0x80]) {
            AppendUtf8(out, upper[byte - 0x80]);
        } else if (upper || ascii) {
            Undecodable(out, lossy, counts);
        } else {
            unsupported();
            AppendUtf8(out, replacement);
            ++counts["characters_replaced"];
            // The trail byte of a pair may look like ASCII (even '\\'): it belongs to the lead byte.
            const bool single = page == 932 && byte >= 0xa1 && byte <= 0xdf;
            if (pairs && !single && at + 1 < text.size() && static_cast<unsigned char>(text[at + 1]) >= 0x40) ++at;
        }
    }
    return out;
}
std::string DecodeUtf16(Bytes bytes, bool lossy, Counts& counts) {
    std::string out;
    out.reserve(bytes.size());
    const std::size_t units = bytes.size() / 2;
    const auto unit = [&](std::size_t i) {
        return char32_t(std::to_integer<std::uint32_t>(bytes[2 * i]) | (std::to_integer<std::uint32_t>(bytes[2 * i + 1]) << 8));
    };
    for (std::size_t i = 0; i < units; ++i) {
        const auto first = unit(i);
        if (first < 0xd800 || first >= 0xe000) {
            AppendUtf8(out, first);
        } else if (first < 0xdc00 && i + 1 < units && unit(i + 1) >= 0xdc00 && unit(i + 1) < 0xe000) {
            AppendUtf8(out, 0x10000 + ((first - 0xd800) << 10) + (unit(i + 1) - 0xdc00));
            ++i;
        } else {
            Undecodable(out, lossy, counts);
        }
    }
    if (bytes.size() % 2) Undecodable(out, lossy, counts);
    return out;
}
} // namespace arken::fmt::tnef
