#include "codec.hpp"
#include <new>

namespace arken::fmt::legacyimg {
namespace detail {
void Reading::admit(std::uint64_t width, std::uint64_t height) {
    if (width == 0 || height == 0) Throw(Error::invalid_dimensions, "The image width or height is zero.");
    if (width > limits.maximumDimension || height > limits.maximumDimension)
        Throw(Error::limit_exceeded, "The image is wider or taller than this conversion admits.");
    if (width * height > limits.maximumPixels)
        Throw(Error::limit_exceeded, "The image has more pixels than this conversion admits.");
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
}
void Writing::budget(std::uint64_t bytes) const {
    if (bytes > limits.maximumOutputBytes) Throw(Error::output_limit, "The converted image is larger than this conversion admits.");
}
std::vector<std::uint8_t> Bilevel(Writing& w) {
    const auto& rgba = w.image.rgba8;
    std::vector<std::uint8_t> black(rgba.size() / 4);
    std::uint64_t changed = 0;
    for (std::size_t i = 0; i < black.size(); ++i) {
        const std::uint32_t r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
        if (a == 255 && r == g && g == b && (r == 0 || r == 255)) {
            black[i] = r == 0;
            continue;
        }
        if (!w.options.bilevelThreshold)
            Throw(Error::not_bilevel, "This format stores only opaque black and white pixels; the image has other colours or transparency "
                "(bilevel=threshold converts it on a white background).");
        ++changed;
        const auto onWhite = [a](std::uint32_t c) { return (c * a + 255 * (255 - a) + 127) / 255; };
        black[i] = 299 * onWhite(r) + 587 * onWhite(g) + 114 * onWhite(b) < 127500;
    }
    if (changed) {
        w.note("bilevel_pixels_changed", changed);
        w.lossy();
    }
    return black;
}
namespace {
struct Codec { void (*read)(Reading&); void (*write)(Writing&); bool (*sniff)(Bytes); };
const Codec& Select(Format format) {
    static constexpr Codec codecs[] = {
        {ReadXbm, WriteXbm, SniffXbm}, {ReadXpm, WriteXpm, SniffXpm}, {ReadSgi, WriteSgi, SniffSgi},
        {ReadRas, WriteRas, SniffRas}, {ReadWbmp, WriteWbmp, SniffWbmp}, {ReadFarbfeld, WriteFarbfeld, SniffFarbfeld}};
    const auto index = static_cast<std::size_t>(format);
    if (index >= std::size(codecs)) Throw(Error::unsupported_variant, "The requested raster format is unknown.");
    return codecs[index];
}
template <class Result, class Work> Result Guard(Work work) noexcept {
    const auto failed = [](Error error, std::string_view message) {
        Result result;
        result.error = error;
        result.message = message;
        return result;
    };
    try {
        Result result;
        work(result);
        return result;
    } catch (const Fail& fail) { return failed(fail.error, fail.message);
    } catch (...) { return failed(Error::allocation_failed, "The image conversion ran out of memory."); }
}
}
} // namespace detail

DecodeResult Decode(Format format, std::span<const std::byte> source, const Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        if (source.size() > limits.maximumSourceBytes)
            detail::Throw(Error::source_limit, "The source image file is larger than this conversion admits.");
        detail::Reading reading{source, limits, options, result.image, result.report};
        detail::Select(format).read(reading);
    });
}
EncodeResult Encode(Format format, const arken::image::v1::Image& image, const Limits& limits, const EncodeOptions& options) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        if (image.width == 0 || image.height == 0 || !image.embeddedJpeg.empty()
            || image.rgba8.size() != std::uint64_t(image.width) * image.height * 4)
            detail::Throw(Error::invalid_image, "The image is empty or its pixels do not match its dimensions.");
        if (image.width > limits.maximumDimension || image.height > limits.maximumDimension
            || std::uint64_t(image.width) * image.height > limits.maximumPixels)
            detail::Throw(Error::limit_exceeded, "The image is larger than this conversion admits.");
        detail::Writing writing{image, limits, options, result.bytes, result.report};
        detail::Select(format).write(writing);
        writing.budget(result.bytes.size());
    });
}
bool Sniff(Format format, std::span<const std::byte> source) noexcept {
    try { return detail::Select(format).sniff(source); } catch (...) { return false; }
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none"; case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated"; case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_header: return "invalid_header"; case Error::invalid_dimensions: return "invalid_dimensions";
        case Error::limit_exceeded: return "limit_exceeded"; case Error::unsupported_variant: return "unsupported_variant";
        case Error::invalid_run: return "invalid_run"; case Error::invalid_data: return "invalid_data";
        case Error::unknown_color: return "unknown_color"; case Error::invalid_image: return "invalid_image";
        case Error::color_limit: return "color_limit"; case Error::alpha_unrepresentable: return "alpha_unrepresentable";
        case Error::not_bilevel: return "not_bilevel"; case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
} // namespace arken::fmt::legacyimg
