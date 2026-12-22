#include "core.hpp"

namespace arken::fmt::pcm {
using namespace detail;

DecodeResult DecodeRaw(Bytes b, const RawLayout& raw, const DecodeOptions& options, const Limits& limits) {
    if (b.size() > limits.maximumSourceBytes) return Fail("source_limit", "The audio file is larger than this conversion admits.");
    Layout layout;
    layout.channels = raw.channels;
    layout.sampleRate = raw.sampleRate;
    layout.bigEndian = raw.bigEndian;
    switch (raw.encoding) {
    case RawEncoding::integer:
        if (raw.bitDepth != 8 && raw.bitDepth != 16 && raw.bitDepth != 24 && raw.bitDepth != 32)
            return Fail("unsupported_bit_depth", "Raw integer PCM must be 8, 16, 24 or 32-bit.");
        layout.coding = Coding::integer;
        layout.width = raw.bitDepth / 8;
        layout.validBits = raw.bitDepth;
        layout.offsetBinary = !raw.isSigned;
        break;
    case RawEncoding::float32:
    case RawEncoding::float64:
        layout.coding = Coding::ieeeFloat;
        layout.width = raw.encoding == RawEncoding::float32 ? 4 : 8;
        break;
    case RawEncoding::mulaw:
    case RawEncoding::alaw:
        layout.coding = raw.encoding == RawEncoding::mulaw ? Coding::mulaw : Coding::alaw;
        layout.width = 1;
        break;
    }
    return DecodeSamples(b, layout, options, limits, {});
}

EncodeResult EncodeRaw(const Audio& audio, bool bigEndian, bool isSigned, const Limits& limits) {
    if (auto failure = CheckAudio(audio, limits)) return EncodeFail(failure->code, failure->message);
    const std::uint32_t width = (audio.bitsPerSample + 7) / 8;
    const std::uint64_t total = std::uint64_t(audio.samples.size()) * width;
    if (total > limits.maximumOutputBytes) return EncodeFail("output_limit", "The raw PCM output is larger than this conversion admits.");
    EncodeResult result;
    result.bytes.reserve(std::size_t(total));
    Sink sink{result.bytes};
    PutSamples(sink, audio, bigEndian, !isSigned);
    // A headerless file says nothing about itself, so the report must.
    result.report = {{"raw_sample_rate", std::to_string(audio.sampleRate)}, {"raw_channels", std::to_string(audio.channels)},
                     {"raw_bit_depth", std::to_string(width * 8)}, {"raw_endian", bigEndian ? "big" : "little"},
                     {"raw_signed", isSigned ? "true" : "false"}};
    if (audio.channelMask) result.report.push_back({"channel_mask_dropped", "true"});
    return result;
}
} // namespace arken::fmt::pcm
