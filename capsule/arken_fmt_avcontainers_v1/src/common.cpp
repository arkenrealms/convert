#include "common.hpp"
#include <new>

namespace arken::fmt::avcontainers::detail {
std::string Hex(std::uint32_t value, int digits) {
    std::string text = "0x";
    for (int i = digits - 1; i >= 0; --i) text += "0123456789ABCDEF"[(value >> (4 * i)) & 15];
    return text;
}
std::string FourCc(View v, std::size_t at) {
    std::string text;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto c = v[at + i];
        const bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == ' ' || c == '-' || c == '.' || c == '_';
        if (!plain) return Hex(v.be32(at), 8);
        text += char(c);
    }
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text.empty() ? "none" : text;
}
std::uint32_t Crc32Mpeg(View v, std::size_t at, std::size_t size) noexcept {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= std::uint32_t(v[at + i]) << 24;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}
const Stream& Select(Context& ctx, const std::vector<Stream>& streams) {
    const Stream* chosen = nullptr;
    std::uint64_t audio = 0, video = 0, other = 0;
    for (const auto& s : streams) {
        if (s.kind == Kind::video) ++video;
        else if (s.kind == Kind::other) ++other;
        else if (++audio == ctx.options.track) chosen = &s;
    }
    ctx.add("audio_tracks", audio);
    ctx.add("video_streams_ignored", video);
    ctx.count("other_streams_ignored", other);
    for (const auto& s : streams)
        if (&s != chosen)
            ctx.add(s.kind == Kind::audio ? "ignored_audio" : s.kind == Kind::video ? "ignored_video" : "ignored_stream", s.label);
    if (!audio) Fail("no_audio_stream", "The file declares no audio stream.");
    if (!chosen) Fail("track_not_found", "The file has " + std::to_string(audio) + " audio track(s); the requested track does not exist.");
    ctx.add("track", std::uint64_t(ctx.options.track));
    ctx.add("audio_codec", chosen->label);
    if (chosen->format.codec == Codec::unsupported)
        Fail("unsupported_codec", "Audio track " + std::to_string(ctx.options.track) + " uses " + chosen->label
            + ", which this conversion does not decode." + (audio > 1 ? " The file has " + std::to_string(audio) + " audio tracks; choose another with track." : ""));
    return *chosen;
}
void CheckShape(const Context& ctx, std::uint32_t sampleRate, std::uint32_t channels) {
    if (!channels || channels > ctx.limits.maximumChannels) Fail("channel_limit", "The channel count is zero or above the limit.");
    if (!sampleRate || sampleRate > ctx.limits.maximumSampleRate) Fail("sample_rate_limit", "The sample rate is zero or above the limit.");
}
void CheckSamples(const Context& ctx, std::uint64_t frames, std::uint32_t channels) {
    if (!frames) Fail("no_audio_data", "The audio track holds no complete audio frame.");
    if (frames > ctx.limits.maximumTotalSamples / channels) Fail("sample_limit", "The audio is longer than this conversion admits.");
}
Result Run(std::span<const std::byte> source, const Options& options, const Limits& limits, Demuxer demux) noexcept {
    Result result;
    try {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The file is larger than this conversion admits.");
        if (!options.track) Fail("invalid_options", "Track numbers start at 1.");
        Context ctx{View{reinterpret_cast<const std::uint8_t*>(source.data()), source.size()}, options, limits, {}, 0};
        auto audio = demux(ctx);
        ctx.add("sample_rate", std::uint64_t(audio.sampleRate));
        ctx.add("channels", std::uint64_t(audio.channels));
        ctx.add("bits_per_sample", std::uint64_t(audio.bitsPerSample));
        ctx.add("frames", audio.frames);
        ctx.count("damaged_places", ctx.damaged);
        result.audio = std::move(audio);
        result.report = std::move(ctx.report);
    } catch (const Error& error) {
        try {
            result = Result{error.code, error.message, {}, {}};
        } catch (...) {
            result.code = "failed"; // short string, no allocation
        }
    } catch (const std::bad_alloc&) {
        result = Result{};
        result.code = "alloc_failed";
    } catch (...) {
        result = Result{};
        result.code = "failed";
    }
    return result;
}
} // namespace arken::fmt::avcontainers::detail
