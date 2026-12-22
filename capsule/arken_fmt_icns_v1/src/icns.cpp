#include "arken_fmt_icns_v1/icns.hpp"
#include "arken_image_codecs_v1/encode.hpp"
#include <algorithm>
#include <array>
#include <new>

namespace arken::fmt::icns {
namespace {
using Bytes = std::span<const std::byte>;
namespace image = arken::image::v1;

constexpr std::uint32_t Tag(const char (&text)[5]) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(text[i]);
    return value;
}
std::uint8_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint8_t>(b[p]); }
std::uint32_t Be32(Bytes b, std::size_t p) {
    return (std::uint32_t(U8(b, p)) << 24) | (std::uint32_t(U8(b, p + 1)) << 16) | (std::uint32_t(U8(b, p + 2)) << 8) | U8(b, p + 3);
}
void PutBe32(std::vector<std::byte>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::byte((v >> shift) & 0xff));
}

// What a type may hold. `modern` types carry PNG, JPEG 2000 or ARGB; the others one raw coding.
enum class Kind : std::uint8_t { modern, modernOrRgb, rgb, indexed8, indexed4, mono, monoMask, mask8, metadata, nested };
struct TypeRow {
    std::uint32_t type;
    Kind kind;
    std::uint16_t width, height;
};
constexpr TypeRow typeTable[] = {
    {Tag("ic04"), Kind::modern, 16, 16}, {Tag("ic05"), Kind::modern, 32, 32}, {Tag("icsb"), Kind::modern, 18, 18},
    {Tag("icsB"), Kind::modern, 36, 36}, {Tag("sb24"), Kind::modern, 24, 24}, {Tag("SB24"), Kind::modern, 48, 48},
    {Tag("icp4"), Kind::modernOrRgb, 16, 16}, {Tag("icp5"), Kind::modernOrRgb, 32, 32}, {Tag("icp6"), Kind::modern, 64, 64},
    {Tag("ic07"), Kind::modern, 128, 128}, {Tag("ic08"), Kind::modern, 256, 256}, {Tag("ic09"), Kind::modern, 512, 512},
    {Tag("ic10"), Kind::modern, 1024, 1024}, {Tag("ic11"), Kind::modern, 32, 32}, {Tag("ic12"), Kind::modern, 64, 64},
    {Tag("ic13"), Kind::modern, 256, 256}, {Tag("ic14"), Kind::modern, 512, 512},
    {Tag("is32"), Kind::rgb, 16, 16}, {Tag("il32"), Kind::rgb, 32, 32}, {Tag("ih32"), Kind::rgb, 48, 48}, {Tag("it32"), Kind::rgb, 128, 128},
    {Tag("s8mk"), Kind::mask8, 16, 16}, {Tag("l8mk"), Kind::mask8, 32, 32}, {Tag("h8mk"), Kind::mask8, 48, 48}, {Tag("t8mk"), Kind::mask8, 128, 128},
    {Tag("ICON"), Kind::mono, 32, 32}, {Tag("ICN#"), Kind::monoMask, 32, 32}, {Tag("icm#"), Kind::monoMask, 16, 12},
    {Tag("ics#"), Kind::monoMask, 16, 16}, {Tag("ich#"), Kind::monoMask, 48, 48},
    {Tag("icm4"), Kind::indexed4, 16, 12}, {Tag("ics4"), Kind::indexed4, 16, 16}, {Tag("icl4"), Kind::indexed4, 32, 32}, {Tag("ich4"), Kind::indexed4, 48, 48},
    {Tag("icm8"), Kind::indexed8, 16, 12}, {Tag("ics8"), Kind::indexed8, 16, 16}, {Tag("icl8"), Kind::indexed8, 32, 32}, {Tag("ich8"), Kind::indexed8, 48, 48},
    {Tag("TOC "), Kind::metadata, 0, 0}, {Tag("icnV"), Kind::metadata, 0, 0}, {Tag("name"), Kind::metadata, 0, 0}, {Tag("info"), Kind::metadata, 0, 0},
    // Whole icon families for other appearances: template, selected, dark.
    {Tag("sbtp"), Kind::nested, 0, 0}, {Tag("slct"), Kind::nested, 0, 0}, {0xfdd92fa8u, Kind::nested, 0, 0},
};
const TypeRow* FindType(std::uint32_t type) {
    for (const auto& row : typeTable)
        if (row.type == type) return &row;
    return nullptr;
}

// Classic Macintosh system palettes ('clut' 4 and 8).
constexpr std::array<std::array<std::uint8_t, 3>, 16> palette16 = {{
    {0xff, 0xff, 0xff}, {0xfc, 0xf3, 0x05}, {0xff, 0x64, 0x02}, {0xdd, 0x08, 0x06}, {0xf2, 0x08, 0x84}, {0x46, 0x00, 0xa5},
    {0x00, 0x00, 0xd4}, {0x02, 0xab, 0xea}, {0x1f, 0xb7, 0x14}, {0x00, 0x64, 0x11}, {0x56, 0x2c, 0x05}, {0x90, 0x71, 0x3a},
    {0xc0, 0xc0, 0xc0}, {0x80, 0x80, 0x80}, {0x40, 0x40, 0x40}, {0x00, 0x00, 0x00}}};
// 215 entries of the 6x6x6 cube from white downwards (without black), then ten-step red,
// green, blue and grey ramps of the values the cube lacks, then black.
constexpr std::array<std::array<std::uint8_t, 3>, 256> MakePalette256() {
    std::array<std::array<std::uint8_t, 3>, 256> table{};
    for (unsigned i = 0; i < 215; ++i)
        table[i] = {static_cast<std::uint8_t>(255 - 51 * (i / 36)), static_cast<std::uint8_t>(255 - 51 * (i / 6 % 6)),
                    static_cast<std::uint8_t>(255 - 51 * (i % 6))};
    constexpr std::uint8_t ramp[] = {0xee, 0xdd, 0xbb, 0xaa, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11};
    for (unsigned i = 0; i < 10; ++i) {
        table[215 + i][0] = ramp[i];
        table[225 + i][1] = ramp[i];
        table[235 + i][2] = ramp[i];
        table[245 + i] = {ramp[i], ramp[i], ramp[i]};
    }
    return table;
}
constexpr auto palette256 = MakePalette256();

constexpr std::uint8_t pngSignature[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
bool StartsWith(Bytes b, std::span<const std::uint8_t> prefix) {
    if (b.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (U8(b, i) != prefix[i]) return false;
    return true;
}
bool IsJpeg2000(Bytes b) {
    constexpr std::uint8_t box[] = {0, 0, 0, 12, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a};
    constexpr std::uint8_t codestream[] = {0xff, 0x4f, 0xff, 0x51}, bare[] = {0x0d, 0x0a, 0x87, 0x0a};
    return StartsWith(b, box) || StartsWith(b, codestream) || StartsWith(b, bare);
}
Element Classify(Bytes payload, std::uint32_t type, std::uint32_t offset) {
    Element element;
    element.type = type; element.offset = offset; element.length = static_cast<std::uint32_t>(payload.size());
    const auto* row = FindType(type);
    if (!row) return element;
    element.width = row->width; element.height = row->height;
    element.role = Role::rendition;
    switch (row->kind) {
        case Kind::metadata: element.role = Role::metadata; break;
        case Kind::nested: element.role = Role::nestedFamily; break;
        case Kind::mask8: element.role = Role::mask; break;
        case Kind::rgb: element.coding = Coding::rgb; break;
        case Kind::indexed8: element.coding = Coding::indexed8; break;
        case Kind::indexed4: element.coding = Coding::indexed4; break;
        case Kind::mono: case Kind::monoMask: element.coding = Coding::mono; break;
        case Kind::modern: case Kind::modernOrRgb: {
            constexpr std::uint8_t argb[] = {'A', 'R', 'G', 'B'};
            if (StartsWith(payload, pngSignature)) {
                element.coding = Coding::png;
                if (payload.size() >= 24) { // IHDR is validated by the decoder; here it only ranks the element
                    element.width = Be32(payload, 16); element.height = Be32(payload, 20);
                    element.sizeMismatch = element.width != row->width || element.height != row->height;
                }
            } else if (IsJpeg2000(payload)) element.coding = Coding::jpeg2000;
            else if (StartsWith(payload, argb)) element.coding = Coding::argb;
            else element.coding = row->kind == Kind::modernOrRgb ? Coding::rgb : Coding::unknown;
            break;
        }
    }
    return element;
}

// Expands run-length bytes into exactly `target.size()` bytes. A control byte below 128 is
// followed by that many plus one literals; from 128 up, by one byte repeated value-125 times.
// Returns the source bytes used, or nullopt when the data ends early or a run overshoots.
std::optional<std::size_t> Expand(Bytes source, std::span<std::uint8_t> target) {
    std::size_t in = 0, out = 0;
    while (out < target.size()) {
        if (in >= source.size()) return std::nullopt;
        const unsigned control = U8(source, in++);
        const std::size_t count = control < 128 ? control + 1u : control - 125u;
        if (count > target.size() - out) return std::nullopt;
        if (control < 128) {
            if (count > source.size() - in) return std::nullopt;
            for (std::size_t i = 0; i < count; ++i) target[out++] = U8(source, in++);
        } else {
            if (in >= source.size()) return std::nullopt;
            const auto value = U8(source, in++);
            for (std::size_t i = 0; i < count; ++i) target[out++] = value;
        }
    }
    return in;
}
void CopyPlanes(std::span<const std::uint8_t> planes, std::size_t pixels, std::span<const unsigned> channels, std::vector<std::uint8_t>& rgba) {
    for (std::size_t c = 0; c < channels.size(); ++c)
        for (std::size_t i = 0; i < pixels; ++i) rgba[i * 4 + channels[c]] = planes[c * pixels + i];
}
// 24-bit colour: three run-length planes, or interleaved RGB when it is exactly that long.
// it32 starts with four zero bytes; some writers add them to other types, some omit them.
Error DecodeRgb(Bytes payload, bool prefixExpected, std::size_t pixels, std::vector<std::uint8_t>& rgba, std::uint64_t& ignored) {
    std::vector<std::uint8_t> planes(pixels * 3);
    const bool zeros = payload.size() >= 4 && Be32(payload, 0) == 0;
    // Preferred reading first; a reading that uses every byte wins over one that does not.
    std::array<std::size_t, 2> starts{0, 0};
    std::size_t count = 1;
    if (zeros) { starts = prefixExpected ? std::array<std::size_t, 2>{4, 0} : std::array<std::size_t, 2>{0, 4}; count = 2; }
    std::optional<std::size_t> loose;
    std::size_t looseUsed = 0;
    constexpr unsigned channels[] = {0, 1, 2};
    for (std::size_t i = 0; i < count; ++i) {
        const auto used = Expand(payload.subspan(starts[i]), planes);
        if (!used) continue;
        if (starts[i] + *used == payload.size()) { CopyPlanes(planes, pixels, channels, rgba); return Error::none; }
        if (!loose) { loose = starts[i]; looseUsed = *used; }
    }
    for (const auto start : {std::size_t(0), std::size_t(4)}) {
        if (start && !zeros) continue;
        if (payload.size() - start != pixels * 3) continue;
        for (std::size_t i = 0; i < pixels; ++i)
            for (std::size_t c = 0; c < 3; ++c) rgba[i * 4 + c] = U8(payload, start + i * 3 + c);
        return Error::none;
    }
    if (!loose) return Error::invalid_element;
    if (!Expand(payload.subspan(*loose), planes)) return Error::invalid_element;
    CopyPlanes(planes, pixels, channels, rgba);
    ignored = payload.size() - *loose - looseUsed;
    return Error::none;
}

const Element* FindElement(const Directory& directory, std::uint32_t type) {
    if (type)
        for (const auto& element : directory.elements)
            if (element.type == type) return &element;
    return nullptr;
}
struct MaskTypes { std::uint32_t eight, one; };
MaskTypes MasksFor(std::uint32_t width, std::uint32_t height) {
    if (width == 16 && height == 12) return {0, Tag("icm#")};
    if (width == 16) return {Tag("s8mk"), Tag("ics#")};
    if (width == 32) return {Tag("l8mk"), Tag("ICN#")};
    if (width == 48) return {Tag("h8mk"), Tag("ich#")};
    return {Tag("t8mk"), 0};
}
bool Bit(Bytes b, std::size_t base, std::size_t pixel) { return (U8(b, base + pixel / 8) >> (7 - pixel % 8)) & 1u; }
// Alpha from the companion mask of the same size: 24-bit icons prefer the 8-bit mask, older
// ones the 1-bit mask they were drawn for. Without either the icon is opaque (already set).
// A mask that is present but too short is damage, not absence.
Error ApplyMask(Bytes source, const Element& element, bool preferEight, DecodeResult& result) {
    const std::size_t pixels = std::size_t(element.width) * element.height;
    const auto masks = MasksFor(element.width, element.height);
    const auto* eight = FindElement(result.directory, masks.eight);
    const auto* one = FindElement(result.directory, masks.one);
    auto& rgba = result.image.rgba8;
    if (eight && (preferEight || !one)) {
        if (eight->length < pixels) return Error::invalid_element;
        for (std::size_t i = 0; i < pixels; ++i) rgba[i * 4 + 3] = U8(source, eight->offset + i);
        result.maskType = masks.eight;
    } else if (one) {
        if (one->length < pixels / 4) return Error::invalid_element;
        for (std::size_t i = 0; i < pixels; ++i) rgba[i * 4 + 3] = Bit(source, one->offset + pixels / 8, i) ? 255 : 0;
        result.maskType = masks.one;
    }
    return Error::none;
}

Error PngError(image::DecodeError error) {
    switch (error) {
        case image::DecodeError::unsupported_content: case image::DecodeError::unsupported_compression:
        case image::DecodeError::unsupported_alpha_depth: return Error::unsupported_png;
        case image::DecodeError::resource_limit: case image::DecodeError::input_too_large: return Error::dimension_limit;
        case image::DecodeError::allocation_failed: return Error::allocation_failed;
        default: return Error::invalid_png;
    }
}
// Bytes up to and including IEND, so that padding inside an element is not mistaken for a
// damaged PNG. The full payload when no IEND is found (the decoder then rejects it).
std::size_t PngExtent(Bytes payload) {
    std::size_t at = 8;
    while (payload.size() - at >= 12) {
        const auto count = Be32(payload, at), kind = Be32(payload, at + 4);
        if (count > payload.size() - at - 12) break;
        at += std::size_t(count) + 12;
        if (kind == Tag("IEND")) return at;
    }
    return payload.size();
}
std::uint32_t Crc32(Bytes bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint8_t>(b);
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
// Current Apple tools label PNG elements with a cICP chunk (usually Display P3) next to an
// equivalent iCCP profile; the PNG decoder does not read cICP. cICP takes precedence over
// every other colour chunk, so for the two combinations icons use, sRGB (1/13/0, full range)
// and Display P3 (12/13/0, full range), the PNG is rewritten with the same meaning in terms
// the decoder knows: no colour chunk, or the P3 chromaticities with the sRGB curve.
// nullopt leaves the PNG as it is: no cICP, or one that the decoder then rejects.
std::optional<std::vector<std::byte>> ReplaceCicp(Bytes png) {
    unsigned primaries = 0, found = 0;
    const auto next = [&](std::size_t at) { return at + 12 + Be32(png, at); };
    const auto whole = [&](std::size_t at) { return at < png.size() && png.size() - at >= 12 && Be32(png, at) <= png.size() - at - 12; };
    for (std::size_t at = 8; whole(at) && Be32(png, at + 4) != Tag("IDAT"); at = next(at)) {
        if (Be32(png, at + 4) != Tag("cICP")) continue;
        if (++found > 1 || Be32(png, at) != 4) return std::nullopt;
        primaries = U8(png, at + 8);
        if ((primaries != 1 && primaries != 12) || U8(png, at + 9) != 13 || U8(png, at + 10) != 0 || U8(png, at + 11) != 1) return std::nullopt;
    }
    if (!found) return std::nullopt;
    std::vector<std::byte> out(png.begin(), png.begin() + 8);
    out.reserve(png.size() + 44);
    std::size_t at = 8;
    for (bool data = false; whole(at); at = next(at)) {
        const auto kind = Be32(png, at + 4);
        const auto chunk = png.subspan(at, next(at) - at);
        data = data || kind == Tag("IDAT");
        if (!data && (kind == Tag("cICP") || kind == Tag("iCCP") || kind == Tag("sRGB") || kind == Tag("gAMA") || kind == Tag("cHRM"))) {
            if (Crc32(chunk.subspan(4, chunk.size() - 8)) != Be32(chunk, chunk.size() - 4)) return std::nullopt;
            continue;
        }
        out.insert(out.end(), chunk.begin(), chunk.end());
        // Only behind the leading IHDR: repeated ones (the decoder rejects them) must not grow the copy.
        if (chunk.data() != png.data() + 8 || kind != Tag("IHDR") || primaries != 12) continue;
        PutBe32(out, 32);
        const auto start = out.size();
        PutBe32(out, Tag("cHRM"));
        for (const auto value : {31270u, 32900u, 68000u, 32000u, 26500u, 69000u, 15000u, 6000u}) PutBe32(out, value);
        PutBe32(out, Crc32(Bytes(out).subspan(start)));
    }
    out.insert(out.end(), png.begin() + static_cast<std::ptrdiff_t>(at), png.end()); // a damaged tail stays damaged
    return out;
}
struct SizeRow { std::uint32_t side, type; };
// The types Apple's own tools and Pillow use for a lone PNG of that many pixels.
constexpr SizeRow outputTypes[] = {{16, Tag("icp4")}, {32, Tag("ic11")}, {64, Tag("ic12")}, {128, Tag("ic07")},
    {256, Tag("ic08")}, {512, Tag("ic09")}, {1024, Tag("ic10")}};

Directory Read(Bytes source, const Limits& limits) {
    Directory directory;
    const auto fail = [&](Error error) { directory = {}; directory.error = error; return directory; };
    if (source.size() > limits.maximumSourceBytes || source.size() > 0xffffffffull) return fail(Error::source_limit);
    if (source.size() < 4) return fail(Error::truncated);
    if (Be32(source, 0) != Tag("icns")) return fail(Error::wrong_magic);
    if (source.size() < 8) return fail(Error::truncated);
    const std::uint32_t declared = Be32(source, 4);
    if (declared < 8) return fail(Error::invalid_header);
    if (declared > source.size()) return fail(Error::truncated);
    directory.trailingBytes = source.size() - declared;
    for (std::uint32_t at = 8; at < declared;) {
        if (declared - at < 8) return fail(Error::invalid_element);
        const std::uint32_t type = Be32(source, at), length = Be32(source, at + 4);
        if (length < 8 || length > declared - at) return fail(Error::invalid_element);
        if (directory.elements.size() >= limits.maximumElements) return fail(Error::element_limit);
        directory.elements.push_back(Classify(source.subspan(at + 8, length - 8), type, at + 8));
        if (directory.elements.back().role == Role::rendition)
            directory.renditions.push_back(static_cast<std::uint32_t>(directory.elements.size() - 1));
        at += length;
    }
    std::stable_sort(directory.renditions.begin(), directory.renditions.end(), [&](std::uint32_t a, std::uint32_t b) {
        const auto& left = directory.elements[a];
        const auto& right = directory.elements[b];
        const auto leftArea = std::uint64_t(left.width) * left.height, rightArea = std::uint64_t(right.width) * right.height;
        return leftArea != rightArea ? leftArea > rightArea : left.coding < right.coding;
    });
    return directory;
}

Error DecodeElement(Bytes source, const Element& element, const Limits& limits, DecodeResult& result) {
    const auto payload = source.subspan(element.offset, element.length);
    auto& out = result.image;
    if (element.coding == Coding::jpeg2000) return Error::unsupported_variant;
    if (element.coding == Coding::unknown || element.coding == Coding::none) return Error::unsupported_payload;
    const std::uint64_t pixels = std::uint64_t(element.width) * element.height;
    if (element.coding == Coding::png) {
        if (element.length < 24) return Error::invalid_png;
        if (!pixels) return Error::invalid_png;
        if (element.width > limits.maximumDimension || element.height > limits.maximumDimension || pixels > limits.maximumPixels) return Error::dimension_limit;
        if (pixels > limits.maximumModelBytes / 4) return Error::model_limit;
        const auto extent = PngExtent(payload);
        image::DecodeOptions options;
        options.maximumPixels = limits.maximumPixels;
        options.maximumDimension = limits.maximumDimension;
        options.allowPng16BitRenderingDerivative = true;
        const auto rewritten = ReplaceCicp(payload.first(extent));
        const Bytes png = rewritten ? Bytes(*rewritten) : payload.first(extent);
        options.maximumSourceBytes = png.size();
        auto decoded = image::DecodeRasterImage(image::Format::png, png, options);
        if (!decoded) { result.detail = image::ErrorMessage(decoded.issue.code); return PngError(decoded.issue.code); }
        out = std::move(decoded.image);
        result.ignoredPayloadBytes = payload.size() - extent;
        result.cicpApplied = rewritten.has_value();
        return Error::none;
    }
    // Everything below has the small fixed size of its type (at most 128 x 128).
    if (pixels > limits.maximumModelBytes / 4) return Error::model_limit;
    const auto count = static_cast<std::size_t>(pixels);
    out.width = element.width; out.height = element.height;
    out.rgba8.assign(count * 4, 255);
    const auto exact = [&](std::size_t bytes) {
        if (payload.size() < bytes) return false;
        result.ignoredPayloadBytes = payload.size() - bytes;
        return true;
    };
    switch (element.coding) {
        case Coding::argb: {
            std::vector<std::uint8_t> planes(count * 4);
            const auto used = Expand(payload.subspan(4), planes);
            if (!used) return Error::invalid_element;
            constexpr unsigned channels[] = {3, 0, 1, 2};
            CopyPlanes(planes, count, channels, out.rgba8);
            result.ignoredPayloadBytes = payload.size() - 4 - *used;
            return Error::none;
        }
        case Coding::rgb:
            if (const auto error = DecodeRgb(payload, element.type == Tag("it32"), count, out.rgba8, result.ignoredPayloadBytes); error != Error::none) return error;
            return ApplyMask(source, element, true, result);
        case Coding::indexed8:
            if (!exact(count)) return Error::invalid_element;
            for (std::size_t i = 0; i < count; ++i) std::copy_n(palette256[U8(payload, i)].begin(), 3, out.rgba8.begin() + static_cast<std::ptrdiff_t>(i * 4));
            return ApplyMask(source, element, false, result);
        case Coding::indexed4:
            if (!exact(count / 2)) return Error::invalid_element;
            for (std::size_t i = 0; i < count; ++i) {
                const unsigned pair = U8(payload, i / 2);
                std::copy_n(palette16[i % 2 ? pair & 15u : pair >> 4].begin(), 3, out.rgba8.begin() + static_cast<std::ptrdiff_t>(i * 4));
            }
            return ApplyMask(source, element, false, result);
        case Coding::mono: {
            // A set bit is black. All but ICON carry their 1-bit mask as a second bitmap.
            const bool masked = element.type != Tag("ICON");
            if (!exact(count / (masked ? 4 : 8))) return Error::invalid_element;
            for (std::size_t i = 0; i < count; ++i) {
                if (Bit(payload, 0, i)) std::fill_n(out.rgba8.begin() + static_cast<std::ptrdiff_t>(i * 4), 3, std::uint8_t(0));
                if (masked && !Bit(payload, count / 8, i)) out.rgba8[i * 4 + 3] = 0;
            }
            if (masked) result.maskType = element.type;
            return Error::none;
        }
        default: return Error::unsupported_payload;
    }
}
} // namespace

Directory ReadDirectory(Bytes source, const Limits& limits) noexcept {
    try { return Read(source, limits); }
    catch (const std::bad_alloc&) { Directory failed; failed.error = Error::allocation_failed; return failed; }
}

DecodeResult Decode(Bytes source, std::optional<std::uint32_t> rendition, const Limits& limits) noexcept {
    const auto fail = [](Error error, std::string_view detail = {}) {
        DecodeResult failed;
        failed.error = error; failed.detail = detail;
        return failed;
    };
    try {
        DecodeResult result;
        result.directory = Read(source, limits);
        if (!result.directory) return fail(result.directory.error);
        const auto& order = result.directory.renditions;
        if (order.empty()) return fail(Error::no_rendition);
        if (rendition) {
            if (*rendition >= order.size()) return fail(Error::rendition_out_of_range);
            result.selected = *rendition;
        } else {
            while (result.selected < order.size() && result.directory.elements[order[result.selected]].coding == Coding::jpeg2000) ++result.selected;
            if (result.selected == order.size()) return fail(Error::unsupported_variant);
            result.jpeg2000Skipped = result.selected;
        }
        const auto error = DecodeElement(source, result.directory.elements[order[result.selected]], limits, result);
        if (error != Error::none) return fail(error, result.detail);
        result.image.frameCount = static_cast<std::uint32_t>(order.size());
        return result;
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
}

EncodeResult Encode(const image::Image& source, const Limits& limits) noexcept {
    const auto fail = [](Error error, std::string_view detail = {}) {
        EncodeResult failed;
        failed.error = error; failed.detail = detail;
        return failed;
    };
    try {
        const auto* row = std::find_if(std::begin(outputTypes), std::end(outputTypes), [&](const SizeRow& r) { return r.side == source.width && r.side == source.height; });
        if (row == std::end(outputTypes)) return fail(Error::unsupported_size);
        if (source.rgba8.size() != std::size_t(row->side) * row->side * 4) return fail(Error::invalid_image);
        constexpr std::uint64_t overhead = 16; // family header and element header
        if (limits.maximumOutputBytes <= overhead) return fail(Error::output_limit);
        image::EncodeOptions options;
        options.maximumOutputBytes = std::min<std::uint64_t>(limits.maximumOutputBytes - overhead, options.maximumOutputBytes);
        auto png = image::EncodeImage(image::Format::png, source.width, source.height, source.rgba8, options);
        if (!png) {
            if (png.error == image::EncodeError::output_limit) return fail(Error::output_limit);
            if (png.error == image::EncodeError::allocation_failed) return fail(Error::allocation_failed);
            return fail(Error::invalid_image, image::EncodeErrorMessage(png.error));
        }
        EncodeResult result;
        result.type = row->type;
        const auto payload = static_cast<std::uint32_t>(png.bytes.size()); // bounded by maximumOutputBytes above
        result.bytes.reserve(png.bytes.size() + overhead);
        PutBe32(result.bytes, Tag("icns")); PutBe32(result.bytes, payload + 16);
        PutBe32(result.bytes, row->type); PutBe32(result.bytes, payload + 8);
        result.bytes.insert(result.bytes.end(), png.bytes.begin(), png.bytes.end());
        return result;
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
}

std::string TypeName(std::uint32_t type) {
    std::string text;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const auto c = static_cast<unsigned char>((type >> shift) & 0xff);
        const bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '#' || (c == ' ' && !shift);
        if (!plain) {
            constexpr char digits[] = "0123456789abcdef";
            text = "0x";
            for (int s = 28; s >= 0; s -= 4) text += digits[(type >> s) & 15u];
            return text;
        }
        if (c != ' ') text += static_cast<char>(c);
    }
    return text;
}
std::string_view CodingName(const Element& element) noexcept {
    switch (element.role) {
        case Role::mask: return "mask8";
        case Role::metadata: return "metadata";
        case Role::nestedFamily: return "nested_family";
        case Role::unknown: return "unknown_type";
        case Role::rendition: break;
    }
    switch (element.coding) {
        case Coding::png: return "png"; case Coding::jpeg2000: return "jpeg2000"; case Coding::argb: return "argb";
        case Coding::rgb: return "rgb24"; case Coding::indexed8: return "indexed8"; case Coding::indexed4: return "indexed4";
        case Coding::mono: return "mono"; case Coding::unknown: case Coding::none: break;
    }
    return "unknown_payload";
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none"; case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated"; case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_header: return "invalid_header"; case Error::invalid_element: return "invalid_element";
        case Error::element_limit: return "element_limit"; case Error::no_rendition: return "no_rendition";
        case Error::rendition_out_of_range: return "rendition_out_of_range"; case Error::unsupported_variant: return "unsupported_variant";
        case Error::unsupported_payload: return "unsupported_payload"; case Error::invalid_png: return "invalid_png";
        case Error::unsupported_png: return "unsupported_png"; case Error::dimension_limit: return "dimension_limit";
        case Error::model_limit: return "model_limit"; case Error::invalid_image: return "invalid_image";
        case Error::unsupported_size: return "unsupported_size"; case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "ICNS icon converted.";
        case Error::source_limit: return "The ICNS file is larger than this conversion admits.";
        case Error::truncated: return "The ICNS file is truncated.";
        case Error::wrong_magic: return "The file is not an Apple ICNS icon.";
        case Error::invalid_header: return "The ICNS header is inconsistent.";
        case Error::invalid_element: return "An ICNS element is damaged or has the wrong length.";
        case Error::element_limit: return "The ICNS file has more elements than this conversion admits.";
        case Error::no_rendition: return "The ICNS file holds no picture element that this converter knows.";
        case Error::rendition_out_of_range: return "The rendition index is not below the number of renditions in the ICNS file.";
        case Error::unsupported_variant: return "The ICNS picture is stored as JPEG 2000, which is not supported.";
        case Error::unsupported_payload: return "The selected ICNS element is not PNG, JPEG 2000 or run-length colour data.";
        case Error::invalid_png: return "The selected ICNS element holds a damaged PNG.";
        case Error::unsupported_png: return "The selected ICNS element holds a PNG variant that is not supported.";
        case Error::dimension_limit: return "The selected ICNS picture is larger than this conversion admits.";
        case Error::model_limit: return "The decoded ICNS picture is larger than this conversion admits.";
        case Error::invalid_image: return "The image pixels are inconsistent with the declared size.";
        case Error::unsupported_size: return "ICNS output needs a square image of exactly 16, 32, 64, 128, 256, 512 or 1024 pixels; resize the image first.";
        case Error::output_limit: return "The ICNS output is larger than this conversion admits.";
        case Error::allocation_failed: return "There was not enough memory to convert the ICNS icon.";
    }
    return "ICNS conversion failed.";
}
} // namespace arken::fmt::icns
