#include "detail.hpp"
#include <array>
#include <map>

namespace arken::fmt::comic::detail {
namespace {
constexpr std::uint64_t maximumProfileBytes = 4 * 1024 * 1024;

// The coding tables a scan may refer to. Damage here leaves a page no decoder can show, and the
// data is never decoded in this capsule, so the tables are checked the way a decoder would.
struct Tables {
    std::array<bool, 4> quantisation{}, dc{}, ac{}; // defined and usable
};
bool ReadQuantisation(Bytes b, Tables& tables) {
    for (std::uint64_t p = 0; p < b.size();) {
        const auto head = U8(b, p);
        const std::uint64_t size = 1 + 64ull * (1 + (head >> 4));
        if ((head >> 4) > 1 || (head & 15) > 3 || size > b.size() - p) return false;
        tables.quantisation[head & 15] = true;
        p += size;
    }
    return true;
}
bool ReadHuffman(Bytes b, Tables& tables) {
    for (std::uint64_t p = 0; p < b.size();) {
        if (b.size() - p < 17) return false;
        const auto head = U8(b, p);
        if ((head >> 4) > 1 || (head & 15) > 3) return false;
        std::uint32_t symbols = 0, code = 0;
        bool usable = true;
        for (std::uint32_t length = 1; length <= 16; ++length) {
            const auto count = U8(b, p + length);
            symbols += count;
            code = (code << 1) + count;
            if (count && code >= 1u << length) usable = false; // more codes than fit; all ones is reserved
            code = usable ? code : 0;
        }
        if (symbols > 256 || symbols > b.size() - p - 17) return false;
        const bool ac = (head >> 4) == 1;
        for (std::uint32_t i = 0; !ac && i < symbols; ++i) usable = usable && U8(b, p + 17 + i) <= 15;
        (ac ? tables.ac : tables.dc)[head & 15] = usable;
        p += 17 + symbols;
    }
    return true;
}

}

// Exif orientation (tag 0x0112) of the first image directory; 1 when absent or unusable.
std::uint32_t ExifOrientation(Bytes exif) {
    if (exif.size() < 14) return 1;
    const bool little = StartsWith(exif, "II*"), big = StartsWith(exif, std::string_view("MM\0*", 4));
    if (!little && !big) return 1;
    const auto u16 = [&](std::uint64_t p) { return little ? Le16(exif, p) : Be16(exif, p); };
    const std::uint64_t directory = little ? Le32(exif, 4) : Be32(exif, 4);
    if (directory > exif.size() - 2) return 1;
    const auto count = u16(directory);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto entry = directory + 2 + std::uint64_t(i) * 12;
        if (entry + 12 > exif.size()) return 1;
        if (u16(entry) != 0x0112) continue;
        const auto value = u16(entry + 8);
        return u16(entry + 2) == 3 && value >= 1 && value <= 8 ? value : 1;
    }
    return 1;
}
namespace {
bool ProfileFits(Bytes profile, std::uint32_t components) {
    if (profile.size() < 132 || profile.size() > maximumProfileBytes || Be32(profile, 0) != profile.size() || !StartsWith(profile, "acsp", 36)) return false;
    return StartsWith(profile, components == 1 ? "GRAY" : components == 3 ? "RGB " : "CMYK", 16);
}
}

Jpeg ParseJpeg(Bytes b) {
    const auto bad = [](const char* reason) { Fail("invalid_jpeg", reason); };
    const auto unsupported = [](const char* reason) { Fail("unsupported_jpeg", reason); };
    if (!StartsWith(b, "\xff\xd8")) bad("it does not start as a JPEG");
    Jpeg jpeg;
    bool frame = false, progressive = false, jfif = false, exif = false, quantisation = false, huffman = false, profileSeen = false;
    Tables tables;
    std::array<std::uint32_t, 4> ids{}, blocks{}, quantiser{};
    std::uint32_t scanned = 0; // one bit per frame component
    std::map<std::uint32_t, Bytes> profileParts;
    std::uint32_t profileCount = 0;
    std::uint64_t p = 2;
    for (;;) {
        if (p >= b.size()) bad("its data ends before the end-of-image marker");
        if (U8(b, p) != 0xff) bad("a marker is missing");
        while (p < b.size() && U8(b, p) == 0xff) ++p;
        if (p >= b.size()) bad("its data ends before the end-of-image marker");
        const auto marker = U8(b, p++);
        if (marker == 0xd9) break;
        if (marker == 0x01) continue; // TEM stands alone
        if (marker < 0xc0 || (marker >= 0xd0 && marker <= 0xd8)) bad("a marker is out of place");
        if (b.size() - p < 2) bad("a segment is truncated");
        const std::uint64_t length = Be16(b, p);
        if (length < 2 || length > b.size() - p) bad("a segment is truncated");
        const auto segment = b.subspan(static_cast<std::size_t>(p + 2), static_cast<std::size_t>(length - 2));
        p += length;
        if (marker == 0xdb) {
            if (!ReadQuantisation(segment, tables)) bad("a quantisation table is damaged");
            quantisation = true;
        } else if (marker == 0xc4) {
            if (!ReadHuffman(segment, tables)) bad("a Huffman table is damaged");
            huffman = true;
        } else if (marker == 0xcc) {
            unsupported("it uses arithmetic coding");
        } else if (marker == 0xdc) {
            unsupported("it defines its height after the scan");
        } else if (marker == 0xe0) {
            jfif = jfif || StartsWith(segment, std::string_view("JFIF\0", 5));
        } else if (marker == 0xe1) {
            if (!exif && StartsWith(segment, std::string_view("Exif\0\0", 6))) {
                exif = true;
                jpeg.orientation = ExifOrientation(segment.subspan(6));
            }
        } else if (marker == 0xe2) {
            if (StartsWith(segment, std::string_view("ICC_PROFILE\0", 12)) && segment.size() >= 14) {
                profileSeen = true;
                const std::uint32_t part = U8(segment, 12), count = U8(segment, 13);
                // Any inconsistency leaves an incomplete set, which is ignored and reported.
                if (profileCount == 0) profileCount = count;
                if (part == 0 || part > count || count != profileCount || !profileParts.emplace(part, segment.subspan(14)).second) profileCount = 256;
            }
        } else if (marker == 0xee) {
            jpeg.adobe = jpeg.adobe || (segment.size() >= 12 && StartsWith(segment, "Adobe"));
        } else if (marker >= 0xc0 && marker <= 0xcf) { // SOFn (DHT, JPG and DAC are handled above or below)
            if (marker == 0xc8 || marker > 0xc2) unsupported("it is a lossless, hierarchical or arithmetic-coded JPEG");
            if (frame) bad("it holds two frames");
            if (segment.size() < 6) bad("its frame header is truncated");
            if (U8(segment, 0) != 8) unsupported("its samples are not 8 bits deep");
            jpeg.height = Be16(segment, 1);
            jpeg.width = Be16(segment, 3);
            jpeg.components = U8(segment, 5);
            if (!jpeg.width) bad("its width is zero");
            if (!jpeg.height) unsupported("it defines its height after the scan");
            if (jpeg.components != 1 && jpeg.components != 3 && jpeg.components != 4) unsupported("it does not have 1, 3 or 4 components");
            if (segment.size() != 6 + jpeg.components * 3) bad("its frame header is inconsistent");
            for (std::uint32_t i = 0; i < jpeg.components; ++i) {
                ids[i] = U8(segment, 6 + i * 3);
                const auto sampling = U8(segment, 7 + i * 3);
                if ((sampling >> 4) < 1 || (sampling >> 4) > 4 || (sampling & 15) < 1 || (sampling & 15) > 4 || U8(segment, 8 + i * 3) > 3)
                    bad("its frame header is inconsistent");
                blocks[i] = std::uint32_t(sampling >> 4) * (sampling & 15u);
                quantiser[i] = U8(segment, 8 + i * 3);
                for (std::uint32_t k = 0; k < i; ++k)
                    if (ids[k] == ids[i]) bad("its frame header is inconsistent");
            }
            frame = true;
            progressive = marker == 0xc2;
        } else if (marker == 0xda) {
            if (!frame) bad("a scan precedes its frame header");
            if (!quantisation || !huffman) bad("its coding tables are missing");
            const std::uint32_t count = segment.empty() ? 0 : U8(segment, 0);
            if (count < 1 || count > jpeg.components || segment.size() != 4 + count * 2) bad("a scan header is inconsistent");
            // Spectral band and bit position; sequential decoders ignore them.
            const std::uint32_t first = U8(segment, 1 + count * 2), last = U8(segment, 2 + count * 2), high = U8(segment, 3 + count * 2) >> 4,
                low = U8(segment, 3 + count * 2) & 15u;
            if (progressive && ((first == 0 ? last != 0 : first > last || last > 63 || count != 1) || (high && low + 1 != high) || low > 13))
                bad("a scan header is inconsistent");
            const bool needsDc = !progressive || (first == 0 && high == 0), needsAc = !progressive || first != 0;
            std::uint32_t inScan = 0, unit = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                std::uint32_t match = 0;
                while (match < jpeg.components && ids[match] != U8(segment, 1 + i * 2)) ++match;
                if (match == jpeg.components) bad("a scan names an unknown component");
                if (inScan >> match & 1u) bad("a scan names a component twice");
                inScan |= 1u << match;
                unit += blocks[match];
                const std::uint32_t selector = U8(segment, 2 + i * 2), dc = selector >> 4, ac = selector & 15u;
                if (!tables.quantisation[quantiser[match]] || (needsDc && (dc > 3 || !tables.dc[dc])) || (needsAc && (ac > 3 || !tables.ac[ac])))
                    bad("a scan uses a coding table that is missing or damaged");
            }
            if (count > 1 && unit > 10) bad("a scan interleaves too many blocks");
            scanned |= inScan;
            // Entropy-coded data runs to the next marker that is neither stuffing nor a restart.
            const auto start = p;
            for (;;) {
                while (p < b.size() && U8(b, p) != 0xff) ++p;
                if (b.size() - p < 2) bad("its data ends before the end-of-image marker");
                const auto next = U8(b, p + 1);
                if (next == 0xff) ++p; // fill byte
                else if (next == 0x00 || (next >= 0xd0 && next <= 0xd7)) p += 2;
                else break;
            }
            if (p == start) bad("a scan is empty");
        }
    }
    if (!frame) bad("it has no frame header");
    if (scanned != (1u << jpeg.components) - 1) bad("a component has no scan");
    jpeg.untaggedRgb = jpeg.components == 3 && !jfif && !jpeg.adobe && ids[0] == 'R' && ids[1] == 'G' && ids[2] == 'B';
    if (profileSeen) {
        if (profileParts.size() == profileCount)
            for (const auto& [part, bytes] : profileParts) jpeg.profile.insert(jpeg.profile.end(), bytes.begin(), bytes.end());
        if (!ProfileFits(jpeg.profile, jpeg.components)) {
            jpeg.profile.clear();
            jpeg.profileIgnored = true;
        }
    }
    return jpeg;
}
} // namespace arken::fmt::comic::detail
