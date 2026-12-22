#include "text.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::tnef {
namespace {
// The initial dictionary of MS-OXRTFCP 2.1.3.1.
constexpr std::string_view prefix =
    "{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss \\fmodern \\fscript "
    "\\fdecor MS Sans SerifSymbolArialTimes New RomanCourier{\\colortbl\\red0\\green0\\blue0\r\n\\par "
    "\\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx";
static_assert(prefix.size() == 207);

std::uint32_t Crc(Bytes bytes) { // reflected 0xEDB88320, zero start, no final inversion
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
        table[i] = value;
    }
    std::uint32_t crc = 0;
    for (const auto byte : bytes) crc = table[(crc ^ std::to_integer<std::uint32_t>(byte)) & 0xff] ^ (crc >> 8);
    return crc;
}
}

RtfResult DecompressRtf(Bytes source, std::uint64_t maximumOutputBytes) {
    return Guarded<RtfResult>([&](RtfResult& result) {
        Reader header(source);
        if (source.size() < 16) Fail("rtf_truncated", "The compressed RTF body is shorter than its header.");
        const std::uint64_t total = std::uint64_t(header.u32()) + 4; // the size field does not count itself
        const std::uint32_t rawSize = header.u32(), kind = header.u32(), crc = header.u32();
        if (total < 16) Fail("rtf_malformed", "The compressed RTF body declares an impossible size.");
        if (total > source.size()) Fail("rtf_truncated", "The compressed RTF body is shorter than it declares.");
        const auto body = source.subspan(16, static_cast<std::size_t>(total - 16));
        if (rawSize > maximumOutputBytes) Fail("model_limit", "The RTF body expands beyond what this conversion admits.");
        auto& out = result.value;
        if (kind == 0x414c454du) { // "MELA": stored
            if (rawSize > body.size()) Fail("rtf_truncated", "The stored RTF body is shorter than it declares.");
            out.assign(AsText(body.first(rawSize)));
            return;
        }
        if (kind != 0x75465a4cu) Fail("rtf_unsupported", "The RTF body uses an unknown compression type.");
        if (Crc(body) != crc) Fail("rtf_checksum_mismatch", "The compressed RTF body does not match its checksum.");
        // A two-byte reference yields at most 17 bytes, so a larger claim cannot be met.
        if (rawSize > std::uint64_t(body.size()) * 9) Fail("rtf_malformed", "The compressed RTF body declares an impossible size.");
        out.reserve(rawSize);
        std::array<char, 4096> window{};
        std::copy(prefix.begin(), prefix.end(), window.begin());
        std::size_t write = prefix.size(), at = 0;
        const auto emit = [&](char c) {
            if (out.size() >= rawSize) Fail("rtf_malformed", "The compressed RTF body is longer than it declares.");
            out.push_back(c);
            window[write] = c;
            write = (write + 1) % window.size();
        };
        const auto next = [&]() -> std::uint32_t {
            if (at >= body.size()) Fail("rtf_truncated", "The compressed RTF body ends inside a token.");
            return std::to_integer<std::uint32_t>(body[at++]);
        };
        bool ended = false;
        while (!ended && at < body.size()) {
            const auto control = next();
            for (int bit = 0; bit < 8 && !ended; ++bit) {
                if (!((control >> bit) & 1)) {
                    // Some writers stop without the end marker once the text is complete.
                    if (at >= body.size() && out.size() == rawSize) ended = true;
                    else emit(static_cast<char>(static_cast<unsigned char>(next())));
                    continue;
                }
                const auto high = next();
                const auto token = (high << 8) | next();
                std::size_t from = token >> 4;
                if (from == write) {
                    ended = true; // a reference to the write position marks the end
                    break;
                }
                for (std::size_t length = (token & 15) + 2; length > 0; --length) {
                    emit(window[from]);
                    from = (from + 1) % window.size();
                }
            }
        }
        if (out.size() != rawSize) Fail("rtf_malformed", "The compressed RTF body is shorter than it declares.");
    });
}
} // namespace arken::fmt::tnef
