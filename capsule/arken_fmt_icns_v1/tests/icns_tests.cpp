#include "arken_fmt_icns_v1/icns.hpp"
#include "arken_image_codecs_v1/encode.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>

// Largest single allocation, to prove that damaged input cannot amplify memory.
static std::size_t largestAllocation = 0;
// Not inlined: GCC would otherwise take the malloc/free pairs for mismatched ones.
[[gnu::noinline]] void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    largestAllocation = std::max(largestAllocation, size);
    return std::malloc(size ? size : 1);
}
[[gnu::noinline]] void* operator new(std::size_t size) {
    if (void* memory = operator new(size, std::nothrow)) return memory;
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, const std::nothrow_t&) noexcept { std::free(memory); }

namespace {
namespace icns = arken::fmt::icns;
namespace image = arken::image::v1;
namespace registry = arken::file_conversion::v1::registry;
using Buffer = std::vector<std::byte>;
using Raw = std::vector<std::uint8_t>;
using E = icns::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
struct Random {
    std::uint32_t state;
    std::uint32_t operator()() {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    }
};
void Be32(Buffer& out, std::size_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::byte((v >> shift) & 0xff));
}
struct Part { std::string type; Raw data; };
Buffer Family(const std::vector<Part>& parts) {
    std::size_t total = 8;
    for (const auto& part : parts) total += 8 + part.data.size();
    Buffer out;
    Be32(out, 0x69636e73); Be32(out, total);
    for (const auto& part : parts) {
        for (const char c : part.type) out.push_back(static_cast<std::byte>(c));
        Be32(out, 8 + part.data.size());
        for (const auto b : part.data) out.push_back(std::byte{b});
    }
    return out;
}
Raw FromBytes(const Buffer& bytes) {
    Raw out;
    for (const auto b : bytes) out.push_back(std::to_integer<std::uint8_t>(b));
    return out;
}
image::Image Picture(std::uint32_t width, std::uint32_t height, std::uint32_t seed = 7) {
    image::Image result;
    result.width = width; result.height = height;
    Random random{seed};
    for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
        // Runs and noise, so that both run-length forms occur.
        const bool flat = (i / 40) % 2;
        for (unsigned c = 0; c < 4; ++c) result.rgba8.push_back(static_cast<std::uint8_t>(flat ? 50 * c + i / 40 : random()));
    }
    return result;
}
Raw Png(std::uint32_t width, std::uint32_t height, std::uint32_t seed = 7) {
    const auto picture = Picture(width, height, seed);
    return FromBytes(image::EncodeImage(image::Format::png, width, height, picture.rgba8).bytes);
}
// Independent run-length writer, one plane at a time.
void Pack(const Raw& rgba, unsigned channel, Raw& out) {
    const std::size_t count = rgba.size() / 4;
    const auto at = [&](std::size_t i) { return rgba[i * 4 + channel]; };
    for (std::size_t i = 0; i < count;) {
        std::size_t run = 1;
        while (i + run < count && run < 130 && at(i + run) == at(i)) ++run;
        if (run >= 3) {
            out.push_back(static_cast<std::uint8_t>(run + 125)); out.push_back(at(i));
            i += run;
            continue;
        }
        std::size_t end = i;
        while (end < count && end - i < 128 && !(end + 2 < count && at(end) == at(end + 1) && at(end) == at(end + 2))) ++end;
        out.push_back(static_cast<std::uint8_t>(end - i - 1));
        for (; i < end; ++i) out.push_back(at(i));
    }
}
Raw PackAll(const Raw& rgba, std::initializer_list<unsigned> channels, Raw prefix = {}) {
    for (const auto c : channels) Pack(rgba, c, prefix);
    return prefix;
}
Raw Alpha(const Raw& rgba) {
    Raw out;
    for (std::size_t i = 3; i < rgba.size(); i += 4) out.push_back(rgba[i]);
    return out;
}
Raw Opaque(Raw rgba) {
    for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    return rgba;
}
icns::DecodeResult Good(const std::vector<Part>& parts, const std::string& what, std::optional<std::uint32_t> rendition = std::nullopt) {
    auto result = icns::Decode(Family(parts), rendition);
    Check(bool(result), what + ": " + std::string(icns::ErrorCode(result.error)));
    return result;
}
void Bad(const std::vector<Part>& parts, E error, const std::string& what, std::optional<std::uint32_t> rendition = std::nullopt, const icns::Limits& limits = {}) {
    const auto result = icns::Decode(Family(parts), rendition, limits);
    Check(result.error == error && result.image.rgba8.empty() && result.directory.elements.empty(), what + ": " + std::string(icns::ErrorCode(result.error)));
}

void RunLength() {
    const struct { const char *colour, *mask; std::uint32_t side; } rows[] = {{"is32", "s8mk", 16}, {"il32", "l8mk", 32}, {"ih32", "h8mk", 48}, {"it32", "t8mk", 128}, {"icp4", "s8mk", 16}, {"icp5", "l8mk", 32}};
    for (const auto& row : rows) {
        const auto rgba = Picture(row.side, row.side).rgba8;
        const bool large = !std::strcmp(row.colour, "it32");
        const auto packed = PackAll(rgba, {0, 1, 2}, large ? Raw{0, 0, 0, 0} : Raw{});
        auto result = Good({{row.mask, Alpha(rgba)}, {row.colour, packed}}, row.colour);
        Check(result.image.rgba8 == rgba && result.image.width == row.side && result.image.height == row.side && result.image.frameCount == 1, "run-length pixels differ");
        Check(icns::TypeName(result.maskType) == row.mask, "mask not reported");
        result = Good({{row.colour, packed}}, row.colour);
        Check(result.image.rgba8 == Opaque(rgba) && !result.maskType, "icon without a mask is not opaque");
        // Four zero bytes in front are optional for every type.
        result = Good({{row.colour, PackAll(rgba, {0, 1, 2}, large ? Raw{} : Raw{0, 0, 0, 0})}}, "prefix variant");
        Check(result.image.rgba8 == Opaque(rgba) && !result.ignoredPayloadBytes, "prefix variant differs");
        // Uncompressed interleaved RGB.
        Raw raw(large ? 4 : 0, 0);
        for (std::size_t i = 0; i < rgba.size(); ++i)
            if (i % 4 != 3) raw.push_back(rgba[i]);
        Check(Good({{row.colour, raw}}, "raw").image.rgba8 == Opaque(rgba), "uncompressed colour differs");
        auto longer = packed; longer.insert(longer.end(), {9, 9});
        result = Good({{row.colour, longer}}, "trailing");
        Check(result.image.rgba8 == Opaque(rgba) && result.ignoredPayloadBytes == 2, "trailing payload bytes not counted");
        for (std::size_t cut = 0; cut < packed.size(); cut += row.side > 48 ? 97 : 11)
            Bad({{row.colour, Raw(packed.begin(), packed.begin() + static_cast<std::ptrdiff_t>(cut))}}, E::invalid_element, "short run-length data accepted");
        Bad({{row.mask, Raw(10, 1)}, {row.colour, packed}}, E::invalid_element, "short mask accepted");
        Bad({{row.mask, Alpha(rgba)}}, E::no_rendition, "mask alone accepted");
    }
    // Run-length data that happens to be as long as raw RGB (dosbox-staging's old icon) is
    // still run-length data: 2 + 121 + 129 bytes for the first plane, 258 for the others.
    Raw flat(16 * 16 * 4, 255), coincidence{133, 9};
    for (unsigned i = 0; i < 256; ++i)
        for (unsigned c = 0; c < 3; ++c) flat[i * 4 + c] = static_cast<std::uint8_t>(!c && i < 8 ? 9 : i * 7 + c);
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = c ? 0 : 8; i < 256; ++i) {
            if (i % 128 == 0 || (!c && i == 8)) coincidence.push_back(static_cast<std::uint8_t>(127 - i % 128));
            coincidence.push_back(flat[i * 4 + c]);
        }
    Check(coincidence.size() == 768 && Good({{"is32", coincidence}}, "coincidence").image.rgba8 == flat, "run-length data of raw length misread");
    // A stream that starts with zeros on its own account must not lose them.
    Raw black(16 * 16 * 4, 0);
    Raw literal;
    for (unsigned i = 0; i < 6; ++i) { literal.push_back(127); literal.insert(literal.end(), 128, 0); }
    Check(Good({{"is32", literal}}, "literals").image.rgba8 == Opaque(black), "literal zeros differ");
    Raw singles;
    for (unsigned i = 0; i < 4; ++i) singles.insert(singles.end(), {0, 0});
    for (unsigned i = 0; i < 5; ++i) singles.insert(singles.end(), {255, 0});
    singles.insert(singles.end(), {239, 0}); // 4 + 650 + 114 = 768; runs cross the plane borders
    Check(Good({{"is32", singles}}, "leading zero literals").image.rgba8 == Opaque(black), "leading zero literals differ");
    singles.back() = 5; singles[singles.size() - 2] = 240; // one pixel too many
    Bad({{"is32", singles}}, E::invalid_element, "overshooting run accepted");
}
void Argb() {
    for (const auto& [type, side] : {std::pair{"ic04", 16u}, {"ic05", 32u}, {"icsb", 18u}, {"icsB", 36u}, {"sb24", 24u}, {"SB24", 48u}, {"icp6", 64u}, {"ic07", 128u}}) {
        const auto rgba = Picture(side, side, 99).rgba8;
        const auto packed = PackAll(rgba, {3, 0, 1, 2}, {'A', 'R', 'G', 'B'});
        const auto result = Good({{type, packed}}, type);
        Check(result.image.rgba8 == rgba && result.image.width == side, "ARGB pixels differ");
        for (std::size_t cut = 4; cut < packed.size(); cut += side > 48 ? 97 : 7)
            Bad({{type, Raw(packed.begin(), packed.begin() + static_cast<std::ptrdiff_t>(cut))}}, E::invalid_element, "short ARGB accepted");
        Check(Good({{type, Png(side, side)}}, "PNG").image.rgba8 == Picture(side, side).rgba8, "PNG in an ARGB type differs");
        Bad({{type, Raw{'A', 'R', 'G'}}}, E::unsupported_payload, "unknown payload accepted");
    }
}
void Legacy() {
    struct Row { const char *mono, *four, *eight; std::uint32_t width, height; };
    for (const Row& row : {Row{"icm#", "icm4", "icm8", 16, 12}, Row{"ics#", "ics4", "ics8", 16, 16}, Row{"ICN#", "icl4", "icl8", 32, 32}, Row{"ich#", "ich4", "ich8", 48, 48}}) {
        const std::size_t count = std::size_t(row.width) * row.height;
        Random random{5};
        Raw bits, four, eight;
        for (std::size_t i = 0; i < count / 4; ++i) bits.push_back(static_cast<std::uint8_t>(random()));
        for (std::size_t i = 0; i < count / 2; ++i) four.push_back(static_cast<std::uint8_t>(random()));
        for (std::size_t i = 0; i < count; ++i) eight.push_back(static_cast<std::uint8_t>(i));
        const auto bit = [&](std::size_t base, std::size_t i) { return (bits[base + i / 8] >> (7 - i % 8)) & 1; };
        const auto mono = Good({{row.mono, bits}}, row.mono);
        const auto low = Good({{row.mono, bits}, {row.four, four}}, row.four);
        const auto high = Good({{row.four, four}, {row.eight, eight}, {row.mono, bits}}, row.eight);
        Check(mono.image.width == row.width && mono.image.height == row.height && high.image.frameCount == 3 && low.image.frameCount == 2, "legacy size wrong");
        Check(icns::TypeName(high.maskType) == row.mono && icns::TypeName(low.maskType) == row.mono && icns::TypeName(mono.maskType) == row.mono, "1-bit mask not reported");
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint8_t alpha = bit(count / 8, i) ? 255 : 0, shade = bit(0, i) ? 0 : 255;
            const auto *m = &mono.image.rgba8[i * 4], *h = &high.image.rgba8[i * 4], *l = &low.image.rgba8[i * 4];
            if (m[0] != shade || m[1] != shade || m[2] != shade || m[3] != alpha || h[3] != alpha || l[3] != alpha) Check(false, "legacy bitmap differs");
        }
        const auto colour = [&](std::size_t i, unsigned r, unsigned g, unsigned b) {
            const auto* p = &high.image.rgba8[i * 4];
            Check(p[0] == r && p[1] == g && p[2] == b, "256-colour palette entry " + std::to_string(i) + " wrong");
        };
        colour(0, 255, 255, 255); colour(1, 255, 255, 204); colour(5, 255, 255, 0); colour(6, 255, 204, 255); colour(36, 204, 255, 255);
        colour(43, 204, 204, 204);
        if (count > 255) {
            colour(214, 0, 0, 51); colour(215, 238, 0, 0); colour(224, 17, 0, 0); colour(225, 0, 238, 0); colour(235, 0, 0, 238);
            colour(245, 238, 238, 238); colour(254, 17, 17, 17); colour(255, 0, 0, 0);
        }
        Check(Good({{row.eight, eight}}, "no mask").image.rgba8[3] == 255, "indexed icon without a mask is not opaque");
        Bad({{row.mono, Raw(bits.begin(), bits.end() - 1)}}, E::invalid_element, "short bitmap accepted");
        Bad({{row.mono, bits}, {row.four, Raw(four.begin(), four.end() - 1)}}, E::invalid_element, "short 4-bit icon accepted");
        Bad({{row.eight, Raw(eight.begin(), eight.end() - 1)}}, E::invalid_element, "short 8-bit icon accepted");
        Bad({{row.mono, Raw(count / 8, 1)}, {row.eight, eight}}, E::invalid_element, "short 1-bit mask accepted");
    }
    Raw ramp;
    for (unsigned i = 0; i < 128; ++i) ramp.push_back(static_cast<std::uint8_t>(((2 * i) % 16) << 4 | ((2 * i + 1) % 16)));
    Raw soft(256);
    for (unsigned i = 0; i < 256; ++i) soft[i] = static_cast<std::uint8_t>(i);
    const auto four = Good({{"ics4", ramp}, {"s8mk", soft}}, "ics4 with an 8-bit mask");
    const unsigned expected[16] = {0xffffff, 0xfcf305, 0xff6402, 0xdd0806, 0xf20884, 0x4600a5, 0x0000d4, 0x02abea, 0x1fb714, 0x006411, 0x562c05, 0x90713a, 0xc0c0c0, 0x808080, 0x404040, 0};
    for (unsigned i = 0; i < 256; ++i) {
        const auto* p = &four.image.rgba8[i * 4];
        if (((unsigned(p[0]) << 16) | (unsigned(p[1]) << 8) | p[2]) != expected[i % 16] || p[3] != i) Check(false, "16-colour palette wrong");
    }
    Raw icon(128, 0); icon[0] = 0x80;
    const auto plain = Good({{"ICON", icon}}, "ICON");
    Check(plain.image.rgba8[0] == 0 && plain.image.rgba8[4] == 255 && plain.image.rgba8[3] == 255 && plain.image.rgba8[7] == 255 && !plain.maskType, "ICON wrong");
    icon.pop_back();
    Bad({{"ICON", icon}}, E::invalid_element, "short ICON accepted");
}
const Raw jp2{0, 0, 0, 12, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a, 1, 2, 3}, codestream{0xff, 0x4f, 0xff, 0x51, 0, 0};
void Selection() {
    const auto small = Picture(16, 16).rgba8;
    const std::vector<Part> parts = {{"TOC ", Raw(16, 0)}, {"icnV", Raw(4, 1)}, {"is32", PackAll(small, {0, 1, 2})}, {"s8mk", Alpha(small)},
        {"ic11", Png(32, 32, 1)}, {"ic09", jp2}, {"ic08", codestream}, {"ic07", Png(128, 128, 2)}, {"icp5", Png(32, 32, 3)},
        {"slct", Raw(20, 0)}, {"wxyz", Raw(3, 0)}, {"info", Raw(5, 0)}, {"ic04", PackAll(small, {3, 0, 1, 2}, {'A', 'R', 'G', 'B'})}, {"icp4", Png(16, 16, 4)}};
    const auto source = Family(parts);
    const auto directory = icns::ReadDirectory(source);
    std::string order;
    for (const auto index : directory.renditions) order += icns::TypeName(directory.elements[index].type) + ' ';
    Check(order == "ic09 ic08 ic07 ic11 icp5 icp4 ic04 is32 ", "preference order is " + order);
    const auto best = Good(parts, "selection");
    Check(best.selected == 2 && best.jpeg2000Skipped == 2 && best.image.frameCount == 8 && best.image.rgba8 == Picture(128, 128, 2).rgba8, "wrong default rendition");
    Check(Good(parts, "3", 3).image.rgba8 == Picture(32, 32, 1).rgba8 && Good(parts, "4", 4).image.rgba8 == Picture(32, 32, 3).rgba8, "wrong indexed rendition");
    Check(Good(parts, "7", 7).image.rgba8 == small && Good(parts, "6", 6).image.rgba8 == small, "small renditions differ");
    Bad(parts, E::unsupported_variant, "JPEG 2000 rendition accepted", 0);
    Bad(parts, E::rendition_out_of_range, "rendition out of range accepted", 8);
    Bad({{"ic09", jp2}, {"ic08", codestream}}, E::unsupported_variant, "JPEG 2000 alone accepted");
    Check(icns::ErrorMessage(E::unsupported_variant).find("JPEG 2000") != std::string_view::npos, "message does not name JPEG 2000");
    Bad({}, E::no_rendition, "empty family accepted");
    Bad({{"TOC ", {}}, {"slct", Raw(20, 0)}, {"zzzz", {}}}, E::no_rendition, "family without pictures accepted");
    // A PNG of another size than its type names ranks and decodes at its real size.
    const auto odd = Good({{"ic07", Png(128, 128, 2)}, {"ic10", Png(64, 48)}}, "odd size");
    Check(odd.selected == 0 && odd.image.width == 128 && odd.directory.elements[1].sizeMismatch, "size mismatch not handled");
    Check(Good({{"ic10", Png(64, 48)}}, "odd size").image.rgba8 == Picture(64, 48).rgba8, "odd-sized PNG differs");
    // Padding after IEND and after the family is counted, not fatal.
    auto padded = Png(32, 32); padded.insert(padded.end(), 5, 0);
    Check(Good({{"ic11", padded}}, "padding").ignoredPayloadBytes == 5, "PNG padding not counted");
    auto longer = source; longer.insert(longer.end(), 9, std::byte{0});
    const auto trailing = icns::Decode(longer);
    Check(bool(trailing) && trailing.directory.trailingBytes == 9, "trailing bytes not counted");
}
void Structure() {
    const auto good = Family({{"ic11", Png(32, 32)}, {"icnV", Raw(4, 0)}});
    const auto code = [](const Buffer& bytes, const icns::Limits& limits = {}) { return icns::Decode(bytes, std::nullopt, limits).error; };
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto partial = icns::Decode(std::span(good).first(cut));
        Check(partial.error == E::truncated && partial.image.rgba8.empty(), "truncated file accepted");
        // The same prefix with a corrected family length is damaged inside instead.
        if (cut < 8) continue;
        Buffer shorter(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
        Buffer length; Be32(length, cut);
        std::copy(length.begin(), length.end(), shorter.begin() + 4);
        const auto error = code(shorter);
        const std::size_t firstEnd = good.size() - 12;
        Check(error == (cut == 8 ? E::no_rendition : cut == firstEnd ? E::none : E::invalid_element), "shortened family: " + std::string(icns::ErrorCode(error)));
    }
    auto bad = good; bad[0] = std::byte{'I'};
    Check(code(bad) == E::wrong_magic, "wrong magic accepted");
    bad = good; bad[4] = bad[5] = bad[6] = std::byte{0}; bad[7] = std::byte{7};
    Check(code(bad) == E::invalid_header, "short family length accepted");
    for (const unsigned length : {0u, 7u}) {
        bad = good; bad[12] = bad[13] = bad[14] = std::byte{0}; bad[15] = std::byte(length);
        Check(code(bad) == E::invalid_element, "short element length accepted");
    }
    bad = good; bad[12] = bad[13] = bad[14] = bad[15] = std::byte{0xff};
    Check(code(bad) == E::invalid_element, "huge element length accepted");
    bad = good; bad[100] ^= std::byte{1};
    Check(code(bad) == E::invalid_png, "damaged PNG accepted");
    Bad({{"ic11", Raw{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a}}}, E::invalid_png, "PNG signature alone accepted");
    Bad({{"ic11", {}}}, E::unsupported_payload, "empty picture accepted");

    icns::Limits limits; limits.maximumSourceBytes = good.size();
    Check(code(good, limits) == E::none, "source limit too tight");
    --limits.maximumSourceBytes;
    Check(code(good, limits) == E::source_limit, "source limit ignored");
    limits = {}; limits.maximumElements = 2;
    Check(code(good, limits) == E::none, "element limit too tight");
    limits.maximumElements = 1;
    Check(code(good, limits) == E::element_limit, "element limit ignored");
    limits = {}; limits.maximumModelBytes = 32 * 32 * 4;
    Check(code(good, limits) == E::none, "model limit too tight");
    --limits.maximumModelBytes;
    Check(code(good, limits) == E::model_limit, "model limit ignored");
    limits = {}; limits.maximumPixels = 32 * 32; limits.maximumDimension = 32;
    Check(code(good, limits) == E::none, "pixel limit too tight");
    limits.maximumPixels = 32 * 32 - 1;
    Check(code(good, limits) == E::dimension_limit, "pixel limit ignored");
    limits = {}; limits.maximumDimension = 31;
    Check(code(good, limits) == E::dimension_limit, "dimension limit ignored");
    limits = {}; limits.maximumModelBytes = 16 * 16 * 4 - 1;
    Bad({{"ics8", Raw(256, 0)}}, E::model_limit, "model limit ignored for a raw element", std::nullopt, limits);
    std::vector<Part> many(1024, Part{"icnV", {}});
    many.back() = {"ics8", Raw(256, 0)};
    Good(many, "1024 elements");
    many.push_back({"icnV", {}});
    Bad(many, E::element_limit, "1025 elements accepted");
    // A PNG that claims an absurd size is refused before anything is allocated for it.
    auto huge = Png(32, 32); huge[16] = 0x7f; huge[20] = 0x7f;
    Bad({{"ic10", huge}}, E::dimension_limit, "huge PNG accepted");
}
Raw Chunk(const char* type, const Raw& data) {
    Buffer out;
    Be32(out, data.size());
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(type[i]));
    for (const auto b : data) out.push_back(std::byte{b});
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 4; i < out.size(); ++i) {
        crc ^= std::to_integer<std::uint8_t>(out[i]);
        for (int bit = 0; bit < 8; ++bit) crc = crc & 1 ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    Be32(out, ~crc);
    return FromBytes(out);
}
// The PNG of `picture` with chunks inserted after IHDR.
Raw Labelled(const image::Image& picture, const std::vector<Raw>& chunks) {
    auto png = FromBytes(image::EncodeImage(image::Format::png, picture.width, picture.height, picture.rgba8).bytes);
    std::size_t at = 33;
    for (const auto& chunk : chunks) {
        png.insert(png.begin() + static_cast<std::ptrdiff_t>(at), chunk.begin(), chunk.end());
        at += chunk.size();
    }
    return png;
}
void ColourLabels() {
    image::Image picture;
    picture.width = picture.height = 32;
    for (unsigned i = 0; i < 1024; ++i)
        for (const unsigned value : {128u, 64u, 32u, i / 4}) picture.rgba8.push_back(static_cast<std::uint8_t>(value));
    const Raw gamma{0, 0, 0xb1, 0x8f}, linear{0, 1, 0x86, 0xa0};
    auto result = Good({{"ic11", Labelled(picture, {Chunk("cICP", {1, 13, 0, 1}), Chunk("gAMA", linear)})}}, "sRGB cICP");
    Check(result.cicpApplied && result.image.rgba8 == picture.rgba8, "cICP does not win over gAMA");
    // Display P3 (128, 64, 32) is sRGB (138, 59, 21): linear 0.2159, 0.0513, 0.0144 through
    // the D65 P3 -> sRGB matrix gives 0.2529, 0.0444, 0.0076.
    for (const auto& extra : {Raw{}, Chunk("gAMA", gamma), Chunk("sRGB", {0})}) {
        result = Good({{"ic11", Labelled(picture, {Chunk("cICP", {12, 13, 0, 1}), extra})}}, "Display P3 cICP");
        const auto* p = &result.image.rgba8[4 * 1000];
        const auto near = [](int a, int b) { return a - b <= 1 && b - a <= 1; };
        Check(result.cicpApplied && near(p[0], 138) && near(p[1], 59) && near(p[2], 21) && p[3] == 250,
            "Display P3 converted to " + std::to_string(p[0]) + ' ' + std::to_string(p[1]) + ' ' + std::to_string(p[2]));
    }
    for (const auto& other : {Raw{9, 16, 0, 1}, Raw{12, 13, 0, 0}, Raw{12, 13, 1, 1}, Raw{12, 13, 0}, Raw{1, 1, 0, 1}})
        Bad({{"ic11", Labelled(picture, {Chunk("cICP", other)})}}, E::unsupported_png, "other cICP accepted");
    Bad({{"ic11", Labelled(picture, {Chunk("cICP", {1, 13, 0, 1}), Chunk("cICP", {12, 13, 0, 1})})}}, E::unsupported_png, "two cICP chunks accepted");
    auto broken = Labelled(picture, {Chunk("cICP", {12, 13, 0, 1})}); broken[33 + 14] ^= 1;
    Bad({{"ic11", broken}}, E::invalid_png, "damaged cICP accepted");
    // Every repeated IHDR used to gain a 44-byte cHRM chunk in the translated copy.
    Raw repeated;
    const auto header = Chunk("IHDR", {});
    for (unsigned i = 0; i < 100'000; ++i) repeated.insert(repeated.end(), header.begin(), header.end());
    const auto amplified = Family({{"ic11", Labelled(picture, {Chunk("cICP", {12, 13, 0, 1}), repeated})}});
    largestAllocation = 0;
    Check(icns::Decode(amplified).error == E::invalid_png, "repeated IHDR accepted");
    Check(largestAllocation <= amplified.size() + 64, "repeated IHDR amplified to " + std::to_string(largestAllocation) + " bytes");
    const auto good = Labelled(picture, {Chunk("cICP", {12, 13, 0, 1})});
    for (std::size_t cut = 8; cut < good.size(); ++cut) {
        const auto partial = icns::Decode(Family({{"ic11", Raw(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut))}}));
        if (partial) Check(false, "truncated PNG with cICP accepted");
    }
    // 16-bit PNG elements are rounded to eight bits and reported as such.
    const auto wide = image::EncodeScalarPng16(16, 16, std::vector<std::uint16_t>(256, 0x8080));
    result = Good({{"icp4", FromBytes(wide.bytes)}}, "16-bit PNG");
    Check(result.image.sourceBitsPerChannel == 16 && result.image.rgba8[0] == 0x80 && result.image.rgba8[3] == 255, "16-bit PNG wrong");
}
void Encoding() {
    for (const auto& [side, type] : {std::pair{16u, "icp4"}, {32u, "ic11"}, {64u, "ic12"}, {128u, "ic07"}, {256u, "ic08"}, {512u, "ic09"}, {1024u, "ic10"}}) {
        const auto picture = Picture(side, side);
        const auto encoded = icns::Encode(picture);
        Check(bool(encoded) && icns::TypeName(encoded.type) == type, "encode failed");
        Check(icns::Encode(picture).bytes == encoded.bytes, "encoding is not deterministic");
        const auto decoded = icns::Decode(encoded.bytes);
        Check(bool(decoded) && decoded.image.rgba8 == picture.rgba8 && decoded.image.width == side && !decoded.directory.trailingBytes
            && !decoded.directory.elements[0].sizeMismatch && !decoded.ignoredPayloadBytes, "round trip changed pixels");
        icns::Limits limits; limits.maximumOutputBytes = encoded.bytes.size();
        Check(icns::Encode(picture, limits).bytes == encoded.bytes, "output limit too tight");
        --limits.maximumOutputBytes;
        Check(icns::Encode(picture, limits).error == E::output_limit, "output limit ignored");
        limits.maximumOutputBytes = 16;
        Check(icns::Encode(picture, limits).error == E::output_limit, "tiny output limit ignored");
        for (const auto& [w, h] : {std::pair{side + 1, side}, {side, side + 1}, {side - 1, side - 1}, {side * 2, side}})
            Check(icns::Encode(Picture(w, h)).error == E::unsupported_size, "other size accepted");
        auto broken = picture; broken.rgba8.pop_back();
        Check(icns::Encode(broken).error == E::invalid_image, "inconsistent image accepted");
    }
    for (const auto side : {0u, 48u, 2048u}) {
        image::Image picture; picture.width = picture.height = side;
        Check(icns::Encode(picture).error == E::unsupported_size, "unsupported size accepted");
    }
    const auto message = icns::ErrorMessage(E::unsupported_size);
    for (const auto* size : {"16", "32", "64", "128", "256", "512", "1024"})
        Check(message.find(size) != std::string_view::npos, "message does not name the allowed sizes");
    Check(icns::TypeName(0xfdd92fa8u) == "0xfdd92fa8" && icns::TypeName(0x544f4320u) == "TOC" && icns::TypeName(0x20202020u) == "0x20202020", "type names wrong");
}
void Mutations() {
    const auto small = Picture(16, 16).rgba8, medium = Picture(32, 32).rgba8;
    const Buffer sources[] = {
        Family({{"is32", PackAll(small, {0, 1, 2})}, {"s8mk", Alpha(small)}}),
        Family({{"ic04", PackAll(small, {3, 0, 1, 2}, {'A', 'R', 'G', 'B'})}, {"ic05", PackAll(medium, {3, 0, 1, 2}, {'A', 'R', 'G', 'B'})}}),
        Family({{"ics#", Raw(64, 0x5a)}, {"ics4", Raw(128, 0x3c)}, {"ics8", Raw(256, 77)}, {"icm#", Raw(48, 9)}, {"icm8", Raw(192, 8)}}),
        Family({{"icp4", Png(16, 16)}, {"ic09", jp2}, {"TOC ", Raw(16, 0)}}),
        Family({{"it32", PackAll(Picture(128, 128).rgba8, {0, 1, 2}, {0, 0, 0, 0})}, {"t8mk", Raw(16384, 200)}})};
    Random random{20240607};
    unsigned accepted = 0, rejected = 0;
    const auto probe = [&](const Buffer& bytes, std::optional<std::uint32_t> rendition) {
        const auto result = icns::Decode(bytes, rendition);
        if (result) {
            ++accepted;
            if (!result.image.width || result.image.rgba8.size() != std::size_t(result.image.width) * result.image.height * 4) Check(false, "inconsistent image from a mutated file");
        } else {
            ++rejected;
            if (!result.image.rgba8.empty() || icns::ErrorCode(result.error) == "unknown") Check(false, "partial result from a mutated file");
        }
    };
    for (const auto& source : sources) {
        for (std::size_t cut = 0; cut < source.size(); cut += source.size() > 4096 ? 101 : 1) {
            const auto partial = icns::Decode(std::span(source).first(cut));
            if (partial.error != E::truncated) Check(false, "truncated file accepted");
        }
        for (unsigned round = 0; round < 4000; ++round) {
            auto bytes = source;
            const unsigned edits = 1 + random() % 4;
            for (unsigned i = 0; i < edits; ++i) {
                // Half of the edits go to the first 64 bytes, where the structure is.
                const auto at = random() % (random() % 2 ? std::min<std::size_t>(64, bytes.size()) : bytes.size());
                switch (random() % 4) {
                    case 0: bytes[at] = std::byte(random() & 0xff); break;
                    case 1: bytes[at] ^= std::byte(1u << (random() % 8)); break;
                    case 2: bytes.erase(bytes.begin() + at); break;
                    default: bytes.insert(bytes.begin() + at, std::byte(random() & 0xff)); break;
                }
            }
            // Mostly repair the family length so that the damage reaches the elements.
            if (random() % 4 && bytes.size() >= 8)
                for (unsigned i = 0; i < 4; ++i) bytes[4 + i] = std::byte((bytes.size() >> (24 - 8 * i)) & 0xff);
            probe(bytes, random() % 2 ? std::optional<std::uint32_t>(random() % 6) : std::nullopt);
        }
    }
    Check(accepted > 1000 && rejected > 1000, "mutation sweep is one-sided");
    std::printf("mutations: %u accepted, %u rejected\n", accepted, rejected);
}
std::string Find(const registry::Report& report, std::string_view name) {
    std::string joined;
    for (const auto& [key, value] : report)
        if (key == name) joined += (joined.empty() ? "" : "|") + value;
    return joined;
}
void Registry() {
    registry::Registry formats;
    arken_fmt_icns_register(formats);
    Check(formats.format("icns") && formats.formatForFileName("App.ICNS") == formats.format("icns") && formats.canConvert("icns", "icns"), "lookup failed");
    Check(formats.samples().size() == 3, "sample missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("icns", "icns", sample.bytes);
        Check(bool(converted) && converted.mediaType == "image/icns" && converted.route == "decode:image:encode" && !converted.lossy, sample.name + " did not convert");
        Check(formats.format("icns")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto before = icns::Decode(sample.bytes), after = icns::Decode(converted.bytes);
        Check(before && after && before.image.rgba8 == after.image.rgba8, sample.name + " changed pixels");
        Check(formats.convert("icns", "icns", sample.bytes).bytes == converted.bytes, "route is not deterministic");
        Check(formats.convert("icns", "icns", converted.bytes).bytes == converted.bytes, "second conversion differs");
    }
    const auto& indexed = formats.samples()[1].bytes;
    registry::Options options; options.set("rendition", "1");
    const auto second = formats.convert("icns", "icns", indexed, options);
    Check(bool(second) && Find(second.report, "selected_type") == "ics#" && Find(second.report, "selected_rendition") == "1" && Find(second.report, "renditions") == "2"
        && Find(second.report, "element") == "ics# mono 16x16|ics8 indexed8 16x16" && Find(second.report, "mask_type") == "ics#" && Find(second.report, "element_type") == "icp4", "report wrong");
    options.set("rendition", "2");
    Check(formats.convert("icns", "icns", indexed, options).failure->code == "rendition_out_of_range", "index beyond the end accepted");
    for (const auto* value : {"-1", "1024", "x", ""}) {
        options.set("rendition", value);
        Check(formats.convert("icns", "icns", indexed, options).failure->code == "invalid_options", "malformed rendition accepted");
    }
    registry::Options unknown; unknown.set("quality", "5");
    Check(formats.convert("icns", "icns", indexed, unknown).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits; limits.maximumSourceBytes = 8;
    Check(formats.convert("icns", "icns", indexed, {}, limits).failure->code == "source_limit", "registry source limit ignored");
    limits = {}; limits.maximumOutputBytes = 20;
    Check(formats.convert("icns", "icns", indexed, {}, limits).failure->code == "output_limit", "registry output limit ignored");
    limits = {}; limits.maximumModelBytes = 1023;
    Check(formats.convert("icns", "icns", indexed, {}, limits).failure->code == "model_limit", "registry model limit ignored");
    limits = {}; limits.maximumItems = 1;
    Check(formats.convert("icns", "icns", indexed, {}, limits).failure->code == "element_limit", "registry item limit ignored");
}

// Oracle access (tests/oracle.py): not used by the self-contained run.
Buffer Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    Buffer bytes;
    for (const char c : text) bytes.push_back(static_cast<std::byte>(c));
    return bytes;
}
template <class T> void Save(const char* path, const T& bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
int Tool(int argc, char** argv) {
    if (argc == 5 && !std::strcmp(argv[1], "--decode")) { // FILE INDEX|- OUT.rgba
        std::optional<std::uint32_t> rendition;
        if (std::strcmp(argv[3], "-")) rendition = static_cast<std::uint32_t>(std::stoul(argv[3]));
        const auto decoded = icns::Decode(Load(argv[2]), rendition);
        if (!decoded) { std::printf("error %s %s\n", std::string(icns::ErrorCode(decoded.error)).c_str(), std::string(decoded.detail).c_str()); return 0; }
        const auto& element = decoded.directory.elements[decoded.directory.renditions[decoded.selected]];
        std::printf("ok %u %u %u %u %s %s %s %llu\n", decoded.image.width, decoded.image.height, decoded.image.frameCount, decoded.selected,
            icns::TypeName(element.type).c_str(), std::string(icns::CodingName(element)).c_str(), decoded.maskType ? icns::TypeName(decoded.maskType).c_str() : "none",
            static_cast<unsigned long long>(decoded.ignoredPayloadBytes + decoded.directory.trailingBytes));
        Save(argv[4], decoded.image.rgba8);
        return 0;
    }
    if (argc == 5 && !std::strcmp(argv[1], "--encode")) { // SIDE IN.rgba OUT.icns
        image::Image picture;
        picture.width = picture.height = static_cast<std::uint32_t>(std::stoul(argv[2]));
        for (const auto b : Load(argv[3])) picture.rgba8.push_back(std::to_integer<std::uint8_t>(b));
        const auto encoded = icns::Encode(picture);
        if (!encoded) return 1;
        Save(argv[4], encoded.bytes);
        return 0;
    }
    return 2;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(icns::revision).c_str()); return 0; }
    try {
        if (argc > 1) return Tool(argc, argv);
        RunLength(); Argb(); Legacy(); Selection(); Structure(); ColourLabels(); Encoding(); Mutations(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("ICNS format checks passed: %u\n", checks);
    return 0;
}
