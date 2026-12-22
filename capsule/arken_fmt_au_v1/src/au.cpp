#include "arken_fmt_au_v1/au.hpp"
#include "arken_fmt_pcm_v1/samples.hpp" // header-only G.711 and float policy
#include <limits>
#include <new>

namespace arken::fmt::au {
namespace {
using Bytes = std::span<const std::byte>;
std::uint32_t Be32(Bytes b, std::size_t p) {
    return (std::uint32_t(std::to_integer<std::uint8_t>(b[p])) << 24) | (std::uint32_t(std::to_integer<std::uint8_t>(b[p + 1])) << 16)
         | (std::uint32_t(std::to_integer<std::uint8_t>(b[p + 2])) << 8) | std::uint32_t(std::to_integer<std::uint8_t>(b[p + 3]));
}
void PutBe32(std::vector<std::byte>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::byte((v >> shift) & 0xff));
}
DecodeResult Fail(Error error) { DecodeResult r; r.error = error; return r; }
}

DecodeResult Decode(Bytes source, const Limits& limits) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        if (source.size() < 24) return Fail(Error::truncated);
        if (Be32(source, 0) != 0x2e736e64u) return Fail(Error::wrong_magic);
        const std::uint64_t offset = Be32(source, 4);
        const std::uint32_t declared = Be32(source, 8), encoding = Be32(source, 12);
        const std::uint32_t rate = Be32(source, 16), channels = Be32(source, 20);
        if (offset < 24 || offset > source.size()) return Fail(offset < 24 ? Error::invalid_header : Error::truncated);
        if (offset - 24 > limits.maximumAnnotationBytes) return Fail(Error::invalid_header);
        const bool mulaw = encoding == 1, alaw = encoding == 27, real = encoding == 6 || encoding == 7;
        if (!mulaw && !alaw && (encoding < 2 || encoding > 7)) return Fail(Error::unsupported_encoding);
        if (limits.floatBitDepth != 16 && limits.floatBitDepth != 24 && limits.floatBitDepth != 32) return Fail(Error::invalid_option);
        if (channels == 0 || channels > limits.maximumChannels) return Fail(Error::channel_limit);
        if (rate == 0) return Fail(Error::sample_rate_limit);
        const std::uint32_t width = mulaw || alaw ? 1 : real ? (encoding == 6 ? 4 : 8) : encoding - 1; // bytes per sample
        std::uint64_t dataBytes = source.size() - offset, trailing = 0;
        if (declared != 0xffffffffu) {
            if (declared > dataBytes) return Fail(Error::truncated);
            // A recorder that never patched its header: an empty success would lose the audio.
            if (declared == 0 && dataBytes != 0) return Fail(Error::unfinalized_header);
            trailing = dataBytes - declared;
            dataBytes = declared;
        }
        const std::uint64_t frameBytes = std::uint64_t(width) * channels;
        if (dataBytes % frameBytes) return Fail(Error::invalid_header);
        const std::uint64_t frames = dataBytes / frameBytes;
        if (frames * channels > limits.maximumTotalSamples) return Fail(Error::sample_limit);
        DecodeResult result;
        result.annotationBytes = static_cast<std::uint32_t>(offset - 24);
        result.encoding = encoding; result.floatSource = real;
        result.trailingBytes = trailing; result.unknownLength = declared == 0xffffffffu;
        auto& audio = result.audio;
        audio.sampleRate = rate; audio.channels = channels; audio.frames = frames;
        audio.bitsPerSample = mulaw || alaw ? 16 : real ? limits.floatBitDepth : width * 8;
        audio.samples.resize(static_cast<std::size_t>(frames * channels));
        std::size_t at = static_cast<std::size_t>(offset);
        if (mulaw || alaw) {
            for (auto& sample : audio.samples) {
                const auto code = std::to_integer<std::uint8_t>(source[at++]);
                sample = mulaw ? pcm::MulawToLinear(code) : pcm::AlawToLinear(code);
            }
            return result;
        }
        if (real) {
            pcm::FloatCounts counts;
            for (auto& sample : audio.samples) {
                sample = pcm::FloatToInteger(pcm::ReadFloat(source, at, width, true), limits.floatBitDepth, counts);
                at += width;
            }
            result.clippedSamples = counts.clipped; result.nanSamples = counts.nan;
            return result;
        }
        for (auto& sample : audio.samples) {
            std::uint32_t value = 0;
            for (std::uint32_t i = 0; i < width; ++i) value = (value << 8) | std::to_integer<std::uint8_t>(source[at++]);
            if (width == 4) sample = static_cast<std::int32_t>(value);
            else {
                const std::uint32_t sign = 1u << (width * 8 - 1);
                sample = static_cast<std::int32_t>(value ^ sign) - static_cast<std::int32_t>(sign);
            }
        }
        return result;
    } catch (const std::bad_alloc&) { return Fail(Error::sample_limit); }
}

EncodeResult Encode(const arken::audio::v1::Audio& audio, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [&](Error error) { result.error = error; result.bytes.clear(); return result; };
    try {
        const std::uint32_t bits = audio.bitsPerSample;
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return fail(Error::unsupported_bit_depth);
        if (audio.channels == 0 || audio.channels > limits.maximumChannels) return fail(Error::channel_limit);
        if (audio.sampleRate == 0) return fail(Error::sample_rate_limit);
        if (audio.samples.size() != audio.frames * audio.channels) return fail(Error::invalid_audio);
        if (audio.samples.size() > limits.maximumTotalSamples) return fail(Error::sample_limit);
        const std::uint32_t width = bits / 8;
        const std::uint64_t dataBytes = std::uint64_t(audio.samples.size()) * width;
        if (dataBytes > 0xfffffffeull || 24 + dataBytes > limits.maximumOutputBytes) return fail(Error::output_limit);
        const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = (std::int64_t(1) << (bits - 1)) - 1;
        result.bytes.reserve(static_cast<std::size_t>(24 + dataBytes));
        PutBe32(result.bytes, 0x2e736e64u); PutBe32(result.bytes, 24);
        PutBe32(result.bytes, static_cast<std::uint32_t>(dataBytes)); PutBe32(result.bytes, width + 1);
        PutBe32(result.bytes, audio.sampleRate); PutBe32(result.bytes, audio.channels);
        for (const auto sample : audio.samples) {
            if (sample < low || sample > high) return fail(Error::invalid_audio);
            const auto value = static_cast<std::uint32_t>(sample);
            for (int shift = static_cast<int>(width) * 8 - 8; shift >= 0; shift -= 8) result.bytes.push_back(std::byte((value >> shift) & 0xff));
        }
        return result;
    } catch (const std::bad_alloc&) { return fail(Error::output_limit); }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none"; case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated"; case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_header: return "invalid_header"; case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::channel_limit: return "channel_limit"; case Error::sample_rate_limit: return "sample_rate_limit";
        case Error::sample_limit: return "sample_limit"; case Error::unsupported_bit_depth: return "unsupported_bit_depth";
        case Error::invalid_audio: return "invalid_audio"; case Error::output_limit: return "output_limit";
        case Error::invalid_option: return "invalid_options"; case Error::unfinalized_header: return "unfinalized_header";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "AU audio converted.";
        case Error::source_limit: return "The AU file is larger than this conversion admits.";
        case Error::truncated: return "The AU file is truncated.";
        case Error::wrong_magic: return "The file is not Sun/NeXT AU audio.";
        case Error::invalid_header: return "The AU header is inconsistent.";
        case Error::unsupported_encoding: return "This AU encoding is not supported: only linear PCM, IEEE float, mu-law and A-law are.";
        case Error::channel_limit: return "The channel count is zero or above the limit.";
        case Error::sample_rate_limit: return "The sample rate is invalid.";
        case Error::sample_limit: return "The audio is longer than this conversion admits.";
        case Error::unsupported_bit_depth: return "AU output needs 8, 16, 24 or 32-bit audio.";
        case Error::invalid_audio: return "The audio samples are inconsistent with their declared format.";
        case Error::output_limit: return "The AU output is larger than this conversion admits.";
        case Error::invalid_option: return "float_bit_depth must be 16, 24 or 32.";
        case Error::unfinalized_header: return "The recording was never finalised: its data size is zero.";
    }
    return "AU conversion failed.";
}
} // namespace arken::fmt::au
