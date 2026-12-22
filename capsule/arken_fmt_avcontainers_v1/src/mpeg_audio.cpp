#include "common.hpp"
#include "minimp3_private.h"
#include <minimp3.h>
#include <memory>

// MPEG-1/2/2.5 audio Layers I, II and III. The joined track payload is first walked frame by
// frame (so the output size is known and checked before decoding), then each exact frame goes
// to minimp3, which never has to search for a header itself.
namespace arken::fmt::avcontainers::detail {
namespace {
struct Header {
    std::uint32_t version = 0, layer = 0, rate = 0, channels = 0, bytes = 0, samples = 0, sideInfo = 0;
    bool crc = false, freeFormat = false;
    [[nodiscard]] bool same(const Header& o) const noexcept {
        return version == o.version && layer == o.layer && rate == o.rate && channels == o.channels;
    }
};
constexpr std::uint16_t kbps1[3][15] = {
    {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
    {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
    {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};
constexpr std::uint16_t kbps2[2][15] = {
    {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
constexpr std::uint32_t rates[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};

bool Parse(View v, std::size_t p, Header& h) noexcept {
    if (!v.has(p, 4) || v[p] != 0xff || (v[p + 1] & 0xe0) != 0xe0) return false;
    const unsigned versionBits = (v[p + 1] >> 3) & 3u, layerBits = (v[p + 1] >> 1) & 3u;
    const unsigned bitrate = v[p + 2] >> 4, rate = (v[p + 2] >> 2) & 3u;
    if (versionBits == 1 || !layerBits || bitrate == 15 || rate == 3) return false;
    h.version = versionBits == 3 ? 0 : versionBits == 2 ? 1 : 2;
    h.layer = 4 - layerBits;
    if (h.version == 2 && h.layer != 3) return false; // MPEG-2.5 defines Layer III only
    h.rate = rates[h.version][rate];
    h.channels = (v[p + 3] >> 6) == 3 ? 1 : 2;
    h.crc = !(v[p + 1] & 1);
    h.freeFormat = bitrate == 0;
    const std::uint32_t kbps = h.version == 0 ? kbps1[h.layer - 1][bitrate] : kbps2[h.layer == 1 ? 0 : 1][bitrate];
    const std::uint32_t padding = (v[p + 2] >> 1) & 1u;
    h.samples = h.layer == 1 ? 384 : (h.layer == 3 && h.version) ? 576 : 1152;
    h.bytes = h.layer == 1 ? (12000 * kbps / h.rate + padding) * 4 : h.samples / 8 * 1000 * kbps / h.rate + padding;
    h.sideInfo = h.layer != 3 ? 0 : h.version == 0 ? (h.channels == 1 ? 17 : 32) : (h.channels == 1 ? 9 : 17);
    return true;
}
// A header followed by compatible headers at the exact frame distance: three after a search,
// one where a frame was expected anyway, fewer only when the track ends first.
bool Confirmed(View v, std::size_t p, bool expected, Header& first) noexcept {
    if (!Parse(v, p, first) || first.freeFormat) return false;
    std::size_t at = p;
    Header h = first;
    for (int i = 0; i < 3; ++i) {
        if (!v.has(at, h.bytes)) return i > 0;
        at += h.bytes;
        if (!v.has(at, 4)) return i > 0 || (expected && at == v.size);
        if (!Parse(v, at, h) || h.freeFormat || !h.same(first)) return false;
        if (expected) return true;
    }
    return true;
}
std::size_t Id3v2(View v, std::size_t p) noexcept {
    if (!v.has(p, 10) || !v.is(p, "ID3")) return 0;
    std::uint64_t size = 10;
    std::uint32_t body = 0;
    for (std::size_t i = 6; i < 10; ++i) {
        if (v[p + i] & 0x80) return 0;
        body = (body << 7) | v[p + i];
    }
    size += body + ((v[p + 5] & 0x10) ? 10u : 0u);
    return v.has(p, size) ? std::size_t(size) : 0;
}
bool CrcMatches(View v, std::size_t p, const Header& h) noexcept {
    std::uint32_t crc = 0xffff;
    const auto feed = [&](std::uint32_t byte) {
        crc ^= byte << 8;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x8005u) & 0xffffu : (crc << 1) & 0xffffu;
    };
    feed(v[p + 2]);
    feed(v[p + 3]);
    for (std::uint32_t i = 0; i < h.sideInfo; ++i) feed(v[p + 6 + i]);
    return crc == v.be16(p + 4);
}
bool IsInfoFrame(View v, std::size_t p, const Header& h) noexcept {
    if (h.layer != 3) return false;
    const std::size_t at = p + 4 + h.sideInfo, end = p + h.bytes;
    for (const std::size_t q : {at, at + 2})
        if (q + 8 <= end && (v.is(q, "Xing") || v.is(q, "Info"))) return true;
    return p + 40 <= end && v.is(p + 36, "VBRI");
}
struct Frame { std::size_t offset; std::uint32_t bytes; bool afterGap; };
constexpr std::size_t edgeBytes = 8192; // more than two of the largest frames
}

arken::audio::v1::Audio DecodeMpegAudio(Context& ctx, const AudioFormat&, const Elementary& track) {
    const View v{track.bytes.data(), track.bytes.size()};
    std::vector<Frame> frames;
    Header first;
    std::uint64_t leading = 0, trailing = 0, skipped = 0, tags = 0, crcErrors = 0, infoFrames = 0;
    std::size_t p = 0;
    bool gap = false, expected = true; // expected: a frame should start exactly here
    while (p < v.size) {
        Header h;
        const bool parsed = Parse(v, p, h);
        if (parsed && !frames.empty() && h.same(first) && !h.freeFormat) {
            if (!v.has(p, h.bytes)) { // the track ends inside a frame
                trailing = v.size - p;
                break;
            }
        } else if (frames.empty() && parsed && h.freeFormat && !p) {
            Fail("unsupported_variant", "The MPEG audio uses a free-format bitrate, which this conversion does not decode.");
        } else if (!(frames.empty() && Confirmed(v, p, expected, h))) {
            if (const auto tag = Id3v2(v, p)) {
                p += tag;
                ++tags;
                expected = true;
                continue;
            }
            if (v.size - p == 128 && v.is(p, "TAG")) {
                ++tags;
                break;
            }
            // Search for the next confirmed frame.
            std::size_t next = p + (frames.empty() || !parsed ? 1 : 0);
            const std::size_t stop = std::min<std::uint64_t>(v.size, std::uint64_t(p) + ctx.limits.maximumResyncBytes);
            while (next < stop && !Confirmed(v, next, false, h)) ++next;
            if (next >= stop) {
                if (stop != v.size) Fail("corrupt_stream", "The MPEG audio track has no valid frame within the search limit.");
                // Some multiplexers declare AAC as MPEG audio.
                if (frames.empty() && v.has(0, 2) && ((v[0] == 0xff && (v[1] & 0xf6) == 0xf0) || (v[0] == 0x56 && (v[1] & 0xe0) == 0xe0)))
                    Fail("unsupported_codec", "The track is declared as MPEG audio but holds AAC, which this conversion does not decode.");
                if (frames.empty()) Fail("corrupt_stream", "The audio track holds no valid MPEG audio frame.");
                if (v.size - p > edgeBytes) ctx.damage("corrupt_stream", "The MPEG audio track ends with bytes that are not audio frames.");
                trailing = v.size - p;
                break;
            }
            if (!frames.empty() && !h.same(first))
                Fail("unsupported_variant", "The MPEG audio changes its layer, sample rate or channel count inside the track.");
            const auto distance = next - p;
            // A track cut from a longer stream starts inside a frame; anything more is damage.
            if (!frames.empty() || distance > edgeBytes)
                ctx.damage("corrupt_stream", "The MPEG audio track is damaged between two frames.");
            (frames.empty() ? leading : skipped) += distance;
            gap = !frames.empty();
            p = next;
        }
        expected = true;
        if (frames.empty()) {
            first = h;
            CheckShape(ctx, h.rate, h.channels);
        }
        if (h.bytes < 4 + (h.crc ? 2u : 0u) + h.sideInfo) {
            ctx.damage("corrupt_stream", "An MPEG audio frame is too small for its own header.");
            p += h.bytes ? h.bytes : 1;
            gap = true;
            continue;
        }
        if (frames.empty() && !infoFrames && IsInfoFrame(v, p, h)) {
            ++infoFrames;
            p += h.bytes;
            continue;
        }
        if (h.crc && h.layer == 3 && !CrcMatches(v, p, h)) ++crcErrors;
        if ((std::uint64_t(frames.size()) + 1) * h.samples > ctx.limits.maximumTotalSamples / h.channels)
            Fail("sample_limit", "The audio is longer than this conversion admits.");
        frames.push_back({p, h.bytes, gap});
        gap = false;
        p += h.bytes;
    }
    CheckSamples(ctx, std::uint64_t(frames.size()) * first.samples, first.channels);

    arken::audio::v1::Audio audio;
    audio.sampleRate = first.rate;
    audio.channels = first.channels;
    audio.bitsPerSample = 16;
    audio.frames = std::uint64_t(frames.size()) * first.samples;
    audio.samples.reserve(std::size_t(audio.frames) * first.channels);
    const auto decoder = std::make_unique<mp3dec_t>();
    mp3dec_init(decoder.get());
    std::vector<mp3d_sample_t> pcm(MINIMP3_MAX_SAMPLES_PER_FRAME);
    const std::size_t frameSamples = std::size_t(first.samples) * first.channels;
    std::uint64_t silenced = 0;
    bool decodedAny = false;
    for (const auto& frame : frames) {
        if (frame.afterGap) {
            mp3dec_init(decoder.get());
            decodedAny = false;
        }
        mp3dec_frame_info_t info{};
        const int n = mp3dec_decode_frame(decoder.get(), v.data + frame.offset, int(frame.bytes), pcm.data(), &info);
        if (n && (std::uint32_t(n) != first.samples || std::uint32_t(info.channels) != first.channels))
            Fail("corrupt_stream", "An MPEG audio frame does not decode to its declared shape.");
        if (!n) {
            // Layer III frames may refer to data before the start of a cut track: silence.
            if (decodedAny || first.layer != 3) ctx.damage("corrupt_stream", "An MPEG audio frame cannot be decoded.");
            ++silenced;
            audio.samples.insert(audio.samples.end(), frameSamples, 0);
            continue;
        }
        decodedAny = true;
        audio.samples.insert(audio.samples.end(), pcm.begin(), pcm.begin() + std::ptrdiff_t(frameSamples));
    }
    if (!decodedAny && silenced == frames.size()) Fail("corrupt_stream", "No MPEG audio frame could be decoded.");
    ctx.add("mpeg_audio", std::string(first.version == 0 ? "MPEG-1" : first.version == 1 ? "MPEG-2" : "MPEG-2.5") + " Layer "
        + (first.layer == 1 ? "I" : first.layer == 2 ? "II" : "III"));
    ctx.add("mpeg_frames", frames.size());
    ctx.add("lossy_source", "true");
    ctx.add("encoder_delay_trimmed", "false");
    ctx.count("leading_partial_bytes", leading);
    ctx.count("trailing_partial_bytes", trailing);
    ctx.count("skipped_audio_bytes", skipped);
    ctx.count("info_frames_skipped", infoFrames);
    ctx.count("id3_tags_skipped", tags);
    ctx.count("frame_crc_mismatches", crcErrors);
    ctx.count("silenced_frames", silenced);
    return audio;
}
} // namespace arken::fmt::avcontainers::detail
