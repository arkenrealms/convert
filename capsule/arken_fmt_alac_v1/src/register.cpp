#include "arken_fmt_alac_v1/alac.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace mp4 = arken::fmt::mp4;
namespace alac = arken::fmt::alac;

alac::Limits Bounded(const registry::Limits& limits) {
    alac::Limits bounded;
    bounded.container.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.container.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.container.maximumSampleRuns = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        {bounded.container.maximumSampleRuns, limits.maximumItems, limits.maximumModelBytes / sizeof(mp4::SampleRun)}));
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    return bounded;
}
std::pair<std::string, std::string> Describe(alac::Error error, mp4::Error container, const std::string& codec, std::uint64_t packet) {
    if (error == alac::Error::container) return {std::string(mp4::ErrorCode(container)), std::string(mp4::ErrorMessage(container))};
    std::string message(alac::ErrorMessage(error));
    if (error == alac::Error::unsupported_codec) message = "Audio codec '" + codec + "' is not Apple Lossless.";
    if (error == alac::Error::corrupt_packet) message = "Apple Lossless packet " + std::to_string(packet) + " is damaged or incomplete.";
    return {std::string(alac::ErrorCode(error)), std::move(message)};
}

registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t ordinal = 0;
    if (!options.integer("audio_track", 1, 256, ordinal))
        return registry::DecodeFailure("invalid_options", "Option 'audio_track' must be a number from 1 to 256.");
    const auto bounded = Bounded(limits);
    const auto parsed = mp4::Parse(source, bounded.container, {.audioTablesOnly = true});
    if (!parsed) return registry::DecodeFailure(std::string(mp4::ErrorCode(parsed.error)), std::string(mp4::ErrorMessage(parsed.error)));
    const auto& movie = parsed.movie;
    auto decoded = alac::Decode(source, movie, {.audioTrack = static_cast<std::uint32_t>(ordinal)}, bounded);
    if (!decoded) {
        auto [code, message] = Describe(decoded.error, decoded.containerError, decoded.codec, decoded.packet);
        return registry::DecodeFailure(std::move(code), std::move(message));
    }
    std::uint32_t audio = 0, video = 0, other = 0;
    for (const auto& t : movie.tracks) ++(t.kind == mp4::TrackKind::audio ? audio : t.kind == mp4::TrackKind::video ? video : other);
    registry::Decoded result;
    const auto count = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { if (value) result.report.push_back({name, "true"}); };
    const auto& r = decoded.report;
    result.report.push_back({"container_brand", movie.majorBrand ? mp4::TagText(movie.majorBrand) : "none"});
    result.report.push_back({"audio_codec", "alac"});
    count("sample_rate", decoded.audio.sampleRate);
    count("channels", decoded.audio.channels);
    count("bits_per_sample", decoded.audio.bitsPerSample);
    count("frames", decoded.audio.frames);
    count("packets", r.packets);
    count("tracks", movie.tracks.size());
    count("audio_track_selected", r.audioTrack);
    count("audio_tracks_ignored", audio - 1);
    count("video_tracks_ignored", video);
    count("other_tracks_ignored", other);
    count("tags_dropped", movie.tags);
    if (r.emptyPackets) count("empty_packets", r.emptyPackets);
    if (movie.fragmented) count("fragments", movie.fragments);
    if (r.editsApplied) count("edits_applied", r.editsApplied);
    if (r.leadingFramesTrimmed) count("leading_frames_trimmed", r.leadingFramesTrimmed);
    if (r.trailingFramesTrimmed) count("trailing_frames_trimmed", r.trailingFramesTrimmed);
    if (r.emptyFrames) count("start_delay_frames_not_inserted", r.emptyFrames);
    flag("channels_reordered", r.channelsReordered);
    flag("channel_layout_assumed", r.channelLayoutAssumed);
    flag("channel_layout_ignored", r.channelLayoutIgnored);
    flag("container_sample_rate_ignored", r.containerRateDiffers);
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}

registry::Encoded Encode(const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
    auto encoded = alac::Encode(registry::ModelAs<arken::audio::v1::Audio>(model), Bounded(limits));
    if (!encoded) {
        auto [code, message] = Describe(encoded.error, encoded.containerError, {}, 0);
        return registry::EncodeFailure(std::move(code), std::move(message));
    }
    registry::Encoded result;
    const auto& r = encoded.report;
    result.report.push_back({"alac_bits_per_sample", std::to_string(r.storedBits)});
    result.report.push_back({"alac_packets", std::to_string(r.packets)});
    if (r.widenedFrom) result.report.push_back({"bits_per_sample_widened_from", std::to_string(r.widenedFrom)});
    if (r.layoutAssumed) result.report.push_back({"channel_layout_assumed", "true"});
    if (r.sidesAsBacks) result.report.push_back({"side_channels_stored_as_rear", "true"});
    if (r.layoutNotRepresentable) result.report.push_back({"channel_mask_dropped", "true"});
    result.bytes = std::move(encoded.bytes);
    return result;
}

// Sixty-four frames of a small stereo triangle wave, written by the encoder itself.
std::vector<std::byte> SampleFile(std::uint32_t brand, std::uint32_t bits) {
    arken::audio::v1::Audio audio;
    audio.sampleRate = 8000; audio.channels = 2; audio.bitsPerSample = bits; audio.frames = 64;
    for (std::int32_t i = 0; i < 64; ++i) {
        const auto wave = (i % 32 < 16 ? i % 16 : 16 - i % 16) << (bits - 6);
        audio.samples.push_back(wave);
        audio.samples.push_back(-wave / 2);
    }
    auto bytes = alac::Encode(audio).bytes;
    // Major brand at 8, first compatible brand at 16.
    for (const std::size_t at : {std::size_t(8), std::size_t(16)})
        for (std::size_t i = 0; i < 4 && bytes.size() > 20; ++i) bytes[at + i] = std::byte((brand >> (24 - 8 * i)) & 0xff);
    return bytes;
}
}

void arken_fmt_alac_register(registry::Registry& target) {
    registry::FormatInfo info;
    // The registry's validation refuses a format without an extension, so the format takes the
    // one nobody else claims; files stay .m4a when the caller selects output_format=alac.
    info.id = "alac"; info.name = "Apple Lossless (ALAC)"; info.family = "audio";
    info.extensions = {"alac"}; info.mediaType = "audio/mp4";
    target.addFormat(std::move(info));

    for (const char* id : {"m4a", "mp4", "mov", "alac"}) {
        registry::Decoder decoder;
        decoder.format = id; decoder.model = std::string(registry::kind::audio);
        decoder.options = {{"audio_track", "integer:1..256", "", "Which audio track to read, counting audio tracks only (default: the first Apple Lossless one)."}};
        decoder.notes = "Apple Lossless audio of one track, bit exact: 16, 20, 24 and 32 bits, 1 to 8 channels (more than two are brought into WAVE order). "
            "Edit lists are applied. Other tracks are ignored and counted. Tracks with another codec and encrypted or external audio are rejected.";
        decoder.run = Decode;
        target.addDecoder(std::move(decoder));
    }
    registry::Encoder encoder;
    encoder.format = "alac"; encoder.model = std::string(registry::kind::audio);
    encoder.notes = "Apple Lossless in an M4A container. Lossless at 16, 20, 24 and 32 bits, 1 to 8 channels; other depths up to 32 are widened exactly. "
        "Channel layouts Apple Lossless does not have are stored as discrete channels.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    target.addSample({"alac", "alac16-stereo", SampleFile(mp4::Tag("M4A "), 16)});
    target.addSample({"m4a", "alac24-stereo", SampleFile(mp4::Tag("M4A "), 24)});
    target.addSample({"mp4", "alac16-stereo", SampleFile(mp4::Tag("mp42"), 16)});
    target.addSample({"mov", "alac32-stereo", SampleFile(mp4::Tag("qt  "), 32)});
}
