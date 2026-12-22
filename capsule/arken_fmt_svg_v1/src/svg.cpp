#include "detail.hpp"
#include <cmath>
#include <lunasvg.h>

namespace arken::fmt::svg {
namespace {
// Pixels for one axis. A size that is a whole number up to float noise stays whole.
double Pixels(double size) { return std::max(1.0, std::ceil(size - 1e-3)); }

DecodeResult DecodeOrThrow(std::span<const std::byte> source, const Options& options, const Limits& limits) {
    DecodeResult result;
    if (options.scale < 0.1 || options.scale > 16 || !std::isfinite(options.scale)
        || (options.scale != 1.0 && (options.width || options.height)) || (options.background && *options.background > 0xffffff))
        throw detail::Failure{Error::invalid_options};
    if (source.size() > limits.maximumSourceBytes) throw detail::Failure{Error::source_limit};
    if (source.empty()) throw detail::Failure{Error::truncated};
    auto document = [&] {
        if (!detail::IsGzip(source)) return detail::Sanitize(detail::ToUtf8(source, limits.maximumXmlBytes), limits);
        result.compressed = true;
        const auto inflated = detail::InflateGzip(source, limits.maximumXmlBytes);
        return detail::Sanitize(detail::ToUtf8(std::as_bytes(std::span(inflated)), limits.maximumXmlBytes), limits);
    }();
    result.intrinsicWidth = document.width;
    result.intrinsicHeight = document.height;
    result.elements = document.elements;

    double width = 0, height = 0, sx = options.scale, sy = options.scale;
    if (options.width || options.height) {
        width = options.width ? options.width : std::max(1.0, std::round(options.height * document.width / document.height));
        height = options.height ? options.height : std::max(1.0, std::round(options.width * document.height / document.width));
        sx = options.width ? width / document.width : height / document.height;
        sy = options.height ? height / document.height : sx;
    } else {
        width = Pixels(document.width * options.scale);
        height = Pixels(document.height * options.scale);
    }
    if (width > limits.maximumDimension || height > limits.maximumDimension || width > 32000 || height > 32000) throw detail::Failure{Error::dimension_limit};
    if (std::uint64_t(width) * std::uint64_t(height) > limits.maximumPixels) throw detail::Failure{Error::pixel_limit};

    lunasvg::ResourceLimits resources;
    resources.maximumWork = limits.maximumWork;
    resources.maximumLayerBytes = limits.maximumLayerBytes;
    resources.maximumAttributeBytes = limits.maximumAttributeBytes;
    resources.maximumElements = limits.maximumExpandedElements;
    const auto parsed = lunasvg::Document::loadFromData(document.xml.data(), document.xml.size(), resources);
    if (!parsed) throw detail::Failure{Error::render_failed};
    std::string().swap(document.xml);

    lunasvg::Bitmap bitmap{static_cast<int>(width), static_cast<int>(height)};
    if (bitmap.isNull()) throw detail::Failure{Error::allocation_failed};
    if (options.background) bitmap.clear((*options.background << 8) | 0xffu);
    parsed->render(bitmap, lunasvg::Matrix(float(sx), 0, 0, float(sy), 0, 0));

    auto& image = result.image;
    image.width = std::uint32_t(width);
    image.height = std::uint32_t(height);
    image.rgba8.resize(std::size_t(image.width) * image.height * 4);
    auto* out = image.rgba8.data();
    for (std::uint32_t y = 0; y < image.height; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(bitmap.data() + std::size_t(y) * std::size_t(bitmap.stride()));
        for (std::uint32_t x = 0; x < image.width; ++x, out += 4) {
            // Premultiplied 0xAARRGGBB to straight RGBA, rounded to nearest; alpha 0 is 0,0,0,0.
            const auto pixel = row[x], a = pixel >> 24;
            if (a == 0) continue;
            const auto straight = [a](std::uint32_t c) { return std::uint8_t(std::min(255u, (c * 255 + a / 2) / a)); };
            out[0] = straight((pixel >> 16) & 0xff);
            out[1] = straight((pixel >> 8) & 0xff);
            out[2] = straight(pixel & 0xff);
            out[3] = std::uint8_t(a);
        }
    }
    result.omissions = document.omissions;
    result.omissions.images += parsed->budget().imagesFailed;
    result.embeddedImages = parsed->budget().imagesDecoded;
    result.work = parsed->budget().usedWork();
    return result;
}
DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
}

DecodeResult Decode(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    try { return DecodeOrThrow(source, options, limits); }
    catch (const detail::Failure& failure) { return Fail(failure.error); }
    catch (const lunasvg::ResourceError& error) {
        switch (error.kind()) {
            case lunasvg::ResourceError::Kind::Elements: return Fail(Error::element_limit);
            case lunasvg::ResourceError::Kind::Depth: return Fail(Error::depth_limit);
            case lunasvg::ResourceError::Kind::Work: return Fail(Error::render_limit);
            case lunasvg::ResourceError::Kind::LayerBytes:
            case lunasvg::ResourceError::Kind::AttributeBytes: return Fail(Error::memory_limit);
        }
        return Fail(Error::render_limit);
    }
    catch (const std::bad_alloc&) { return Fail(Error::allocation_failed); }
    catch (...) { return Fail(Error::render_failed); }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::not_svg: return "not_svg";
        case Error::malformed_xml: return "malformed_xml";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::dtd_internal_subset: return "dtd_internal_subset";
        case Error::undefined_entity: return "undefined_entity";
        case Error::element_limit: return "element_limit";
        case Error::depth_limit: return "depth_limit";
        case Error::attribute_limit: return "attribute_limit";
        case Error::missing_size: return "missing_size";
        case Error::invalid_size: return "invalid_size";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::render_limit: return "render_limit";
        case Error::memory_limit: return "memory_limit";
        case Error::not_gzip: return "not_gzip";
        case Error::corrupt_gzip: return "corrupt_gzip";
        case Error::inflate_limit: return "inflate_limit";
        case Error::invalid_options: return "invalid_options";
        case Error::render_failed: return "render_failed";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "SVG rasterised.";
        case Error::source_limit: return "The SVG document is larger than this conversion admits.";
        case Error::truncated: return "The SVG document is truncated.";
        case Error::not_svg: return "The file is not an SVG document.";
        case Error::malformed_xml: return "The SVG document is not well-formed XML.";
        case Error::unsupported_encoding: return "Only UTF-8, UTF-16, ISO-8859-1 and Windows-1252 SVG text is supported.";
        case Error::invalid_encoding: return "The SVG text does not match its character encoding.";
        case Error::dtd_internal_subset: return "SVG documents with an internal DTD subset (entity declarations) are not accepted.";
        case Error::undefined_entity: return "The SVG document uses an entity that is not predefined in XML.";
        case Error::element_limit: return "The SVG document has more elements than this conversion admits, counting <use> copies.";
        case Error::depth_limit: return "The SVG document is nested more deeply than this conversion admits.";
        case Error::attribute_limit: return "An SVG element has more attributes than this conversion admits.";
        case Error::missing_size: return "The SVG document declares neither a usable width and height nor a viewBox.";
        case Error::invalid_size: return "The SVG width, height or viewBox is invalid, zero or not finite.";
        case Error::dimension_limit: return "The rendered image would be wider or higher than this conversion admits; choose a smaller width, height or scale.";
        case Error::pixel_limit: return "The rendered image would have more pixels than this conversion admits; choose a smaller width, height or scale.";
        case Error::render_limit: return "Rendering the SVG document takes more work than this conversion admits.";
        case Error::memory_limit: return "Rendering the SVG document takes more memory than this conversion admits.";
        case Error::not_gzip: return "The file is not a gzip-compressed SVG document.";
        case Error::corrupt_gzip: return "The compressed SVG document is truncated or corrupt.";
        case Error::inflate_limit: return "The compressed SVG document expands beyond the size this conversion admits.";
        case Error::invalid_options: return "Use width and height (1 to 8192), or scale (0.1 to 16) alone, and background as transparent or #rrggbb.";
        case Error::render_failed: return "The SVG document could not be rendered.";
        case Error::allocation_failed: return "Rendering the SVG document ran out of memory.";
    }
    return "SVG conversion failed.";
}
} // namespace arken::fmt::svg
