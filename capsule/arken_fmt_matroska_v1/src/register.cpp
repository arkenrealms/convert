#include "arken_fmt_matroska_v1/matroska.hpp"
#include <algorithm>
#include <array>
#include <initializer_list>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace matroska = arken::fmt::matroska;
using Buffer = std::vector<std::byte>;

matroska::Limits Bounded(const registry::Limits& limits) {
    matroska::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumFrames = std::uint32_t(std::min<std::uint64_t>(bounded.maximumFrames, limits.maximumItems));
    return bounded;
}

// True when the bytes start with an EBML header whose DocType is `type`.
bool Sniff(registry::Bytes bytes, std::string_view type) {
    static constexpr std::array<std::byte, 4> magic{std::byte{0x1A}, std::byte{0x45}, std::byte{0xDF}, std::byte{0xA3}};
    if (bytes.size() < 8 || !std::equal(magic.begin(), magic.end(), bytes.begin())) return false;
    const auto window = std::min<std::size_t>(bytes.size(), 256);
    for (std::size_t p = 4; p + 3 + type.size() <= window; ++p) {
        if (bytes[p] != std::byte{0x42} || bytes[p + 1] != std::byte{0x82}) continue;
        // The size may use a longer form than needed; find the text just after it.
        for (std::size_t q = p + 3; q <= p + 10 && q + type.size() <= window; ++q)
            if (std::equal(type.begin(), type.end(), bytes.begin() + std::ptrdiff_t(q),
                    [](char c, std::byte b) { return std::byte(static_cast<unsigned char>(c)) == b; })) return true;
        return false;
    }
    return type == "matroska"; // DocType's default
}

registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t track = 1;
    if (!options.integer("track", 1, 256, track))
        return registry::DecodeFailure("invalid_options", "Option 'track' must be the number of an audio track, 1 to 256.");
    auto decoded = matroska::Decode(source, {std::uint32_t(track)}, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(matroska::ErrorCode(decoded.error)), matroska::ErrorText(decoded));
    registry::Decoded result;
    const auto& r = decoded.report;
    const auto add = [&](const char* name, std::string value) { result.report.emplace_back(name, std::move(value)); };
    const auto count = [&](const char* name, std::uint64_t value) { if (value) add(name, std::to_string(value)); };
    const auto flag = [&](const char* name, bool value) { if (value) add(name, "true"); };
    add("container", r.docType);
    add("codec", r.codecId);
    add("audio_track", std::to_string(track));
    add("audio_tracks", std::to_string(r.audioTracks));
    add("sample_rate", std::to_string(decoded.audio.sampleRate));
    add("channels", std::to_string(decoded.audio.channels));
    add("bits_per_sample", std::to_string(decoded.audio.bitsPerSample));
    add("frames", std::to_string(decoded.audio.frames));
    add("source_lossy", r.lossy ? "true" : "false");
    count("audio_tracks_ignored", r.audioTracks - 1);
    count("video_tracks_ignored", r.videoTracks);
    count("subtitle_tracks_ignored", r.subtitleTracks);
    count("other_tracks_ignored", r.otherTracks);
    count("blocks_of_other_tracks_ignored", r.otherBlocks);
    count("attachments_ignored", r.attachments);
    count("chapters_ignored", r.chapters);
    count("tags_ignored", r.tags);
    count("names_dropped", r.names);
    count("unknown_elements_ignored", r.unknownElements);
    count("additional_segments_ignored", r.additionalSegments);
    count("junk_bytes_ignored", r.junkBytes);
    count("trailing_bytes_ignored", r.trailingBytes);
    count("codec_comments_dropped", r.droppedComments);
    count("codec_metadata_blocks_dropped", r.droppedMetadataBlocks);
    count("trimmed_leading_frames", r.trimmedLeading);
    count("trimmed_trailing_frames", r.trimmedTrailing);
    count("silenced_mpeg_frames", r.silencedFrames);
    count("info_frames_decoded_as_silence", r.infoFrames);
    count("concealed_opus_frames", r.concealedFrames);
    count("timestamp_gaps_not_filled", r.timestampGaps);
    if (r.startMicroseconds) add("start_microseconds", std::to_string(r.startMicroseconds));
    flag("codec_delay_disagrees_with_opus_head", r.preSkipDiffers);
    flag("flac_length_differs_from_header", r.flacLengthDiffers);
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}

// ---- samples: a minimal Matroska writer ----
Buffer Raw(std::string_view text) {
    Buffer out;
    for (const char c : text) out.push_back(std::byte(static_cast<unsigned char>(c)));
    return out;
}
Buffer Octets(std::initializer_list<unsigned> values) {
    Buffer out;
    for (const auto v : values) out.push_back(std::byte(v));
    return out;
}
Buffer Join(std::initializer_list<Buffer> parts) {
    Buffer out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}
Buffer Element(std::uint32_t id, const Buffer& payload) {
    Buffer out;
    for (int shift = 24; shift >= 0; shift -= 8)
        if (id >> shift) out.push_back(std::byte((id >> shift) & 0xFF));
    out.push_back(std::byte(0x40 | (payload.size() >> 8))); // two-byte size: samples stay below 16 KiB
    out.push_back(std::byte(payload.size() & 0xFF));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
Buffer File(std::string_view docType, const Buffer& tracks, const Buffer& cluster) {
    const auto header = Element(0x1A45DFA3, Join({Element(0x4286, Octets({1})), Element(0x42F7, Octets({1})), Element(0x42F2, Octets({4})),
        Element(0x42F3, Octets({8})), Element(0x4282, Raw(docType)), Element(0x4287, Octets({4})), Element(0x4285, Octets({2}))}));
    const auto info = Element(0x1549A966, Join({Element(0x2AD7B1, Octets({0x0F, 0x42, 0x40})), Element(0x4D80, Raw("arken")), Element(0x5741, Raw("arken"))}));
    return Join({header, Element(0x18538067, Join({info, Element(0x1654AE6B, tracks), Element(0x1F43B675, Join({Element(0xE7, Octets({0})), cluster}))}))});
}
Buffer AudioTrack(unsigned number, std::string_view codec, unsigned rateHigh, unsigned rateLow, unsigned channels, const Buffer& extra, const Buffer& audioExtra) {
    // SamplingFrequency is a 32-bit float given by its upper two bytes.
    return Element(0xAE, Join({Element(0xD7, Octets({number})), Element(0x73C5, Octets({number})), Element(0x83, Octets({2})),
        Element(0x86, Raw(codec)), extra,
        Element(0xE1, Join({Element(0xB5, Octets({rateHigh, rateLow, 0, 0})), Element(0x9F, Octets({channels})), audioExtra}))}));
}
} // namespace

void arken_fmt_matroska_register(registry::Registry& target) {
    const auto format = [&](const char* id, const char* name, const char* family, const char* mediaType, const char* docType) {
        registry::FormatInfo info;
        info.id = id;
        info.name = name;
        info.family = family;
        info.extensions = {id};
        info.mediaType = mediaType;
        info.sniff = [type = std::string(docType)](registry::Bytes bytes) { return Sniff(bytes, type); };
        target.addFormat(std::move(info));
        registry::Decoder decoder;
        decoder.format = id;
        decoder.model = std::string(registry::kind::audio);
        decoder.options = {{"track", "integer:1..256", "1", "Which audio track to decode, counted among the audio tracks in file order."}};
        decoder.notes = "Audio of one track: Opus, Vorbis, FLAC, MP3, MP2 and 8/16/24/32-bit integer PCM, all lacing modes, zlib and header-stripping "
                        "compression, CodecDelay and DiscardPadding trimmed. Video, subtitles, attachments, chapters and tags are ignored and counted. "
                        "AAC, AC-3, E-AC-3, DTS, TrueHD and other codecs, float PCM, encryption and more than 8 channels are rejected.";
        decoder.run = Run;
        target.addDecoder(std::move(decoder));
    };
    format("mkv", "Matroska video (audio track)", "video", "video/x-matroska", "matroska");
    format("webm", "WebM (audio track)", "video", "video/webm", "webm");
    format("mka", "Matroska audio", "audio", "audio/x-matroska", "matroska");

    // Four 16-bit mono frames at 8000 Hz (0x45FA0000 = 8000.0f).
    const auto pcm = Octets({0x00, 0x00, 0xFF, 0x7F, 0x00, 0x80, 0xFF, 0xFF});
    const auto depth = Element(0x6264, Octets({16}));
    target.addSample({"mka", "pcm16-mono", File("matroska", AudioTrack(1, "A_PCM/INT/LIT", 0x45, 0xFA, 1, {}, depth),
        Element(0xA3, Join({Octets({0x81, 0, 0, 0x80}), pcm})))});
    // The same audio as track 2 beside a video track whose block is ignored.
    const auto video = Element(0xAE, Join({Element(0xD7, Octets({1})), Element(0x73C5, Octets({1})), Element(0x83, Octets({1})), Element(0x86, Raw("V_UNCOMPRESSED")),
        Element(0xE0, Join({Element(0xB0, Octets({2})), Element(0xBA, Octets({2}))}))}));
    target.addSample({"mkv", "video-and-pcm16-mono", File("matroska", Join({video, AudioTrack(2, "A_PCM/INT/LIT", 0x45, 0xFA, 1, {}, depth)}),
        Join({Element(0xA3, Join({Octets({0x81, 0, 0, 0x80}), Buffer(12)})), Element(0xA3, Join({Octets({0x82, 0, 0, 0x80}), pcm}))}))});
    // Two 20 ms Opus silence packets, pre-skip 312 (0x473B8000 = 48000.0f); the last 500 samples
    // (DiscardPadding 10416667 ns) are cut.
    const auto head = Join({Raw("OpusHead"), Octets({1, 1, 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0})});
    const auto silence = Octets({0xF8, 0xFF, 0xFE});
    target.addSample({"webm", "opus-silence", File("webm",
        AudioTrack(1, "A_OPUS", 0x47, 0x3B, 1, Join({Element(0x63A2, head), Element(0x56AA, Octets({0x63, 0x2E, 0xA0})), Element(0x56BB, Octets({0x04, 0xC4, 0xB4, 0x00}))}), {}),
        Join({Element(0xA3, Join({Octets({0x81, 0, 0, 0x80}), silence})),
            Element(0xA0, Join({Element(0xA1, Join({Octets({0x81, 0, 20, 0}), silence})), Element(0x75A2, Octets({0x00, 0x9E, 0xF2, 0x1B}))}))}))});
}
