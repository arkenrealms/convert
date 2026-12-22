#include "arken_fmt_aac_v1/aac.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace aac = arken::fmt::aac;
using arken::audio::v1::Audio;

aac::Limits Bounded(const registry::Limits& limits) {
    aac::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
template <class R> registry::Failure Failed(const R& result) {
    // An empty code means that even the message could not be allocated.
    return {result.code.empty() ? std::string(aac::ErrorCode(result.error)) : result.code,
        result.message.empty() ? std::string(aac::ErrorMessage(result.error)) : result.message};
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits, bool mp4) {
    aac::DecodeOptions chosen;
    std::int64_t track = 1;
    if (!options.boolean("skip_damaged", chosen.skipDamaged)) return registry::DecodeFailure("invalid_options", "Option 'skip_damaged' must be true or false.");
    if (mp4 && !options.integer("audio_track", 1, 256, track))
        return registry::DecodeFailure("invalid_options", "Option 'audio_track' must be a number from 1 to 256.");
    chosen.audioTrack = static_cast<std::uint32_t>(track);
    auto decoded = mp4 ? aac::DecodeMp4(source, chosen, Bounded(limits)) : aac::DecodeAdts(source, chosen, Bounded(limits));
    if (!decoded) {
        registry::Decoded failure;
        failure.failure = Failed(decoded);
        return failure;
    }
    registry::Decoded result;
    const auto& r = decoded.report;
    const auto count = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto some = [&](const char* name, std::uint64_t value) { if (value) result.report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { if (value) result.report.push_back({name, "true"}); };
    result.report.push_back({"container_brand", r.container});
    result.report.push_back({"audio_codec", r.profile});
    count("sample_rate", decoded.audio.sampleRate);
    count("channels", decoded.audio.channels);
    count("bits_per_sample", 16);
    count("frames", decoded.audio.frames);
    count("packets", r.packets);
    if (r.coreSampleRate != decoded.audio.sampleRate) count("core_sample_rate", r.coreSampleRate);
    if (mp4) {
        count("tracks", r.tracks);
        count("audio_track_selected", static_cast<std::uint64_t>(track));
        count("audio_tracks_ignored", r.audioTracks - 1);
        count("video_tracks_ignored", r.videoTracks);
        count("other_tracks_ignored", r.tracks - r.audioTracks - r.videoTracks);
    }
    count("tags_dropped", r.tagsDropped);
    some("edits_applied", r.editsApplied);
    some("leading_frames_trimmed", r.leadingFramesTrimmed);
    some("trailing_frames_trimmed", r.trailingFramesTrimmed);
    some("start_delay_frames_not_inserted", r.startDelayFrames);
    flag("encoder_delay_unknown", r.encoderDelayUnknown);
    flag("mono_parts_duplicated", r.monoPartsDuplicated);
    flag("encoder_delay_from_faac_signature", r.faacDelay);
    flag("assumed_side_speakers", r.assumedSideSpeakers);
    flag("profile_label_corrected", r.relabelledProfile);
    some("damaged_frames_concealed", r.damagedPackets);
    some("junk_bytes_skipped", r.skippedBytes);
    flag("channel_layout_unknown", decoded.audio.channels > 2 && !decoded.audio.channelMask);
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits, aac::Target target) {
    const auto& audio = registry::ModelAs<Audio>(model);
    aac::EncodeOptions chosen;
    std::int64_t bitrate = 0, vbr = 0;
    if (!options.integer("bitrate_kbps", 8, 1152, bitrate))
        return registry::EncodeFailure("invalid_options", "Option 'bitrate_kbps' must be a whole number from 8 to 1152.");
    if (!options.integer("vbr", 1, 5, vbr)) return registry::EncodeFailure("invalid_options", "Option 'vbr' must be a whole number from 1 to 5.");
    if (bitrate) chosen.bitrateKbps = static_cast<std::uint32_t>(bitrate);
    if (vbr) chosen.vbr = static_cast<std::uint32_t>(vbr);
    auto encoded = aac::Encode(audio, target, chosen, Bounded(limits));
    registry::Encoded result;
    if (!encoded) {
        result.failure = Failed(encoded);
        return result;
    }
    const auto& r = encoded.report;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"encoded_codec", "AAC-LC"}, {"encoded_bitrate", std::to_string(r.bitrate)}, {"encoded_packets", std::to_string(r.packets)},
        {"encoder_delay_frames", std::to_string(r.encoderDelay)}, {"encoder_padding_frames", std::to_string(r.padding)}};
    // M4A stores the delay and padding, so players remove them. ADTS cannot.
    result.report.push_back({"encoder_delay_stored", target == aac::Target::m4a ? "true" : "false"});
    if (r.roundedTo16Bit) result.report.push_back({"rounded_to_16_bit", "true"});
    if (audio.channelMask) result.report.push_back({"channel_mask_dropped", "true"});
    return result;
}

// A short mono tone; the samples are encoded by the capsule itself, whose output is deterministic.
std::vector<std::byte> SampleFile(aac::Target target) {
    Audio audio;
    audio.sampleRate = 8000;
    audio.channels = 1;
    audio.bitsPerSample = 16;
    audio.frames = 800;
    for (int i = 0; i < 800; ++i) audio.samples.push_back((i / 10) % 2 ? 4000 : -4000);
    aac::EncodeOptions options;
    options.bitrateKbps = 16;
    return aac::Encode(audio, target, options).bytes;
}
}

void arken_fmt_aac_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "aac";
    info.name = "AAC audio (ADTS)";
    info.family = "audio";
    info.extensions = {"aac", "adts"};
    info.mediaType = "audio/aac";
    info.sniff = aac::SniffAdts;
    target.addFormat(std::move(info));

    const registry::OptionSpec skip{"skip_damaged", "boolean", "false", "Conceal damaged AAC frames and skip junk instead of failing; both are counted."};
    registry::Decoder adts;
    adts.format = "aac";
    adts.model = std::string(registry::kind::audio);
    adts.options = {skip};
    adts.notes = "ADTS AAC-LC, HE-AAC and HE-AAC v2, 1 to 8 channels, to 16-bit PCM. ID3 and APE tags are skipped. ADTS does not store the encoder "
        "delay, so nothing is trimmed. ADIF, LATM and the extra tools of AAC Main, SSR and LTP are rejected, and so are format changes inside a stream.";
    adts.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) { return Decode(source, options, limits, false); };
    target.addDecoder(std::move(adts));

    for (const char* id : {"m4a", "mp4", "mov", "threegp"}) {
        registry::Decoder decoder;
        decoder.format = id;
        decoder.model = std::string(registry::kind::audio);
        decoder.options = {{"audio_track", "integer:1..256", "1", "Which audio track to read, counting audio tracks only."}, skip};
        decoder.notes = "AAC-LC, HE-AAC v1 and v2, ER AAC-LC, AAC-LD, AAC-ELD and xHE-AAC of one track, 1 to 8 channels, to 16-bit PCM. The edit list and iTunSMPB "
            "trim encoder delay and padding. Other tracks and tags are ignored and counted. Other codecs and encrypted audio are rejected by name.";
        decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) { return Decode(source, options, limits, true); };
        target.addDecoder(std::move(decoder));
    }
    for (const auto to : {aac::Target::adts, aac::Target::m4a}) {
        registry::Encoder encoder;
        encoder.format = to == aac::Target::adts ? "aac" : "m4a";
        encoder.model = std::string(registry::kind::audio);
        encoder.options = {
            {"bitrate_kbps", "integer:8..1152", "128", "Constant AAC bitrate of all channels together; the default for mono is 96. At most 6 bits per sample."},
            {"vbr", "integer:1..5", "", "Variable bitrate quality, 1 smallest to 5 best; excludes bitrate_kbps."}};
        encoder.notes = std::string("AAC-LC, 1 or 2 channels, at the AAC sample rates from 8000 to 96000 Hz; deeper samples are rounded to 16 bits. ")
            + (to == aac::Target::m4a ? "The edit list and iTunSMPB store delay and padding, so decoders reproduce the exact length."
                                      : "ADTS cannot store the encoder delay, so decoded files start 2048 frames late and end padded.");
        encoder.lossy = true;
        encoder.run = [to](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) { return Encode(model, options, limits, to); };
        target.addEncoder(std::move(encoder));

        registry::Sample sample;
        sample.format = to == aac::Target::adts ? "aac" : "m4a";
        sample.name = "aac-lc-mono";
        sample.bytes = SampleFile(to);
        target.addSample(std::move(sample));
    }
}
