#include "arken_fmt_xcf_v1/xcf.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace xcf = arken::fmt::xcf;
namespace registry = arken::file_conversion::v1::registry;
using File = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

struct Fixture {
    const char* name;
    std::uint32_t width, height;
    const char *file, *expected;
};
constexpr Fixture fixtures[] = {
#include "fixtures.inc"
};
File Hex(const char* text) {
    const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
    File out;
    for (; *text; text += 2) out.push_back(static_cast<std::byte>(digit(text[0]) * 16 + digit(text[1])));
    return out;
}
const Fixture& Named(std::string_view name) {
    for (const auto& f : fixtures)
        if (name == f.name) return f;
    throw std::runtime_error("no fixture " + std::string(name));
}

// ---- A second, structural writer: any tile coding, any number of tiles, raw properties ----
struct Property {
    std::uint32_t type;
    std::vector<std::uint32_t> words;
};
using Source = std::function<std::uint8_t(std::uint32_t x, std::uint32_t y, std::uint32_t channel)>;
struct Item {
    std::uint32_t width = 4, height = 4, type = 1;
    std::vector<Property> properties;
    Source pixel = [](auto x, auto y, auto c) { return static_cast<std::uint8_t>(c == 3 ? 255 : x * 40 + y * 9 + c * 60); };
    Source mask = nullptr;
    std::uint32_t effects = 0; // 1: one hidden filter, 2: one visible filter
    bool noPixels = false, noTiles = false, effectMask = false;
};
struct Picture {
    std::uint32_t version = 1, width = 4, height = 4, base = 0, precision = 150;
    std::uint8_t compression = 1;
    std::vector<Item> layers = {Item{}};
    std::uint32_t channels = 0, paths = 0;
    std::vector<Property> properties;
    std::vector<std::uint8_t> colormap;
};
class Writer {
public:
    explicit Writer(const Picture& picture) : p_(picture) {
        text("gimp xcf ");
        char version[5] = "file";
        if (p_.version) std::snprintf(version, sizeof version, "v%03u", p_.version % 1000);
        text(version);
        u8(0);
        u32(p_.width);
        u32(p_.height);
        u32(p_.base);
        if (p_.version >= 4) u32(p_.precision);
        if (!p_.colormap.empty()) {
            const auto count = p_.version ? p_.colormap.size() / 3 : p_.colormap.size();
            u32(1);
            u32(static_cast<std::uint32_t>(count + 4)); // the wrong length old GIMP versions wrote
            u32(static_cast<std::uint32_t>(count));
            for (const auto b : p_.colormap) u8(b);
        }
        u32(17);
        u32(1);
        u8(p_.compression);
        list(p_.properties);
        const auto slots = reserve(p_.layers.size() + 1);
        const auto channelSlots = reserve(p_.channels + 1);
        const auto pathSlots = p_.version >= 18 ? reserve(p_.paths + 1) : 0;
        for (std::size_t i = 0; i < p_.layers.size(); ++i) {
            patch(slots + i * offsetBytes());
            layer(p_.layers[i]);
        }
        for (std::size_t i = 0; i < p_.channels; ++i) {
            patch(channelSlots + i * offsetBytes());
            channel(p_.width, p_.height, [](auto x, auto, auto) { return static_cast<std::uint8_t>(x); });
        }
        for (std::size_t i = 0; i < p_.paths; ++i) { // name, payload size, properties, version, no strokes
            patch(pathSlots + i * offsetBytes());
            name("path");
            u32(16);
            list({});
            u32(1);
            u32(0);
        }
    }
    File bytes;

private:
    const Picture& p_;
    [[nodiscard]] std::size_t offsetBytes() const { return p_.version >= 11 ? 8 : 4; }
    void u8(std::uint32_t v) { bytes.push_back(static_cast<std::byte>(v & 255)); }
    void u32(std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) u8(v >> s);
    }
    void text(std::string_view s) {
        for (const char c : s) u8(static_cast<unsigned char>(c));
    }
    void name(std::string_view s) {
        u32(static_cast<std::uint32_t>(s.size() + 1));
        text(s);
        u8(0);
    }
    void list(const std::vector<Property>& properties) {
        for (const auto& property : properties) {
            u32(property.type);
            u32(static_cast<std::uint32_t>(property.words.size() * 4));
            for (const auto w : property.words) u32(w);
        }
        u32(0);
        u32(0);
    }
    std::size_t reserve(std::size_t count) {
        const auto at = bytes.size();
        bytes.resize(at + count * offsetBytes());
        return at;
    }
    void patch(std::size_t at) {
        const auto value = static_cast<std::uint64_t>(bytes.size());
        for (std::size_t i = 0; i < offsetBytes(); ++i) bytes[at + i] = static_cast<std::byte>((value >> (8 * (offsetBytes() - 1 - i))) & 255);
    }
    void layer(const Item& item) {
        u32(item.width);
        u32(item.height);
        u32(item.type);
        name("layer");
        list(item.properties);
        const auto slots = reserve(2);
        std::size_t effect = 0;
        if (p_.version >= 20) {
            effect = reserve(item.effects ? 2 : 1);
        }
        if (!item.noPixels) {
            patch(slots);
            const std::uint32_t channels = (p_.base == 0 ? 3u : 1u) + (item.type & 1u);
            hierarchy(item.width, item.height, channels, item.noTiles ? nullptr : item.pixel);
        }
        if (item.mask) {
            patch(slots + offsetBytes());
            channel(item.width, item.height, item.mask);
        }
        if (item.effects) {
            patch(effect);
            name("blur");
            name("icon");
            name("gegl:gaussian-blur");
            if (p_.version >= 22) name("0:0");
            list({{8, {item.effects == 2 ? 1u : 0u}}});
            const auto slot = reserve(1);
            if (item.effectMask) {
                patch(slot);
                channel(item.width, item.height, [](auto x, auto, auto) { return static_cast<std::uint8_t>(x); });
            }
        }
    }
    void channel(std::uint32_t width, std::uint32_t height, const Source& source) {
        u32(width);
        u32(height);
        name("channel");
        list({});
        const auto slot = reserve(1);
        patch(slot);
        hierarchy(width, height, 1, source);
    }
    void hierarchy(std::uint32_t width, std::uint32_t height, std::uint32_t channels, const Source& source) {
        u32(width);
        u32(height);
        u32(channels);
        const auto level = reserve(2);
        patch(level);
        u32(width);
        u32(height);
        if (!source) {
            reserve(1);
            return;
        }
        const auto columns = (width + 63) / 64, rows = (height + 63) / 64;
        const auto slots = reserve(std::size_t(columns) * rows + 1);
        for (std::uint32_t t = 0; t < columns * rows; ++t) {
            patch(slots + t * offsetBytes());
            const auto x0 = t % columns * 64, y0 = t / columns * 64;
            std::vector<std::uint8_t> tile;
            for (auto y = y0; y < std::min(height, y0 + 64); ++y)
                for (auto x = x0; x < std::min(width, x0 + 64); ++x)
                    for (std::uint32_t c = 0; c < channels; ++c) tile.push_back(source(x, y, c));
            if (p_.compression == 1) runs(tile, channels);
            else if (p_.compression == 2) deflateStored(tile);
            else for (const auto b : tile) u8(b);
        }
    }
    void runs(const std::vector<std::uint8_t>& tile, std::uint32_t channels) {
        const auto pixels = tile.size() / channels;
        for (std::uint32_t c = 0; c < channels; ++c) {
            const auto at = [&](std::size_t i) { return tile[i * channels + c]; };
            for (std::size_t i = 0; i < pixels;) {
                std::size_t run = 1;
                while (i + run < pixels && at(i + run) == at(i)) ++run;
                if (run > 1) {
                    if (run <= 127) u8(static_cast<std::uint32_t>(run - 1));
                    else {
                        u8(127);
                        u8(static_cast<std::uint32_t>(run >> 8));
                        u8(static_cast<std::uint32_t>(run));
                    }
                    u8(at(i));
                } else {
                    while (i + run < pixels && (i + run + 1 >= pixels || at(i + run) != at(i + run + 1))) ++run;
                    if (run <= 127) u8(static_cast<std::uint32_t>(256 - run));
                    else {
                        u8(128);
                        u8(static_cast<std::uint32_t>(run >> 8));
                        u8(static_cast<std::uint32_t>(run));
                    }
                    for (std::size_t k = 0; k < run; ++k) u8(at(i + k));
                }
                i += run;
            }
        }
    }
    void deflateStored(const std::vector<std::uint8_t>& tile) {
        u8(0x78);
        u8(0x01);
        u8(1);
        const auto n = static_cast<std::uint32_t>(tile.size());
        u8(n);
        u8(n >> 8);
        u8(~n);
        u8(~n >> 8);
        std::uint32_t a = 1, b = 0;
        for (const auto v : tile) {
            u8(v);
            a = (a + v) % 65521;
            b = (b + a) % 65521;
        }
        u32((b << 16) | a);
    }
};
File Write(const Picture& picture) { return std::move(Writer(picture).bytes); }

void Fixtures() {
    for (const auto& fixture : fixtures) {
        const auto file = Hex(fixture.file), expected = Hex(fixture.expected);
        const auto decoded = xcf::Decode(file);
        Check(bool(decoded), std::string(fixture.name) + ": " + std::string(xcf::ErrorCode(decoded.error)) + " " + decoded.detail);
        Check(decoded.image.width == fixture.width && decoded.image.height == fixture.height &&
              decoded.image.rgba8.size() == expected.size(), std::string(fixture.name) + ": wrong size");
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const int difference = int(decoded.image.rgba8[i]) - std::to_integer<int>(expected[i]);
            Check(difference >= -1 && difference <= 1, std::string(fixture.name) + ": byte " + std::to_string(i) + " differs by " + std::to_string(difference));
        }
        Check(xcf::Decode(file).image.rgba8 == decoded.image.rgba8, std::string(fixture.name) + ": not deterministic");
    }
}
// Exact pixels across tile borders, every tile coding and every offset width.
void Tiles() {
    for (const std::uint32_t version : {0u, 1u, 3u, 7u, 10u, 11u, 14u, 20u, 27u})
        for (const std::uint8_t compression : {0, 1, 2})
            for (const std::uint32_t side : {1u, 63u, 64u, 65u, 130u}) {
                Picture picture;
                picture.version = version;
                picture.compression = compression;
                picture.width = side;
                picture.height = side == 130 ? 70 : side;
                picture.channels = 2;
                Item item;
                item.width = picture.width;
                item.height = picture.height;
                item.pixel = [](auto x, auto y, auto c) {
                    return static_cast<std::uint8_t>(c == 0 ? x * 3 : c == 1 ? y / 7 : c == 2 ? x ^ y : (y % 9 ? 255 : 1 + x % 200));
                };
                picture.layers = {item};
                const auto decoded = xcf::Decode(Write(picture));
                Check(bool(decoded), "tiles: " + std::string(xcf::ErrorCode(decoded.error)));
                Check(decoded.summary.channelsDropped == 2, "channels not counted");
                for (std::uint32_t y = 0; y < picture.height; ++y)
                    for (std::uint32_t x = 0; x < picture.width; ++x)
                        for (std::uint32_t c = 0; c < 4; ++c)
                            if (decoded.image.rgba8[(std::size_t(y) * picture.width + x) * 4 + c] != item.pixel(x, y, c))
                                Check(false, "tile pixel differs");
            }
}
void ExpectFailure(const File& file, xcf::Error error, const std::string& what, const xcf::DecodeOptions& options = {}, const xcf::Limits& limits = {}) {
    const auto decoded = xcf::Decode(file, options, limits);
    Check(decoded.error == error, what + ": got " + std::string(xcf::ErrorCode(decoded.error)));
    Check(decoded.image.rgba8.empty() && decoded.image.width == 0, what + ": partial image");
    Check(!xcf::ErrorMessage(decoded).empty(), what + ": no message");
}
void Rejections() {
    using E = xcf::Error;
    const auto valid = Write({});
    Check(bool(xcf::Decode(valid)), "valid file rejected");
    auto bad = valid;
    bad[0] = std::byte{'G'};
    ExpectFailure(bad, E::wrong_magic, "magic");
    ExpectFailure({}, E::wrong_magic, "empty");
    const auto with = [&](auto&& change, E error, const std::string& what, const xcf::DecodeOptions& options = {}) {
        Picture picture;
        change(picture);
        ExpectFailure(Write(picture), error, what, options);
    };
    with([](Picture& p) { p.version = 28; }, E::unsupported_version, "version");
    with([](Picture& p) { p.version = 7; p.precision = 400; }, E::unsupported_precision, "precision 400");
    with([](Picture& p) { p.version = 7; p.precision = 151; }, E::unsupported_precision, "precision 151");
    with([](Picture& p) { p.version = 4; p.precision = 5; }, E::unsupported_precision, "precision v4");
    with([](Picture& p) { p.version = 5; p.precision = 600; }, E::unsupported_precision, "precision v5");
    with([](Picture& p) { p.compression = 3; }, E::unsupported_compression, "fractal");
    with([](Picture& p) { p.width = 0; }, E::invalid_dimensions, "empty canvas");
    with([](Picture& p) { p.base = 3; }, E::invalid_layout, "base type");
    with([](Picture& p) { p.base = 2; p.layers[0].type = 5; }, E::invalid_colormap, "no colormap");
    with([](Picture& p) { p.base = 2; p.layers[0].type = 5; p.colormap = {1, 2, 3}; p.layers[0].pixel = [](auto, auto, auto) { return std::uint8_t{1}; }; },
         E::invalid_colormap, "index outside the colormap");
    with([](Picture& p) { p.layers[0].type = 3; }, E::invalid_layout, "layer type");
    with([](Picture& p) { p.layers[0].properties = {{5, {0}}}; }, E::unsupported_floating_selection, "floating selection");
    with([](Picture& p) { p.version = 25; p.layers[0].properties = {{48, {0}}}; p.layers[0].noPixels = true; }, E::unsupported_link_layer, "link layer");
    with([](Picture& p) { p.layers[0].noPixels = true; }, E::invalid_layout, "no hierarchy");
    with([](Picture& p) { p.layers[0].properties = {{30, {0, 0}}}; }, E::invalid_layer_tree, "missing parent");
    with([](Picture& p) { p.layers.push_back(p.layers[0]); p.layers[1].properties = {{30, {0, 0}}}; }, E::invalid_layer_tree, "parent is no group");
    with([](Picture& p) { p.layers[0].properties = {{30, std::vector<std::uint32_t>(34, 0)}}; }, E::depth_limit, "deep path");
    with([](Picture& p) { p.version = 20; p.layers[0].effects = 2; }, E::unsupported_layer_effect, "visible filter");
    // Blend modes: rejected by name above other layers, accepted at the bottom, ignorable on request.
    const std::pair<std::uint32_t, std::string_view> modes[] = {{1, "dissolve"}, {2, "behind (legacy)"}, {22, "color erase (legacy)"},
        {24, "lch hue"}, {25, "lch chroma"}, {26, "lch color"}, {27, "lch lightness"}, {29, "behind"}, {57, "color erase"},
        {58, "erase"}, {59, "merge"}, {60, "split"}, {62, "number 62"}, {0xffffffffu, "number 4294967295"}};
    for (const auto& [mode, name] : modes) {
        Picture picture;
        picture.version = 10;
        picture.layers = {Item{}, Item{}};
        picture.layers[0].properties = {{7, {mode}}};
        const auto file = Write(picture);
        const auto decoded = xcf::Decode(file);
        Check(decoded.error == E::unsupported_blend_mode && decoded.detail == name, "blend mode not named: " + decoded.detail);
        const auto forced = xcf::Decode(file, {.ignoreBlendModes = true});
        Picture plain;
        plain.version = 10;
        Check(bool(forced) && forced.summary.blendModesIgnored == 1 && forced.summary.ignoredModes.at(0) == name, "blend mode not ignored");
        Check(forced.image.rgba8 == xcf::Decode(Write(plain)).image.rgba8, "ignored mode is not Normal");
        picture.layers.pop_back();
        Check(bool(xcf::Decode(Write(picture))) == (mode != 1 && mode < 62), "bottom layer mode");
        picture.layers[0].properties.push_back({8, {0}});
        Check(bool(xcf::Decode(Write(picture))), "hidden layer mode");
    }
    with([](Picture& p) {
        p.version = 10;
        p.layers = {Item{}, Item{}};
        p.layers[0].properties = {{7, {30}}, {37, {3}}};
    }, E::unsupported_color_space, "Lab blending");
    // Tile damage, also where nothing is drawn.
    for (const bool hidden : {false, true}) {
        Picture picture;
        picture.layers[0].pixel = [](auto, auto, auto) { return std::uint8_t{7}; };
        if (hidden) picture.layers[0].properties = {{8, {0}}};
        auto file = Write(picture);
        file[file.size() - 2] = std::byte{16}; // 17 repeats in a 16 pixel tile
        ExpectFailure(file, E::invalid_tile, "run past the tile");
        picture.compression = 2;
        file = Write(picture);
        file.back() ^= std::byte{1};
        ExpectFailure(file, E::invalid_tile, "Adler-32");
    }
}
void Structure() {
    // Version 0 colormaps hold no colours: a grey ramp, reported. Wrong stored lengths are tolerated.
    Picture picture;
    picture.version = 0;
    picture.base = 2;
    picture.colormap = {9, 9, 9, 9};
    picture.layers[0].type = 4;
    picture.layers[0].pixel = [](auto x, auto, auto) { return static_cast<std::uint8_t>(x); };
    auto decoded = xcf::Decode(Write(picture));
    Check(bool(decoded) && decoded.summary.grayscaleColormapSubstituted && decoded.image.rgba8[12] == 3 && decoded.image.rgba8[15] == 255, "version 0 colormap");
    // A stale index under a transparent pixel is harmless.
    picture.version = 1;
    picture.colormap = {1, 2, 3};
    picture.layers[0].type = 5;
    picture.layers[0].pixel = [](auto, auto, auto c) { return static_cast<std::uint8_t>(c ? 0 : 200); };
    decoded = xcf::Decode(Write(picture));
    Check(bool(decoded) && decoded.image.rgba8 == std::vector<std::uint8_t>(64, 0), "transparent index");
    // Filters: hidden ones are dropped and counted, visible ones on request.
    picture = {};
    picture.version = 22;
    picture.layers[0].effects = 1;
    decoded = xcf::Decode(Write(picture));
    Check(bool(decoded) && decoded.summary.effectsDropped == 1, "hidden filter");
    picture.layers[0].effects = 2;
    decoded = xcf::Decode(Write(picture), {.ignoreEffects = true});
    Check(bool(decoded) && decoded.summary.effectsDropped == 1, "ignored filter");
    // A mask on a filter is checked although the filter is not drawn.
    picture.layers[0].effectMask = true;
    const auto masked = Write(picture);
    picture.layers[0].effectMask = false;
    const auto unmasked = Write(picture).size();
    Check(bool(xcf::Decode(masked, {.ignoreEffects = true})), "filter mask");
    for (std::size_t cut = unmasked; cut < masked.size(); ++cut)
        Check(!xcf::Decode(std::span(masked).first(cut), {.ignoreEffects = true}), "truncated filter mask accepted");
    // Paths (their own list since version 18) are dropped and counted, but a cut one is damage.
    picture = {};
    picture.version = 18;
    picture.paths = 2;
    const auto pathed = Write(picture);
    decoded = xcf::Decode(pathed);
    Check(bool(decoded) && decoded.summary.pathsDropped == 2, "paths not counted");
    for (std::size_t cut = 0; cut < pathed.size(); ++cut) Check(!xcf::Decode(std::span(pathed).first(cut)), "truncated path accepted");
    // A hidden link layer needs no stored pixels.
    picture = {};
    picture.version = 25;
    picture.layers.push_back(Item{});
    picture.layers[0].properties = {{8, {0}}, {48, {0}}};
    picture.layers[0].noPixels = true;
    decoded = xcf::Decode(Write(picture));
    Check(bool(decoded) && decoded.summary.layersHidden == 1 && decoded.image.rgba8[3] != 0, "hidden link layer");
    // A level without tiles is all zero.
    picture = {};
    picture.layers[0].noTiles = true;
    decoded = xcf::Decode(Write(picture));
    Check(bool(decoded) && decoded.summary.layersEmpty == 1 && decoded.image.rgba8 == std::vector<std::uint8_t>(64, 0), "empty level");
    // Not-a-number samples become zero and are counted.
    picture = {};
    picture.version = 12;
    picture.precision = 500;
    picture.compression = 0;
    picture.base = 1;
    picture.layers[0].type = 2;
    picture.layers[0].width = 2;
    picture.layers[0].height = 1;
    picture.layers[0].pixel = [](auto, auto, auto) { return std::uint8_t{0x3c}; };
    auto file = Write(picture);
    file.resize(file.size() - 2); // the writer stored one byte per sample: supply both 16-bit samples
    const std::size_t bytesPerPixel = file.size() - 8 - 16 - 16 - 1;
    Check(file[bytesPerPixel] == std::byte{1}, "test writer layout");
    file[bytesPerPixel] = std::byte{2};
    for (const auto b : {0x7e, 0x00, 0x3c, 0x00}) file.push_back(static_cast<std::byte>(b));
    decoded = xcf::Decode(file);
    Check(bool(decoded) && decoded.summary.nonFiniteSamples == 1 && decoded.image.rgba8[0] == 0 && decoded.image.rgba8[4] == 255, "not a number");
    Check(decoded.image.sourceBitsPerChannel == 16, "source bits");
}
void Truncation() {
    for (const auto* name : {"mode_00", "mode_30", "groups_nested_masked", "outside_and_hidden", "indexed", "precision_600_rgb"}) {
        const auto file = Hex(Named(name).file);
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto decoded = xcf::Decode(std::span(file).first(cut));
            Check(!decoded && decoded.image.rgba8.empty(), std::string(name) + ": truncated input accepted at " + std::to_string(cut));
        }
    }
    Picture picture;
    picture.channels = 1;
    picture.version = 18;
    for (const std::uint8_t compression : {0, 1, 2}) {
        picture.compression = compression;
        const auto file = Write(picture);
        for (std::size_t cut = 0; cut < file.size(); ++cut) Check(!xcf::Decode(std::span(file).first(cut)), "truncated channel accepted");
    }
}
void Mutations() {
    std::uint32_t seed = 0x584346;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    xcf::Limits limits;
    limits.maximumPixels = 1 << 20;
    limits.maximumDecodedBytes = 64 << 20;
    unsigned accepted = 0, rejected = 0;
    for (const auto& fixture : fixtures) {
        const auto file = Hex(fixture.file);
        for (int round = 0; round < 300; ++round) {
            auto changed = file;
            for (std::uint32_t edits = 1 + next() % 4; edits > 0; --edits) {
                const auto at = next() % changed.size();
                constexpr std::uint32_t interesting[] = {0, 1, 127, 128, 255, 64};
                changed[at] = static_cast<std::byte>(next() % 2 ? next() & 255 : interesting[next() % 6]);
            }
            const auto decoded = xcf::Decode(changed, {.ignoreBlendModes = next() % 2 == 0, .ignoreEffects = true}, limits);
            if (decoded) {
                ++accepted;
                Check(decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4, "mutated image size");
            } else {
                ++rejected;
                Check(decoded.image.rgba8.empty() && xcf::ErrorCode(decoded.error) != "unknown", "mutated failure");
            }
        }
    }
    Check(accepted > 1000 && rejected > 1000, "mutation sweep is one-sided");
}
// Finds the smallest admitted value of each limit and checks both sides of the boundary.
template <class Field> void Boundary(const File& file, Field xcf::Limits::*field, xcf::Error error, std::uint64_t expected, const std::string& what) {
    std::uint64_t low = 0, high = xcf::Limits{}.*field;
    const auto run = [&](std::uint64_t value) {
        xcf::Limits limits;
        limits.*field = static_cast<Field>(value);
        return xcf::Decode(file, {}, limits);
    };
    while (low < high) {
        const auto middle = low + (high - low) / 2;
        if (run(middle)) high = middle;
        else low = middle + 1;
    }
    Check(low == expected, what + " boundary is " + std::to_string(low));
    Check(run(low).image.rgba8 == xcf::Decode(file).image.rgba8, what + " changes the picture");
    Check(run(low - 1).error == error, what + " is not reported");
}
void LimitBoundaries() {
    using L = xcf::Limits;
    using E = xcf::Error;
    Picture picture;
    picture.width = 5;
    picture.version = 3;
    picture.layers.assign(4, Item{});
    picture.layers[0].properties = {{29, {}}};
    picture.layers[1].properties = {{29, {}}, {30, {0, 0}}};
    picture.layers[2].properties = {{30, {0, 0, 0}}};
    const auto file = Write(picture);
    Boundary(file, &L::maximumSourceBytes, E::source_limit, file.size(), "source");
    Boundary(file, &L::maximumPixels, E::canvas_limit, 20, "pixels");
    Boundary(file, &L::maximumDimension, E::canvas_limit, 5, "dimension");
    Boundary(file, &L::maximumLayers, E::layer_limit, 4, "layers");
    Boundary(file, &L::maximumDepth, E::depth_limit, 2, "depth");
    Boundary(file, &L::maximumTiles, E::tile_limit, 2, "tiles");
    Boundary(file, &L::maximumProperties, E::property_limit, 10, "properties");
    // Two 4x4 RGBA tiles, the canvas buffer and two group buffers.
    Boundary(file, &L::maximumDecodedBytes, E::decoded_limit, 2 * 64 + 20 * 16 + 2 * 16 * 16, "decoded bytes");
    Boundary(file, &L::maximumWorkingBytes, E::memory_limit, 20 * 16 + 2 * 16 * 16, "working bytes");

    // Blending charges at least four bytes a pixel, and the first item of a stack converts nothing.
    picture = {};
    picture.base = 1;
    picture.layers[0].type = 2;
    picture.layers[0].properties = {{7, {0}}};
    Boundary(Write(picture), &L::maximumDecodedBytes, E::decoded_limit, 16 * 16 + 16 * 4, "narrow pixels");

    // Hostile sharing: thousands of layers that reuse one large pixel store stop at the budget.
    Picture bomb;
    bomb.width = bomb.height = 1024;
    bomb.layers[0].width = bomb.layers[0].height = 1024;
    bomb.layers[0].pixel = [](auto, auto, auto) { return std::uint8_t{9}; };
    auto single = Write(bomb);
    // Rebuild the layer list at the end of the file and point the header's properties past it.
    std::vector<std::byte> many(single.begin(), single.begin() + 26);
    const auto put = [&](std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) many.push_back(static_cast<std::byte>((v >> s) & 255));
    };
    put(17);
    put(1);
    many.push_back(std::byte{1});
    put(0);
    put(0);
    const std::uint32_t count = 5000, shift = (count + 2) * 4 + 9 + 8;
    const std::uint32_t original = 26 + 9 + 8 + 12; // first layer in `single`
    for (std::uint32_t i = 0; i < count; ++i) put(original + shift);
    put(0);
    put(0);
    while (many.size() < 26 + shift) many.push_back({});
    many.insert(many.end(), single.begin() + 26, single.end());
    // Relocate the stored offsets of the copied layer.
    const auto word = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v = (v << 8) | std::to_integer<std::uint32_t>(many.at(at + static_cast<std::size_t>(i)));
        return v;
    };
    const auto move = [&](std::size_t at) {
        const auto v = word(at) + shift;
        for (int i = 0; i < 4; ++i) many.at(at + static_cast<std::size_t>(i)) = static_cast<std::byte>((v >> (24 - 8 * i)) & 255);
        return std::size_t(v);
    };
    const auto hierarchy = move(original + shift + 12 + 4 + 6 + 8);
    const auto level = move(hierarchy + 12);
    for (std::size_t t = 0; t < 256; ++t) move(level + 8 + t * 4);
    xcf::Limits limits;
    limits.maximumDecodedBytes = 64 << 20;
    ExpectFailure(many, E::decoded_limit, "shared pixels", {}, limits);
    limits = {};
    limits.maximumTiles = 1000;
    ExpectFailure(many, E::tile_limit, "shared tiles", {}, limits);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_xcf_register(formats);
    registry::FormatInfo raw;
    raw.id = "raw";
    raw.name = "test";
    raw.family = "image";
    raw.extensions = {"raw"};
    raw.mediaType = "application/octet-stream";
    formats.addFormat(raw);
    registry::Encoder encoder;
    encoder.format = "raw";
    encoder.model = "image";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
        registry::Encoded result;
        for (const auto b : image.rgba8) result.bytes.push_back(static_cast<std::byte>(b));
        return result;
    };
    formats.addEncoder(encoder);
    Check(formats.format("xcf") && formats.formatForFileName("Logo.XCF") == formats.format("xcf"), "format lookup failed");
    Check(formats.format("xcf")->mediaType == "image/x-xcf" && formats.format("xcf")->family == "image", "format description");
    Check(formats.samples().size() == 3, "samples missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("xcf", "raw", sample.bytes);
        Check(bool(converted), "sample " + sample.name + " failed: " + (converted.failure ? converted.failure->code : ""));
        Check(formats.format("xcf")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto pixel = [&](std::size_t i) {
            std::array<int, 4> p{};
            for (std::size_t c = 0; c < 4; ++c) p[c] = std::to_integer<int>(converted.bytes.at(i * 4 + c));
            return p;
        };
        if (sample.name == "rgb-layers-rle") {
            Check(converted.bytes.size() == 48 && pixel(0) == std::array{0, 40, 200, 255}, "rgb sample background");
            Check(pixel(5) == std::array{110, 30, 100, 255}, "rgb sample blend"); // 128/255 of (220, 20, 0) over (0, 40, 200)
        } else if (sample.name == "gray-linear16") {
            Check(pixel(0) == std::array{0, 0, 0, 255} && pixel(1) == std::array{118, 118, 118, 255} && pixel(2) == std::array{255, 255, 255, 255}, "grey sample");
        } else {
            Check(pixel(1) == std::array{0, 255, 0, 255} && pixel(3) == std::array{0, 0, 0, 0}, "indexed sample");
        }
        const auto has = [&](std::string_view key) {
            return std::any_of(converted.report.begin(), converted.report.end(), [&](const auto& e) { return e.first == key; });
        };
        Check(has("layers") && has("flattened") && has("compression") && has("source_bits_per_channel"), "report entries missing");
    }
    const auto& bytes = formats.samples().front().bytes;
    registry::Options options;
    options.set("ignore_blend_modes", "maybe");
    Check(formats.convert("xcf", "raw", bytes, options).failure->code == "invalid_options", "malformed option accepted");
    options = {};
    options.set("quality", "5");
    Check(formats.convert("xcf", "raw", bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 47;
    Check(formats.convert("xcf", "raw", bytes, {}, limits).failure->code == "canvas_limit", "model limit ignored");
    limits.maximumModelBytes = 48;
    Check(bool(formats.convert("xcf", "raw", bytes, {}, limits)), "model limit boundary");
    Picture picture;
    picture.version = 10;
    picture.layers = {Item{}, Item{}};
    picture.layers[0].properties = {{7, {58}}};
    const auto file = Write(picture);
    const auto failed = formats.convert("xcf", "raw", file);
    Check(failed.failure && failed.failure->code == "unsupported_blend_mode" && failed.failure->message.find("'erase'") != std::string::npos, "blend mode not named");
    options = {};
    options.set("ignore_blend_modes", "true");
    options.set("ignore_effects", "true");
    const auto forced = formats.convert("xcf", "raw", file, options);
    Check(bool(forced) && std::find(forced.report.begin(), forced.report.end(), std::pair<std::string, std::string>{"blend_mode_as_normal", "erase"}) != forced.report.end(),
          "ignored blend mode not reported");
}
// Development aid for the corpus and GIMP comparisons in NOTES.md: --decode in.xcf out.rgba [ignore]
int DecodeFile(const char* in, const char* out, bool ignore) {
    std::ifstream stream(in, std::ios::binary);
    const std::vector<char> raw{std::istreambuf_iterator<char>(stream), {}};
    const auto decoded = xcf::Decode(std::as_bytes(std::span(raw)), {ignore, ignore});
    std::printf("%s %s %u %u v%u\n", std::string(xcf::ErrorCode(decoded.error)).c_str(), decoded.detail.c_str(), decoded.image.width,
                decoded.image.height, decoded.summary.version);
    if (decoded)
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(decoded.image.rgba8.data()), static_cast<std::streamsize>(decoded.image.rgba8.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(xcf::revision).c_str());
            return 0;
        }
    if (argc >= 4 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv[2], argv[3], argc > 4);
    try {
        Fixtures();
        Tiles();
        Rejections();
        Structure();
        Truncation();
        Mutations();
        LimitBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, error.what());
        return 1;
    }
    std::printf("%u checks passed\n", checks);
    return 0;
}
