#include "arken_image_codecs_v1/api.hpp"
#include "detail.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>

namespace arken::fmt::comic::detail {
namespace {
namespace image = arken::image::v1;

// PNG row prediction (PDF /Predictor 15): the filter with the smallest absolute sum per row.
std::vector<std::byte> PackRows(const std::vector<std::uint8_t>& samples, std::size_t stride, std::size_t rows, std::size_t step) {
    std::vector<std::uint8_t> packed((stride + 1) * rows);
    std::vector<std::uint8_t> trial(stride), blank(stride, 0);
    for (std::size_t y = 0; y < rows; ++y) {
        const auto* row = samples.data() + y * stride;
        const auto* above = y ? row - stride : blank.data();
        auto* target = packed.data() + y * (stride + 1);
        std::uint64_t best = ~std::uint64_t{0};
        for (std::uint8_t filter = 0; filter < 5; ++filter) {
            std::uint64_t cost = 0;
            for (std::size_t x = 0; x < stride; ++x) {
                const int left = x >= step ? row[x - step] : 0, up = above[x], corner = x >= step ? above[x - step] : 0;
                int guess = 0;
                if (filter == 1) guess = left;
                else if (filter == 2) guess = up;
                else if (filter == 3) guess = (left + up) / 2;
                else if (filter == 4) {
                    const int a = std::abs(up - corner), b = std::abs(left - corner), c = std::abs(left + up - 2 * corner);
                    guess = a <= b && a <= c ? left : b <= c ? up : corner;
                }
                trial[x] = static_cast<std::uint8_t>(row[x] - guess);
                cost += trial[x] < 128 ? trial[x] : 256u - trial[x];
            }
            if (cost >= best) continue;
            best = cost;
            target[0] = filter;
            std::copy(trial.begin(), trial.end(), target + 1);
        }
    }
    return DeflateZlib(packed);
}
image::Format CodecFormat(ImageType type) {
    switch (type) {
        case ImageType::png: return image::Format::png;
        case ImageType::gif: return image::Format::gif;
        case ImageType::webp: return image::Format::webp;
        case ImageType::bmp: return image::Format::bmp;
        case ImageType::tiff: return image::Format::tiff;
        case ImageType::avif: return image::Format::avif;
        case ImageType::heif: return image::Format::heif;
        case ImageType::unknown: Fail("unrecognized_image", "its content is not JPEG, PNG, GIF, WebP, BMP, TIFF, AVIF or HEIF");
        case ImageType::jpeg: break; // carried untouched, never decoded
        case ImageType::jpeg2000: Fail("unsupported_image", "JPEG 2000 pages are not read");
        case ImageType::jpegxl: Fail("unsupported_image", "JPEG XL pages are not read");
    }
    Fail("unsupported_image", "its format is not decoded here");
}
// The image codec does not apply Exif orientation to PNG and WebP, so a rotation asked for there is reported.
bool AsksForRotation(ImageType type, Bytes b) {
    const bool png = type == ImageType::png;
    if (!png && type != ImageType::webp) return false;
    for (std::uint64_t p = png ? 8 : 12; p + 8 <= b.size();) {
        const std::uint64_t size = png ? Be32(b, p) : Le32(b, p + 4);
        if (size > b.size() - p - 8) return false;
        if (StartsWith(b, png ? "eXIf" : "EXIF", png ? p + 4 : p)) {
            auto exif = b.subspan(static_cast<std::size_t>(p + 8), static_cast<std::size_t>(size));
            if (StartsWith(exif, std::string_view("Exif\0\0", 6))) exif = exif.subspan(6);
            return ExifOrientation(exif) != 1;
        }
        p += 8 + size + (png ? 4 : size & 1);
    }
    return false;
}
}

ImageType SniffImage(Bytes b) noexcept {
    using std::string_view;
    if (StartsWith(b, "\xff\xd8\xff")) return ImageType::jpeg;
    if (StartsWith(b, "\x89PNG\r\n\x1a\n")) return ImageType::png;
    if (StartsWith(b, "GIF87a") || StartsWith(b, "GIF89a")) return ImageType::gif;
    if (StartsWith(b, "RIFF") && StartsWith(b, "WEBP", 8)) return ImageType::webp;
    if (StartsWith(b, "BM") && b.size() >= 26) return ImageType::bmp;
    if (StartsWith(b, string_view("II*\0", 4)) || StartsWith(b, string_view("MM\0*", 4)) || StartsWith(b, string_view("II+\0", 4))
        || StartsWith(b, string_view("MM\0+", 4)))
        return ImageType::tiff;
    if (StartsWith(b, "ftyp", 4)) {
        if (StartsWith(b, "avif", 8) || StartsWith(b, "avis", 8)) return ImageType::avif;
        for (const string_view brand : {"heic", "heix", "hevc", "heim", "heis", "mif1", "msf1"})
            if (StartsWith(b, brand, 8)) return ImageType::heif;
    }
    if (StartsWith(b, string_view("\0\0\0\x0cjP  \r\n\x87\n", 12)) || StartsWith(b, "\xff\x4f\xff\x51")) return ImageType::jpeg2000;
    if (StartsWith(b, "\xff\x0a") || StartsWith(b, string_view("\0\0\0\x0cJXL \r\n\x87\n", 12))) return ImageType::jpegxl;
    return ImageType::unknown;
}

RasterPage DecodePage(ImageType type, Bytes bytes, const Limits& limits, std::uint64_t& decodedPixels) {
    const auto format = CodecFormat(type);
    const bool large = type == ImageType::png || type == ImageType::bmp;
    image::DecodeOptions options;
    // The codec reports these two as a damaged layout; say what is wrong instead.
    const bool gif = type == ImageType::gif && bytes.size() >= 10, png = type == ImageType::png && bytes.size() >= 24;
    if ((gif && std::max(Le16(bytes, 6), Le16(bytes, 8)) > options.maximumDimension)
        || (png && std::max(Be32(bytes, 16), Be32(bytes, 20)) > options.maximumDimension))
        Fail("pixel_limit", "it is wider or taller than " + std::to_string(options.maximumDimension) + " pixels");
    options.maximumSourceBytes = limits.maximumMemberBytes;
    options.resourceProfile = large ? image::RasterProfile::largeRaster : image::RasterProfile::bounded;
    options.maximumPixels = std::min<std::uint64_t>(limits.maximumPixels, (large ? 32ull : 8ull) * 1024 * 1024);
    options.maximumPixels = std::min(options.maximumPixels, limits.maximumDecodedPixels - std::min(decodedPixels, limits.maximumDecodedPixels));
    if (!options.maximumPixels) Fail("pixel_limit", "the pages before it already used the pixel budget");
    options.allowPng16BitRenderingDerivative = true;
    auto decoded = image::DecodeImage(format, bytes, options);
    if (!decoded) {
        const auto code = decoded.issue.code;
        const std::string reason(image::ErrorMessage(code));
        // The codec reports a size above maximumPixels as invalid_dimensions.
        if (code == image::DecodeError::invalid_dimensions || code == image::DecodeError::resource_limit || code == image::DecodeError::input_too_large) Fail("pixel_limit", reason);
        if (code == image::DecodeError::unsupported_content || code == image::DecodeError::unsupported_compression) Fail("unsupported_image", reason);
        Fail("invalid_image", reason);
    }
    const auto& source = decoded.image;
    const std::size_t pixels = std::size_t(source.width) * source.height;
    if (!pixels || source.rgba8.size() != pixels * 4) Fail("invalid_image", "the decoder returned no picture");
    decodedPixels += pixels;
    RasterPage page;
    page.width = source.width;
    page.height = source.height;
    page.extraFrames = source.frameCount > 1 ? source.frameCount - 1 : 0;
    page.ignoredOrientation = AsksForRotation(type, bytes);
    page.reducedDepth = source.sourceBitsPerChannel > 8;
    bool gray = true, opaque = true;
    for (std::size_t i = 0; i < pixels; ++i) {
        const auto* c = source.rgba8.data() + i * 4;
        gray = gray && c[0] == c[1] && c[1] == c[2];
        opaque = opaque && c[3] == 255;
    }
    page.components = gray ? 1 : 3;
    std::vector<std::uint8_t> plane(pixels * page.components);
    for (std::size_t i = 0; i < pixels; ++i)
        for (std::size_t k = 0; k < page.components; ++k) plane[i * page.components + k] = source.rgba8[i * 4 + k];
    page.colour = PackRows(plane, std::size_t(page.width) * page.components, page.height, page.components);
    if (!opaque) {
        plane.resize(pixels);
        for (std::size_t i = 0; i < pixels; ++i) plane[i] = source.rgba8[i * 4 + 3];
        page.alpha = PackRows(plane, page.width, page.height, 1);
    }
    return page;
}
} // namespace arken::fmt::comic::detail
