#include "arken_fmt_alac_v1/alac.hpp"
#include "layout.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <new>
#include <ALACEncoder.h>

namespace arken::fmt::alac {
namespace {
constexpr std::uint32_t kFrameLength = 4096;
void Put32(std::vector<std::byte>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::byte((v >> shift) & 0xff));
}
struct Order {
    std::uint32_t tag = 0;                 // layout record; 0 for mono and stereo
    std::array<std::uint32_t, 8> source{}; // model channel of each stream channel
};
Order Arrange(const arken::audio::v1::Audio& audio, EncodeReport& report) {
    using namespace internal;
    const auto channels = audio.channels;
    Order order;
    for (std::uint32_t i = 0; i < 8; ++i) order.source[i] = i;
    if (channels <= 2) {
        // Files have no other positions for one and two channels.
        report.layoutNotRepresentable = audio.channelMask && *audio.channelMask != (channels == 1 ? FC : FL | FR);
        return order;
    }
    const auto& layout = kLayouts[channels - 1];
    const auto wanted = Mask(layout);
    std::uint32_t mask = 0;
    if (audio.channelMask) mask = *audio.channelMask;
    else {
        // RFC 9639 / WAVE default orders. Quadraphonic and 7.1 have no ALAC equivalent.
        constexpr std::array<std::uint32_t, 9> defaults = {0, 0, 0, FL | FR | FC, 0, FL | FR | FC | BL | BR, FL | FR | FC | LFE | BL | BR,
            FL | FR | FC | LFE | BC | SL | SR, 0};
        mask = defaults[channels];
        report.layoutAssumed = mask != 0;
    }
    // Surrounds may be labelled as sides or as backs; ALAC has one pair, Ls and Rs.
    const bool sides = (mask & (SL | SR)) == (SL | SR) && (mask & (BL | BR)) == 0;
    if ((sides ? (mask & ~(SL | SR)) | BL | BR : mask) != wanted) {
        report.layoutAssumed = false;
        report.layoutNotRepresentable = true;
        order.tag = kDiscreteInOrder | channels;
        return order;
    }
    report.sidesAsBacks = sides;
    order.tag = layout.tag;
    for (std::uint32_t i = 0; i < channels; ++i) {
        auto speaker = layout.speakers[i];
        if (sides && (speaker == BL || speaker == BR)) speaker = speaker == BL ? SL : SR;
        order.source[i] = WaveIndex(mask, speaker);
    }
    return order;
}
} // namespace

EncodeResult Encode(const arken::audio::v1::Audio& audio, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [&](Error error, mp4::Error container = mp4::Error::none) {
        result.error = error; result.containerError = container; result.bytes = {}; result.report = {};
        return result;
    };
    try {
        const auto channels = audio.channels, depth = audio.bitsPerSample;
        if (depth < 4 || depth > 32) return fail(Error::unsupported_bit_depth);
        if (channels == 0 || channels > std::min(limits.maximumChannels, 8u)) return fail(Error::channel_limit);
        if (audio.sampleRate == 0 || audio.sampleRate > limits.maximumSampleRate) return fail(Error::sample_rate_limit);
        if (audio.frames > limits.maximumTotalSamples / channels) return fail(Error::sample_limit);
        if (audio.samples.size() != audio.frames * channels) return fail(Error::invalid_audio);
        if (audio.frames == 0) return fail(Error::no_samples);
        const std::int64_t high = (std::int64_t(1) << (depth - 1)) - 1;
        for (const auto sample : audio.samples)
            if (sample > high || sample < -high - 1) return fail(Error::invalid_audio);

        auto& report = result.report;
        const std::uint32_t bits = depth <= 16 ? 16 : depth <= 20 ? 20 : depth <= 24 ? 24 : 32;
        report.storedBits = bits;
        report.widenedFrom = bits == depth ? 0 : depth;
        const auto order = Arrange(audio, report);

        const std::uint32_t width = bits == 16 ? 2 : bits == 32 ? 4 : 3;
        AudioFormatDescription input{}, output{};
        input.mSampleRate = output.mSampleRate = audio.sampleRate;
        input.mChannelsPerFrame = output.mChannelsPerFrame = channels;
        input.mFormatID = kALACFormatLinearPCM; output.mFormatID = kALACFormatAppleLossless;
        input.mFramesPerPacket = 1; output.mFramesPerPacket = kFrameLength;
        input.mBitsPerChannel = bits;
        input.mBytesPerPacket = input.mBytesPerFrame = width * channels;
        output.mFormatFlags = bits == 16 ? 1 : bits == 20 ? 2 : bits == 24 ? 3 : 4;
        const auto encoder = std::make_unique<ALACEncoder>(); // about 17 KiB of predictor state
        encoder->SetFrameSize(kFrameLength);
        if (encoder->InitializeEncoder(output) != 0) return fail(Error::allocation_failed);

        // int32 storage: the codec reads 16- and 32-bit samples through typed pointers.
        std::vector<std::int32_t> pcm(std::size_t(kFrameLength) * channels);
        auto* const raw = reinterpret_cast<unsigned char*>(pcm.data());
        // The bound of the (patched) encoder: 12 bytes per sample plus headers.
        std::vector<unsigned char> packet(std::size_t(kFrameLength) * channels * 12 + 1024);
        std::vector<std::byte> media;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> packets; // bytes, frames
        packets.reserve(static_cast<std::size_t>((audio.frames + kFrameLength - 1) / kFrameLength));
        std::uint32_t largest = 0;
        for (std::uint64_t at = 0; at < audio.frames; at += kFrameLength) {
            const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(kFrameLength, audio.frames - at));
            auto* out = raw;
            for (std::uint32_t f = 0; f < count; ++f) {
                const auto* frame = audio.samples.data() + (at + f) * channels;
                for (std::uint32_t c = 0; c < channels; ++c) {
                    // Left-aligned in 32 bits, then the top `width` bytes in the codec's layout.
                    const auto value = static_cast<std::uint32_t>(frame[order.source[c]]) << (32 - depth);
                    if (width == 2) { const auto v = static_cast<std::uint16_t>(value >> 16); std::memcpy(out, &v, 2); }
                    else if (width == 4) std::memcpy(out, &value, 4);
                    else { out[0] = static_cast<unsigned char>(value >> 8); out[1] = static_cast<unsigned char>(value >> 16); out[2] = static_cast<unsigned char>(value >> 24); }
                    out += width;
                }
            }
            auto bytes = static_cast<std::int32_t>(count * input.mBytesPerPacket);
            if (encoder->Encode(input, output, raw, packet.data(), &bytes) != 0 || bytes <= 0 || static_cast<std::size_t>(bytes) > packet.size())
                return fail(Error::codec_failed);
            const auto size = static_cast<std::uint32_t>(bytes);
            if (media.size() + size > limits.container.maximumOutputBytes) return fail(Error::output_limit);
            const auto* first = reinterpret_cast<const std::byte*>(packet.data());
            media.insert(media.end(), first, first + size);
            packets.emplace_back(size, count);
            largest = std::max(largest, size);
        }

        mp4::MuxTrack track;
        track.sampleEntry = track.configType = mp4::Tag("alac");
        track.channels = channels; track.bitsPerSample = bits;
        track.sampleRate = track.timescale = audio.sampleRate;
        const auto rate = media.size() * 8 * audio.sampleRate / audio.frames; // below 2^32 * 2^20
        auto& cookie = track.config;
        Put32(cookie, 0); // version and flags of the box
        Put32(cookie, kFrameLength);
        Put32(cookie, (bits << 16) | (40u << 8) | 10u);          // version 0, depth, pb, mb
        Put32(cookie, (14u << 24) | (channels << 16) | 255u);    // kb, channels, maxRun
        Put32(cookie, largest);
        Put32(cookie, static_cast<std::uint32_t>(std::min<std::uint64_t>(rate, 0xffffffffu)));
        Put32(cookie, audio.sampleRate);
        if (order.tag) {
            Put32(cookie, 24); Put32(cookie, mp4::Tag("chan")); Put32(cookie, 0);
            Put32(cookie, order.tag); Put32(cookie, 0); Put32(cookie, 0);
        }
        std::vector<mp4::Packet> list;
        list.reserve(packets.size());
        std::size_t offset = 0;
        for (const auto& [size, count] : packets) {
            list.push_back({Bytes(media).subspan(offset, size), count});
            offset += size;
        }
        report.packets = list.size();
        auto muxed = mp4::MuxM4a(track, list, limits.container);
        if (!muxed) return fail(muxed.error == mp4::Error::output_limit ? Error::output_limit : Error::container, muxed.error);
        result.bytes = std::move(muxed.bytes);
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
    return result;
}
} // namespace arken::fmt::alac
