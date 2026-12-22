#include "arken_fmt_radiance_v1/radiance.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace radiance = arken::fmt::radiance;

radiance::Limits Bounded(const registry::Limits& limits) {
    radiance::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // RGBA8
    return bounded;
}
std::string Number(double value) {
    char text[32];
    const auto result = arken::number_text::ToChars(text, text + sizeof text, value, std::chars_format::general, 9);
    return std::string(text, result.ptr);
}
std::string Number(std::uint64_t value) { return std::to_string(value); }

// "-1.5" -> -1500. Plain decimals only; digits past the third decimal must be zero.
bool MilliStops(std::string_view text, std::int32_t& out) {
    const bool negative = text.starts_with('-');
    if (negative) text.remove_prefix(1);
    const auto dot = text.find('.');
    const auto whole = text.substr(0, dot);
    const auto fraction = dot == std::string_view::npos ? std::string_view{} : text.substr(dot + 1);
    if (whole.empty() || whole.size() > 2 || (dot != std::string_view::npos && fraction.empty()) || fraction.size() > 32) return false;
    std::int32_t value = 0;
    for (const char c : whole) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    for (std::size_t i = 0; i < std::max<std::size_t>(3, fraction.size()); ++i) {
        const char c = i < fraction.size() ? fraction[i] : '0';
        if (c < '0' || c > '9' || (i >= 3 && c != '0')) return false;
        if (i < 3) value = value * 10 + (c - '0');
    }
    if (value > radiance::maximumMilliStops) return false;
    out = negative ? -value : value;
    return true;
}
bool Colour(std::string_view text, std::array<std::uint8_t, 3>& out) {
    if (text.size() != 7 || text[0] != '#') return false;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto* first = text.data() + 1 + i * 2;
        const auto result = std::from_chars(first, first + 2, out[i], 16);
        if (result.ec != std::errc{} || result.ptr != first + 2) return false;
    }
    return true;
}

registry::Decoded Read(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    radiance::DecodeOptions decode;
    std::string tonemap = "clamp";
    if (!options.choice("tonemap", {"clamp", "reinhard"}, tonemap))
        return registry::DecodeFailure("invalid_options", "tonemap must be clamp or reinhard.");
    if (tonemap == "reinhard") decode.tonemap = radiance::Tonemap::reinhard;
    if (const auto stops = options.text("exposure_stops"); stops && !MilliStops(*stops, decode.exposureMilliStops))
        return registry::DecodeFailure("invalid_options", "exposure_stops must be a decimal number from -32 to 32 with at most three decimals.");
    auto decoded = radiance::Decode(source, decode, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(radiance::ErrorCode(decoded.error)), std::string(radiance::ErrorMessage(decoded.error)));
    const auto& details = decoded.details;
    registry::Decoded result;
    auto& report = result.report;
    report = {{"width", Number(std::uint64_t{decoded.image.width})}, {"height", Number(std::uint64_t{decoded.image.height})},
        {"pixel_format", details.xyze ? "32-bit_rle_xyze" : "32-bit_rle_rgbe"}, {"orientation", details.orientation},
        {"rle_scanlines", Number(details.rleScanlines)}, {"old_rle_scanlines", Number(details.oldRleScanlines)},
        {"flat_scanlines", Number(details.flatScanlines)},
        {"tonemap", tonemap}, {"exposure_stops", Number(decode.exposureMilliStops / 1000.0)},
        {"clipped_pixels", Number(details.clippedPixels)}, {"max_luminance", Number(details.maximumLuminance)},
        {"lossy_output", "true"}};
    if (details.xyze) report.push_back({"out_of_gamut_pixels", Number(details.outOfGamutPixels)});
    if (details.signatureMissing) report.push_back({"signature_missing", "true"});
    if (details.formatAssumed) report.push_back({"pixel_format_assumed", "true"});
    if (details.exposure) report.push_back({"header_exposure", Number(*details.exposure)});
    if (details.gamma) report.push_back({"header_gamma_not_applied", Number(*details.gamma)});
    if (details.pixelAspect) report.push_back({"header_pixel_aspect_not_applied", Number(*details.pixelAspect)});
    if (details.primaries) {
        std::string text;
        for (const auto value : *details.primaries) text += (text.empty() ? "" : " ") + Number(value);
        report.push_back({"header_primaries_not_applied", text});
    }
    report.push_back({"header_variables_dropped", Number(details.otherVariables)});
    report.push_back({"header_comments_dropped", Number(details.comments)});
    if (details.malformedLines) report.push_back({"header_lines_malformed", Number(details.malformedLines)});
    if (details.trailingBytes) report.push_back({"trailing_bytes_ignored", Number(details.trailingBytes)});
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
registry::Encoded Write(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    radiance::EncodeOptions encode;
    if (const auto text = options.text("background")) {
        std::array<std::uint8_t, 3> colour{};
        if (!Colour(*text, colour)) return registry::EncodeFailure("invalid_options", "background must be a colour written #rrggbb.");
        encode.background = colour;
    }
    auto encoded = radiance::Encode(registry::ModelAs<arken::image::v1::Image>(model), encode, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(radiance::ErrorCode(encoded.error)), std::string(radiance::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"alpha_flattened_pixels", Number(encoded.flattenedPixels)}};
    return result;
}
void AddSample(registry::Registry& target, std::string name, std::string_view header, std::initializer_list<std::uint8_t> pixels) {
    registry::Sample sample;
    sample.format = "hdr";
    sample.name = std::move(name);
    for (const char c : header) sample.bytes.push_back(static_cast<std::byte>(c));
    for (const auto b : pixels) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
}

void arken_fmt_radiance_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "hdr";
    info.name = "Radiance HDR";
    info.family = "image";
    info.extensions = {"hdr"};
    info.mediaType = "image/vnd.radiance";
    info.sniff = [](registry::Bytes bytes) {
        const std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 11));
        for (const std::string_view name : {"#?RADIANCE", "#?RGBE"})
            if (text.size() > name.size() && text.starts_with(name)
                && (text[name.size()] == '\n' || text[name.size()] == '\r' || text[name.size()] == ' ')) return true;
        return false;
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "hdr";
    decoder.model = std::string(registry::kind::image);
    decoder.options = {
        {"tonemap", "choice:clamp|reinhard", "clamp", "How linear light becomes 8-bit sRGB: clamp keeps values up to 1 and clips the rest; reinhard compresses luminance L to L/(1+L)."},
        {"exposure_stops", "text", "0", "Decimal number from -32 to 32: linear values are multiplied by 2 to this power before tone mapping."}};
    decoder.notes = "RGBE and XYZE pixels, flat, old-style or new-style run-length scanlines, all eight orientations. "
        "High dynamic range is rendered to 8-bit sRGB (lossy): tonemap and exposure_stops select how, clipped_pixels and max_luminance report the effect. "
        "Header EXPOSURE, GAMMA, PIXASPECT and PRIMARIES are reported, not applied.";
    decoder.run = Read;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "hdr";
    encoder.model = std::string(registry::kind::image);
    encoder.options = {{"background", "text", "", "Colour #rrggbb that transparent pixels are composited on; without it a transparent image is rejected."}};
    encoder.notes = "8-bit sRGB decoded to linear light (1.0 is white) and stored as run-length encoded RGBE. "
        "Lossy: the three channels share one exponent, and no dynamic range is added.";
    encoder.lossy = true;
    encoder.run = Write;
    target.addEncoder(std::move(encoder));

    AddSample(target, "rle-8x2", "#?RADIANCE\nEXPOSURE=1\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 8\n",
        {2, 2, 0, 8, 136, 128, 8, 0, 16, 32, 48, 64, 80, 96, 112, 136, 64, 132, 129, 4, 130, 131, 132, 133,
         2, 2, 0, 8, 136, 200, 136, 100, 136, 50, 136, 127});
    AddSample(target, "flat-xyze-column-major", "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n+X 2 -Y 2\n",
        {122, 128, 139, 129, 61, 64, 70, 129, 30, 32, 35, 129, 0, 0, 0, 0});
    AddSample(target, "old-rle", "#?RGBE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 9\n",
        {255, 128, 64, 130, 1, 1, 1, 7, 10, 20, 30, 128});
}
