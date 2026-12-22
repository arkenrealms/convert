#include "arken_fmt_audioauto_v1/audioauto.hpp"
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_fmt_amr_v1/amr.hpp"
#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include <algorithm>
#include <cmath>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace audio = arken::audio::v1;
namespace fx = arken::fmt::audiofx;
using Encode = audio::EncodeResult (*)(const audio::Audio&, const audio::LossyOptions&, const audio::Limits&) noexcept;
using Rates = std::span<const std::uint32_t>;

registry::Encoded NotNeeded() {
    return registry::EncodeFailure("audio_preparation_not_needed", "Resampling would not change whether this audio can be encoded.");
}
registry::Encoded Explicit(const char* option) {
    return registry::EncodeFailure("explicit_option_kept", std::string("The requested ") + option + " is not one this format can hold, and it is not overridden.");
}
audio::Limits CodecLimits(const registry::Limits& limits) {
    audio::Limits bounded;
    bounded.maximumOutputBytes = std::min(bounded.maximumOutputBytes, limits.maximumOutputBytes);
    bounded.maximumTotalSamples = std::min(bounded.maximumTotalSamples, limits.maximumModelBytes / 4); // canonical samples are int32
    return bounded;
}

// Runs the audiofx processor with what the caller left open. `dither` is honoured because the
// rounding it applies to happens here.
struct Prepared {
    std::optional<registry::Failure> failure;
    audio::Audio audio;
    registry::Report report;
};
Prepared Prepare(const audio::Audio& source, fx::Settings settings, const registry::Options& options, const registry::Limits& limits) {
    Prepared result;
    const auto fail = [&](fx::Error error) {
        result.failure = registry::Failure{std::string(fx::ErrorCode(error)), std::string(fx::ErrorMessage(error))};
        return std::move(result);
    };
    std::string dither = "none";
    if (!options.choice("dither", {"none", "tpdf"}, dither)) return fail(fx::Error::invalid_option);
    settings.dither = dither == "tpdf" ? fx::Dither::tpdf : fx::Dither::none;
    fx::Limits bounded;
    bounded.maximumTotalSamples = CodecLimits(limits).maximumTotalSamples;
    auto processed = fx::Process(source, settings, bounded);
    if (!processed) return fail(processed.error);
    const auto change = [&](const char* from, const char* to, std::uint32_t before, std::uint32_t after) {
        if (before == after) return;
        result.report.emplace_back(from, std::to_string(before));
        result.report.emplace_back(to, std::to_string(after));
    };
    change("resampled_from", "resampled_to", source.sampleRate, processed.audio.sampleRate);
    if (source.sampleRate != processed.audio.sampleRate) // content above this is attenuated or removed
        result.report.emplace_back("resampler_passband_hz", std::to_string(static_cast<std::uint32_t>(
            std::floor(fx::passbandEdge * std::min(source.sampleRate, processed.audio.sampleRate)))));
    change("channels_from", "channels_to", source.channels, processed.audio.channels);
    if (source.channels != processed.audio.channels && source.channelMask) result.report.emplace_back("source_channel_mask_replaced", "true");
    change("bit_depth_from", "bit_depth_to", source.bitsPerSample, processed.audio.bitsPerSample);
    // The audiofx filter, which `dither` also selects, ran before this and reported on its own step only.
    if (settings.dither == fx::Dither::tpdf) result.report.emplace_back("dither", processed.outcome.dithered ? "tpdf" : "not_needed");
    result.report.emplace_back("clipped_samples", std::to_string(processed.outcome.clippedSamples));
    result.report.emplace_back("audio_processing_exact", processed.outcome.exact ? "true" : "false");
    result.audio = std::move(processed.audio);
    return result;
}

// ---- Opus, MP3, Vorbis: owned by arken_audio_codecs_v1 ----

// The encoder itself says which rates it takes with these options: one silent frame is encoded.
audio::Error Probe(Encode encode, std::uint32_t rate, std::uint32_t channels, const audio::LossyOptions& lossy) {
    audio::Audio frame;
    frame.sampleRate = rate; frame.channels = channels; frame.bitsPerSample = 16; frame.frames = 1;
    frame.samples.assign(channels, 0);
    return encode(frame, lossy, {}).error;
}
constexpr std::uint32_t opusRates[] = {48000};
constexpr std::uint32_t mp3Rates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};
constexpr std::uint32_t vorbisRates[] = {176400, 192000};

// The rate to resample to, or nothing when no rate in the ascending list helps. The lowest rate
// not below the source keeps all of its content; a source at a listed rate (whose bitrate that
// rate does not define) prefers a whole multiple; a source above the list goes to its highest
// rate, or the one before for the 44.1 kHz family.
std::optional<std::uint32_t> Choose(Encode encode, Rates rates, const audio::Audio& source, const audio::LossyOptions& lossy) {
    const std::uint32_t rate = source.sampleRate;
    const auto accepted = [&](std::uint32_t candidate) { return Probe(encode, candidate, source.channels, lossy) == audio::Error::none; };
    const auto first = std::lower_bound(rates.begin(), rates.end(), rate);
    if (first == rates.end()) {
        const bool family = rates.size() > 1 && rate % 44100 == 0;
        const std::uint32_t top = rates[rates.size() - (family ? 2 : 1)];
        if (accepted(top)) return top;
        return std::nullopt;
    }
    if (*first == rate)
        for (auto it = first + 1; it != rates.end(); ++it)
            if (*it % rate == 0 && accepted(*it)) return *it;
    for (auto it = first; it != rates.end(); ++it)
        if (*it != rate && accepted(*it)) return *it;
    return std::nullopt;
}
// The same controls, ranges and conflicts as the built-in encoders (arken_file_conversion_v1).
bool Controls(const registry::Options& options, audio::LossyOptions& out) {
    std::int64_t quality = out.vorbisQuality, opus = out.opusBitrateKbps, bitrate = out.mp3BitrateKbps, vbrQuality = out.mp3VbrQuality;
    std::string control = "cbr";
    if (!options.integer("vorbis_quality", 0, 100, quality) || !options.integer("opus_bitrate_kbps", 6, 510, opus)
        || !options.choice("mp3_rate_control", {"cbr", "vbr"}, control) || !options.integer("mp3_bitrate_kbps", 8, 320, bitrate)
        || !options.integer("mp3_vbr_quality", 0, 9, vbrQuality))
        return false;
    const bool vbr = control == "vbr";
    if (options.has(vbr ? "mp3_bitrate_kbps" : "mp3_vbr_quality")) return false;
    out.vorbisQuality = static_cast<std::uint32_t>(quality);
    out.opusBitrateKbps = static_cast<std::uint32_t>(opus);
    out.mp3RateControl = vbr ? audio::Mp3RateControl::vbr : audio::Mp3RateControl::cbr;
    out.mp3BitrateKbps = static_cast<std::uint32_t>(bitrate);
    out.mp3VbrQuality = static_cast<std::uint32_t>(vbrQuality);
    return true;
}
void AddLossy(registry::Registry& target, const char* format, Encode encode, Rates rates, std::vector<registry::OptionSpec> specs, std::string notes) {
    registry::Encoder encoder;
    encoder.format = format; encoder.model = std::string(registry::kind::audio); encoder.lossy = true;
    encoder.options = std::move(specs);
    encoder.notes = std::move(notes);
    encoder.run = [encode, rates](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        const auto& source = registry::ModelAs<audio::Audio>(model);
        audio::LossyOptions lossy;
        if (!Controls(options, lossy)) return registry::EncodeFailure("invalid_options", "An encoder option is malformed, out of range or conflicts with another.");
        if (source.channels == 0 || source.channels > 2) return NotNeeded();
        const auto refusal = Probe(encode, source.sampleRate, source.channels, lossy);
        // A bitrate too low for the rate has its own actionable error; raising the rate is no cure.
        if (refusal == audio::Error::none || refusal == audio::Error::bitrate_too_low_for_gapless_tag) return NotNeeded();
        if (options.has("sample_rate")) return Explicit("sample_rate");
        const auto rate = Choose(encode, rates, source, lossy);
        if (!rate) return NotNeeded();
        fx::Settings settings;
        settings.sampleRate = *rate;
        auto prepared = Prepare(source, settings, options, limits);
        if (prepared.failure) return registry::EncodeFailure(prepared.failure->code, prepared.failure->message);
        auto encoded = encode(prepared.audio, lossy, CodecLimits(limits));
        if (!encoded) // refusals of the form were ruled out by the probe: a limit or an internal failure is left
            return registry::EncodeFailure(encoded.error == audio::Error::output_limit ? "output_limit" : "encode_failed", std::string(audio::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = std::move(prepared.report);
        result.report.emplace_back("lossy_output", "true");
        return result;
    };
    target.addEncoder(std::move(encoder));
}

// ---- AMR-NB: owned by arken_fmt_amr_v1 ----

void AddAmr(registry::Registry& target) {
    registry::Registry owner;
    arken_fmt_amr_register(owner);
    for (const auto& own : owner.encoders()) {
        if (own.format != "amr" || own.model != registry::kind::audio) continue;
        auto encoder = own; // its options and codec, behind the preparation
        encoder.notes = "Used when the AMR encoder refuses the audio: stereo is mixed to mono, any rate is resampled to 8 kHz and samples are rounded to 16 bits. "
            "An explicit sample_rate, channels or bit_depth is never overridden.";
        encoder.run = [inner = own.run](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
            const auto& source = registry::ModelAs<audio::Audio>(model);
            fx::Settings settings;
            if (source.sampleRate != 8000) settings.sampleRate = 8000;
            if (source.channels != 1) settings.channels = 1;
            if (source.bitsPerSample != 16) settings.bitDepth = 16;
            if (!settings.sampleRate && !settings.channels && !settings.bitDepth) return NotNeeded();
            if (settings.sampleRate && options.has("sample_rate")) return Explicit("sample_rate");
            if (settings.channels && options.has("channels")) return Explicit("channels");
            if (settings.bitDepth && options.has("bit_depth")) return Explicit("bit_depth");
            audio::Audio frame; // the codec's own options are checked, on one silent sample, before the resampling
            frame.sampleRate = 8000; frame.channels = 1; frame.bitsPerSample = 16; frame.frames = 1;
            frame.samples.assign(1, 0);
            if (auto refusal = inner(registry::MakeModel(registry::kind::audio, std::move(frame)), options, {}); !refusal) return refusal;
            auto prepared = Prepare(source, settings, options, limits);
            if (prepared.failure) return registry::EncodeFailure(prepared.failure->code, prepared.failure->message);
            auto result = inner(registry::MakeModel(registry::kind::audio, std::move(prepared.audio)), options, limits);
            result.report.insert(result.report.begin(), prepared.report.begin(), prepared.report.end());
            if (result) result.report.emplace_back("lossy_output", "true");
            return result;
        };
        target.addEncoder(std::move(encoder));
    }
}
}

void arken_fmt_audioauto_register(registry::Registry& target) {
    const std::string kept = " An explicit sample_rate is never overridden.";
    AddLossy(target, "opus", audio::EncodeOpus, opusRates,
        {{"opus_bitrate_kbps", "integer:6..510", "128", "Target bitrate, unconstrained VBR."}},
        "Used when the Opus encoder refuses the sample rate: 1-2 channels at any other rate are resampled to 48 kHz." + kept);
    AddLossy(target, "mp3", audio::EncodeMp3, mp3Rates,
        {{"mp3_rate_control", "choice:cbr|vbr", "cbr", "Constant bitrate, or variable bitrate at mp3_vbr_quality."},
         {"mp3_bitrate_kbps", "integer:8..320", "192", "A legal Layer III bitrate for the sample rate; requires cbr."},
         {"mp3_vbr_quality", "integer:0..9", "2", "0 is best, 9 is smallest; requires vbr."}},
        "Used when the MP3 encoder refuses the sample rate, or the bitrate at that rate (192 kbps needs 32 kHz or more): "
        "resampled to a higher MP3 rate that takes it, or down to 44.1 or 48 kHz from above." + kept);
    AddLossy(target, "vorbis", audio::EncodeVorbis, vorbisRates,
        {{"vorbis_quality", "integer:0..100", "50", "libvorbis VBR quality from -0.1 to 1.0."}},
        "Used when the Vorbis encoder refuses the sample rate (above 200 kHz): resampled to 176.4 or 192 kHz." + kept);
    AddAmr(target);
}
