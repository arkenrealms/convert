#include "arken_fmt_aac_v1/aac.hpp"
#include "arken_fmt_mp4_v1/mp4.hpp"
#include <aacenc_lib.h>
#include <algorithm>
#include <memory>
#include <new>

namespace arken::fmt::aac {
namespace {
constexpr std::uint32_t kRates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000};
constexpr std::uint32_t kFrameLength = 1024;

struct Closer { void operator()(AACENCODER* handle) const noexcept { aacEncClose(&handle); } };

EncodeResult Fail(Error error, std::string message = {}) {
    EncodeResult result;
    result.error = error;
    result.code = ErrorCode(error);
    result.message = message.empty() ? std::string(ErrorMessage(error)) : std::move(message);
    return result;
}
Error Validate(const arken::audio::v1::Audio& audio) {
    if (audio.channels < 1 || audio.channels > 2) return Error::channel_limit;
    if (std::find(std::begin(kRates), std::end(kRates), audio.sampleRate) == std::end(kRates)) return Error::sample_rate_unsupported;
    if (audio.bitsPerSample < 4 || audio.bitsPerSample > 32 || audio.frames == 0) return Error::invalid_audio;
    if (audio.samples.size() % audio.channels != 0 || audio.samples.size() / audio.channels != audio.frames) return Error::invalid_audio;
    const std::int64_t high = (std::int64_t(1) << (audio.bitsPerSample - 1)) - 1;
    for (const auto s : audio.samples)
        if (s > high || s < -high - 1) return Error::invalid_audio;
    return Error::none;
}
// Rounds to nearest (halves away from minus infinity) and saturates.
INT_PCM To16(std::int32_t sample, std::uint32_t bits) {
    std::int64_t value = sample;
    if (bits > 16) value = (value + (std::int64_t(1) << (bits - 17))) >> (bits - 16);
    else value *= std::int64_t(1) << (16 - bits);
    return static_cast<INT_PCM>(std::clamp<std::int64_t>(value, -32768, 32767));
}

EncodeResult EncodeChecked(const arken::audio::v1::Audio& audio, Target target, const EncodeOptions& options, const Limits& limits) {
    if (const auto error = Validate(audio); error != Error::none) return Fail(error);
    if (options.bitrateKbps && options.vbr) return Fail(Error::invalid_option);
    if (options.vbr && (*options.vbr < 1 || *options.vbr > 5)) return Fail(Error::invalid_option);
    if (options.bitrateKbps && (*options.bitrateKbps < 8 || *options.bitrateKbps > 1152)) return Fail(Error::invalid_option);
    const auto channels = audio.channels;
    // A frame holds at most 6144 bits per channel.
    const std::uint32_t maximumBitrate = 6 * audio.sampleRate * channels;
    std::uint32_t bitrate = options.bitrateKbps ? *options.bitrateKbps * 1000 : std::min(channels == 2 ? 128000u : 96000u, maximumBitrate);
    if (bitrate > maximumBitrate)
        return Fail(Error::bitrate_unavailable, "AAC-LC at " + std::to_string(audio.sampleRate) + " Hz with " + std::to_string(channels)
            + " channel(s) allows at most " + std::to_string(maximumBitrate / 1000) + " kbit/s.");

    HANDLE_AACENCODER raw = nullptr;
    if (aacEncOpen(&raw, 0x01, channels) != AACENC_OK) return Fail(Error::allocation_failed);
    const std::unique_ptr<AACENCODER, Closer> encoder(raw);
    const auto set = [&](AACENC_PARAM name, UINT value) { return aacEncoder_SetParam(encoder.get(), name, value) == AACENC_OK; };
    const bool configured = set(AACENC_AOT, AOT_AAC_LC) && set(AACENC_SAMPLERATE, audio.sampleRate)
        && set(AACENC_CHANNELMODE, channels == 2 ? MODE_2 : MODE_1) && set(AACENC_CHANNELORDER, 1)
        && set(AACENC_BITRATEMODE, options.vbr.value_or(0)) && (options.vbr || set(AACENC_BITRATE, bitrate))
        && set(AACENC_TRANSMUX, target == Target::adts ? TT_MP4_ADTS : TT_MP4_RAW) && set(AACENC_AFTERBURNER, 1);
    if (!configured) return Fail(Error::codec_failed);
    if (aacEncEncode(encoder.get(), nullptr, nullptr, nullptr, nullptr) != AACENC_OK)
        return options.vbr ? Fail(Error::invalid_option, "This vbr mode is not available at this sample rate and channel count.")
                           : Fail(Error::bitrate_unavailable);
    if (!options.vbr) {
        const auto used = aacEncoder_GetParam(encoder.get(), AACENC_BITRATE);
        if (used != bitrate && options.bitrateKbps)
            return Fail(Error::bitrate_unavailable, "AAC-LC at " + std::to_string(audio.sampleRate) + " Hz with " + std::to_string(channels)
                + " channel(s) cannot use " + std::to_string(*options.bitrateKbps) + " kbit/s; the nearest available is "
                + std::to_string(used) + " bit/s.");
        bitrate = used;
    }
    AACENC_InfoStruct info = {};
    if (aacEncInfo(encoder.get(), &info) != AACENC_OK || info.frameLength != kFrameLength || info.inputChannels != channels
        || info.confSize == 0 || info.confSize > sizeof info.confBuf || info.maxOutBufBytes == 0 || info.maxOutBufBytes > 65536)
        return Fail(Error::codec_failed);

    EncodeResult result;
    std::vector<std::uint32_t> sizes;
    const auto expected = (audio.frames + info.nDelay) / kFrameLength + 2;
    if (expected > limits.maximumItems) return Fail(Error::sample_limit);
    sizes.reserve(static_cast<std::size_t>(expected));
    std::vector<std::byte> stream;
    std::vector<INT_PCM> input(kFrameLength * channels);
    std::vector<UCHAR> packet(info.maxOutBufBytes);
    std::size_t at = 0, filled = 0;
    std::uint32_t largest = 0;
    for (;;) {
        const auto wanted = std::min(input.size() - filled, audio.samples.size() - at);
        for (std::size_t i = 0; i < wanted; ++i) input[filled + i] = To16(audio.samples[at + i], audio.bitsPerSample);
        at += wanted;
        filled += wanted;
        void* inputPointer = input.data();
        void* outputPointer = packet.data();
        INT inputId = IN_AUDIO_DATA, outputId = OUT_BITSTREAM_DATA;
        INT inputBytes = static_cast<INT>(filled * sizeof(INT_PCM)), outputBytes = static_cast<INT>(packet.size());
        INT inputElement = sizeof(INT_PCM), outputElement = 1;
        const AACENC_BufDesc in{1, &inputPointer, &inputId, &inputBytes, &inputElement};
        const AACENC_BufDesc out{1, &outputPointer, &outputId, &outputBytes, &outputElement};
        const AACENC_InArgs arguments{filled == 0 ? -1 : static_cast<INT>(filled), 0};
        AACENC_OutArgs done = {};
        const auto status = aacEncEncode(encoder.get(), &in, &out, &arguments, &done);
        if (status == AACENC_ENCODE_EOF) break;
        if (status != AACENC_OK || done.numOutBytes < 0 || static_cast<std::size_t>(done.numOutBytes) > packet.size()
            || done.numInSamples < 0 || static_cast<std::size_t>(done.numInSamples) > filled)
            return Fail(Error::codec_failed);
        if (done.numInSamples == 0 && done.numOutBytes == 0) return Fail(Error::codec_failed); // no progress
        filled -= static_cast<std::size_t>(done.numInSamples);
        std::copy_n(input.begin() + done.numInSamples, filled, input.begin());
        if (done.numOutBytes == 0) continue;
        if (sizes.size() >= expected) return Fail(Error::codec_failed);
        if (stream.size() + static_cast<std::size_t>(done.numOutBytes) > limits.maximumOutputBytes) return Fail(Error::output_limit);
        const auto* bytes = reinterpret_cast<const std::byte*>(packet.data());
        stream.insert(stream.end(), bytes, bytes + done.numOutBytes);
        sizes.push_back(static_cast<std::uint32_t>(done.numOutBytes));
        largest = std::max(largest, sizes.back());
    }
    const std::uint64_t total = sizes.size() * std::uint64_t(kFrameLength);
    if (total < audio.frames + info.nDelay || total - audio.frames - info.nDelay >= 2 * kFrameLength) return Fail(Error::codec_failed);
    result.report.encoderDelay = info.nDelay;
    result.report.padding = static_cast<std::uint32_t>(total - audio.frames - info.nDelay);
    result.report.packets = sizes.size();
    result.report.roundedTo16Bit = audio.bitsPerSample > 16;
    result.report.bitrate = static_cast<std::uint32_t>(stream.size() * 8 * audio.sampleRate / total);
    if (target == Target::adts) {
        result.bytes = std::move(stream);
        return result;
    }

    std::vector<mp4::Packet> packets;
    packets.reserve(sizes.size());
    std::size_t offset = 0;
    for (const auto size : sizes) {
        packets.push_back({Bytes(stream).subspan(offset, size), kFrameLength});
        offset += size;
    }
    mp4::MuxTrack track;
    const auto peak = static_cast<std::uint32_t>(std::uint64_t(largest) * 8 * audio.sampleRate / kFrameLength);
    track.config = mp4::MakeEsds(std::as_bytes(std::span(info.confBuf, info.confSize)), result.report.bitrate, peak, 768 * channels);
    track.channels = channels;
    track.sampleRate = track.timescale = audio.sampleRate;
    track.encoderDelay = result.report.encoderDelay;
    track.padding = result.report.padding;
    mp4::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    auto muxed = mp4::MuxM4a(track, packets, bounded);
    if (!muxed) {
        auto failed = Fail(Error::container_error, std::string(mp4::ErrorMessage(muxed.error)));
        failed.code = mp4::ErrorCode(muxed.error);
        return failed;
    }
    result.bytes = std::move(muxed.bytes);
    return result;
}
} // namespace

EncodeResult Encode(const arken::audio::v1::Audio& audio, Target target, const EncodeOptions& options, const Limits& limits) noexcept {
    try {
        return EncodeChecked(audio, target, options, limits);
    } catch (...) {
        EncodeResult result;
        result.error = Error::allocation_failed;
        try {
            result.code = ErrorCode(result.error);
            result.message = ErrorMessage(result.error);
        } catch (...) {
            result.code.clear();
        }
        return result;
    }
}
} // namespace arken::fmt::aac
