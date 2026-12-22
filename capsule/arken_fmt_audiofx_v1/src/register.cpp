#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include <algorithm>
#include <cmath>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace fx = arken::fmt::audiofx;

bool Parse(const registry::Options& options, fx::Settings& settings) {
    std::int64_t rate = 0, channels = 0;
    std::string bits, dither = "none", downmix = "normalized";
    if (!options.integer("sample_rate", fx::minimumTargetRate, fx::maximumTargetRate, rate)
        || !options.integer("channels", 1, 8, channels) || !options.choice("bit_depth", {"8", "16", "24", "32"}, bits)
        || !options.choice("dither", {"none", "tpdf"}, dither) || !options.choice("downmix", {"normalized", "unity"}, downmix))
        return false;
    if (rate) settings.sampleRate = static_cast<std::uint32_t>(rate);
    if (channels) settings.channels = static_cast<std::uint32_t>(channels);
    if (!bits.empty()) settings.bitDepth = bits == "8" ? 8u : bits == "16" ? 16u : bits == "24" ? 24u : 32u;
    settings.dither = dither == "tpdf" ? fx::Dither::tpdf : fx::Dither::none;
    settings.downmix = downmix == "unity" ? fx::Downmix::unity : fx::Downmix::normalized;
    return true;
}
registry::Report Describe(const arken::audio::v1::Audio& source, const fx::Settings& settings, const fx::Result& result) {
    registry::Report report;
    const auto& outcome = result.outcome;
    const auto change = [&](const char* from, const char* to, std::uint32_t before, std::uint32_t after) {
        report.emplace_back(from, std::to_string(before));
        report.emplace_back(to, std::to_string(after));
    };
    if (settings.sampleRate) {
        change("resampled_from", "resampled_to", source.sampleRate, result.audio.sampleRate);
        if (source.sampleRate != result.audio.sampleRate) // content above this is attenuated or removed
            report.emplace_back("resampler_passband_hz", std::to_string(static_cast<std::uint32_t>(
                std::floor(fx::passbandEdge * std::min(source.sampleRate, result.audio.sampleRate)))));
    }
    if (settings.channels) {
        change("channels_from", "channels_to", source.channels, result.audio.channels);
        if (source.channels != result.audio.channels && source.channelMask) report.emplace_back("source_channel_mask_replaced", "true");
        if (outcome.layoutAssumed) report.emplace_back("channel_layout_assumed", source.channels == 6 ? "5.1" : "7.1");
        if (outcome.lfeDropped) {
            report.emplace_back("lfe_channel_dropped", "true");
            report.emplace_back("downmix", settings.downmix == fx::Downmix::unity ? "unity" : "normalized");
        }
    }
    if (settings.bitDepth) change("bit_depth_from", "bit_depth_to", source.bitsPerSample, result.audio.bitsPerSample);
    if (settings.dither == fx::Dither::tpdf) report.emplace_back("dither", outcome.dithered ? "tpdf" : "not_needed");
    report.emplace_back("clipped_samples", std::to_string(outcome.clippedSamples));
    report.emplace_back("audio_processing_exact", outcome.exact ? "true" : "false");
    return report;
}
}

void arken_fmt_audiofx_register(registry::Registry& target) {
    registry::Filter filter;
    filter.model = std::string(registry::kind::audio);
    filter.lossy = true;
    filter.options = {
        {"sample_rate", "integer:8000..384000", "", "Resample to this rate in Hz (band-limited); default keeps the source rate."},
        {"channels", "integer:1..8", "", "Output channel count: stereo to mono, mono to any count (front left/right), 5.1 or 7.1 to stereo; default keeps the source channels."},
        {"bit_depth", "choice:8|16|24|32", "", "Output bits per sample; default keeps the source depth."},
        {"dither", "choice:none|tpdf", "none", "Deterministic triangular dither applied when samples are rounded."},
        {"downmix", "choice:normalized|unity", "normalized", "5.1/7.1 to stereo gain: normalized cannot clip, unity uses the ITU-R BS.775 coefficients unscaled."}};
    filter.notes = "Kaiser-windowed-sinc rational resampler: flat to 0.4535 of the lower rate, at least 115 dB rejection "
        "from 0.5, zero latency, length round(frames * ratio). ITU-R BS.775 stereo downmix without LFE. "
        "Other channel mappings are rejected. Saturated samples are counted.";
    filter.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        fx::Settings settings;
        if (!Parse(options, settings))
            return registry::DecodeFailure(std::string(fx::ErrorCode(fx::Error::invalid_option)), std::string(fx::ErrorMessage(fx::Error::invalid_option)));
        const auto& source = registry::ModelAs<arken::audio::v1::Audio>(model);
        fx::Limits bounded;
        bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
        auto processed = fx::Process(source, settings, bounded);
        if (!processed) return registry::DecodeFailure(std::string(fx::ErrorCode(processed.error)), std::string(fx::ErrorMessage(processed.error)));
        registry::Decoded result;
        result.report = Describe(source, settings, processed);
        result.model = registry::MakeModel(registry::kind::audio, std::move(processed.audio));
        return result;
    };
    target.addFilter(std::move(filter));
}
