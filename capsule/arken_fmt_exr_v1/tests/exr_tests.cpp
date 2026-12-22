#include "arken_fmt_exr_v1/exr.hpp"
#include "fixtures.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <stdexcept>
#include <string>

namespace {
namespace exr = arken::fmt::exr;
namespace registry = arken::file_conversion::v1::registry;
using File = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
File Hex(const char* text) {
    const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
    File bytes;
    for (; text[0] && text[1]; text += 2) bytes.push_back(static_cast<std::byte>(digit(text[0]) * 16 + digit(text[1])));
    return bytes;
}
std::uint64_t Fnv(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const auto b : bytes) hash = (hash ^ b) * 0x100000001b3ull;
    return hash;
}
void Put32(File& bytes, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) bytes.at(at + i) = static_cast<std::byte>(value >> (8 * i));
}
std::uint32_t Get32(const File& bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value |= std::to_integer<std::uint32_t>(bytes.at(at + i)) << (8 * i);
    return value;
}
// Position of the first attribute named `name`; its value follows name, type and size.
std::size_t Attribute(const File& bytes, std::string_view name) {
    std::string key(name);
    key.push_back('\0');
    const auto it = std::search(bytes.begin(), bytes.end(), key.begin(), key.end(), [](std::byte a, char b) { return a == static_cast<std::byte>(b); });
    if (it == bytes.end()) throw std::runtime_error("test attribute not found");
    return static_cast<std::size_t>(it - bytes.begin());
}
std::size_t Value(const File& bytes, std::string_view name) {
    auto at = Attribute(bytes, name) + name.size() + 1;
    while (bytes.at(at) != std::byte{0}) ++at;
    return at + 5;
}
void Expect(const File& bytes, exr::Error error, const std::string& what, const exr::Options& options = {}, const exr::Limits& limits = {}) {
    const auto decoded = exr::Decode(bytes, options, limits);
    Check(decoded.error == error, what + ": got " + std::string(exr::ErrorCode(decoded.error)) + " (" + decoded.message + ")");
    if (error != exr::Error::none) Check(decoded.image.rgba8.empty() && !decoded.message.empty(), what + ": failure carries an image or no message");
}
const File& Sample(std::size_t index) {
    static const auto samples = [] {
        registry::Registry formats;
        arken_fmt_exr_register(formats);
        return formats.samples();
    }();
    return samples.at(index).bytes;
}
File Named(const char* name) {
    for (const auto& item : fixture::cases)
        if (!std::strcmp(item.name, name)) return Hex(item.file);
    throw std::runtime_error("unknown fixture");
}

// Files written by the OpenEXR library against pixels computed from its own decoding.
void Oracle() {
    for (const auto& item : fixture::cases) {
        exr::Options options;
        options.layer = item.layer;
        options.exposureStops = item.stops;
        options.tonemap = item.reinhard ? exr::Tonemap::reinhard : exr::Tonemap::clamp;
        options.premultiplied = item.premultiplied;
        options.dataWindow = item.dataWindow;
        const auto file = Hex(item.file);
        const auto decoded = exr::Decode(file, options);
        const std::string name = item.name;
        Check(bool(decoded), name + ": " + decoded.message);
        Check(decoded.image.width == item.width && decoded.image.height == item.height
            && decoded.image.rgba8.size() == std::size_t(item.width) * item.height * 4, name + ": wrong size");
        if (item.tolerance == 0) Check(Fnv(decoded.image.rgba8) == item.check, name + ": pixels differ from the oracle");
        const auto probes = Hex(item.probes);
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const int expected = std::to_integer<int>(probes[i]), actual = decoded.image.rgba8.at(i / 4 * 41 * 4 + i % 4);
            Check(std::abs(expected - actual) <= static_cast<int>(item.tolerance), name + ": probe differs from the oracle");
        }
        Check(exr::Decode(file, options).image.rgba8 == decoded.image.rgba8, name + ": not deterministic");
    }
}
void Reports() {
    auto info = exr::Decode(Named("multipart")).info;
    Check(info.parts == 3 && info.partIndex == 2 && info.deepParts == 1 && info.partName == "beauty", "multipart selection not reported");
    exr::Options options;
    options.layer = "beauty";
    Expect(Named("multipart"), exr::Error::none, "part selected by name", options);
    options.layer = "depth"; // a flat part without colour
    Expect(Named("multipart"), exr::Error::no_color_channels, "depth part", options);
    options.layer = "nothing";
    Expect(Named("multipart"), exr::Error::layer_not_found, "unknown layer", options);
    info = exr::Decode(Named("layers")).info;
    Check(info.layer == "beauty" && info.layers == 2 && info.channelsDropped == 2 && info.droppedChannels == "depth.Z,glow.Y", "layer selection not reported");
    options.layer = "depth";
    Expect(Named("layers"), exr::Error::no_color_channels, "depth layer", options);
    info = exr::Decode(Named("ripmap")).info;
    Check(info.tiled && info.levelsDropped == 6 * 5 - 1, "ripmap levels not reported");
    Check(exr::Decode(Named("no_mixed")).info.pixelType == "float", "float beside uint not reported as the widest type");
    info = exr::Decode(Named("chroma")).info;
    Check(info.colorModel == "luminance-chroma", "luminance-chroma not reported");
    info = exr::Decode(Named("window")).info;
    Check(info.croppedPixels == 22 * 19 - 18 * 10 && info.uncoveredPixels == 25 * 10 - 18 * 10 && info.dataWindow[0] == -4, "windows not reported");

    // The sample holds 0, 0.1, 0.5, 1 and 4: exact codes and the clipping count.
    const auto decoded = exr::Decode(Sample(0));
    const std::vector<std::uint8_t> row{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 89, 89, 89, 255};
    Check(decoded && std::equal(row.begin(), row.end(), decoded.image.rgba8.begin()), "sample pixels are wrong");
    // Second line: 0.5 opaque; 4 opaque (clipped); green 0.5 under alpha 0.5, so full green; alpha 0.
    const std::vector<std::uint8_t> second{188, 188, 188, 255, 255, 255, 255, 255, 0, 255, 0, 128, 0, 0, 0, 0};
    Check(std::equal(second.begin(), second.end(), decoded.image.rgba8.begin() + 16), "sample alpha or clipping is wrong");
    Check(decoded.info.clippedPixels == 1 && std::fabs(decoded.info.maxLuminance - 4) < 1e-6 && decoded.info.alphaUnassociated, "sample report is wrong");
    options = {};
    options.exposureStops = -2;
    Check(exr::Decode(Sample(0), options).info.clippedPixels == 0, "exposure not applied");
    options.exposureStops = 33;
    Expect(Sample(0), exr::Error::invalid_options, "absurd exposure", options);
    options.exposureStops = std::nan("");
    Expect(Sample(0), exr::Error::invalid_options, "NaN exposure", options);
    // NaN, infinities and negative light.
    auto odd = Sample(1);
    const std::size_t pixels = odd.size() - 16;
    const std::uint16_t values[] = {0x7e00, 0x7c00, 0xfc00, 0xbc00};
    for (std::size_t i = 0; i < 4; ++i) {
        odd[pixels + 2 * i] = static_cast<std::byte>(values[i] & 0xff);
        odd[pixels + 2 * i + 1] = static_cast<std::byte>(values[i] >> 8);
    }
    for (const auto tonemap : {exr::Tonemap::clamp, exr::Tonemap::reinhard}) {
        options = {};
        options.tonemap = tonemap;
        const auto result = exr::Decode(odd, options);
        Check(result && result.image.rgba8[0] == 0 && result.image.rgba8[4] == 255 && result.image.rgba8[8] == 0 && result.image.rgba8[12] == 0
            && result.info.nonFinitePixels == 3 && result.info.negativePixels == 2, "non-finite light mishandled");
    }
}
void Rejections() {
    const auto& scan = Sample(0);
    const auto& tile = Sample(1);
    auto bad = scan;
    bad[0] = std::byte{0};
    Expect(bad, exr::Error::wrong_magic, "wrong magic");
    bad = scan; bad[4] = std::byte{1};
    Expect(bad, exr::Error::unsupported_version, "version 1");
    bad = scan; bad[5] = std::byte{0x20};
    Expect(bad, exr::Error::unsupported_version, "unknown flag");
    bad = tile; bad[5] = std::byte{0x12};
    Expect(bad, exr::Error::invalid_header, "tiled multipart flags");
    bad = scan; bad[5] = std::byte{0x08};
    Expect(bad, exr::Error::deep_unsupported, "deep image");
    bad = scan; bad[5] = std::byte{0x02};
    Expect(bad, exr::Error::invalid_header, "tiled without tile description");
    bad = scan; bad[5] = std::byte{0x10};
    Expect(bad, exr::Error::invalid_header, "multipart part without type");

    // In a single-part file the version flags outrank a contradicting type attribute.
    bad = Named("zip_mixed");
    std::memcpy(bad.data() + Value(bad, "type"), "deepscanline", 12);
    Expect(bad, exr::Error::none, "contradicting type attribute");

    const char* methods[] = {"DWAA", "DWAB", "HTJ2K256", "HTJ2K32", "number 12"};
    for (std::uint32_t i = 0; i < 5; ++i) {
        bad = scan; bad[Value(scan, "compression")] = static_cast<std::byte>(8 + i);
        const auto decoded = exr::Decode(bad);
        Check(decoded.error == exr::Error::unsupported_compression && decoded.message.find(methods[i]) != std::string::npos, "compression method not named");
    }
    Expect(Hex(fixture::file_dwaa), exr::Error::unsupported_compression, "real DWAA file");

    const auto patched = [&](const File& base, const char* name, std::size_t offset, std::uint32_t value) {
        auto copy = base;
        Put32(copy, Value(base, name) + offset, value);
        return copy;
    };
    Expect(patched(scan, "dataWindow", 8, 0xffffffffu), exr::Error::invalid_header, "empty data window");
    Expect(patched(scan, "displayWindow", 8, 0xffffffffu), exr::Error::empty_display_window, "empty display window");
    Expect(patched(patched(scan, "displayWindow", 8, 20), "displayWindow", 0, 10), exr::Error::empty_display_window, "disjoint display window");
    Expect(patched(scan, "displayWindow", 8, 0x7fffffffu), exr::Error::dimension_limit, "huge display window");
    Expect(patched(patched(scan, "displayWindow", 0, 0x80000000u), "displayWindow", 8, 0x7fffffffu), exr::Error::dimension_limit, "2^32 wide display window");
    Expect(patched(scan, "dataWindow", 8, 0x7fffffffu), exr::Error::dimension_limit, "huge data window");
    Expect(patched(patched(scan, "dataWindow", 4, 0x80000000u), "dataWindow", 12, 0x7fffffffu), exr::Error::truncated, "offset table beyond the file");
    Expect(patched(tile, "tiles", 0, 0), exr::Error::invalid_header, "zero tile width");
    Expect(patched(tile, "tiles", 4, 0xffffffffu), exr::Error::invalid_header, "absurd tile height");
    Expect(patched(tile, "tiles", 0, 1), exr::Error::corrupt_data, "tile offsets inside the header"); // the table swallows the only chunk
    bad = tile; bad[Value(tile, "tiles") + 8] = std::byte{3};
    Expect(bad, exr::Error::invalid_header, "unknown level mode");
    bad = tile; bad[Value(tile, "tiles") + 8] = std::byte{1};
    Expect(bad, exr::Error::corrupt_data, "mipmap levels missing");
    const auto channels = Value(scan, "channels"); // "A", 0, type, linear and reserved, x and y sampling: 18 bytes each
    bad = scan; Put32(bad, channels + 2, 3);
    Expect(bad, exr::Error::invalid_header, "unknown pixel type");
    bad = scan; Put32(bad, channels + 10, 0);
    Expect(bad, exr::Error::invalid_header, "zero sampling");
    bad = scan; Put32(bad, channels + 10, 3);
    Expect(bad, exr::Error::invalid_header, "sampling that does not divide the window");
    bad = scan; Put32(bad, channels + 10, 2);
    Expect(bad, exr::Error::unsupported_sampling, "reduced alpha");
    bad = scan; bad[channels] = std::byte{'C'};
    Expect(bad, exr::Error::invalid_header, "unsorted channels");
    bad = tile; bad[Value(tile, "channels")] = std::byte{'Z'};
    Expect(bad, exr::Error::no_color_channels, "depth only");
    bad = scan; Put32(bad, channels - 4, 0x80000000u);
    Expect(bad, exr::Error::invalid_header, "negative attribute size");
    bad = scan; Put32(bad, channels - 4, 0x7fffffffu);
    Expect(bad, exr::Error::truncated, "attribute beyond the file");
    bad = scan; bad[Attribute(scan, "compression")] = std::byte{'k'};
    Expect(bad, exr::Error::invalid_header, "missing compression");
    bad = scan; bad[Value(scan, "lineOrder")] = std::byte{9};
    Expect(bad, exr::Error::invalid_header, "unknown line order");

    const std::size_t table = scan.size() - 2 * 40 - 16;
    bad = scan; Put32(bad, table, 0);
    Expect(bad, exr::Error::incomplete_file, "zero offset");
    bad = scan; Put32(bad, table, 8);
    Expect(bad, exr::Error::corrupt_data, "offset into the header");
    bad = scan; Put32(bad, table + 4, 1);
    Expect(bad, exr::Error::truncated, "offset beyond the file");
    bad = scan; Put32(bad, table, Get32(scan, table + 8));
    Expect(bad, exr::Error::corrupt_data, "two entries naming one chunk");
    bad = scan; Put32(bad, table + 16 + 4, 31);
    Expect(bad, exr::Error::corrupt_data, "short plain chunk");
    bad = scan; Put32(bad, table + 16 + 4, 33);
    Expect(bad, exr::Error::corrupt_data, "chunk larger than its pixels");
}
// Writes just enough of the format for files no library would produce.
struct Writer {
    File bytes;
    void u8(std::uint32_t v) { bytes.push_back(static_cast<std::byte>(v & 0xff)); }
    void u16(std::uint32_t v) { u8(v); u8(v >> 8); }
    void u32(std::uint32_t v) { u16(v); u16(v >> 16); }
    void text(std::string_view v) { for (const char c : v) u8(static_cast<unsigned char>(c)); }
    void attribute(std::string_view name, std::string_view type, std::uint32_t size) { text(name); u8(0); text(type); u8(0); u32(size); }
    void window(std::string_view name, std::uint32_t low, std::uint32_t high) { attribute(name, "box2i", 16); u32(low); u32(low); u32(high); u32(high); }
    void header(std::uint32_t compression, std::uint32_t low, std::uint32_t high, std::uint32_t displayHigh) {
        attribute("channels", "chlist", 19); text("Y"); u8(0); u32(1); u32(0); u32(1); u32(1); u8(0);
        attribute("compression", "compression", 1); u8(compression);
        window("dataWindow", low, high); window("displayWindow", 0, displayHigh);
    }
    void tiles(std::uint32_t width, std::uint32_t height) { attribute("tiles", "tiledesc", 9); u32(width); u32(height); u8(0); }
};
// A dropped part of 2^32 x 2^32 tiles must not wrap to "no chunks" and pass as intact.
void HugeTileGrid() {
    const auto build = [](bool huge) {
        Writer out;
        out.u32(20000630); out.u32(0x1002);
        for (int part = 0; part < 2; ++part) {
            const bool absurd = huge && part == 1;
            out.header(0, absurd ? 0x80000000u : 0, absurd ? 0x7fffffffu : 0, 0);
            const std::string_view type = part ? "tiledimage" : "scanlineimage";
            out.attribute("name", "string", 1); out.text(part ? "b" : "a");
            out.attribute("type", "string", static_cast<std::uint32_t>(type.size())); out.text(type);
            if (part) out.tiles(1, 1);
            out.attribute("chunkCount", "int", 4); out.u32(absurd ? 0 : 1);
            out.u8(0);
        }
        out.u8(0);
        const auto tables = static_cast<std::uint32_t>(out.bytes.size()), data = tables + (huge ? 8 : 16);
        out.u32(data); out.u32(0);
        if (!huge) { out.u32(data + 14); out.u32(0); }
        out.u32(0); out.u32(0); out.u32(2); out.u16(0x3c00);
        if (!huge) { out.u32(1); for (int i = 0; i < 4; ++i) out.u32(0); out.u32(2); out.u16(0x3c00); }
        return out.bytes;
    };
    Expect(build(false), exr::Error::none, "small second part");
    Expect(build(true), exr::Error::truncated, "second part with 2^64 tiles");
}
// Black tiles of 8x16 half values, each a PIZ chunk with its own code table.
File PizTiles(std::uint32_t across, std::uint32_t down, std::uint32_t repeatSymbol, bool overlong = false) {
    std::string bits;
    const auto put = [&](std::uint32_t value, int width) { while (width--) bits.push_back((value >> width) & 1 ? '1' : '0'); };
    const auto pad = [&] { while (bits.size() % 8) bits.push_back('0'); };
    put(1, 6); // value 0 and the repeat code have 1-bit codes, everything between is unused
    std::uint32_t unused = repeatSymbol - 1 + (overlong ? 2 : 0);
    for (; unused >= 6; unused -= std::min(unused, 261u)) { put(63, 6); put(std::min(unused, 261u) - 6, 8); }
    if (unused) throw std::runtime_error("test table needs a short run");
    put(1, 6);
    pad();
    const auto table = bits.size();
    put(0, 1); put(1, 1); put(127, 8); // one 0, repeated 127 times
    const auto stream = static_cast<std::uint32_t>(bits.size() - table);
    pad();
    const auto packed = static_cast<std::uint32_t>(bits.size() / 8), body = 4 + 4 + 20 + packed;
    Writer out;
    out.u32(20000630); out.u32(0x202);
    out.attribute("channels", "chlist", 19); out.text("Y"); out.u8(0); out.u32(1); out.u32(0); out.u32(1); out.u32(1); out.u8(0);
    out.attribute("compression", "compression", 1); out.u8(4);
    for (const auto window : {"dataWindow", "displayWindow"}) {
        out.attribute(window, "box2i", 16);
        out.u32(0); out.u32(0); out.u32(across * 8 - 1); out.u32(down * 16 - 1);
    }
    out.tiles(8, 16);
    out.u8(0);
    const auto data = static_cast<std::uint32_t>(out.bytes.size()) + across * down * 8;
    for (std::uint32_t i = 0; i < across * down; ++i) { out.u32(data + i * (20 + body)); out.u32(0); }
    for (std::uint32_t i = 0; i < across * down; ++i) {
        out.u32(i % across); out.u32(i / across); out.u32(0); out.u32(0); out.u32(body);
        out.u16(8191); out.u16(0); // no value but 0
        out.u32(20 + packed);
        out.u32(0); out.u32(repeatSymbol); out.u32(static_cast<std::uint32_t>(table / 8)); out.u32(stream); out.u32(0);
        for (std::size_t at = 0; at < bits.size(); at += 8) {
            std::uint32_t value = 0;
            for (std::size_t bit = 0; bit < 8; ++bit) value = value * 2 + (bits[at + bit] == '1');
            out.u8(value);
        }
    }
    return out.bytes;
}
void PizTables() {
    Expect(PizTiles(1, 1, 7), exr::Error::none, "PIZ table with the shortest long run");
    Expect(PizTiles(1, 1, 1 + 4 * 261), exr::Error::none, "PIZ table with long runs");
    Expect(PizTiles(1, 1, 4 * 261 - 1, true), exr::Error::corrupt_data, "PIZ run beyond the last symbol");
    // The most tiles admitted. Setup that touches all 65537 symbols per tile takes over 30 s.
    // Unoptimized and sanitizer builds take a sixteenth, so that the bound means the same everywhere.
#ifdef NDEBUG
    constexpr std::uint32_t down = 256;
#else
    constexpr std::uint32_t down = 16;
#endif
    const auto many = PizTiles(512, down, 1);
    const auto start = std::clock();
    const auto decoded = exr::Decode(many);
    const auto seconds = static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC;
    Check(decoded && decoded.image.width == 4096 && decoded.image.rgba8[0] == 0 && decoded.image.rgba8[3] == 255, "tiny PIZ tiles: " + decoded.message);
    Check(seconds < 20, "tiny PIZ tiles took too long");
    std::printf("%u PIZ tiles: %.1f s\n", 512 * down, seconds);
}
void LimitBoundaries() {
    const auto& scan = Sample(0); // 4x2, two chunks of 32 bytes, 4 channels, 1 part
    const auto pair = [&](auto member, std::uint64_t exact, exr::Error error, const char* what) {
        exr::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(exact);
        Expect(scan, exr::Error::none, std::string(what) + " at the limit", {}, limits);
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(exact - 1);
        Expect(scan, error, std::string(what) + " above the limit", {}, limits);
    };
    pair(&exr::Limits::maximumSourceBytes, scan.size(), exr::Error::source_limit, "source size");
    pair(&exr::Limits::maximumPixels, 8, exr::Error::dimension_limit, "pixels");
    pair(&exr::Limits::maximumModelBytes, 32, exr::Error::dimension_limit, "model bytes");
    pair(&exr::Limits::maximumExpandedBytes, 64, exr::Error::expansion_limit, "expanded bytes");
    pair(&exr::Limits::maximumChunkBytes, 32, exr::Error::expansion_limit, "chunk bytes");
    pair(&exr::Limits::maximumChunks, 2, exr::Error::expansion_limit, "chunks");
    pair(&exr::Limits::maximumDimension, 4, exr::Error::dimension_limit, "dimension");
    pair(&exr::Limits::maximumChannels, 4, exr::Error::header_limit, "channels");
    pair(&exr::Limits::maximumAttributes, 8, exr::Error::header_limit, "attributes");
    exr::Limits limits;
    limits.maximumParts = 3;
    Expect(Named("multipart"), exr::Error::none, "parts at the limit", {}, limits);
    limits.maximumParts = 2;
    Expect(Named("multipart"), exr::Error::header_limit, "parts above the limit", {}, limits);
}
void Damage() {
    std::uint32_t seed = 20000630;
    const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    std::vector<File> sources{Sample(0), Sample(1), Hex(fixture::file_dwaa)};
    for (const auto& item : fixture::cases)
        if (item.layer[0] == 0 && std::strcmp(item.name, "window_data")) sources.push_back(Hex(item.file));
    unsigned survived = 0, refused = 0;
    exr::Limits limits;
    limits.maximumPixels = 1 << 20; // keeps mutated windows cheap; the rest are the defaults
    exr::Options options;
    options.dataWindow = true;
    for (const auto& source : sources) {
        for (std::size_t cut = 0; cut < source.size(); cut += source.size() > 6000 ? 5 : 1) {
            const File partial(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(cut)); // exact heap extent for sanitizers
            const auto decoded = exr::Decode(partial);
            Check(!decoded && decoded.image.rgba8.empty(), "truncated input accepted at " + std::to_string(cut));
        }
        for (int round = 0; round < 1200; ++round) {
            auto mutated = source;
            const auto edits = 1 + next() % 4;
            // Half of the rounds aim at the header and offset tables, the rest anywhere.
            const auto range = round % 2 ? mutated.size() : std::min<std::size_t>(mutated.size(), 500);
            for (std::uint32_t i = 0; i < edits; ++i) {
                const auto at = next() % range;
                const auto pick = next() % 4;
                mutated[at] = pick == 0 ? std::byte{0xff} : pick == 1 ? std::byte{0} : pick == 2 ? mutated[at] ^ static_cast<std::byte>(1u << (next() % 8)) : static_cast<std::byte>(next() & 0xff);
            }
            const auto decoded = exr::Decode(mutated, options, limits);
            if (decoded) {
                Check(decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4, "mutated input gave an inconsistent image");
                ++survived;
            } else {
                Check(decoded.image.rgba8.empty() && !decoded.message.empty(), "mutated input failed without a reason");
                ++refused;
            }
        }
    }
    Check(survived > 0 && refused > 0, "the mutation sweep proved nothing");
    std::printf("mutations: %u refused, %u decoded\n", refused, survived);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_exr_register(formats);
    // A plain encoder that makes the decoded pixels visible to the generic route.
    registry::FormatInfo raw;
    raw.id = "rgba"; raw.name = "raw"; raw.family = "image"; raw.extensions = {"rgba"}; raw.mediaType = "application/octet-stream";
    formats.addFormat(raw);
    registry::Encoder encoder;
    encoder.format = "rgba"; encoder.model = std::string(registry::kind::image);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
        registry::Encoded result;
        for (const auto value : image.rgba8) result.bytes.push_back(std::byte{value});
        return result;
    };
    formats.addEncoder(encoder);
    Check(formats.format("exr") && formats.formatForFileName("Render.EXR") == formats.format("exr"), "format lookup failed");
    Check(formats.samples().size() == 2, "samples missing");
    const auto reported = [](const registry::Registry::Conversion& conversion, std::string_view name) {
        for (const auto& [key, value] : conversion.report)
            if (key == name) return value;
        return std::string();
    };
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "rgba", sample.bytes);
        Check(bool(converted) && converted.bytes.size() == 32 && converted.route == "decode:image:encode", "sample did not convert");
        Check(formats.format("exr")->sniff(sample.bytes), "sniff rejected its own sample");
        Check(reported(converted, "clipped_pixels") != "" && reported(converted, "max_luminance") != "" && reported(converted, "lossy_output") == "true", "report incomplete");
        Check(formats.convert(sample.format, "rgba", sample.bytes).bytes == converted.bytes, "route is not deterministic");
    }
    const auto& bytes = formats.samples().front().bytes;
    const auto run = [&](const char* name, const char* value) {
        registry::Options options;
        options.set(name, value);
        return formats.convert("exr", "rgba", bytes, options);
    };
    Check(reported(run("exposure_stops", "-1.5"), "exposure_stops") == "-1.5", "fractional exposure refused");
    Check(bool(run("tonemap", "reinhard")) && bool(run("window", "data")) && bool(run("premultiplied", "false")) && bool(run("layer", "")), "an option was refused");
    for (const auto& [name, value] : {std::pair{"exposure_stops", "33"}, {"exposure_stops", "nan"}, {"exposure_stops", "1x"}, {"exposure_stops", ""},
             {"tonemap", "aces"}, {"window", "all"}, {"premultiplied", "maybe"}, {"quality", "5"}}) {
        const auto failed = run(name, value);
        Check(!failed && failed.failure->code == "invalid_options", std::string("bad option accepted: ") + name + "=" + value);
    }
    Check(run("layer", "missing").failure->code == "layer_not_found", "missing layer accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 31;
    Check(formats.convert("exr", "rgba", bytes, {}, limits).failure->code == "dimension_limit", "registry model limit ignored");
    limits.maximumModelBytes = 32;
    Check(bool(formats.convert("exr", "rgba", bytes, {}, limits)), "registry model limit is off by one");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(exr::revision).c_str());
            return 0;
        }
    try {
        Oracle();
        Reports();
        Rejections();
        HugeTileGrid();
        PizTables();
        LimitBoundaries();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("OpenEXR format checks passed: %u\n", checks);
    return 0;
}
