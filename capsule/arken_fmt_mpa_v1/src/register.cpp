#include "arken_fmt_mpa_v1/mpa.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace mpa = arken::fmt::mpa;
#include "samples.inc"

mpa::Limits Bounded(const registry::Limits& limits) {
    mpa::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumFrames = std::min(bounded.maximumFrames, limits.maximumItems);
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    return bounded;
}
std::string Number(std::uint64_t value) { return std::to_string(value); }
std::string_view ModeName(mpa::Mode mode) {
    switch (mode) {
        case mpa::Mode::stereo: return "stereo";
        case mpa::Mode::jointStereo: return "joint_stereo";
        case mpa::Mode::dualChannel: return "dual_channel";
        case mpa::Mode::mono: return "mono";
    }
    return "unknown";
}
registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    mpa::Settings settings;
    if (!options.boolean("verify_crc", settings.verifyCrc))
        return registry::DecodeFailure("invalid_options", "verify_crc must be true or false.");
    if (!options.boolean("allow_truncated_tail", settings.allowTruncatedTail))
        return registry::DecodeFailure("invalid_options", "allow_truncated_tail must be true or false.");
    auto decoded = mpa::Decode(source, settings, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(mpa::ErrorCode(decoded.error)), std::string(mpa::ErrorMessage(decoded.error)));
    const auto& audio = decoded.audio;
    const auto& r = decoded.report;
    registry::Decoded result;
    result.report = {{"sample_rate", Number(audio.sampleRate)}, {"channels", Number(audio.channels)},
        {"bits_per_sample", Number(audio.bitsPerSample)}, {"frames", Number(audio.frames)}, {"lossy_source", "true"},
        {"layer", Number(r.layer)}, {"mpeg_version", Number(r.version)}, {"mode", std::string(ModeName(r.mode))},
        {"mpeg_frames", Number(r.mpegFrames)}, {"bitrate_kbps_min", Number(r.minimumBitrateKbps)}, {"bitrate_kbps_max", Number(r.maximumBitrateKbps)},
        {"crc_frames", Number(r.protectedFrames)}, {"crc_mismatches", Number(r.crcMismatches)},
        {"dual_channel_frames", Number(r.dualChannelFrames)}, {"emphasis_frames_not_applied", Number(r.emphasisFrames)},
        {"ancillary_data_frames_dropped", Number(r.ancillaryFrames)},
        {"id3v2_tags_skipped", Number(r.id3v2Tags)}, {"id3v1_tags_skipped", Number(r.id3v1Tags)}, {"ape_tags_skipped", Number(r.apeTags)},
        {"tag_bytes_skipped", Number(r.tagBytes)}, {"leading_bytes_skipped", Number(r.leadingBytes)},
        {"trailing_padding_bytes", Number(r.trailingZeroBytes)}, {"truncated_tail_bytes_dropped", Number(r.truncatedTailBytes)},
        {"encoder_delay_unknown", "true"}}; // neither layer has a field for it: nothing is trimmed
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}
void Add(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions, std::uint32_t layer) {
    registry::FormatInfo info;
    info.id = id;
    info.name = std::move(name);
    info.family = "audio";
    info.extensions = std::move(extensions);
    info.mediaType = "audio/mpeg";
    info.sniff = [layer](registry::Bytes bytes) { return mpa::Sniff(bytes, layer); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = std::move(id);
    decoder.model = std::string(registry::kind::audio);
    decoder.options = {{"verify_crc", "boolean", "true", "Reject a protected frame that does not match its CRC; false decodes it and counts it in crc_mismatches."},
        {"allow_truncated_tail", "boolean", "false", "Drop an incomplete last frame (counted in truncated_tail_bytes_dropped) instead of rejecting the file."}};
    decoder.notes = "MPEG-1 and MPEG-2 (16-48 kHz) Layer I or Layer II to 16-bit PCM, mono or two channels, constant or variable bitrate. "
        "Free-format, Layer III, MPEG-2.5 and streams that change layer, rate or channel count are rejected. ID3 and APE tags are counted, not carried; "
        "encoder delay is not trimmed. Read only: there is no Layer I or II encoder.";
    decoder.run = Run;
    target.addDecoder(std::move(decoder));
}
template <std::size_t N> void AddSample(registry::Registry& target, std::string format, std::string name, const unsigned char (&bytes)[N]) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    sample.bytes.reserve(N);
    for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
}

void arken_fmt_mpa_register(registry::Registry& target) {
    Add(target, "mp2", "MPEG audio Layer II (MP2)", {"mp2", "mpa"}, 2);
    Add(target, "mp1", "MPEG audio Layer I (MP1)", {"mp1"}, 1);
    AddSample(target, "mp2", "layer2-mpeg2-mono", layer2Mono);
    AddSample(target, "mp2", "layer2-mpeg1-joint-stereo-crc", layer2JointCrc);
    AddSample(target, "mp1", "layer1-mpeg1-stereo-crc", layer1Stereo);
}
