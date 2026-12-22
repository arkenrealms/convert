#include "arken_fmt_mp4_v1/mp4.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace mp4 = arken::fmt::mp4;
using mp4::Tag;

std::uint32_t Word(registry::Bytes b, std::size_t p) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v = (v << 8) | std::to_integer<std::uint32_t>(b[p + i]);
    return v;
}
enum class Flavor { none, m4a, mp4, mov, threegp };
// By major brand; a file without ftyp that starts with a classic QuickTime atom is mov.
Flavor Classify(registry::Bytes b) {
    if (b.size() < 12) return Flavor::none;
    const auto type = Word(b, 4);
    if (type == Tag("moov") || type == Tag("mdat") || type == Tag("wide") || type == Tag("pnot")) return Flavor::mov;
    if (type == Tag("free") || type == Tag("skip")) {
        const std::uint64_t next = Word(b, 0);
        if (next < 8 || next + 8 > b.size()) return Flavor::none;
        const auto second = Word(b, static_cast<std::size_t>(next) + 4);
        return second == Tag("moov") || second == Tag("mdat") || second == Tag("wide") ? Flavor::mov : Flavor::none;
    }
    if (type != Tag("ftyp")) return Flavor::none;
    const auto brand = Word(b, 8);
    if (brand == Tag("qt  ")) return Flavor::mov;
    if (brand == Tag("M4A ") || brand == Tag("M4B ") || brand == Tag("M4P ")) return Flavor::m4a;
    const auto family = brand >> 8;
    if (family == (Tag("3gp ") >> 8) || family == (Tag("3g2 ") >> 8) || family == (Tag("3ge ") >> 8)
        || family == (Tag("3gr ") >> 8) || family == (Tag("3gs ") >> 8))
        return Flavor::threegp;
    // Still and animated image brands of the same container, and JPEG 2000 / Canon raw.
    for (const auto image : {Tag("heic"), Tag("heix"), Tag("heim"), Tag("heis"), Tag("hevc"), Tag("hevx"), Tag("mif1"), Tag("mif2"),
             Tag("msf1"), Tag("avif"), Tag("avis"), Tag("avci"), Tag("avcs"), Tag("jpeg"), Tag("jpgs"), Tag("jp2 "), Tag("jpx "), Tag("jpm "), Tag("mj2s"), Tag("crx ")})
        if (brand == image) return Flavor::none;
    return Flavor::mp4;
}
mp4::Limits Bounded(const registry::Limits& limits) {
    mp4::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    bounded.maximumSampleRuns = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        {bounded.maximumSampleRuns, limits.maximumItems, limits.maximumModelBytes / sizeof(mp4::SampleRun)}));
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    const auto fail = [](mp4::Error error, const std::string& codec = {}) {
        std::string message(mp4::ErrorMessage(error));
        if (!codec.empty()) message = "Audio codec '" + codec + "': " + message;
        return registry::DecodeFailure(std::string(mp4::ErrorCode(error)), std::move(message));
    };
    std::int64_t ordinal = 1;
    if (!options.integer("audio_track", 1, 256, ordinal))
        return registry::DecodeFailure("invalid_options", "Option 'audio_track' must be a number from 1 to 256.");
    const auto bounded = Bounded(limits);
    const auto parsed = mp4::Parse(source, bounded, {.audioTablesOnly = true});
    if (!parsed) return fail(parsed.error);
    const auto& movie = parsed.movie;
    const auto* track = mp4::AudioTrack(movie, static_cast<std::uint32_t>(ordinal - 1));
    if (!track) return fail(mp4::Error::no_audio_track);
    const auto codec = track->entry() ? mp4::TagText(track->entry()->originalCodec ? track->entry()->originalCodec : track->entry()->codec) : std::string();
    auto decoded = mp4::DecodePcm(source, movie, *track, bounded);
    if (!decoded) return fail(decoded.error, codec);

    std::uint32_t audio = 0, video = 0, other = 0;
    for (const auto& t : movie.tracks) ++(t.kind == mp4::TrackKind::audio ? audio : t.kind == mp4::TrackKind::video ? video : other);
    registry::Decoded result;
    const auto count = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { if (value) result.report.push_back({name, "true"}); };
    result.report.push_back({"container_brand", movie.majorBrand ? mp4::TagText(movie.majorBrand) : "none"});
    result.report.push_back({"audio_codec", codec});
    count("sample_rate", decoded.audio.sampleRate);
    count("channels", decoded.audio.channels);
    count("bits_per_sample", decoded.audio.bitsPerSample);
    count("frames", decoded.audio.frames);
    count("tracks", movie.tracks.size());
    count("audio_track_selected", static_cast<std::uint64_t>(ordinal));
    count("audio_tracks_ignored", audio - 1);
    count("video_tracks_ignored", video);
    count("other_tracks_ignored", other);
    count("tags_dropped", movie.tags);
    if (movie.fragmented) count("fragments", movie.fragments);
    if (movie.orphanFragments) count("orphan_fragments_ignored", movie.orphanFragments);
    const auto& r = decoded.report;
    if (r.timelineGapFrames) count("timeline_gap_frames_not_inserted", r.timelineGapFrames);
    if (r.editsApplied) count("edits_applied", r.editsApplied);
    if (r.leadingFramesTrimmed) count("leading_frames_trimmed", r.leadingFramesTrimmed);
    if (r.trailingFramesTrimmed) count("trailing_frames_trimmed", r.trailingFramesTrimmed);
    if (r.emptyFrames) count("start_delay_frames_not_inserted", r.emptyFrames);
    flag("channels_reordered", r.channelsReordered);
    flag("channel_layout_ignored", r.channelLayoutIgnored);
    flag("expanded_from_8_bit_companding", r.companded);
    flag("declared_sample_size_corrected", r.sampleSizeCorrected);
    flag("sample_rate_rounded", r.sampleRateRounded);
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}

// Builds a sample: ftyp (or none), moov with one sound track, mdat with eight 16-bit frames.
std::vector<std::byte> SampleFile(std::uint32_t brand, std::uint32_t codec, bool pcmC) {
    mp4::MuxTrack track;
    track.sampleEntry = codec;
    track.configType = 0;
    if (pcmC) {
        track.configType = Tag("pcmC");
        track.config = {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{16}};
    }
    track.channels = 1; track.sampleRate = track.timescale = 8000;
    const std::byte pcm[] = {std::byte{0x00}, std::byte{0x00}, std::byte{0xff}, std::byte{0x7f}, std::byte{0x00}, std::byte{0x80}, std::byte{0xff}, std::byte{0xff},
        std::byte{0x34}, std::byte{0x12}, std::byte{0x01}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}, std::byte{0xcc}, std::byte{0xed}};
    const mp4::Packet packet{pcm, 8};
    auto bytes = mp4::MuxM4a(track, std::span(&packet, 1)).bytes;
    // Major brand at 8, compatible brands at 16, 20 and 24.
    for (const std::size_t at : {std::size_t(8), std::size_t(16)})
        for (std::size_t i = 0; i < 4 && bytes.size() > 28; ++i) bytes[at + i] = std::byte((brand >> (24 - 8 * i)) & 0xff);
    return bytes;
}
}

void arken_fmt_mp4_register(registry::Registry& target) {
    struct Entry { const char* id; const char* name; const char* family; std::vector<std::string> extensions; const char* media; Flavor flavor;
        std::uint32_t brand, codec; };
    const Entry entries[] = {
        {"m4a", "MPEG-4 audio (M4A)", "audio", {"m4a", "m4b"}, "audio/mp4", Flavor::m4a, Tag("M4A "), Tag("ipcm")},
        {"mp4", "MPEG-4 (MP4)", "video", {"mp4", "m4v"}, "video/mp4", Flavor::mp4, Tag("mp42"), Tag("ipcm")},
        {"mov", "QuickTime movie", "video", {"mov", "qt"}, "video/quicktime", Flavor::mov, Tag("qt  "), Tag("sowt")},
        {"threegp", "3GPP multimedia", "video", {"3gp", "3g2"}, "video/3gpp", Flavor::threegp, Tag("3gp6"), Tag("ipcm")}};
    for (const auto& entry : entries) {
        registry::FormatInfo info;
        info.id = entry.id; info.name = entry.name; info.family = entry.family;
        info.extensions = entry.extensions; info.mediaType = entry.media;
        info.sniff = [flavor = entry.flavor](registry::Bytes bytes) { return Classify(bytes) == flavor; };
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = entry.id; decoder.model = std::string(registry::kind::audio);
        decoder.options = {{"audio_track", "integer:1..256", "1", "Which audio track to read, counting audio tracks only."}};
        decoder.notes = "Uncompressed audio of one track (sowt, twos, raw, in24, in32, lpcm and ipcm integers; ulaw and alaw expanded to 16 bits). "
            "Edit lists are applied. Video and other tracks are ignored and counted. Compressed codecs, floating-point, encrypted "
            "and external audio are rejected by name.";
        decoder.run = Decode;
        target.addDecoder(std::move(decoder));

        registry::Sample sample;
        sample.format = entry.id; sample.name = "pcm16-mono";
        sample.bytes = SampleFile(entry.brand, entry.codec, entry.codec == Tag("ipcm"));
        target.addSample(std::move(sample));
    }
}
