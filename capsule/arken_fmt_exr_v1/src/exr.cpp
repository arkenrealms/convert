#include "internal.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <new>

namespace arken::fmt::exr {
namespace detail {
namespace {
constexpr int absent = -1;

// Channels of one layer ("beauty.R" belongs to layer "beauty"; "R" to the unnamed layer).
struct Layer {
    std::string name;
    int r = absent, g = absent, b = absent, a = absent, y = absent, ry = absent, by = absent;
    [[nodiscard]] bool rgb() const noexcept { return r >= 0 || g >= 0 || b >= 0; }
    [[nodiscard]] bool visible() const noexcept { return rgb() || y >= 0; }
};
std::vector<Layer> Layers(const Part& part) {
    std::vector<Layer> layers(1);
    for (int i = 0; i < static_cast<int>(part.channels.size()); ++i) {
        const std::string_view full = part.channels[static_cast<std::size_t>(i)].name;
        const auto dot = full.rfind('.');
        const auto prefix = dot == std::string_view::npos ? std::string_view{} : full.substr(0, dot);
        const auto base = dot == std::string_view::npos ? full : full.substr(dot + 1);
        // The list is sorted, but "a.R" and "a.b.R" interleave: look at every layer (at most 1024).
        auto layer = std::find_if(layers.begin(), layers.end(), [&](const Layer& l) { return l.name == prefix; });
        if (layer == layers.end()) {
            layers.emplace_back();
            layer = std::prev(layers.end());
            layer->name = prefix;
        }
        if (base == "R") layer->r = i;
        else if (base == "G") layer->g = i;
        else if (base == "B") layer->b = i;
        else if (base == "A") layer->a = i;
        else if (base == "Y") layer->y = i;
        else if (base == "RY") layer->ry = i;
        else if (base == "BY") layer->by = i;
    }
    return layers;
}
std::string Printable(std::string_view text) {
    std::string result;
    for (const char c : text.substr(0, 128)) result.push_back(c >= 0x20 && c < 0x7f ? c : '?');
    return result;
}

struct Selection {
    std::size_t part = 0;
    Layer layer;
};
Selection Select(const File& file, const std::string& wanted, Info& info) {
    std::optional<Selection> chosen;
    bool named = false;
    for (std::size_t p = 0; p < file.parts.size(); ++p) {
        const auto& part = file.parts[p];
        if (part.deep) {
            ++info.deepParts;
            continue;
        }
        for (const auto& layer : Layers(part)) {
            const bool match = wanted.empty() || layer.name == wanted
                || (!part.name.empty() && (layer.name.empty() ? part.name : part.name + "." + layer.name) == wanted);
            named = named || (match && !wanted.empty());
            if (!layer.visible()) continue;
            ++info.layers;
            if (match && !chosen) chosen = Selection{p, layer};
        }
    }
    info.parts = static_cast<std::uint32_t>(file.parts.size());
    if (info.deepParts == info.parts) Reject(Error::deep_unsupported, "Deep OpenEXR images (many samples per pixel) are not supported.");
    if (chosen) return *chosen;
    if (!wanted.empty() && !named) Reject(Error::layer_not_found, "The EXR file has no layer or part with the requested name.");
    Reject(Error::no_color_channels, "The EXR image has no R, G, B or Y channel to show.");
}

// Relative luminance of the red, green and blue primaries (the Y row of RGB to XYZ).
std::array<double, 3> LuminanceWeights(const float (&c)[8]) {
    constexpr std::array<double, 3> fallback{0.2126, 0.7152, 0.0722};
    double x[4], y[4], z[4];
    for (int i = 0; i < 4; ++i) {
        const double cx = c[i * 2], cy = c[i * 2 + 1];
        if (!std::isfinite(cx) || !std::isfinite(cy) || std::fabs(cx) > 1e3 || std::fabs(cy) > 1e3) return fallback;
        x[i] = cx; y[i] = cy; z[i] = 1 - cx - cy;
    }
    if (std::fabs(y[3]) < 1e-6) return fallback;
    const double white[3] = {x[3] / y[3], 1, z[3] / y[3]};
    const auto determinant = [](double a, double b, double d, double e, double f, double g, double h, double i, double j) {
        return a * (f * j - g * i) - b * (e * j - g * h) + d * (e * i - f * h);
    };
    const double whole = determinant(x[0], x[1], x[2], y[0], y[1], y[2], z[0], z[1], z[2]);
    if (std::fabs(whole) < 1e-9) return fallback;
    const double red = determinant(white[0], x[1], x[2], white[1], y[1], y[2], white[2], z[1], z[2]) / whole;
    const double green = determinant(x[0], white[0], x[2], y[0], white[1], y[2], z[0], white[2], z[2]) / whole;
    const std::array<double, 3> weights{red * y[0], green * y[1], 1 - red * y[0] - green * y[1]};
    for (const auto weight : weights)
        if (!std::isfinite(weight)) return fallback;
    return weights;
}

// round(255 * sRGB(x)) for x in [0, 1]: exact decision thresholds and a direct first guess.
class SrgbTable {
public:
    SrgbTable() {
        for (int code = 1; code < 256; ++code) {
            const double encoded = (code - 0.5) / 255;
            thresholds_[static_cast<std::size_t>(code)] = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
        }
        std::uint8_t code = 0;
        for (std::size_t i = 0; i < guess_.size(); ++i) {
            while (code < 255 && double(i) / steps >= thresholds_[code + 1u]) ++code;
            guess_[i] = code;
        }
    }
    [[nodiscard]] std::uint8_t operator()(double value) const noexcept {
        if (!(value > 0)) return 0;
        if (value >= 1) return 255;
        auto code = guess_[static_cast<std::size_t>(value * steps)];
        while (code < 255 && value >= thresholds_[code + 1u]) ++code;
        return code;
    }

private:
    static constexpr double steps = 8192;
    std::array<double, 256> thresholds_{};
    std::array<std::uint8_t, 8193> guess_{};
};

class Painter {
public:
    Painter(const Options& options, const Window& canvas, std::array<double, 3> weights, image::v1::Image& image, Info& info)
        : options_(options), canvas_(canvas), weights_(weights), image_(image), info_(info), scale_(std::exp2(options.exposureStops)) {}
    // `count` pixels starting at absolute (x, y); alpha may be null.
    void row(std::int64_t x, std::int64_t y, std::size_t count, const float* r, const float* g, const float* b, const float* a) {
        if (y < canvas_.yMin || y > canvas_.yMax) return;
        const std::int64_t first = std::max<std::int64_t>(x, canvas_.xMin);
        const std::int64_t end = std::min<std::int64_t>(x + static_cast<std::int64_t>(count), std::int64_t(canvas_.xMax) + 1);
        if (first >= end) return;
        painted_ += static_cast<std::uint64_t>(end - first);
        auto* out = image_.rgba8.data() + 4 * (static_cast<std::size_t>(y - canvas_.yMin) * image_.width + static_cast<std::size_t>(first - canvas_.xMin));
        for (auto at = static_cast<std::size_t>(first - x); at < static_cast<std::size_t>(end - x); ++at, out += 4)
            pixel(r[at], g[at], b[at], a ? a[at] : 1.0f, out);
    }
    [[nodiscard]] std::uint64_t painted() const noexcept { return painted_; }

private:
    void pixel(float r, float g, float b, float a, std::uint8_t* out) {
        double color[3] = {r, g, b};
        const bool finite = std::isfinite(r) && std::isfinite(g) && std::isfinite(b) && std::isfinite(a);
        if (!finite) ++info_.nonFinitePixels;
        const double luminance = weights_[0] * color[0] + weights_[1] * color[1] + weights_[2] * color[2];
        if (std::isfinite(luminance)) info_.maxLuminance = std::max(info_.maxLuminance, luminance);
        const double alpha = std::isnan(a) ? 0 : std::clamp<double>(a, 0, 1);
        const bool divide = options_.premultiplied && alpha > 0 && alpha < 1;
        if (divide) info_.alphaUnassociated = true;
        bool clipped = false, negative = false;
        for (int i = 0; i < 3; ++i) {
            double value = color[i];
            if (std::isnan(value)) value = 0;
            if (divide) value /= alpha;
            value *= scale_;
            if (options_.tonemap == Tonemap::reinhard && value > 0) value = std::isinf(value) ? 1 : value / (1 + value);
            clipped = clipped || value > 1;
            negative = negative || value < 0;
            out[i] = srgb_(value);
        }
        if (clipped) ++info_.clippedPixels;
        if (negative) ++info_.negativePixels;
        out[3] = static_cast<std::uint8_t>(alpha * 255 + 0.5);
    }
    const Options& options_;
    const Window& canvas_;
    std::array<double, 3> weights_;
    image::v1::Image& image_;
    Info& info_;
    double scale_;
    std::uint64_t painted_ = 0;
    SrgbTable srgb_;
};

// Luminance/chroma images keep RY and BY at half resolution both ways. The reconstruction
// (27-tap separable filter, then limiting of over-saturated pixels) is the one the OpenEXR
// library documents for its RGBA interface.
class LuminanceChroma {
public:
    LuminanceChroma(std::uint32_t width, std::uint32_t height, bool subsampled, bool alpha)
        : width_(width), height_(height), subsampled_(subsampled), chromaWidth_(subsampled ? width / 2 : width),
          y_(std::size_t(width) * height), a_(alpha ? y_.size() : 0) {
        for (auto& plane : chroma_) plane.resize(std::size_t(chromaWidth_) * (subsampled ? height / 2 : height));
    }
    float* luma(std::size_t row) { return y_.data() + row * width_; }
    float* alpha(std::size_t row) { return a_.data() + row * width_; }
    float* chroma(int which, std::size_t row) { return chroma_[static_cast<std::size_t>(which)].data() + row * chromaWidth_; }
    // Bytes held per pixel at most: Y, A, two chroma planes (full when not subsampled) and row buffers.
    static constexpr std::uint64_t bytesPerPixel = 16;

    void paint(Painter& painter, const Window& data, std::array<double, 3> weights) {
        const std::size_t w = width_;
        for (auto& row : rows_) row.resize(w * 3);
        std::vector<float> fixedR(w), fixedG(w), fixedB(w);
        convert(0, weights, rows_[1]);
        rows_[0] = rows_[1];
        for (std::uint32_t y = 0; y < height_; ++y) {
            if (y + 1 < height_) convert(y + 1, weights, rows_[2]);
            else rows_[2] = rows_[1];
            limitSaturation(weights, fixedR.data(), fixedG.data(), fixedB.data());
            painter.row(data.xMin, std::int64_t(data.yMin) + y, w, fixedR.data(), fixedG.data(), fixedB.data(), a_.empty() ? nullptr : alpha(y));
            std::swap(rows_[0], rows_[1]);
            std::swap(rows_[1], rows_[2]);
        }
    }

private:
    static constexpr std::array<float, 14> taps{0.002128f, -0.007540f, 0.019597f, -0.043159f, 0.087929f, -0.186077f, 0.627123f,
        0.627123f, -0.186077f, 0.087929f, -0.043159f, 0.019597f, -0.007540f, 0.002128f};

    void chromaRow(int which, std::uint32_t y, std::vector<float>& out) {
        out.assign(width_, 0);
        if (!subsampled_) {
            std::copy_n(chroma(which, y), width_, out.data());
            return;
        }
        // Vertical first, over whole chroma rows; the filter is separable.
        const auto rows = static_cast<std::int64_t>(height_ / 2), columns = static_cast<std::int64_t>(chromaWidth_);
        std::vector<float>& column = column_;
        column.assign(chromaWidth_, 0);
        if (y % 2 == 0) std::copy_n(chroma(which, y / 2), chromaWidth_, column.data());
        else
            for (std::int64_t tap = 0; tap < 14; ++tap) {
                const auto row = std::clamp<std::int64_t>(std::int64_t(y / 2) - 6 + tap, 0, rows - 1);
                const float* in = chroma(which, static_cast<std::size_t>(row));
                for (std::uint32_t x = 0; x < chromaWidth_; ++x) column[x] += taps[static_cast<std::size_t>(tap)] * in[x];
            }
        for (std::int64_t x = 0; x < columns; ++x) {
            out[static_cast<std::size_t>(2 * x)] = column[static_cast<std::size_t>(x)];
            float sum = 0;
            for (std::int64_t tap = 0; tap < 14; ++tap)
                sum += taps[static_cast<std::size_t>(tap)] * column[static_cast<std::size_t>(std::clamp<std::int64_t>(x - 6 + tap, 0, columns - 1))];
            out[static_cast<std::size_t>(2 * x + 1)] = sum;
        }
    }
    void convert(std::uint32_t y, const std::array<double, 3>& weights, std::vector<float>& rgb) {
        chromaRow(0, y, ry_);
        chromaRow(1, y, by_);
        const float* in = luma(y);
        for (std::size_t x = 0; x < width_; ++x) {
            const float luminance = in[x];
            float* out = rgb.data() + 3 * x;
            if (ry_[x] == 0 && by_[x] == 0) {
                out[0] = out[1] = out[2] = luminance;
                continue;
            }
            const float r = (ry_[x] + 1) * luminance, b = (by_[x] + 1) * luminance;
            out[0] = r;
            out[1] = static_cast<float>((luminance - r * weights[0] - b * weights[2]) / weights[1]);
            out[2] = b;
        }
    }
    static float saturation(const float* rgb) {
        const float high = std::max(rgb[0], std::max(rgb[1], rgb[2])), low = std::min(rgb[0], std::min(rgb[1], rgb[2]));
        return high > 0 ? 1 - low / high : 0;
    }
    void limitSaturation(const std::array<double, 3>& weights, float* r, float* g, float* b) {
        const std::size_t w = width_;
        for (std::size_t x = 0; x < w; ++x) {
            const std::size_t left = x ? x - 1 : x, right = x + 1 < w ? x + 1 : x;
            const float mean = std::min(1.0f, 0.25f * (saturation(&rows_[0][3 * left]) + saturation(&rows_[0][3 * right])
                + saturation(&rows_[2][3 * left]) + saturation(&rows_[2][3 * right])));
            const float* in = &rows_[1][3 * x];
            const float own = saturation(in);
            float out[3] = {in[0], in[1], in[2]};
            if (own > mean) {
                const float limit = std::min(1.0f, 1 - (1 - mean) * 0.25f);
                if (own > limit) {
                    const float keep = limit / own, high = std::max(in[0], std::max(in[1], in[2]));
                    double before = 0, after = 0;
                    for (std::size_t i = 0; i < 3; ++i) {
                        out[i] = std::max(0.0f, high - (high - in[i]) * keep);
                        before += in[i] * weights[i];
                        after += out[i] * weights[i];
                    }
                    if (after > 0)
                        for (auto& value : out) value = static_cast<float>(value * (before / after));
                }
            }
            r[x] = out[0]; g[x] = out[1]; b[x] = out[2];
        }
    }

    std::uint32_t width_, height_;
    bool subsampled_;
    std::uint32_t chromaWidth_;
    std::vector<float> y_, a_, ry_, by_, column_;
    std::array<std::vector<float>, 2> chroma_;
    std::array<std::vector<float>, 3> rows_;
};

std::uint32_t Read32(Raw bytes, std::uint64_t at) noexcept {
    const auto* p = bytes.data() + at;
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
// Every chunk of every part must be there, also those of dropped parts and levels: a file cut
// short anywhere is refused, not only one whose cut hits the selected pixels. The number of
// entries is bounded by the file size, because the tables themselves fit in the file.
void CheckChunks(const File& file, Raw bytes) {
    for (const auto& part : file.parts) {
        const std::uint64_t coordinates = (file.multipart ? 4u : 0u) + (part.tiled ? 16u : 4u);
        const std::uint64_t header = coordinates + (part.deep ? 24u : 4u);
        for (std::uint64_t index = 0; index < part.offsetCount; ++index) {
            const std::uint64_t entry = part.offsetTable + index * 8;
            const std::uint64_t offset = Read32(bytes, entry) | (std::uint64_t(Read32(bytes, entry + 4)) << 32);
            if (offset == 0) Reject(Error::incomplete_file, "The EXR file is incomplete: a chunk was never written.");
            if (offset < file.dataStart) Reject(Error::corrupt_data, "The EXR file is damaged: a chunk offset points into the header.");
            if (offset > bytes.size() || bytes.size() - offset < header) Reject(Error::truncated, "The EXR file is truncated: a chunk lies beyond its end.");
            std::uint64_t left = bytes.size() - offset - header;
            const auto consume = [&](std::uint64_t size) {
                if (size > left) Reject(Error::truncated, "The EXR file is truncated inside a chunk.");
                left -= size;
            };
            const std::uint64_t sizes = offset + coordinates;
            consume(Read32(bytes, sizes));
            if (part.deep) { // 64-bit sizes of the sample count table and of the samples
                if (Read32(bytes, sizes + 4) || Read32(bytes, sizes + 12)) Reject(Error::truncated, "The EXR file is truncated inside a chunk.");
                consume(Read32(bytes, sizes + 8));
            }
        }
    }
}
void Samples(const std::uint8_t* in, PixelType type, std::size_t count, float* out) noexcept {
    if (type == PixelType::half) {
        for (std::size_t i = 0; i < count; ++i) out[i] = HalfToFloat(static_cast<std::uint16_t>(in[2 * i] | (in[2 * i + 1] << 8)));
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t bits = std::uint32_t(in[4 * i]) | (std::uint32_t(in[4 * i + 1]) << 8) | (std::uint32_t(in[4 * i + 2]) << 16) | (std::uint32_t(in[4 * i + 3]) << 24);
        out[i] = type == PixelType::uint ? static_cast<float>(bits) : std::bit_cast<float>(bits);
    }
}
void CheckExtent(const Window& window, const Limits& limits, const char* what) {
    if (window.width() > limits.maximumDimension || window.height() > limits.maximumDimension
        || static_cast<std::uint64_t>(window.width()) * static_cast<std::uint64_t>(window.height()) > limits.maximumPixels)
        Reject(Error::dimension_limit, std::string("The EXR ") + what + " window is larger than this conversion admits.");
}
}

void DecodeFile(Raw bytes, const Options& options, const Limits& limits, DecodeResult& result) {
    auto& info = result.info;
    if (!std::isfinite(options.exposureStops) || std::fabs(options.exposureStops) > 32) Reject(Error::invalid_options, "exposure_stops must be between -32 and 32.");
    const File file = ParseFile(bytes, limits);
    const Selection selection = Select(file, options.layer, info);
    const Part& part = file.parts[selection.part];
    const Layer& layer = selection.layer;

    if (part.compression > 7)
        Reject(Error::unsupported_compression, "EXR compression " + CompressionName(part.compression) + " is not supported (NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44 and B44A are).");
    const bool colored = layer.rgb();
    const bool chroma = !colored && layer.ry >= 0 && layer.by >= 0;
    const auto channel = [&](int index) -> const Channel& { return part.channels[static_cast<std::size_t>(index)]; };
    const auto sampling = [&](int index, std::int32_t factor) { return channel(index).xSampling == factor && channel(index).ySampling == factor; };
    for (const int index : {layer.r, layer.g, layer.b, layer.a, colored ? absent : layer.y})
        if (index >= 0 && !sampling(index, 1)) Reject(Error::unsupported_sampling, "The EXR image stores a colour, luminance or alpha channel at reduced resolution.");
    bool subsampled = false;
    if (chroma) {
        subsampled = sampling(layer.ry, 2) && sampling(layer.by, 2);
        if (!subsampled && !(sampling(layer.ry, 1) && sampling(layer.by, 1)))
            Reject(Error::unsupported_sampling, "The EXR chroma channels are neither full nor half resolution.");
    }

    // Window and budget checks, all before any allocation that depends on them.
    const Window& canvas = options.dataWindow ? part.data : part.display;
    if (canvas.xMax < canvas.xMin || canvas.yMax < canvas.yMin)
        Reject(Error::empty_display_window, "The EXR display window is empty; the window option \"data\" converts the stored pixels.");
    CheckExtent(part.data, limits, "data");
    CheckExtent(canvas, limits, "display");
    if (part.data.xMin > canvas.xMax || part.data.xMax < canvas.xMin || part.data.yMin > canvas.yMax || part.data.yMax < canvas.yMin)
        Reject(Error::empty_display_window, "No stored EXR pixel lies inside the display window; the window option \"data\" converts them.");
    const auto width = static_cast<std::uint32_t>(part.data.width()), height = static_cast<std::uint32_t>(part.data.height());
    const std::uint64_t dataPixels = std::uint64_t(width) * height;
    const std::uint64_t canvasPixels = static_cast<std::uint64_t>(canvas.width()) * static_cast<std::uint64_t>(canvas.height());
    if (canvasPixels * 4 + (chroma ? dataPixels * LuminanceChroma::bytesPerPixel : 0) > limits.maximumModelBytes)
        Reject(Error::dimension_limit, "The EXR image needs more memory than this conversion admits.");
    const Rect whole{part.data.xMin, part.data.yMin, width, height};
    if (ChunkBytes(part, whole) > limits.maximumExpandedBytes) Reject(Error::expansion_limit, "The EXR pixel data expand beyond what this conversion admits.");
    const std::uint32_t chunkWidth = part.tiled ? std::min(part.tileWidth, width) : width;
    const std::uint32_t chunkHeight = std::min(part.tiled ? part.tileHeight : LinesPerChunk(part.compression), height);
    if (ChunkBytes(part, Rect{part.data.xMin, part.data.yMin, chunkWidth, chunkHeight}) > limits.maximumChunkBytes)
        Reject(Error::expansion_limit, "One EXR chunk expands beyond what this conversion admits.");
    const std::uint64_t across = (std::uint64_t(width) + chunkWidth - 1) / chunkWidth, down = (std::uint64_t(height) + chunkHeight - 1) / chunkHeight;
    if (across * down > limits.maximumChunks) Reject(Error::expansion_limit, "The EXR image is split into more chunks than this conversion admits.");

    info.compression = CompressionName(part.compression);
    info.layer = Printable(layer.name);
    info.partName = Printable(part.name);
    info.colorModel = colored ? "rgb" : chroma ? "luminance-chroma" : "luminance";
    info.partIndex = static_cast<std::uint32_t>(selection.part);
    info.channels = static_cast<std::uint32_t>(part.channels.size());
    info.levelsDropped = part.levels - 1;
    info.attributesDropped = part.attributesDropped;
    info.tiled = part.tiled;
    info.pixelAspectRatio = part.pixelAspectRatio;
    std::copy(std::begin(part.chromaticities), std::end(part.chromaticities), std::begin(info.chromaticities));
    const float rec709[8] = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};
    for (int i = 0; i < 8; ++i) info.foreignChromaticities = info.foreignChromaticities || !(std::fabs(part.chromaticities[i] - rec709[i]) <= 0.001f);
    const auto store = [](const Window& window, std::int32_t (&out)[4]) {
        out[0] = window.xMin; out[1] = window.yMin; out[2] = window.xMax; out[3] = window.yMax;
    };
    store(part.data, info.dataWindow);
    store(part.display, info.displayWindow);
    if (colored) info.missingColorChannels = (layer.r < 0) + (layer.g < 0) + (layer.b < 0);

    std::vector<bool> used(part.channels.size(), false);
    PixelType widest = PixelType::half;
    std::array<int, 4> sources{colored ? layer.r : layer.y, colored ? layer.g : chroma ? layer.ry : absent,
        colored ? layer.b : chroma ? layer.by : absent, layer.a};
    for (const int index : sources)
        if (index >= 0) {
            used[static_cast<std::size_t>(index)] = true;
            if (channel(index).type == PixelType::float32 || widest == PixelType::half) widest = channel(index).type;
        }
    info.pixelType = widest == PixelType::half ? "half" : widest == PixelType::uint ? "uint" : "float";
    for (std::size_t i = 0; i < used.size(); ++i) {
        if (used[i]) continue;
        if (info.channelsDropped++ < 16) info.droppedChannels += (info.droppedChannels.empty() ? "" : ",") + Printable(part.channels[i].name);
    }

    auto& image = result.image;
    image.width = static_cast<std::uint32_t>(canvas.width());
    image.height = static_cast<std::uint32_t>(canvas.height());
    image.sourceBitsPerChannel = widest == PixelType::half ? 16 : 32;
    image.rgba8.assign(static_cast<std::size_t>(canvasPixels * 4), 0);
    const auto weights = LuminanceWeights(part.chromaticities);
    Painter painter(options, canvas, weights, image, info);
    std::optional<LuminanceChroma> planes;
    if (chroma) planes.emplace(width, height, subsampled, layer.a >= 0);

    std::vector<std::uint8_t> raw;
    std::array<std::vector<float>, 4> rows;
    for (auto& row : rows) row.assign(chunkWidth, 0);
    CheckChunks(file, bytes); // from here on every chunk header and body lies inside the file
    for (std::uint64_t index = 0; index < across * down; ++index) {
        // The first level's entries come first, by row and then by column, whatever the line order.
        const auto column = static_cast<std::uint32_t>(index % across), line = static_cast<std::uint32_t>(index / across);
        const std::uint64_t entry = part.offsetTable + index * 8;
        const std::uint64_t offset = Read32(bytes, entry) | (std::uint64_t(Read32(bytes, entry + 4)) << 32);
        std::uint64_t at = offset;
        const auto next = [&] { at += 4; return Read32(bytes, at - 4); };
        const Rect rect{std::int64_t(part.data.xMin) + std::int64_t(column) * chunkWidth, std::int64_t(part.data.yMin) + std::int64_t(line) * chunkHeight,
            std::min(chunkWidth, width - column * chunkWidth), std::min(chunkHeight, height - line * chunkHeight)};
        bool expected = true;
        if (file.multipart) expected = next() == selection.part;
        if (part.tiled) {
            for (const std::uint32_t coordinate : {column, line, 0u, 0u}) expected = (next() == coordinate) && expected;
        } else expected = (static_cast<std::int32_t>(next()) == rect.y) && expected;
        if (!expected) Reject(Error::corrupt_data, "The EXR file is damaged: a chunk is not the one its offset table names.");
        const std::uint32_t size = next();
        DecodeChunk(part, rect, bytes.subspan(static_cast<std::size_t>(at), size), raw);

        const std::uint8_t* in = raw.data();
        for (std::int64_t y = rect.y; y < rect.y + rect.height; ++y) {
            const auto row = static_cast<std::size_t>(y - part.data.yMin);
            for (std::size_t c = 0; c < part.channels.size(); ++c) {
                const auto& stored = part.channels[c];
                if (y % stored.ySampling) continue;
                const auto count = static_cast<std::size_t>(SampleCount(stored.xSampling, rect.x, rect.x + rect.width - 1));
                if (used[c]) {
                    const auto slot = static_cast<std::size_t>(std::find(sources.begin(), sources.end(), static_cast<int>(c)) - sources.begin());
                    float* out = rows[slot].data();
                    if (planes) {
                        const auto column0 = static_cast<std::size_t>(rect.x - part.data.xMin);
                        out = slot == 0 ? planes->luma(row) + column0 : slot == 3 ? planes->alpha(row) + column0
                            : planes->chroma(static_cast<int>(slot) - 1, subsampled ? row / 2 : row) + column0;
                    }
                    Samples(in, stored.type, count, out);
                }
                in += count * SampleBytes(stored.type);
            }
            if (planes) continue;
            const float* red = rows[0].data();
            painter.row(rect.x, y, rect.width, red, colored ? rows[1].data() : red, colored ? rows[2].data() : red, layer.a >= 0 ? rows[3].data() : nullptr);
        }
    }
    if (planes) planes->paint(painter, part.data, weights);
    info.croppedPixels = dataPixels - painter.painted();
    info.uncoveredPixels = canvasPixels - painter.painted();
}
} // namespace detail

DecodeResult Decode(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](Error error, std::string message) noexcept {
        result.error = error;
        result.message = std::move(message);
        result.image = {};
        result.info = {};
    };
    try {
        if (source.size() > limits.maximumSourceBytes) fail(Error::source_limit, "The EXR file is larger than this conversion admits.");
        else detail::DecodeFile(detail::Raw(reinterpret_cast<const std::uint8_t*>(source.data()), source.size()), options, limits, result);
    } catch (detail::Rejection& rejection) {
        fail(rejection.error, std::move(rejection.message));
    } catch (...) {
        fail(Error::allocation_failed, "Out of memory."); // short enough never to allocate
    }
    return result;
}
bool Sniff(std::span<const std::byte> bytes) noexcept {
    return bytes.size() >= 8 && bytes[0] == std::byte{0x76} && bytes[1] == std::byte{0x2f} && bytes[2] == std::byte{0x31}
        && bytes[3] == std::byte{0x01} && bytes[4] == std::byte{2};
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_header: return "invalid_header";
        case Error::header_limit: return "header_limit";
        case Error::dimension_limit: return "dimension_limit";
        case Error::unsupported_compression: return "unsupported_compression";
        case Error::deep_unsupported: return "deep_unsupported";
        case Error::unsupported_sampling: return "unsupported_sampling";
        case Error::no_color_channels: return "no_color_channels";
        case Error::layer_not_found: return "layer_not_found";
        case Error::incomplete_file: return "incomplete_file";
        case Error::corrupt_data: return "corrupt_data";
        case Error::expansion_limit: return "expansion_limit";
        case Error::empty_display_window: return "empty_display_window";
        case Error::invalid_options: return "invalid_options";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
} // namespace arken::fmt::exr
