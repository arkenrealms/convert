#include "core.hpp"
#include <algorithm>

namespace arken::fmt::pcm::detail {
DecodeResult Fail(std::string code, std::string message) {
    DecodeResult result;
    result.failure = registry::Failure{std::move(code), std::move(message)};
    return result;
}
EncodeResult EncodeFail(std::string code, std::string message) {
    EncodeResult result;
    result.failure = registry::Failure{std::move(code), std::move(message)};
    return result;
}
bool Tag(Bytes bytes, std::size_t at, const char (&id)[5]) noexcept {
    return at <= bytes.size() && bytes.size() - at >= 4 && std::memcmp(bytes.data() + at, id, 4) == 0;
}
std::optional<registry::Failure> CheckShape(std::uint64_t channels, std::uint64_t sampleRate, const Limits& limits) {
    if (channels == 0 || channels > limits.maximumChannels)
        return registry::Failure{"channel_limit", "The audio has " + std::to_string(channels) + " channels; 1 to "
                                                      + std::to_string(limits.maximumChannels) + " are supported."};
    if (sampleRate == 0 || sampleRate > limits.maximumSampleRate)
        return registry::Failure{"sample_rate_limit", "The sample rate is zero or above the supported maximum."};
    return std::nullopt;
}
std::optional<std::uint32_t> WholeRate(double rate, const Limits& limits, bool& rounded) noexcept {
    if (!(rate >= 0.5) || !(rate <= double(limits.maximumSampleRate))) return std::nullopt; // also NaN
    const double whole = std::nearbyint(rate);
    if (whole < 1.0) return std::nullopt;
    rounded = whole != rate;
    return std::uint32_t(whole);
}

namespace {
DecodeResult SampleLimit() {
    return Fail("sample_limit", "The audio is longer than this conversion admits.");
}
void Finish(DecodeResult& result) {
    auto& report = result.report;
    report.insert(report.begin(), {{"sample_rate", std::to_string(result.audio.sampleRate)},
                                   {"channels", std::to_string(result.audio.channels)},
                                   {"bits_per_sample", std::to_string(result.audio.bitsPerSample)},
                                   {"frames", std::to_string(result.audio.frames)}});
}

DecodeResult DecodeLinear(Bytes data, const Layout& layout, const DecodeOptions& options, const Limits& limits,
                          DecodeResult result) {
    const std::uint32_t width = layout.width;
    const std::uint64_t count = data.size() / width;
    if (count % layout.channels || data.size() % width)
        return Fail("partial_frame", "The audio data does not end on a whole sample frame.");
    if (count > limits.maximumTotalSamples) return SampleLimit();
    auto& audio = result.audio;
    audio.frames = count / layout.channels;
    audio.samples.resize(std::size_t(count));
    std::size_t at = 0;
    if (layout.coding == Coding::mulaw || layout.coding == Coding::alaw) {
        audio.bitsPerSample = 16;
        const bool mulaw = layout.coding == Coding::mulaw;
        for (auto& sample : audio.samples) {
            const auto code = std::to_integer<std::uint8_t>(data[at++]);
            sample = mulaw ? MulawToLinear(code) : AlawToLinear(code);
        }
        result.report.push_back({"source_encoding", mulaw ? "mulaw" : "alaw"});
        result.report.push_back({"lossy_source", "true"});
    } else if (layout.coding == Coding::ieeeFloat) {
        audio.bitsPerSample = options.floatBitDepth;
        FloatCounts counts;
        for (auto& sample : audio.samples) {
            sample = FloatToInteger(ReadFloat(data, at, width, layout.bigEndian), options.floatBitDepth, counts);
            at += width;
        }
        result.report.push_back({"source_encoding", width == 4 ? "float32" : "float64"});
        result.report.push_back({"float_source", "true"});
        result.report.push_back({"clipped_samples", std::to_string(counts.clipped)});
        result.report.push_back({"nan_samples", std::to_string(counts.nan)});
    } else {
        const std::uint32_t containerBits = width * 8;
        const std::uint32_t lift = 32 - containerBits;
        std::uint32_t seen = 0;
        for (auto& sample : audio.samples) {
            std::uint32_t raw = std::uint32_t(ReadWord(data, at, width, layout.bigEndian));
            if (layout.offsetBinary) raw ^= 1u << (containerBits - 1);
            seen |= raw;
            sample = std::int32_t(raw << lift) >> lift;
            at += width;
        }
        // Samples are left-justified. When a writer put data below the declared significant
        // bits, or declares fewer bits than the model holds, keep the whole container.
        const std::uint32_t padding = containerBits - layout.validBits;
        audio.bitsPerSample = containerBits;
        if (padding != 0) {
            if (layout.validBits < 4 || (seen & ((1u << padding) - 1u)) != 0) {
                result.report.push_back({"declared_significant_bits_ignored", std::to_string(layout.validBits)});
            } else {
                for (auto& sample : audio.samples) sample >>= padding;
                audio.bitsPerSample = layout.validBits;
            }
        }
    }
    Finish(result);
    return result;
}

DecodeResult DecodeAdpcm(Bytes data, const Layout& layout, const Limits& limits, DecodeResult result) {
    const std::uint32_t channels = layout.channels, align = layout.blockAlign;
    const auto framesOf = [&](std::uint64_t bytes) -> std::uint64_t {
        if (layout.coding == Coding::msAdpcm) return MsAdpcmFrames(bytes, channels);
        if (layout.coding == Coding::imaWav) return ImaWavFrames(bytes, channels);
        return bytes == align ? imaQtPacketFrames : 0;
    };
    const std::uint64_t perBlock = framesOf(align);
    if (perBlock == 0) return Fail("invalid_header", "The ADPCM block size is too small for its channel count.");
    const std::uint64_t blocks = data.size() / align;
    const std::uint64_t rest = data.size() % align;
    const std::uint64_t restFrames = rest ? framesOf(rest) : 0;
    if (rest != 0 && restFrames == 0) return Fail("partial_frame", "The final ADPCM block is cut inside its header.");
    // perBlock is at most 2 frames per block byte and blocks * align <= data.size(), so nothing overflows.
    const std::uint64_t frames = blocks * perBlock + restFrames;
    if (frames > limits.maximumTotalSamples / channels) return SampleLimit();
    auto& audio = result.audio;
    audio.bitsPerSample = 16;
    audio.samples.resize(std::size_t(frames * channels));
    std::array<ImaState, 256> qtStates{};
    if (channels > qtStates.size()) return Fail("channel_limit", "The ADPCM channel count is not supported.");
    std::int32_t* out = audio.samples.data();
    const std::uint64_t total = blocks + (rest ? 1 : 0);
    for (std::uint64_t block = 0; block < total; ++block) {
        const bool last = block == blocks;
        const auto bytes = data.subspan(std::size_t(block * align), std::size_t(last ? rest : align));
        const std::uint64_t count = last ? restFrames : perBlock;
        bool valid = true;
        if (layout.coding == Coding::msAdpcm) valid = DecodeMsAdpcmBlock(bytes, layout, count, out);
        else if (layout.coding == Coding::imaWav) valid = DecodeImaWavBlock(bytes, channels, count, out);
        else
            for (std::uint32_t c = 0; valid && c < channels; ++c)
                valid = DecodeImaQtPacket(bytes.subspan(std::size_t(c) * imaQtPacketBytes, imaQtPacketBytes), qtStates[c],
                                          channels, out + c);
        if (!valid) return Fail("corrupt_stream", "An ADPCM block header is out of range.");
        out += count * channels;
    }
    audio.frames = frames;
    result.report.push_back({"source_encoding", layout.coding == Coding::msAdpcm  ? "ms_adpcm"
                                                : layout.coding == Coding::imaWav ? "ima_adpcm"
                                                                                  : "ima4"});
    result.report.push_back({"lossy_source", "true"});
    if (rest != 0) result.report.push_back({"partial_final_block", "true"});
    // The declared length removes only the final block's padding; anything else is not a length.
    if (layout.declaredFrames && *layout.declaredFrames != 0 && *layout.declaredFrames != frames) {
        if (*layout.declaredFrames < frames && frames - *layout.declaredFrames < perBlock) {
            result.report.push_back({"padding_frames_trimmed", std::to_string(frames - *layout.declaredFrames)});
            audio.frames = *layout.declaredFrames;
            audio.samples.resize(std::size_t(audio.frames * channels));
        } else {
            result.report.push_back({"declared_frames_ignored", std::to_string(*layout.declaredFrames)});
        }
    }
    Finish(result);
    return result;
}
} // namespace

DecodeResult DecodeSamples(Bytes data, const Layout& layout, const DecodeOptions& options, const Limits& limits,
                           registry::Report report) {
    if (auto failure = CheckShape(layout.channels, layout.sampleRate, limits)) return Fail(failure->code, failure->message);
    if (options.floatBitDepth != 16 && options.floatBitDepth != 24 && options.floatBitDepth != 32)
        return Fail("invalid_options", "float_bit_depth must be 16, 24 or 32.");
    DecodeResult result;
    result.report = std::move(report);
    result.audio.sampleRate = layout.sampleRate;
    result.audio.channels = layout.channels;
    result.audio.channelMask = layout.channelMask;
    if (layout.coding == Coding::msAdpcm || layout.coding == Coding::imaWav || layout.coding == Coding::imaQt)
        return DecodeAdpcm(data, layout, limits, std::move(result));
    return DecodeLinear(data, layout, options, limits, std::move(result));
}

std::optional<registry::Failure> CheckAudio(const Audio& audio, const Limits& limits) {
    if (auto failure = CheckShape(audio.channels, audio.sampleRate, limits)) return failure;
    if (audio.bitsPerSample < 4 || audio.bitsPerSample > 32)
        return registry::Failure{"unsupported_bit_depth", "PCM output needs 4 to 32-bit audio."};
    if (audio.samples.size() / audio.channels != audio.frames || audio.samples.size() % audio.channels)
        return registry::Failure{"invalid_audio", "The audio samples are inconsistent with their declared format."};
    if (audio.samples.size() > limits.maximumTotalSamples)
        return registry::Failure{"sample_limit", "The audio is longer than this conversion admits."};
    const std::int64_t low = -(std::int64_t(1) << (audio.bitsPerSample - 1)), high = -low - 1;
    for (const auto sample : audio.samples)
        if (sample < low || sample > high)
            return registry::Failure{"invalid_audio", "The audio samples are inconsistent with their declared format."};
    return std::nullopt;
}
void PutSamples(Sink& sink, const Audio& audio, bool bigEndian, bool offsetBinary) {
    const std::uint32_t width = (audio.bitsPerSample + 7) / 8;
    const std::uint32_t shift = width * 8 - audio.bitsPerSample;
    const std::uint32_t flip = offsetBinary ? 1u << (width * 8 - 1) : 0u;
    for (const auto sample : audio.samples) sink.word((std::uint32_t(sample) << shift) ^ flip, width, bigEndian);
}
} // namespace arken::fmt::pcm::detail
