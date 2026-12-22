#include "detail.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace xcf = arken::fmt::xcf;
xcf::Limits Bounded(const registry::Limits& limits) {
    xcf::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    bounded.maximumLayers = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumLayers, limits.maximumItems));
    return bounded;
}
std::string Flag(bool value) { return value ? "true" : "false"; }
registry::Report Describe(const xcf::DecodeResult& decoded) {
    const auto& s = decoded.summary;
    registry::Report report{{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"container_version", std::to_string(s.version)}, {"base_type", std::string(s.baseType)},
        {"source_bits_per_channel", std::to_string(s.bitsPerChannel)}, {"sample_type", std::string(s.sampleType)},
        {"transfer", std::string(s.transfer)}, {"compression", std::string(s.compression)},
        {"layers", std::to_string(s.layers)}, {"layers_composited", std::to_string(s.layersComposited)},
        {"layers_hidden_dropped", std::to_string(s.layersHidden)}, {"layer_groups", std::to_string(s.groups)},
        {"flattened", Flag(s.layers > 1)}};
    const auto count = [&](std::string name, std::uint64_t value) {
        if (value) report.push_back({std::move(name), std::to_string(value)});
    };
    count("layers_empty", s.layersEmpty);
    count("masks_applied", s.masksApplied);
    count("masks_disabled_dropped", s.masksDisabled);
    count("mask_views_ignored", s.masksShown);
    count("pass_through_groups_as_normal", s.passThroughAsNormal);
    count("blend_modes_ignored", s.blendModesIgnored);
    for (const auto& name : s.ignoredModes) report.push_back({"blend_mode_as_normal", name});
    count("layer_effects_dropped", s.effectsDropped);
    count("text_layers_rasterized", s.textLayersRasterized);
    count("channels_dropped", s.channelsDropped);
    count("paths_dropped", s.pathsDropped);
    count("parasites_dropped", s.parasitesDropped);
    count("non_finite_samples_zeroed", s.nonFiniteSamples);
    if (s.iccProfileIgnored) report.push_back({"icc_profile_ignored", "true"});
    if (s.grayscaleColormapSubstituted) report.push_back({"grayscale_colormap_substituted", "true"});
    return report;
}
}

void arken_fmt_xcf_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "xcf"; info.name = "GIMP XCF image"; info.family = "image";
    info.extensions = {"xcf"}; info.mediaType = "image/x-xcf";
    info.sniff = [](registry::Bytes bytes) { return xcf::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "xcf"; decoder.model = std::string(registry::kind::image);
    decoder.notes = "Flattens the visible layers of GIMP files (container versions 0 to 27): RGB, grayscale and indexed; 8, 16, 32-bit "
        "integer and 16, 32, 64-bit float, linear or perceptual, rounded to 8 bits; uncompressed, RLE and zlib tiles; offsets, opacity, "
        "groups, masks and all blend modes except dissolve, behind, erase, color erase, merge, split and LCh. Visible layer filters, "
        "floating selections and linked layers without pixels are rejected. ICC profiles are not applied.";
    decoder.options = {
        {"ignore_blend_modes", "boolean", "false", "Composite layers whose blend mode is not supported as Normal instead of failing."},
        {"ignore_effects", "boolean", "false", "Composite layers without their visible non-destructive filters instead of failing."}};
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        xcf::DecodeOptions decode;
        if (!options.boolean("ignore_blend_modes", decode.ignoreBlendModes))
            return registry::DecodeFailure("invalid_options", "ignore_blend_modes must be true or false.");
        if (!options.boolean("ignore_effects", decode.ignoreEffects))
            return registry::DecodeFailure("invalid_options", "ignore_effects must be true or false.");
        auto decoded = xcf::Decode(source, decode, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(xcf::ErrorCode(decoded.error)), xcf::ErrorMessage(decoded));
        registry::Decoded result;
        result.report = Describe(decoded);
        result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
        return result;
    };
    target.addDecoder(std::move(decoder));
    target.addSample({"xcf", "rgb-layers-rle", xcf::detail::SampleRgb()});
    target.addSample({"xcf", "gray-linear16", xcf::detail::SampleGray()});
    target.addSample({"xcf", "indexed", xcf::detail::SampleIndexed()});
}
