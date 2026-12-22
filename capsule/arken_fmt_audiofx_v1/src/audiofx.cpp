#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include "resampler.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <new>
#include <numbers>

namespace arken::fmt::audiofx {
namespace {
using arken::audio::v1::Audio;
constexpr double half = 1 / std::numbers::sqrt2; // BS.775's 0.7071: -3 dB
constexpr std::uint64_t absoluteSampleLimit = 1ull << 40; // keeps every frame product inside 64 bits
constexpr std::uint32_t standardMasks[9] = {0, 0, 0, 0x7, 0x33, 0x37, 0x3f, 0x70f, 0x63f};

// Mix in the source domain (mixed x source matrix), process `mixed` signals, then place
// them: output channel c takes signal place[c], or silence when negative.
struct Mapping {
    Error error = Error::none;
    bool identity = true;
    std::uint32_t mixed = 0;
    std::vector<double> matrix; // empty: signal i is source channel i
    std::vector<int> place;
    std::optional<std::uint32_t> mask;
};
Mapping Identity(const Audio& audio) {
    Mapping map;
    map.mixed = audio.channels;
    map.mask = audio.channelMask;
    for (std::uint32_t c = 0; c < audio.channels; ++c) map.place.push_back(static_cast<int>(c));
    return map;
}
Mapping MapChannels(const Audio& audio, std::uint32_t target, Downmix downmix, Outcome& outcome) {
    const std::uint32_t source = audio.channels;
    if (source == target) return Identity(audio);
    Mapping map;
    map.identity = false;
    const std::uint32_t mask = audio.channelMask.value_or(0);
    const auto fail = [&](Error error) { map.error = error; return map; };
    if (source == 1) { // front left and right carry the signal, every other speaker is silent
        map.mixed = 1;
        map.place.assign(target, -1);
        map.place[0] = map.place[1] = 0;
        if (target > 2) map.mask = standardMasks[target];
        return map;
    }
    if (source == 2 && target == 1) {
        // Any left/right pair: front, back, front-of-centre or side.
        if (mask != 0 && mask != 0x3 && mask != 0x30 && mask != 0xc0 && mask != 0x600) return fail(Error::unsupported_channel_layout);
        map.mixed = 1;
        map.matrix = {0.5, 0.5};
        map.place = {0};
        return map;
    }
    if ((source == 6 || source == 8) && target == 2) {
        const bool known = source == 6 ? mask == 0x3f || mask == 0x60f : mask == 0x63f;
        if (mask != 0 && !known) return fail(Error::unsupported_channel_layout);
        outcome.layoutAssumed = mask == 0;
        outcome.lfeDropped = true;
        const double surrounds = source == 6 ? 1 : 2;
        const double gain = downmix == Downmix::normalized ? 1 / (1 + half + surrounds * half) : 1.0;
        outcome.mixGain = gain;
        // L R C LFE then left/right surround pairs.
        map.mixed = 2;
        map.matrix.assign(std::size_t(2) * source, 0.0);
        for (std::uint32_t side = 0; side < 2; ++side) {
            double* row = map.matrix.data() + std::size_t(side) * source;
            row[side] = gain;
            row[2] = half * gain;
            for (std::uint32_t c = 4 + side; c < source; c += 2) row[c] = half * gain;
        }
        map.place = {0, 1};
        return map;
    }
    return fail(Error::unsupported_channel_mapping);
}

// Counter-based generator: the noise depends only on (channel, frame), never on call order.
double TriangularNoise(std::uint64_t channel, std::uint64_t frame) {
    std::uint64_t z = 0x61726b656e667831ull + (frame * 64 + channel + 1) * 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    z ^= z >> 31;
    return (double(z >> 32) - double(z & 0xffffffffull)) / 4294967296.0; // (-1, 1) output steps
}
class Quantizer {
public:
    Quantizer(std::uint32_t bits, bool dither) : low_(-std::ldexp(1.0, int(bits) - 1)), high_(-low_ - 1), dither_(dither) {}
    std::int32_t operator()(double value, std::uint64_t channel, std::uint64_t frame) {
        if (dither_) value += TriangularNoise(channel, frame);
        double rounded = std::floor(value);
        const double rest = value - rounded;
        if (rest > 0.5 || (rest == 0.5 && std::floor(rounded / 2) * 2 != rounded)) rounded += 1;
        if (rounded < low_) { ++clipped_; rounded = low_; }
        else if (rounded > high_) { ++clipped_; rounded = high_; }
        return static_cast<std::int32_t>(rounded);
    }
    [[nodiscard]] std::uint64_t clipped() const noexcept { return clipped_; }

private:
    double low_, high_;
    bool dither_;
    std::uint64_t clipped_ = 0;
};
double Mixed(const Mapping& map, const std::int32_t* frame, std::uint32_t channels, std::uint32_t signal) {
    if (map.matrix.empty()) return double(frame[signal]);
    double sum = 0;
    const double* row = map.matrix.data() + std::size_t(signal) * channels;
    for (std::uint32_t c = 0; c < channels; ++c)
        if (row[c] != 0) sum += row[c] * double(frame[c]);
    return sum;
}
// Four fixed lanes: the summation order, hence the result, never depends on vectorization.
double Dot(const double* a, const double* b, std::size_t count) {
    double lane[4] = {0, 0, 0, 0};
    std::size_t i = 0;
    for (; i + 4 <= count; i += 4)
        for (std::size_t j = 0; j < 4; ++j) lane[j] += a[i + j] * b[i + j];
    for (; i < count; ++i) lane[0] += a[i] * b[i];
    return (lane[0] + lane[2]) + (lane[1] + lane[3]);
}
void Place(const Mapping& map, const double* signals, std::uint64_t frame, Quantizer& quantize, std::int32_t* out) {
    for (std::size_t c = 0; c < map.place.size(); ++c)
        out[c] = map.place[c] < 0 ? 0 : quantize(signals[map.place[c]], c, frame);
}
void Resample(const Audio& source, const Mapping& map, std::uint32_t targetRate, double scale, Quantizer& quantize, Audio& target) {
    Resampler resampler(source.sampleRate, targetRate);
    const std::uint64_t up = resampler.up(), down = resampler.down(), reach = resampler.reach();
    const std::size_t taps = resampler.taps(), channels = map.place.size();
    const std::uint64_t blockInput = std::max<std::uint64_t>(8192, 2 * std::uint64_t(taps));
    const std::uint64_t blockOutput = std::max<std::uint64_t>(1, std::min<std::uint64_t>(65536, blockInput * up / down));
    const auto stride = static_cast<std::size_t>((blockOutput * down) / up + 1 + taps);
    std::vector<double> window(stride * map.mixed); // one contiguous block of mixed input per signal
    std::vector<double> signals(map.mixed);
    for (std::uint64_t first = 0; first < target.frames; first += blockOutput) {
        const std::uint64_t last = std::min(target.frames, first + blockOutput) - 1;
        const std::uint64_t firstBase = first * down / up, lastBase = last * down / up;
        const auto needed = static_cast<std::size_t>(lastBase - firstBase) + taps;
        // Window element i is input frame firstBase - reach + i; silence outside the file.
        for (std::uint32_t s = 0; s < map.mixed; ++s) {
            double* row = window.data() + s * stride;
            for (std::size_t i = 0; i < needed; ++i) {
                const std::uint64_t shifted = firstBase + i;
                const bool inside = shifted >= reach && shifted - reach < source.frames;
                row[i] = inside ? scale * Mixed(map, source.samples.data() + static_cast<std::size_t>((shifted - reach) * source.channels), source.channels, s) : 0.0;
            }
        }
        for (std::uint64_t n = first; n <= last; ++n) {
            const std::uint64_t position = n * down;
            const double* coefficients = resampler.row(position % up);
            const auto at = static_cast<std::size_t>(position / up - firstBase);
            for (std::uint32_t s = 0; s < map.mixed; ++s) signals[s] = Dot(coefficients, window.data() + s * stride + at, taps);
            Place(map, signals.data(), n, quantize, target.samples.data() + static_cast<std::size_t>(n) * channels);
        }
    }
}
Error Validate(const Audio& audio, const Limits& limits) {
    if (audio.channels == 0 || audio.channels > std::min(limits.maximumChannels, 64u)) return Error::channel_limit;
    if (audio.sampleRate == 0) return Error::sample_rate_limit;
    if (audio.bitsPerSample < 4 || audio.bitsPerSample > 32) return Error::unsupported_bit_depth;
    if (audio.frames > std::min(limits.maximumTotalSamples, absoluteSampleLimit) / audio.channels) return Error::sample_limit;
    if (audio.samples.size() != audio.frames * audio.channels) return Error::invalid_audio;
    const std::int64_t high = (std::int64_t(1) << (audio.bitsPerSample - 1)) - 1;
    for (const auto sample : audio.samples)
        if (sample > high || sample < -high - 1) return Error::invalid_audio;
    return Error::none;
}
}

std::uint64_t ResampledFrames(std::uint64_t frames, std::uint32_t from, std::uint32_t to) noexcept {
    // Split so that no product exceeds 64 bits for any frame count whose result fits.
    const std::uint64_t whole = frames / from, rest = frames % from;
    return whole * to + (2 * rest * to + from) / (2ull * from);
}

Result Process(const Audio& source, const Settings& settings, const Limits& limits) noexcept {
    Result result;
    const auto fail = [&](Error error) { result = Result{}; result.error = error; return std::move(result); };
    try {
        if (const auto invalid = Validate(source, limits); invalid != Error::none) return fail(invalid);
        const std::uint32_t rate = settings.sampleRate.value_or(source.sampleRate);
        const std::uint32_t channels = settings.channels.value_or(source.channels);
        const std::uint32_t bits = settings.bitDepth.value_or(source.bitsPerSample);
        if (settings.sampleRate && (rate < minimumTargetRate || rate > maximumTargetRate)) return fail(Error::invalid_option);
        if (settings.channels && (channels == 0 || channels > 8)) return fail(Error::invalid_option);
        if (settings.bitDepth && bits != 8 && bits != 16 && bits != 24 && bits != 32) return fail(Error::invalid_option);
        if (rate != source.sampleRate && source.sampleRate > maximumSourceRate) return fail(Error::sample_rate_limit);

        auto& outcome = result.outcome;
        const auto map = MapChannels(source, channels, settings.downmix, outcome);
        if (map.error != Error::none) return fail(map.error);
        const bool resample = rate != source.sampleRate;
        const std::uint64_t frames = resample ? ResampledFrames(source.frames, source.sampleRate, rate) : source.frames;
        if (frames > std::min(limits.maximumTotalSamples, absoluteSampleLimit) / channels) return fail(Error::sample_limit);
        if (frames > freeResultSamples / channels && frames / maximumExpansion > source.frames) return fail(Error::sample_limit);
        if (frames == 0 && source.frames != 0) return fail(Error::audio_too_short);
        outcome.changed = resample || !map.identity || bits != source.bitsPerSample;
        outcome.exact = !resample && map.matrix.empty() && bits >= source.bitsPerSample;
        // Half sums of two channels are whole numbers after widening by at least one bit.
        const bool wholeHalves = !resample && source.channels == 2 && channels == 1 && bits > source.bitsPerSample;
        outcome.dithered = settings.dither == Dither::tpdf && !outcome.exact && !wholeHalves;

        auto& target = result.audio;
        target.sampleRate = rate;
        target.channels = channels;
        target.bitsPerSample = bits;
        target.channelMask = map.mask;
        target.frames = frames;
        if (!outcome.changed) {
            target.samples = source.samples;
            return result;
        }
        target.samples.resize(static_cast<std::size_t>(frames * channels));
        const double scale = std::ldexp(1.0, int(bits) - int(source.bitsPerSample)); // exact
        Quantizer quantize(bits, outcome.dithered);
        if (resample) Resample(source, map, rate, scale, quantize, target);
        else {
            std::vector<double> signals(map.mixed);
            for (std::uint64_t n = 0; n < frames; ++n) {
                const auto* in = source.samples.data() + static_cast<std::size_t>(n * source.channels);
                for (std::uint32_t s = 0; s < map.mixed; ++s) signals[s] = scale * Mixed(map, in, source.channels, s);
                Place(map, signals.data(), n, quantize, target.samples.data() + static_cast<std::size_t>(n * channels));
            }
        }
        outcome.clippedSamples = quantize.clipped();
        return result;
    } catch (const std::bad_alloc&) {
        return fail(Error::allocation_failed);
    } catch (...) { // std::length_error on a size no allocator could serve
        return fail(Error::sample_limit);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_audio: return "invalid_audio";
        case Error::invalid_option: return "invalid_options";
        case Error::channel_limit: return "channel_limit";
        case Error::sample_rate_limit: return "sample_rate_limit";
        case Error::sample_limit: return "sample_limit";
        case Error::unsupported_bit_depth: return "unsupported_bit_depth";
        case Error::unsupported_channel_mapping: return "unsupported_channel_mapping";
        case Error::unsupported_channel_layout: return "unsupported_channel_layout";
        case Error::audio_too_short: return "audio_too_short";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Audio processed.";
        case Error::invalid_audio: return "The audio samples are inconsistent with their declared format.";
        case Error::invalid_option: return "Audio options are sample_rate 8000 to 384000, channels 1 to 8, bit_depth 8, 16, 24 or 32, dither none or tpdf, and downmix normalized or unity.";
        case Error::channel_limit: return "The source channel count is zero or above the limit.";
        case Error::sample_rate_limit: return "The source sample rate cannot be resampled; rates from 1 to 768000 Hz are supported.";
        case Error::sample_limit: return "The processed audio is longer than this conversion admits.";
        case Error::unsupported_bit_depth: return "The source bit depth is outside 4 to 32 bits.";
        case Error::unsupported_channel_mapping: return "This channel change is not supported; stereo to mono, mono to any count, and 5.1 or 7.1 to stereo are.";
        case Error::unsupported_channel_layout: return "The source declares a speaker layout that has no documented mapping to the requested channel count.";
        case Error::audio_too_short: return "The audio is too short to hold one sample at the requested sample rate.";
        case Error::allocation_failed: return "Audio processing ran out of memory.";
    }
    return "Audio processing failed.";
}
} // namespace arken::fmt::audiofx
