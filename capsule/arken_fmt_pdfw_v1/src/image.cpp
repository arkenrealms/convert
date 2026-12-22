#include "detail.hpp"
#include <algorithm>
#include <cstdlib>

namespace arken::fmt::pdfw {
namespace {
using namespace detail;
constexpr Unit maximumSide = 14'400 * point, minimumSide = 3 * point; // interoperable page extents

// One filter byte per row (PNG prediction), chosen by the smallest sum of absolute differences.
std::string Predict(const std::vector<std::uint8_t>& samples, std::size_t rowBytes, std::size_t rows, std::size_t channels) {
    std::string out;
    out.reserve((rowBytes + 1) * rows);
    const std::vector<std::uint8_t> blank(rowBytes, 0);
    std::string candidate(rowBytes, '\0'), best(rowBytes, '\0');
    for (std::size_t y = 0; y < rows; ++y) {
        const auto* row = samples.data() + y * rowBytes;
        const auto* up = y ? row - rowBytes : blank.data();
        std::uint64_t lowest = ~0ull;
        char chosen = 0;
        for (int filter = 0; filter < 5; ++filter) {
            std::uint64_t sum = 0;
            for (std::size_t x = 0; x < rowBytes; ++x) {
                const int a = x >= channels ? row[x - channels] : 0, b = up[x], c = x >= channels ? up[x - channels] : 0;
                int predicted = 0;
                if (filter == 1) predicted = a;
                else if (filter == 2) predicted = b;
                else if (filter == 3) predicted = (a + b) / 2;
                else if (filter == 4) {
                    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    predicted = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                }
                const auto value = static_cast<std::uint8_t>(row[x] - predicted);
                candidate[x] = static_cast<char>(value);
                sum += value < 128 ? value : 256u - value;
            }
            if (sum < lowest) {
                lowest = sum;
                chosen = static_cast<char>(filter);
                best.swap(candidate);
            }
        }
        out += chosen;
        out += best;
    }
    return out;
}
std::string ImageDictionary(std::uint32_t width, std::uint32_t height, bool gray) {
    const auto w = std::to_string(width);
    return "/Type /XObject /Subtype /Image /Width " + w + " /Height " + std::to_string(height) + " /BitsPerComponent 8 /ColorSpace "
        + (gray ? "/DeviceGray" : "/DeviceRGB") + " /DecodeParms << /Predictor 15 /Colors " + (gray ? "1" : "3")
        + " /BitsPerComponent 8 /Columns " + w + " >>";
}
void Page(File& file, const arken::image::v1::Image& image, const ImageOptions& options, const Limits& limits, Statistics& statistics) {
    const std::uint64_t width = image.width, height = image.height;
    if (!width || !height) Stop(Error::invalid_image);
    if (width > limits.maximumDimension || height > limits.maximumDimension || width * height > limits.maximumPixels
        || width * height > (std::uint64_t{1} << 28)) Stop(Error::image_limit);
    const auto pixels = static_cast<std::size_t>(width * height);
    if (image.rgba8.size() != pixels * 4) Stop(Error::invalid_image);
    bool gray = true, opaque = true;
    for (std::size_t i = 0; i < pixels * 4; i += 4) {
        const auto* p = image.rgba8.data() + i;
        gray = gray && p[0] == p[1] && p[1] == p[2];
        opaque = opaque && p[3] == 255;
        if (!gray && !opaque) break;
    }
    const int picture = file.reserve();
    auto dictionary = ImageDictionary(image.width, image.height, gray);
    if (!opaque) {
        const int mask = file.reserve();
        std::vector<std::uint8_t> alpha(pixels);
        for (std::size_t i = 0; i < pixels; ++i) alpha[i] = image.rgba8[i * 4 + 3];
        file.stream(mask, ImageDictionary(image.width, image.height, true), Predict(alpha, image.width, image.height, 1));
        dictionary += " /SMask " + std::to_string(mask) + " 0 R";
    }
    {
        const std::size_t channels = gray ? 1 : 3;
        std::vector<std::uint8_t> samples(pixels * channels);
        for (std::size_t i = 0; i < pixels; ++i)
            for (std::size_t c = 0; c < channels; ++c) samples[i * channels + c] = image.rgba8[i * 4 + c];
        file.stream(picture, dictionary, Predict(samples, image.width * channels, image.height, channels));
    }
    // Placement.
    const Unit margin = Millimetres(options.marginMm);
    const auto iw = static_cast<Unit>(width), ih = static_cast<Unit>(height);
    Unit w = 0, h = 0;
    Size page{};
    const auto fit = [&](Unit roomWidth, Unit roomHeight) {
        // Both products stay far below 2^63: rooms are at most 1.44e9 units, sides at most 1e6 pixels.
        if (roomWidth * ih <= roomHeight * iw) { w = roomWidth; h = std::max<Unit>(1, roomWidth * ih / iw); }
        else { h = roomHeight; w = std::max<Unit>(1, roomHeight * iw / ih); }
    };
    if (options.pageSize == PageSize::image) {
        w = iw * 72 * point / options.dpi;
        h = ih * 72 * point / options.dpi;
        const Unit room = maximumSide - 2 * margin;
        if (w > room || h > room) {
            fit(room, room);
            statistics.scaledToPageLimit = true;
        }
        page = {std::max(w + 2 * margin, minimumSide), std::max(h + 2 * margin, minimumSide)};
    } else {
        page = Dimensions(options.pageSize);
        if (iw > ih) std::swap(page.width, page.height);
        if (page.width - 2 * margin < 36 * point || page.height - 2 * margin < 36 * point) Stop(Error::invalid_options);
        fit(page.width - 2 * margin, page.height - 2 * margin);
    }
    if (file.pages() >= limits.maximumPages) Stop(Error::page_limit);
    const int id = file.beginPage(), contents = file.reserve();
    std::string drawing = "q ";
    AppendLength(drawing, w);
    drawing += " 0 0 ";
    AppendLength(drawing, h);
    drawing += ' ';
    AppendLength(drawing, (page.width - w) / 2);
    drawing += ' ';
    AppendLength(drawing, (page.height - h) / 2);
    drawing += " cm /Im0 Do Q\n";
    file.stream(contents, "", drawing);
    file.endPage(id, page, "/Resources << /XObject << /Im0 " + std::to_string(picture) + " 0 R >> >> /Contents " + std::to_string(contents) + " 0 R");
    statistics.grayscale = gray;
    statistics.softMask = !opaque;
}
}
Result WriteImages(std::span<const arken::image::v1::Image* const> images, const ImageOptions& options, const Limits& limits) noexcept {
    Result result;
    try {
        if (options.dpi < 10 || options.dpi > 2400 || options.marginMm > 100) Stop(Error::invalid_options);
        CheckMetadata(options.metadata);
        if (images.empty()) Stop(Error::invalid_image);
        File file(limits.maximumOutputBytes);
        for (const auto* image : images) {
            if (!image) Stop(Error::invalid_image);
            Page(file, *image, options, limits, result.statistics);
        }
        result.statistics.pages = file.pages();
        result.bytes = file.finish(options.metadata, "");
    } catch (const Abort& stop) {
        result = {};
        result.error = stop.error;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
} // namespace arken::fmt::pdfw
