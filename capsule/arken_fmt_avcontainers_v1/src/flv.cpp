#include "common.hpp"

namespace arken::fmt::avcontainers {
namespace detail {
namespace {
std::string VideoName(unsigned id) {
    switch (id) {
        case 1: return "JPEG"; case 2: return "Sorenson H.263"; case 3: return "Screen video"; case 4: return "VP6";
        case 5: return "VP6 with alpha"; case 6: return "Screen video 2"; case 7: return "H.264"; case 12: return "H.265";
        default: return "codec " + std::to_string(id);
    }
}
AudioFormat FormatOf(View v, std::size_t p, std::size_t size) {
    constexpr std::uint32_t rates[4] = {5512, 11025, 22050, 44100};
    AudioFormat f;
    const unsigned flags = v[p], id = flags >> 4;
    f.sampleRate = rates[(flags >> 2) & 3u];
    f.channels = (flags & 1u) + 1;
    const std::uint32_t bits = (flags & 2u) ? 16 : 8;
    std::string name;
    switch (id) {
        case 0: case 3: f.codec = Codec::pcm; f.containerBits = f.validBits = bits; name = "PCM"; break;
        case 1: f.codec = Codec::swfAdpcm; name = "Flash ADPCM"; break;
        case 2: f.codec = Codec::mpeg; name = "MP3"; break;
        case 14: f.codec = Codec::mpeg; name = "MP3 at 8 kHz"; break;
        case 7: f.codec = Codec::alaw; f.sampleRate = 8000; name = "A-law"; break;
        case 8: f.codec = Codec::mulaw; f.sampleRate = 8000; name = "mu-law"; break;
        case 4: case 5: case 6: name = "Nellymoser"; break;
        case 9: name = "enhanced audio " + (size >= 5 ? FourCc(v, p + 1) : std::string("without a codec")); break;
        case 10: name = "AAC"; break;
        case 11: name = "Speex"; break;
        default: name = "unknown audio codec"; break;
    }
    f.name = name + " (sound format " + std::to_string(id) + ")";
    return f;
}
arken::audio::v1::Audio Flv(Context& ctx) {
    const View v = ctx.file;
    ctx.add("container", "flv");
    if (!v.is(0, "FLV")) Fail("wrong_magic", "The file is not a Flash Video file.");
    if (!v.has(0, 9)) Fail("truncated", "The FLV file ends inside its header.");
    if (v[3] != 1) Fail("unsupported_variant", "Only FLV version 1 is defined.");
    const std::uint64_t start = v.be32(5);
    if (start < 9) Fail("invalid_header", "The FLV header size is too small.");
    if (!v.has(std::size_t(start), 4)) Fail("truncated", "The FLV file ends before its first tag.");
    std::size_t p = std::size_t(start) + 4; // first back pointer
    std::vector<Stream> streams;
    std::optional<unsigned> audioFlags, videoCodec;
    std::uint64_t scripts = 0, others = 0, videoTags = 0, backPointers = 0, skipped = 0;
    Elementary track;
    while (p < v.size) {
        if (!v.has(p, 11)) {
            ctx.damage("truncated", "The FLV file ends inside a tag header.");
            break;
        }
        const unsigned type = v[p];
        const std::uint32_t size = v.be24(p + 1);
        if (type & 0xc0u) {
            ctx.damage("corrupt_stream", "The FLV file is damaged between two tags.");
            // A tag start is confirmed by its trailing back pointer.
            std::size_t next = p + 1;
            const std::size_t stop = std::size_t(std::min<std::uint64_t>(v.size, std::uint64_t(p) + ctx.limits.maximumResyncBytes));
            const auto valid = [&](std::size_t at) {
                if (!v.has(at, 15) || (v[at] != 8 && v[at] != 9 && v[at] != 18) || v.be24(at + 8)) return false;
                const std::uint32_t body = v.be24(at + 1);
                return v.has(at + 11, std::uint64_t(body) + 4) && v.be32(at + 11 + body) == body + 11;
            };
            while (next < stop && !valid(next)) ++next;
            if (next >= stop && stop != v.size) Fail("corrupt_stream", "The FLV file has no valid tag within the search limit.");
            skipped += next - p; // reported once: a file can hold millions of gaps
            p = next;
            continue;
        }
        const std::size_t body = p + 11;
        const bool cut = !v.has(body, size);
        if (cut) ctx.damage("truncated", "The FLV file ends inside a tag.");
        const std::size_t have = cut ? v.size - body : size;
        const unsigned kind = type & 31u;
        if ((type & 0x20u) && kind == 8) Fail("encrypted", "The FLV audio is encrypted.");
        if (kind == 8 && have) {
            const unsigned flags = v[body];
            if (!audioFlags) {
                audioFlags = flags;
                Stream s;
                s.kind = Kind::audio;
                s.format = FormatOf(v, body, have);
                s.label = s.format.name;
                streams.push_back(std::move(s));
            }
            // MPEG audio describes itself; for the other codecs every flag bit matters.
            const bool mpeg = (*audioFlags >> 4) == 2 || (*audioFlags >> 4) == 14;
            if (mpeg ? (flags >> 4) != 2 && (flags >> 4) != 14 : flags != *audioFlags)
                Fail("unsupported_variant", "The FLV audio changes its format inside the file.");
            if (have > 1) track.append(ctx, body + 1, have - 1);
        } else if (kind == 9) {
            ++videoTags;
            if (have && !videoCodec && (v[body] & 0x80u)) videoCodec = 0x100u;
            else if (have && !videoCodec) videoCodec = v[body] & 15u;
        } else if (kind == 18) ++scripts;
        else if (kind != 8) ++others;
        if (cut) break;
        p = body + size;
        if (!v.has(p, 4)) {
            if (p != v.size) ctx.damage("truncated", "The FLV file ends inside a back pointer.");
            else ctx.damage("truncated", "The FLV file ends before its last back pointer.");
            break;
        }
        if (v.be32(p) != size + 11) ++backPointers;
        p += 4;
    }
    if (videoCodec) {
        Stream s;
        s.kind = Kind::video;
        s.label = *videoCodec == 0x100u ? "enhanced video" : VideoName(*videoCodec);
        streams.push_back(std::move(s));
    }
    ctx.count("skipped_container_bytes", skipped);
    ctx.count("video_tags_ignored", videoTags);
    ctx.count("script_tags_ignored", scripts);
    ctx.count("other_tags_ignored", others);
    ctx.count("back_pointer_mismatches", backPointers);
    const auto& chosen = Select(ctx, streams);
    return DecodeAudio(ctx, chosen.format, track);
}
}
}
Result DecodeFlv(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return detail::Run(source, options, limits, detail::Flv);
}
} // namespace arken::fmt::avcontainers
