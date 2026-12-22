#include "detail.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <new>

namespace arken::fmt::xcf {
namespace detail {
namespace {
enum Property : std::uint32_t {
    propEnd = 0, propColormap = 1, propFloatingSelection = 5, propOpacity = 6, propMode = 7, propVisible = 8,
    propApplyMask = 11, propShowMask = 13, propOffsets = 15, propCompression = 17, propParasites = 21, propPaths = 23,
    propVectors = 25, propTextLayerFlags = 26, propGroupItem = 29, propItemPath = 30, propFloatOpacity = 33,
    propCompositeMode = 35, propCompositeSpace = 36, propBlendSpace = 37, propLinkLayer = 48
};
constexpr std::uint32_t maximumLayerSide = 524288; // GIMP's own limit
constexpr std::uint32_t none = 0xffffffffu;

struct Rect { // half open, canvas coordinates
    std::int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    [[nodiscard]] bool empty() const { return x0 >= x1 || y0 >= y1; }
};
Rect Intersect(Rect a, Rect b) {
    const Rect r{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
    return r.empty() ? Rect{} : r;
}
Rect Join(Rect a, Rect b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}
struct Layer {
    std::uint32_t width = 0, height = 0, type = 0;
    std::uint32_t mode = 28, region = 0, compositeSpace = 0, blendSpace = 0;
    std::int32_t x = 0, y = 0;
    float opacity = 1.0f;
    bool visible = true, applyMask = true, showMask = false, group = false, text = false, link = false;
    std::uint32_t effects = 0, visibleEffects = 0;
    std::vector<std::uint32_t> path;
    std::uint64_t hierarchy = 0, mask = 0;
    std::uint32_t parent = none, depth = 0;
    std::vector<std::uint32_t> children; // top to bottom, as stored
    Rect covered;                        // canvas area its visible pixels can reach
};
struct Buffer {
    Rect area;
    Space space = Space::linear;
    std::vector<Pixel> pixels;
    [[nodiscard]] Pixel* at(std::int64_t x, std::int64_t y) {
        return pixels.data() + static_cast<std::size_t>((y - area.y0) * (area.x1 - area.x0) + (x - area.x0));
    }
    void convert(Space to) {
        if (space == to) return;
        for (auto& p : pixels)
            if (p.a > 0.0f) p = Convert(p, space, to);
        space = to;
    }
};

class Reader {
public:
    Reader(Bytes source, const DecodeOptions& options, const Limits& limits, DecodeResult& result)
        : options_(options), limits_(limits), result_(result), summary_(result.summary),
          budget_{limits.maximumTiles, limits.maximumProperties, limits.maximumDecodedBytes}, working_(limits.maximumWorkingBytes) {
        file_.source = source;
    }
    void run() {
        const auto lists = header();
        const auto tail = layers(lists);
        channels(tail);
        tree();
        render();
    }

private:
    [[nodiscard]] std::uint32_t word(std::uint64_t at) const { return Read32(file_, at); }
    [[nodiscard]] std::uint8_t byte(std::uint64_t at) const {
        if (at >= file_.source.size()) Raise(Error::truncated);
        return std::to_integer<std::uint8_t>(file_.source[static_cast<std::size_t>(at)]);
    }
    // Position after a length-prefixed string.
    [[nodiscard]] std::uint64_t skipString(std::uint64_t at) const {
        const std::uint64_t length = word(at);
        if (length > file_.source.size() - (at + 4)) Raise(Error::truncated);
        return at + 4 + length;
    }
    // Calls visit(type, payload, length) for each property; returns the position after the list.
    template <class Visit> std::uint64_t properties(std::uint64_t at, Visit&& visit) {
        for (;;) {
            if (budget_.properties == 0) Raise(Error::property_limit);
            --budget_.properties;
            const auto type = word(at);
            std::uint64_t length = word(at + 4);
            at += 8;
            if (type == propEnd) return at;
            // Old GIMP versions stored a wrong length for the colormap: its count is authoritative.
            if (type == propColormap) length = 4 + std::uint64_t(word(at)) * (file_.version == 0 ? 1 : 3);
            if (length > file_.source.size() - at) Raise(Error::truncated);
            visit(type, at, length);
            at += length;
        }
    }
    [[nodiscard]] std::uint32_t value(std::uint64_t at, std::uint64_t length) const {
        if (length < 4) Raise(Error::invalid_layout);
        return word(at);
    }
    // Counts parasites and reports whether one of them has this name.
    bool parasites(std::uint64_t at, std::uint64_t length, std::string_view wanted) {
        const auto end = at + length;
        bool found = false;
        while (at < end) {
            if (budget_.properties == 0) Raise(Error::property_limit);
            --budget_.properties;
            const std::uint64_t name = value(at, end - at);
            if (name > end - at - 4) Raise(Error::invalid_layout);
            if (name == wanted.size() + 1 && std::memcmp(file_.source.data() + at + 4, wanted.data(), wanted.size()) == 0) found = true;
            at += 4 + name;
            if (end - at < 8) Raise(Error::invalid_layout);
            const std::uint64_t size = word(at + 4);
            if (size > end - at - 8) Raise(Error::invalid_layout);
            at += 8 + size;
            ++summary_.parasitesDropped;
        }
        return found;
    }

    std::uint64_t header() {
        const auto source = file_.source;
        if (source.size() < 14) Raise(source.size() >= 9 && !std::memcmp(source.data(), "gimp xcf ", 9) ? Error::truncated : Error::wrong_magic);
        char text[15] = {};
        std::memcpy(text, source.data(), 14);
        if (std::memcmp(text, "gimp xcf ", 9) || text[13] != 0) Raise(Error::wrong_magic);
        if (std::memcmp(text + 9, "file", 4) != 0) {
            if (text[9] != 'v') Raise(Error::wrong_magic);
            for (int i = 10; i < 13; ++i) {
                if (text[i] < '0' || text[i] > '9') Raise(Error::wrong_magic);
                file_.version = file_.version * 10 + static_cast<std::uint32_t>(text[i] - '0');
            }
            if (file_.version > maximumVersion) Raise(Error::unsupported_version, std::to_string(file_.version));
        }
        summary_.version = file_.version;
        file_.wideOffsets = file_.version >= 11;
        width_ = word(14);
        height_ = word(18);
        base_ = word(22);
        std::uint64_t at = 26;
        if (width_ == 0 || height_ == 0) Raise(Error::invalid_dimensions);
        if (width_ > limits_.maximumDimension || height_ > limits_.maximumDimension ||
            std::uint64_t(width_) * height_ > limits_.maximumPixels)
            Raise(Error::canvas_limit);
        if (base_ > 2) Raise(Error::invalid_layout);
        constexpr std::string_view names[] = {"rgb", "grayscale", "indexed"};
        summary_.baseType = names[base_];
        if (file_.version >= 4) {
            precision(word(at));
            at += 4;
        } else {
            precision_ = {};
            describePrecision(false);
        }
        if (base_ == 2 && precision_.sample != Sample::u8) Raise(Error::unsupported_precision, "indexed with more than 8 bits");
        bool haveColormap = false;
        at = properties(at, [&](std::uint32_t type, std::uint64_t p, std::uint64_t length) {
            switch (type) {
            case propColormap: {
                const auto count = word(p);
                if (count > 256) Raise(Error::invalid_colormap);
                haveColormap = true;
                palette_.clear();
                for (std::uint32_t i = 0; i < count; ++i) {
                    if (file_.version == 0) { // the colours were never saved correctly; GIMP shows a grey ramp
                        palette_.push_back({static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i)});
                    } else {
                        const auto c = p + 4 + std::uint64_t(i) * 3;
                        palette_.push_back({byte(c), byte(c + 1), byte(c + 2)});
                    }
                }
                summary_.grayscaleColormapSubstituted = file_.version == 0 && base_ == 2;
                break;
            }
            case propCompression:
                if (length < 1) Raise(Error::invalid_layout);
                file_.compression = byte(p);
                if (file_.compression > 2) Raise(Error::unsupported_compression, file_.compression == 3 ? "fractal" : "unknown");
                break;
            case propParasites:
                if (parasites(p, length, "icc-profile")) summary_.iccProfileIgnored = true;
                break;
            case propPaths:
            case propVectors: {
                const std::uint64_t skip = type == propPaths ? 4 : 8;
                if (length >= skip + 4) summary_.pathsDropped += word(p + skip);
                break;
            }
            default: break;
            }
        });
        if (base_ == 2 && (!haveColormap || palette_.empty())) Raise(Error::invalid_colormap);
        constexpr std::string_view codings[] = {"none", "rle", "zlib"};
        summary_.compression = codings[file_.compression];
        return at;
    }
    void precision(std::uint32_t code) {
        const auto unknown = [&] { Raise(Error::unsupported_precision, std::to_string(code)); };
        if (file_.version == 4) {
            constexpr std::uint32_t current[] = {150, 250, 300, 500, 600};
            if (code > 4) unknown();
            else code = current[code];
        } else if (file_.version <= 6) {
            if (code < 100 || code > 550 || code % 50) unknown();
            if (code >= 400) code += 100; // the two float families moved when 64-bit float was added
        }
        const auto kind = code / 100, curve = code % 100;
        if (curve != 0 && curve != 50 && curve != 75) unknown();
        switch (kind) {
        case 1: precision_ = {Sample::u8, false, 1, true}; break;
        case 2: precision_ = {Sample::u16, false, 2, true}; break;
        case 3: precision_ = {Sample::u32, false, 4, true}; break;
        case 5: precision_ = {Sample::half, false, 2, false}; break;
        case 6: precision_ = {Sample::f32, false, 4, false}; break;
        case 7: precision_ = {Sample::f64, false, 8, false}; break;
        default: unknown();
        }
        precision_.linear = curve == 0;
        describePrecision(curve == 75);
    }
    void describePrecision(bool perceptual) {
        summary_.bitsPerChannel = precision_.bytes * 8;
        summary_.sampleType = precision_.integer ? "integer" : "float";
        summary_.transfer = precision_.linear ? "linear" : perceptual ? "perceptual" : "non-linear";
    }

    // Reads the layer list; returns the position of the channel list.
    std::uint64_t layers(std::uint64_t at) {
        std::vector<std::uint64_t> starts;
        for (;; at += file_.offsetBytes()) {
            const auto start = ReadOffset(file_, at);
            if (start == 0) break;
            if (starts.size() >= limits_.maximumLayers) Raise(Error::layer_limit);
            starts.push_back(start);
        }
        layers_.reserve(starts.size());
        for (const auto start : starts) layers_.push_back(layer(start));
        summary_.layers = static_cast<std::uint32_t>(layers_.size());
        return at + file_.offsetBytes();
    }
    Layer layer(std::uint64_t at) {
        Layer l;
        l.width = word(at);
        l.height = word(at + 4);
        l.type = word(at + 8);
        at = properties(skipString(at + 12), [&](std::uint32_t type, std::uint64_t p, std::uint64_t length) {
            switch (type) {
            case propFloatingSelection: Raise(Error::unsupported_floating_selection);
            case propOpacity:
                if (!floatOpacity_) l.opacity = static_cast<float>(std::min(value(p, length), 255u)) / 255.0f;
                break;
            case propFloatOpacity: {
                const auto opacity = std::bit_cast<float>(value(p, length));
                l.opacity = opacity > 0.0f ? std::min(opacity, 1.0f) : 0.0f;
                floatOpacity_ = true;
                break;
            }
            case propMode: l.mode = value(p, length); break;
            case propVisible: l.visible = value(p, length) != 0; break;
            case propApplyMask: l.applyMask = value(p, length) != 0; break;
            case propShowMask: l.showMask = value(p, length) != 0; break;
            case propOffsets:
                if (length < 8) Raise(Error::invalid_layout);
                l.x = static_cast<std::int32_t>(word(p));
                l.y = static_cast<std::int32_t>(word(p + 4));
                break;
            case propCompositeMode: l.region = Choice(value(p, length)); break;
            case propCompositeSpace: l.compositeSpace = Choice(value(p, length)); break;
            case propBlendSpace: l.blendSpace = Choice(value(p, length)); break;
            case propParasites:
                if (parasites(p, length, "gimp-text-layer")) l.text = true;
                break;
            case propTextLayerFlags: l.text = true; break;
            case propLinkLayer: l.link = true; break;
            case propGroupItem: l.group = true; break;
            case propItemPath: {
                if (length == 0 || length % 4) Raise(Error::invalid_layer_tree);
                if (length / 4 > std::uint64_t(limits_.maximumDepth) + 1) Raise(Error::depth_limit);
                l.path.clear();
                for (std::uint64_t i = 0; i < length; i += 4) l.path.push_back(word(p + i));
                break;
            }
            default: break;
            }
        });
        floatOpacity_ = false;
        if (l.type > 5 || l.type / 2 != base_) Raise(Error::invalid_layout);
        // Groups and layers rendered by GIMP itself may be stored without an extent of their own.
        if (!l.group && (l.width == 0 || l.height == 0)) Raise(Error::invalid_dimensions);
        if (l.width > maximumLayerSide || l.height > maximumLayerSide) Raise(Error::invalid_dimensions);
        l.hierarchy = ReadOffset(file_, at);
        l.mask = ReadOffset(file_, at + file_.offsetBytes());
        at += 2ull * file_.offsetBytes();
        if (file_.version >= 20)
            for (;; at += file_.offsetBytes()) {
                const auto effect = ReadOffset(file_, at);
                if (effect == 0) break;
                if (++effects_ > limits_.maximumLayers) Raise(Error::layer_limit);
                ++l.effects;
                if (effectVisible(effect)) ++l.visibleEffects;
            }
        return l;
    }
    static std::uint32_t Choice(std::uint32_t stored) { // negative: "auto", recorded with the value it meant
        return stored > 0x7fffffffu ? 0u - stored : stored;
    }
    bool effectVisible(std::uint64_t at) {
        at = skipString(skipString(skipString(at))); // name, icon, operation
        if (file_.version >= 22) at = skipString(at);
        bool visible = true;
        at = properties(at, [&](std::uint32_t type, std::uint64_t p, std::uint64_t length) {
            if (type == propVisible) visible = value(p, length) != 0;
        });
        if (const auto mask = ReadOffset(file_, at)) { // checked like every other content that is not drawn
            std::uint32_t width = 0, height = 0;
            VerifyTiles(file_, channel(mask, width, height), budget_, bytes_);
        }
        return visible;
    }
    // Layer masks and channels share one structure.
    Level channel(std::uint64_t at, std::uint32_t& width, std::uint32_t& height) {
        width = word(at);
        height = word(at + 4);
        if (width == 0 || height == 0 || width > maximumLayerSide || height > maximumLayerSide) Raise(Error::invalid_dimensions);
        at = properties(skipString(at + 8), [](std::uint32_t, std::uint64_t, std::uint64_t) {});
        const auto hierarchy = ReadOffset(file_, at);
        if (hierarchy == 0) Raise(Error::invalid_layout);
        return OpenHierarchy(file_, hierarchy, width, height, precision_.bytes, budget_);
    }
    // Channels (saved selections, spot masks) and paths are not part of the picture: checked, counted, dropped.
    void channels(std::uint64_t at) {
        for (;; at += file_.offsetBytes()) {
            const auto start = ReadOffset(file_, at);
            if (start == 0) break;
            if (layers_.size() + ++summary_.channelsDropped > limits_.maximumLayers) Raise(Error::layer_limit);
            std::uint32_t width = 0, height = 0;
            VerifyTiles(file_, channel(start, width, height), budget_, bytes_);
        }
        if (file_.version < 18) return;
        for (at += file_.offsetBytes();; at += file_.offsetBytes()) {
            const auto path = ReadOffset(file_, at);
            if (path == 0) break;
            if (++paths_ > limits_.maximumLayers) Raise(Error::layer_limit);
            ++summary_.pathsDropped;
            (void)skipString(skipString(path)); // the name, then the payload with its own length
        }
    }

    // Links the items through their stored paths (parents always precede their children) and
    // computes the canvas area every item can reach.
    void tree() {
        for (std::uint32_t index = 0; index < layers_.size(); ++index) {
            auto& l = layers_[index];
            auto* siblings = &top_;
            for (std::size_t i = 0; i + 1 < l.path.size(); ++i) {
                if (l.path[i] >= siblings->size()) Raise(Error::invalid_layer_tree);
                l.parent = (*siblings)[l.path[i]];
                if (!layers_[l.parent].group) Raise(Error::invalid_layer_tree);
                siblings = &layers_[l.parent].children;
            }
            l.depth = l.parent == none ? 0 : layers_[l.parent].depth + 1;
            if (l.group && l.depth >= limits_.maximumDepth) Raise(Error::depth_limit);
            siblings->push_back(index);
        }
        const Rect canvas{0, 0, width_, height_};
        for (std::size_t i = layers_.size(); i-- > 0;) {
            auto& l = layers_[i];
            if (!l.group || l.mask) {
                const Rect own = Intersect(canvas, {l.x, l.y, std::int64_t(l.x) + l.width, std::int64_t(l.y) + l.height});
                l.covered = l.group ? (l.applyMask ? Intersect(l.covered, own) : l.covered) : own;
            }
            if (l.visible && l.parent != none) layers_[l.parent].covered = Join(layers_[l.parent].covered, l.covered);
        }
    }

    // Everything that is not composited is still decoded, so that a damaged file is never
    // accepted because the damage happens to be in a hidden layer.
    void verify(const Layer& l) {
        const bool linkedOnly = l.link && l.hierarchy == 0; // a hidden link needs no pixels
        if (!l.group && !linkedOnly) VerifyTiles(file_, open(l), budget_, bytes_);
        if (l.mask) {
            std::uint32_t width = 0, height = 0;
            VerifyTiles(file_, channel(l.mask, width, height), budget_, bytes_);
        }
    }
    void verifyBelow(const Layer& group) {
        std::vector<std::uint32_t> pending = group.children;
        while (!pending.empty()) {
            const auto& l = layers_[pending.back()];
            pending.pop_back();
            verify(l);
            ++summary_.layersHidden;
            pending.insert(pending.end(), l.children.begin(), l.children.end());
        }
    }
    Level open(const Layer& l) {
        if (l.hierarchy == 0) Raise(l.link ? Error::unsupported_link_layer : Error::invalid_layout);
        const std::uint32_t channels = (base_ == 0 ? 3u : 1u) + (l.type & 1u);
        return OpenHierarchy(file_, l.hierarchy, l.width, l.height, channels * precision_.bytes, budget_);
    }

    void render() {
        for (const auto& l : layers_)
            if (l.group) ++summary_.groups;
        Buffer canvas = allocate({0, 0, width_, height_});
        stack(top_, canvas);
        auto& image = result_.image;
        image.width = width_;
        image.height = height_;
        image.sourceBitsPerChannel = static_cast<std::uint8_t>(precision_.bytes * 8);
        image.rgba8.assign(canvas.pixels.size() * 4, 0);
        const auto quantize = [](float v) -> std::uint8_t {
            if (!(v > 0.0f)) return 0;
            return v >= 1.0f ? 255 : static_cast<std::uint8_t>(v * 255.0f + 0.5f);
        };
        canvas.convert(Space::perceptual);
        auto* out = image.rgba8.data();
        for (const auto& p : canvas.pixels) {
            const auto alpha = quantize(p.a);
            if (alpha) { // fully transparent pixels are written as zero
                out[0] = quantize(p.r);
                out[1] = quantize(p.g);
                out[2] = quantize(p.b);
                out[3] = alpha;
            }
            out += 4;
        }
    }
    // Whole-buffer passes count against the expansion budget, so many small layers over a large
    // canvas cannot buy unbounded work.
    void charge(const Buffer& buffer) {
        spend(static_cast<std::uint64_t>(buffer.pixels.size()) * sizeof(Pixel));
    }
    void spend(std::uint64_t bytes) {
        if (bytes > budget_.decodedBytes) Raise(Error::decoded_limit);
        budget_.decodedBytes -= bytes;
    }
    void convert(Buffer& buffer, Space to) {
        if (buffer.space == to) return;
        charge(buffer);
        buffer.convert(to);
    }
    Buffer allocate(Rect area) {
        Buffer buffer;
        buffer.area = area;
        const auto count = static_cast<std::uint64_t>(area.x1 - area.x0) * static_cast<std::uint64_t>(area.y1 - area.y0);
        if (count * sizeof(Pixel) > working_) Raise(Error::memory_limit);
        working_ -= count * sizeof(Pixel);
        buffer.pixels.assign(static_cast<std::size_t>(count), Pixel{0, 0, 0, 0});
        charge(buffer);
        return buffer;
    }
    void release(Buffer& buffer) {
        working_ += buffer.pixels.size() * sizeof(Pixel);
        buffer.pixels = {};
    }

    Mode ignored(std::string_view name, std::uint32_t replacement) {
        ++summary_.blendModesIgnored;
        auto& names = summary_.ignoredModes;
        if (std::find(names.begin(), names.end(), name) == names.end()) names.emplace_back(name);
        return *FindMode(replacement);
    }
    // The rendering rule of one layer: its mode with explicit region and spaces applied.
    Mode rule(const Layer& l, bool bottom) {
        const auto* known = FindMode(l.mode);
        if (!known) {
            const auto name = "number " + std::to_string(l.mode);
            if (!options_.ignoreBlendModes) Raise(Error::unsupported_blend_mode, name);
            return ignored(name, 28);
        }
        Mode mode = *known;
        if (l.mode == modePassThrough) ++summary_.passThroughAsNormal;
        // The lowest visible item of a stack has nothing to blend with: GIMP draws it as it is.
        // Dissolve still scatters its alpha, so it is not exempt.
        if (bottom && l.mode != modeDissolve) {
            mode.operation = Operation::normal;
            mode.legacy = false;
            mode.region = Region::unite;
            return mode;
        }
        if (mode.operation == Operation::unsupported) {
            if (!options_.ignoreBlendModes) Raise(Error::unsupported_blend_mode, std::string(mode.name));
            return ignored(mode.name, mode.composite == Space::perceptual ? 0 : 28);
        }
        if (l.mode < 23 && l.mode != modeDissolve) return mode; // the GIMP 2.8 modes ignore the three properties
        const auto space = [](std::uint32_t stored, Space fallback) {
            if (stored == 0) return fallback;
            if (stored == 1) return Space::linear;
            if (stored == 2 || stored == 4) return Space::perceptual;
            Raise(Error::unsupported_color_space, stored == 3 ? "CIE Lab" : "number " + std::to_string(stored));
        };
        mode.composite = space(l.compositeSpace, mode.composite);
        if (l.blendSpace && mode.operation != Operation::normal) {
            mode.blend = space(l.blendSpace, mode.blend);
            mode.blendFollowsComposite = false;
        }
        switch (l.region) {
        case 0: break;
        case 1: mode.region = Region::unite; break;
        case 2: mode.region = Region::clipToBackdrop; break;
        case 3: mode.region = Region::clipToLayer; break;
        case 4: mode.region = Region::intersection; break;
        default: Raise(Error::invalid_layout);
        }
        return mode;
    }

    // Composites a sibling list bottom to top. Recursion is bounded by Limits::maximumDepth.
    void stack(const std::vector<std::uint32_t>& items, Buffer& target) {
        bool bottom = true;
        for (std::size_t i = items.size(); i-- > 0;) {
            const auto& l = layers_[items[i]];
            if (!l.visible) {
                ++summary_.layersHidden;
                verify(l);
                if (l.group) verifyBelow(l);
                summary_.effectsDropped += l.effects;
                continue;
            }
            if (l.visibleEffects && !options_.ignoreEffects) Raise(Error::unsupported_layer_effect);
            summary_.effectsDropped += l.effects;
            const Mode mode = rule(l, bottom);
            if (bottom) target.space = mode.composite; // still transparent everywhere: nothing to convert
            else convert(target, mode.composite);
            bottom = false;
            Coverage coverage(*this, l);
            if (l.group) drawGroup(l, mode, coverage, target);
            else drawLayer(l, mode, coverage, target);
            if (mode.region == Region::clipToLayer || mode.region == Region::intersection) {
                charge(target);
                keepOnly(target, l.covered);
            }
            if (l.text) ++summary_.textLayersRasterized;
            ++summary_.layersComposited;
        }
    }
    static void keepOnly(Buffer& target, Rect area) {
        for (std::int64_t y = target.area.y0; y < target.area.y1; ++y)
            for (std::int64_t x = target.area.x0; x < target.area.x1; ++x)
                if (x < area.x0 || x >= area.x1 || y < area.y0 || y >= area.y1) *target.at(x, y) = {0, 0, 0, 0};
    }

    // Opacity and layer mask of one item, tile by tile on the item's own grid.
    struct Coverage {
        Coverage(Reader& reader, const Layer& l) : opacity(l.opacity) {
            if (!l.mask) return;
            std::uint32_t width = 0, height = 0;
            level = reader.channel(l.mask, width, height);
            if (width != l.width || height != l.height) Raise(Error::invalid_layout);
            if (l.showMask) ++reader.summary_.masksShown;
            if (!l.applyMask) {
                VerifyTiles(reader.file_, level, reader.budget_, reader.bytes_);
                ++reader.summary_.masksDisabled;
                return;
            }
            ++reader.summary_.masksApplied;
            present = true;
        }
        // Fills `values` with opacity * mask for the tile.
        void load(Reader& reader, std::uint32_t column, std::uint32_t row, std::size_t count) {
            values.assign(count, opacity);
            if (!present) return;
            LoadTile(reader.file_, level, column, row, reader.budget_, reader.bytes_);
            for (std::size_t i = 0; i < count; ++i) values[i] = opacity * reader.alpha(reader.bytes_.data() + i * reader.precision_.bytes);
        }
        float opacity;
        bool present = false;
        Level level;
        std::vector<float> values;
    };

    void drawLayer(const Layer& l, const Mode& mode, Coverage& coverage, Buffer& target) {
        const Level level = open(l);
        if (level.empty) ++summary_.layersEmpty;
        const Rect area = Intersect(l.covered, target.area);
        prepare(mode.composite);
        for (std::uint32_t row = 0; row < level.rows; ++row)
            for (std::uint32_t column = 0; column < level.columns; ++column) {
                const auto extent = ExtentOf(level, column, row);
                const std::int64_t x0 = std::int64_t(l.x) + column * std::int64_t(tileSide), y0 = std::int64_t(l.y) + row * std::int64_t(tileSide);
                const Rect tile = Intersect(area, {x0, y0, x0 + extent.width, y0 + extent.height});
                if (level.empty && tile.empty()) {
                    if (!coverage.present || coverage.level.empty) continue;
                }
                coverage.load(*this, column, row, std::size_t(extent.width) * extent.height);
                LoadTile(file_, level, column, row, budget_, bytes_);
                if (tile.empty()) continue;
                const std::size_t stride = level.bytesPerPixel;
                // Blending costs the same however narrow the pixel is: narrow ones count as four bytes.
                if (stride < 4) spend(std::uint64_t(extent.width) * extent.height * (4 - stride));
                for (std::int64_t y = tile.y0; y < tile.y1; ++y) {
                    Pixel* out = target.at(tile.x0, y);
                    std::size_t index = static_cast<std::size_t>((y - y0) * extent.width + (tile.x0 - x0));
                    for (std::int64_t x = tile.x0; x < tile.x1; ++x, ++index, ++out)
                        *out = Composite(mode, *out, pixel(bytes_.data() + index * stride, (l.type & 1u) != 0), coverage.values[index]);
                }
            }
    }
    void drawGroup(const Layer& l, const Mode& mode, Coverage& coverage, Buffer& target) {
        Buffer inner = allocate(l.covered);
        inner.space = mode.composite;
        stack(l.children, inner);
        convert(inner, mode.composite);
        // GIMP keeps a group's projection in the image's own sample type; integers cannot exceed the range.
        if (precision_.integer)
            for (auto& p : inner.pixels) p = {std::clamp(p.r, 0.0f, 1.0f), std::clamp(p.g, 0.0f, 1.0f), std::clamp(p.b, 0.0f, 1.0f), p.a};
        const Rect area = Intersect(l.covered, target.area);
        if (!coverage.present) {
            for (std::int64_t y = area.y0; y < area.y1; ++y) {
                Pixel* out = target.at(area.x0, y);
                const Pixel* in = inner.at(area.x0, y);
                for (std::int64_t x = area.x0; x < area.x1; ++x, ++out, ++in) *out = Composite(mode, *out, *in, l.opacity);
            }
        } else {
            const auto& level = coverage.level;
            for (std::uint32_t row = 0; row < level.rows; ++row)
                for (std::uint32_t column = 0; column < level.columns; ++column) {
                    const auto extent = ExtentOf(level, column, row);
                    const std::int64_t x0 = std::int64_t(l.x) + column * std::int64_t(tileSide), y0 = std::int64_t(l.y) + row * std::int64_t(tileSide);
                    const Rect tile = Intersect(area, {x0, y0, x0 + extent.width, y0 + extent.height});
                    if (tile.empty() && level.empty) continue;
                    coverage.load(*this, column, row, std::size_t(extent.width) * extent.height);
                    for (std::int64_t y = tile.y0; y < tile.y1; ++y)
                        for (std::int64_t x = tile.x0; x < tile.x1; ++x)
                            *target.at(x, y) = Composite(mode, *target.at(x, y), *inner.at(x, y),
                                coverage.values[static_cast<std::size_t>((y - y0) * extent.width + (x - x0))]);
                }
        }
        release(inner);
    }

    // ---- Sample conversion ----
    template <class Word> [[nodiscard]] Word stored(const std::uint8_t* p) const {
        Word value = 0; // big-endian since version 12; the writer's order (little-endian in practice) before
        for (std::size_t i = 0; i < sizeof(Word); ++i)
            value = static_cast<Word>(value | static_cast<Word>(static_cast<Word>(p[i]) << (8 * (file_.version >= 12 ? sizeof(Word) - 1 - i : i))));
        return value;
    }
    static float Half(std::uint16_t bits) {
        const int exponent = (bits >> 10) & 31, fraction = bits & 1023;
        float value = 0;
        if (exponent == 31) return std::numeric_limits<float>::quiet_NaN();
        if (exponent == 0) value = std::ldexp(static_cast<float>(fraction), -24);
        else value = std::ldexp(static_cast<float>(fraction + 1024), exponent - 25);
        return (bits & 0x8000) ? -value : value;
    }
    [[nodiscard]] float sample(const std::uint8_t* p) {
        float value = 0;
        switch (precision_.sample) {
        case Sample::u8: return static_cast<float>(*p) / 255.0f;
        case Sample::u16: return static_cast<float>(stored<std::uint16_t>(p)) / 65535.0f;
        case Sample::u32: return static_cast<float>(static_cast<double>(stored<std::uint32_t>(p)) / 4294967295.0);
        case Sample::half: value = Half(stored<std::uint16_t>(p)); break;
        case Sample::f32: value = std::bit_cast<float>(stored<std::uint32_t>(p)); break;
        case Sample::f64: {
            const auto wide = std::bit_cast<double>(stored<std::uint64_t>(p));
            value = std::fabs(wide) <= 1e30 ? static_cast<float>(wide) : std::numeric_limits<float>::quiet_NaN();
            break;
        }
        }
        if (std::isfinite(value)) return value;
        ++summary_.nonFiniteSamples;
        return 0.0f;
    }
    [[nodiscard]] float alpha(const std::uint8_t* p) {
        const float value = sample(p);
        return value > 0.0f ? std::min(value, 1.0f) : 0.0f;
    }
    // Selects the colour space `pixel` returns.
    void prepare(Space space) {
        const Space native = precision_.linear ? Space::linear : Space::perceptual;
        convert_ = native != space;
        working8_ = space;
        for (std::uint32_t i = 0; i < 256; ++i) {
            const float value = static_cast<float>(i) / 255.0f;
            table_[i] = convert_ ? (space == Space::linear ? ToLinear(value) : ToPerceptual(value)) : value;
        }
    }
    [[nodiscard]] float colour(const std::uint8_t* p) {
        if (precision_.sample == Sample::u8) return table_[*p];
        const float value = sample(p);
        if (!convert_) return value;
        return working8_ == Space::linear ? ToLinear(value) : ToPerceptual(value);
    }
    [[nodiscard]] Pixel pixel(const std::uint8_t* p, bool hasAlpha) {
        const std::size_t step = precision_.bytes;
        Pixel result{0, 0, 0, 1.0f};
        std::size_t channels = 1;
        if (base_ == 0) {
            result = {colour(p), colour(p + step), colour(p + 2 * step), 1.0f};
            channels = 3;
        } else if (base_ == 1) {
            result.r = result.g = result.b = colour(p);
        } else {
            if (*p < palette_.size()) {
                const auto& entry = palette_[*p];
                result = {table_[entry[0]], table_[entry[1]], table_[entry[2]], 1.0f};
            } else if (!hasAlpha || p[1] != 0) { // GIMP leaves stale indices under transparent pixels
                Raise(Error::invalid_colormap);
            }
        }
        if (hasAlpha) result.a = alpha(p + channels * step);
        return result;
    }

    Container file_;
    const DecodeOptions& options_;
    const Limits& limits_;
    DecodeResult& result_;
    Summary& summary_;
    Budget budget_;
    std::uint64_t working_;
    std::uint32_t width_ = 0, height_ = 0, base_ = 0, effects_ = 0, paths_ = 0;
    Precision precision_;
    bool floatOpacity_ = false, convert_ = false;
    Space working8_ = Space::linear;
    std::array<float, 256> table_{};
    std::vector<std::array<std::uint8_t, 3>> palette_;
    std::vector<Layer> layers_;
    std::vector<std::uint32_t> top_;
    std::vector<std::uint8_t> bytes_; // the tile being read
};
}
} // namespace detail

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](Error error, std::string detail) {
        result = {};
        result.error = error;
        result.detail = std::move(detail);
    };
    if (source.size() > limits.maximumSourceBytes) {
        fail(Error::source_limit, {});
        return result;
    }
    try {
        detail::Reader(source, options, limits, result).run();
    } catch (detail::Stop& stop) {
        fail(stop.error, std::move(stop.detail));
    } catch (const std::bad_alloc&) {
        fail(Error::allocation_failed, {});
    }
    return result;
}

bool Sniff(std::span<const std::byte> bytes) noexcept {
    return bytes.size() >= 14 && !std::memcmp(bytes.data(), "gimp xcf ", 9) && bytes[13] == std::byte{0} &&
           (bytes[9] == std::byte{'v'} || !std::memcmp(bytes.data() + 9, "file", 4));
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::wrong_magic: return "wrong_magic";
    case Error::unsupported_version: return "unsupported_version";
    case Error::unsupported_precision: return "unsupported_precision";
    case Error::unsupported_compression: return "unsupported_compression";
    case Error::unsupported_blend_mode: return "unsupported_blend_mode";
    case Error::unsupported_color_space: return "unsupported_color_space";
    case Error::unsupported_layer_effect: return "unsupported_layer_effect";
    case Error::unsupported_floating_selection: return "unsupported_floating_selection";
    case Error::unsupported_link_layer: return "unsupported_link_layer";
    case Error::invalid_dimensions: return "invalid_dimensions";
    case Error::invalid_layout: return "invalid_layout";
    case Error::invalid_colormap: return "invalid_colormap";
    case Error::invalid_layer_tree: return "invalid_layer_tree";
    case Error::invalid_tile: return "invalid_tile";
    case Error::canvas_limit: return "canvas_limit";
    case Error::layer_limit: return "layer_limit";
    case Error::depth_limit: return "depth_limit";
    case Error::tile_limit: return "tile_limit";
    case Error::property_limit: return "property_limit";
    case Error::decoded_limit: return "decoded_limit";
    case Error::memory_limit: return "memory_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string ErrorMessage(const DecodeResult& result) {
    switch (result.error) {
    case Error::none: return "XCF image composited.";
    case Error::source_limit: return "The XCF file is larger than this conversion admits.";
    case Error::truncated: return "The XCF file is truncated: an offset or a structure lies outside the file.";
    case Error::wrong_magic: return "The file is not a GIMP XCF image.";
    case Error::unsupported_version: return "XCF container version " + result.detail + " is newer than this reader knows.";
    case Error::unsupported_precision: return "The XCF precision is not supported: " + result.detail + ".";
    case Error::unsupported_compression: return "The XCF tile compression is not supported: " + result.detail + ".";
    case Error::unsupported_blend_mode:
        return "A visible layer uses the blend mode '" + result.detail + "', which is not supported; ignore_blend_modes=true composites it as Normal.";
    case Error::unsupported_color_space: return "A visible layer blends in an unsupported colour space: " + result.detail + ".";
    case Error::unsupported_layer_effect:
        return "A visible layer has non-destructive filters, which are not supported; ignore_effects=true composites it without them.";
    case Error::unsupported_floating_selection: return "The XCF file holds a floating selection; anchor it in GIMP first.";
    case Error::unsupported_link_layer: return "A linked layer has no pixels stored in the XCF file.";
    case Error::invalid_dimensions: return "The canvas or a layer has an invalid size.";
    case Error::invalid_layout: return "The XCF structures are inconsistent.";
    case Error::invalid_colormap: return "The colormap is missing, too large or does not cover a pixel.";
    case Error::invalid_layer_tree: return "The layer group structure is inconsistent.";
    case Error::invalid_tile: return "A compressed tile is corrupt.";
    case Error::canvas_limit: return "The canvas is larger than this conversion admits.";
    case Error::layer_limit: return "The file holds more layers, channels, paths or filters than this conversion admits.";
    case Error::depth_limit: return "Layer groups are nested deeper than this conversion admits.";
    case Error::tile_limit: return "The file declares more tiles than this conversion admits.";
    case Error::property_limit: return "The file declares more properties than this conversion admits.";
    case Error::decoded_limit: return "The layers expand to more data than this conversion admits.";
    case Error::memory_limit: return "Compositing the nested groups needs more memory than this conversion admits.";
    case Error::allocation_failed: return "The XCF conversion ran out of memory.";
    }
    return "XCF conversion failed.";
}
} // namespace arken::fmt::xcf
