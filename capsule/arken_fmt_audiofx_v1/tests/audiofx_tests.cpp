#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include "arken_fmt_au_v1/au.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <string>

namespace {
namespace fx = arken::fmt::audiofx;
namespace registry = arken::file_conversion::v1::registry;
using arken::audio::v1::Audio;
constexpr double pi = std::numbers::pi;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
struct Random { // splitmix64
    std::uint64_t state;
    std::uint64_t operator()() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
};
Audio Make(std::uint32_t rate, std::uint32_t channels, std::uint32_t bits, std::vector<std::int32_t> samples) {
    Audio audio;
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = bits;
    audio.frames = samples.size() / channels; audio.samples = std::move(samples);
    return audio;
}
Audio Noise(std::uint32_t rate, std::uint32_t channels, std::uint32_t bits, std::uint64_t frames, std::uint64_t seed = 1) {
    Random random{seed};
    std::vector<std::int32_t> samples(static_cast<std::size_t>(frames * channels));
    const std::int64_t low = -(std::int64_t(1) << (bits - 1));
    for (auto& s : samples) s = static_cast<std::int32_t>(low + static_cast<std::int64_t>(random() >> (64 - bits)));
    return Make(rate, channels, bits, std::move(samples));
}
fx::Settings Rate(std::uint32_t rate) { fx::Settings s; s.sampleRate = rate; return s; }
fx::Settings Channels(std::uint32_t channels) { fx::Settings s; s.channels = channels; return s; }
fx::Settings Bits(std::uint32_t bits, fx::Dither dither = fx::Dither::none) { fx::Settings s; s.bitDepth = bits; s.dither = dither; return s; }
fx::Result Run(const Audio& audio, const fx::Settings& settings, const fx::Limits& limits = {}) {
    auto result = fx::Process(audio, settings, limits);
    Check(bool(result), "processing failed: " + std::string(fx::ErrorCode(result.error)));
    Check(result.audio.samples.size() == result.audio.frames * result.audio.channels, "inconsistent result size");
    return result;
}
double Db(double ratio) { return 20 * std::log10(std::max(ratio, 1e-15)); }

void FrameCounts() {
    const std::uint32_t rates[] = {1, 7999, 8000, 11025, 22050, 44100, 44101, 48000, 96000, 384000, 767999, 768000};
    for (const auto from : rates)
        for (const std::uint32_t to : {8000u, 11025u, 44100u, 47999u, 48000u, 384000u})
            for (const std::uint64_t frames : {0ull, 1ull, 2ull, 47ull, 95ull, 96ull, 97ull, 1000ull}) {
                const std::uint64_t expected = (2 * frames * to + from) / (2ull * from);
                Check(fx::ResampledFrames(frames, from, to) == expected, "frame count formula");
                if (expected > 20000) continue;
                const auto result = fx::Process(Make(from, 1, 16, std::vector<std::int32_t>(static_cast<std::size_t>(frames), 100)), Rate(to));
                if (frames && !expected) Check(result.error == fx::Error::audio_too_short, "vanishing audio accepted");
                else Check(bool(result) && result.audio.frames == expected && result.audio.sampleRate == to, "resampled length");
            }
    Check(fx::ResampledFrames(1ull << 40, 1, 384000) == (1ull << 40) * 384000, "large frame count");
}
void IdentityAndDepth() {
    for (const std::uint32_t bits : {4u, 8u, 12u, 16u, 20u, 24u, 32u}) {
        auto audio = Noise(44100, 2, bits, 300);
        audio.channelMask = 0x30;
        fx::Settings same;
        same.sampleRate = 44100; same.channels = 2; same.dither = fx::Dither::tpdf;
        if (bits % 8 == 0) same.bitDepth = bits;
        const auto identity = Run(audio, same);
        Check(!identity.outcome.changed && identity.outcome.exact && !identity.outcome.dithered && identity.audio.samples == audio.samples
            && identity.audio.channelMask == audio.channelMask && identity.audio.bitsPerSample == bits, "identity changed audio");
        for (const std::uint32_t target : {8u, 16u, 24u, 32u}) {
            const auto converted = Run(audio, Bits(target));
            const std::int64_t high = (std::int64_t(1) << (target - 1)) - 1;
            std::uint64_t clipped = 0;
            Check(converted.outcome.exact == (target >= bits), "exactness flag");
            for (std::size_t i = 0; i < audio.samples.size(); ++i) {
                std::int64_t expected = 0;
                if (target >= bits) expected = std::int64_t(audio.samples[i]) * (std::int64_t(1) << (target - bits));
                else { // independent integer round half to even
                    const std::int64_t unit = std::int64_t(1) << (bits - target);
                    const std::int64_t down = audio.samples[i] >> (bits - target), rest = audio.samples[i] - down * unit;
                    expected = down + (2 * rest > unit || (2 * rest == unit && (down & 1)) ? 1 : 0);
                    if (expected > high) { expected = high; ++clipped; }
                }
                Check(converted.audio.samples[i] == expected, "bit depth value");
            }
            Check(converted.outcome.clippedSamples == clipped, "clip count");
            if (target > bits && bits % 8 == 0) Check(Run(converted.audio, Bits(bits)).audio.samples == audio.samples, "widening is not reversible");
        }
    }
    // Ties and saturation, 16 to 8 bits.
    const auto ties = Run(Make(8000, 1, 16, {128, 384, -128, -384, 127, 129, 32767, 32640, 32639, -32768}), Bits(8));
    Check(ties.audio.samples == std::vector<std::int32_t>({0, 2, 0, -2, 0, 1, 127, 127, 127, -128}) && ties.outcome.clippedSamples == 2, "rounding ties");
}
void Matrices() {
    // Mono to N: front left/right only.
    const std::uint32_t masks[9] = {0, 0, 0, 0x7, 0x33, 0x37, 0x3f, 0x70f, 0x63f};
    for (std::uint32_t n = 2; n <= 8; ++n) {
        const auto mono = Noise(48000, 1, 24, 50);
        const auto wide = Run(mono, Channels(n));
        Check(wide.outcome.exact && wide.audio.channelMask == (n > 2 ? std::optional<std::uint32_t>(masks[n]) : std::nullopt), "mono layout");
        for (std::size_t f = 0; f < 50; ++f)
            for (std::uint32_t c = 0; c < n; ++c) Check(wide.audio.samples[f * n + c] == (c < 2 ? mono.samples[f] : 0), "mono duplication");
        if (n == 2) Check(Run(wide.audio, Channels(1)).audio.samples == mono.samples, "mono to stereo to mono");
    }
    Check(Run(Make(8000, 2, 16, {100, 50, 1, 2, 3, 2, 32767, 32767, -32768, -32768, 32767, -32768}), Channels(1)).audio.samples
        == std::vector<std::int32_t>({75, 2, 2, 32767, -32768, 0}), "stereo to mono");
    // One channel at a time through the surround matrices, 32-bit so that coefficients show to 1e-9.
    const double h = std::sqrt(0.5);
    for (const std::uint32_t n : {6u, 8u}) {
        const std::uint32_t surrounds = (n - 4) / 2;
        for (const auto mode : {fx::Downmix::normalized, fx::Downmix::unity})
            for (const std::optional<std::uint32_t> mask : {std::optional<std::uint32_t>{}, std::optional<std::uint32_t>{0u},
                     std::optional<std::uint32_t>{n == 6 ? 0x3fu : 0x63fu}, std::optional<std::uint32_t>{n == 6 ? 0x60fu : 0x63fu}}) {
                std::vector<std::int32_t> samples(std::size_t(n) * n, 0);
                constexpr std::int32_t level = 1 << 30;
                for (std::uint32_t c = 0; c < n; ++c) samples[std::size_t(c) * n + c] = level;
                auto audio = Make(48000, n, 32, samples);
                audio.channelMask = mask;
                auto settings = Channels(2);
                settings.downmix = mode;
                const auto mixed = Run(audio, settings);
                const double gain = mode == fx::Downmix::unity ? 1.0 : 1 / (1 + h * (1 + surrounds));
                Check(mixed.outcome.lfeDropped && mixed.outcome.layoutAssumed == (mask.value_or(0) == 0) && !mixed.audio.channelMask, "downmix outcome");
                Check(std::abs(mixed.outcome.mixGain - gain) < 1e-15, "downmix gain");
                for (std::uint32_t c = 0; c < n; ++c)
                    for (std::uint32_t side = 0; side < 2; ++side) {
                        const double coefficient = c < 2 ? (c == side ? 1.0 : 0.0) : c == 2 ? h : c == 3 ? 0.0 : (c % 2 == side ? h : 0.0);
                        Check(std::abs(mixed.audio.samples[std::size_t(c) * 2 + side] - coefficient * gain * level) <= 0.51, "downmix coefficient");
                    }
                // Every speaker at full scale: normalized never clips, unity saturates both sides.
                audio.samples.assign(n, std::numeric_limits<std::int32_t>::min());
                audio.frames = 1;
                const auto loud = Run(audio, settings);
                Check(loud.outcome.clippedSamples == (mode == fx::Downmix::unity ? 2u : 0u)
                    && loud.audio.samples[0] == std::numeric_limits<std::int32_t>::min(), "downmix saturation");
            }
    }
    const auto rejected = [](std::uint32_t from, std::uint32_t to, std::optional<std::uint32_t> mask, fx::Error error) {
        auto audio = Noise(48000, from, 16, 8);
        audio.channelMask = mask;
        const auto result = fx::Process(audio, Channels(to));
        Check(result.error == error && result.audio.samples.empty(), "channel mapping rejection");
    };
    for (std::uint32_t from = 2; from <= 10; ++from)
        for (std::uint32_t to = 1; to <= 8; ++to)
            if (from != to && !(from == 2 && to == 1) && !((from == 6 || from == 8) && to == 2))
                rejected(from, to, {}, fx::Error::unsupported_channel_mapping);
    rejected(8, 2, 0xffu, fx::Error::unsupported_channel_layout); // 7.1 wide
    rejected(6, 2, 0x13fu, fx::Error::unsupported_channel_layout);
    rejected(2, 1, 0xcu, fx::Error::unsupported_channel_layout); // centre + LFE
    for (const std::uint32_t mask : {0x0u, 0x3u, 0x30u, 0xc0u, 0x600u}) {
        auto audio = Noise(48000, 2, 16, 8);
        audio.channelMask = mask;
        Check(Run(audio, Channels(1)).audio.channels == 1, "stereo pair rejected");
    }
}
void DitherStatistics() {
    // A constant a quarter step above zero vanishes undithered and survives, on average, dithered.
    const std::size_t frames = 200000;
    const auto constant = Make(48000, 2, 24, std::vector<std::int32_t>(frames * 2, 64));
    Check(Run(constant, Bits(16)).audio.samples == std::vector<std::int32_t>(frames * 2, 0), "undithered rounding");
    const auto dithered = Run(constant, Bits(16, fx::Dither::tpdf));
    Check(dithered.outcome.dithered, "dither flag");
    double mean[2] = {0, 0}, square = 0, cross = 0, lag = 0;
    for (std::size_t f = 0; f < frames; ++f) {
        const double l = dithered.audio.samples[2 * f] - 0.25, r = dithered.audio.samples[2 * f + 1] - 0.25;
        Check(std::abs(l) <= 1.75 && std::abs(r) <= 1.75, "dither amplitude");
        mean[0] += l; mean[1] += r; square += l * l; cross += l * r;
        if (f) lag += l * (dithered.audio.samples[2 * f - 2] - 0.25);
    }
    const double n = double(frames);
    Check(std::abs(mean[0] / n) < 0.006 && std::abs(mean[1] / n) < 0.006, "dither mean"); // sigma 0.5 / sqrt(n) = 0.0011
    Check(std::abs(square / n - 0.25) < 0.005, "TPDF total error power is a quarter step squared"); // 1/6 + 1/12
    Check(std::abs(cross / n) < 0.004 && std::abs(lag / n) < 0.004, "dither is correlated");
    Check(Run(constant, Bits(16, fx::Dither::tpdf)).audio.samples == dithered.audio.samples, "dither is not deterministic");
    // Golden values pin the generator.
    const std::vector<std::int32_t> head(dithered.audio.samples.begin(), dithered.audio.samples.begin() + 16);
    std::string text;
    for (const auto v : head) text += std::to_string(v) + ",";
    Check(text == "1,1,0,0,-1,1,1,0,1,0,0,0,0,0,1,0,", "dither sequence changed: " + text);
    Check(!Run(Noise(8000, 1, 16, 10), Bits(24, fx::Dither::tpdf)).outcome.dithered, "exact widening dithered");
    // Averaging two channels into a wider depth needs no rounding, hence no dither.
    const auto stereo = Noise(8000, 2, 16, 100);
    auto average = Bits(24, fx::Dither::tpdf);
    average.channels = 1;
    const auto averaged = Run(stereo, average);
    Check(!averaged.outcome.dithered && !averaged.outcome.exact, "exact average dithered");
    for (std::size_t f = 0; f < 100; ++f) Check(averaged.audio.samples[f] == (stereo.samples[2 * f] + stereo.samples[2 * f + 1]) * 128, "average value");
    average.bitDepth = 16;
    Check(Run(stereo, average).outcome.dithered, "rounded average not dithered");
}

// Response of an impulse resampled upwards: the output samples the continuous kernel.
void ImpulseResponse(std::uint32_t from, std::uint32_t to) {
    const std::uint64_t at = 200;
    std::vector<std::int32_t> samples(401, 0);
    const double level = 1 << 30;
    samples[at] = 1 << 30;
    const auto out = Run(Make(from, 1, 32, samples), Rate(to)).audio;
    const double step = double(to) / from;
    const auto peak = std::max_element(out.samples.begin(), out.samples.end()) - out.samples.begin();
    Check(std::abs(double(peak) - double(at) * step) <= 1, "impulse is not aligned");
    const std::uint64_t common = std::gcd(from, to);
    if (common * (to / common) == to && from == common) { // integer ratio: samples coincide, kernel is symmetric
        const auto centre = static_cast<std::size_t>(at * (to / from));
        Check(static_cast<std::size_t>(peak) == centre, "impulse peak");
        for (std::size_t d = 1; d < centre; ++d) Check(std::abs(double(out.samples[centre + d]) - out.samples[centre - d]) <= 1, "kernel asymmetry");
    }
    std::size_t begin = 0, end = out.samples.size();
    while (begin < end && out.samples[begin] == 0) ++begin;
    while (end > begin && out.samples[end - 1] == 0) --end;
    Check(double(end - begin) <= 2 * 89 * step + 4, "impulse response is longer than documented");
    const auto gain = [&](double frequency) { // cycles per source sample; phase must be linear about the impulse
        const double w = 2 * pi * frequency / step;
        const std::complex<double> turn = std::polar(1.0, -w);
        std::complex<double> sum = 0, z = 0;
        for (std::size_t i = begin; i < end; ++i) {
            if ((i - begin) % 256 == 0) z = std::polar(1.0, -w * (double(i) - double(at) * step));
            sum += double(out.samples[i]) * z;
            z *= turn;
        }
        return sum / (level * step);
    };
    double ripple = 0, stop = 0;
    for (int i = 0; i <= 300; ++i) {
        const auto g = gain(fx::passbandEdge * i / 300);
        ripple = std::max(ripple, std::abs(Db(std::abs(g))));
        Check(std::abs(g.imag()) < 1e-5, "phase is not zero");
    }
    for (int i = 0; i <= 400; ++i) stop = std::max(stop, std::abs(gain(fx::stopbandEdge + 0.5 * i / 400)));
    for (int i = 0; i <= 400; ++i) stop = std::max(stop, std::abs(gain(1.0 + (step / 2 - 1.0) * i / 400)));
    std::printf("impulse %u -> %u: ripple %.7f dB, stopband %.1f dB, -6 dB point %.2f dB\n", from, to, ripple, Db(stop),
        Db(std::abs(gain((fx::passbandEdge + fx::stopbandEdge) / 2))));
    Check(ripple <= fx::passbandRippleDb, "passband ripple");
    Check(Db(stop) <= -fx::stopbandAttenuationDb, "stopband attenuation");
}
std::vector<std::int32_t> Tone(double frequency, double amplitude, std::size_t frames) {
    std::vector<std::int32_t> samples(frames);
    for (std::size_t i = 0; i < frames; ++i) samples[i] = static_cast<std::int32_t>(std::lround(amplitude * std::sin(2 * pi * std::fmod(frequency * double(i), 1.0) + 0.3)));
    return samples;
}
// Stepped sine sweep: gain and phase of the fundamental, and everything that is not the fundamental.
void Sweep(std::uint32_t from, std::uint32_t to) {
    const double r = std::min(from, to), amplitude = 2.0e9;
    // Long enough for 300 periods of the lower rate clear of both edges.
    const auto frames = static_cast<std::size_t>(std::ceil(600.0 * from / r));
    double ripple = 0, spurious = 0, alias = 0;
    for (int i = 1; i <= 24; ++i) {
        const double hz = fx::passbandEdge * r * i / 24;
        const auto out = Run(Make(from, 1, 32, Tone(hz / from, amplitude, frames)), Rate(to)).audio;
        const std::size_t margin = static_cast<std::size_t>(95.0 * to / r), last = out.samples.size() - margin;
        double ss = 0, cc = 0, sc = 0, ys = 0, yc = 0;
        for (std::size_t n = margin; n < last; ++n) {
            const double w = 2 * pi * std::fmod(hz / to * double(n), 1.0) + 0.3, s = std::sin(w), c = std::cos(w), y = out.samples[n];
            ss += s * s; cc += c * c; sc += s * c; ys += y * s; yc += y * c;
        }
        const double det = ss * cc - sc * sc, a = (ys * cc - yc * sc) / det, b = (yc * ss - ys * sc) / det;
        double residual = 0;
        for (std::size_t n = margin; n < last; ++n) {
            const double w = 2 * pi * std::fmod(hz / to * double(n), 1.0) + 0.3, e = out.samples[n] - a * std::sin(w) - b * std::cos(w);
            residual += e * e;
        }
        ripple = std::max(ripple, std::abs(Db(std::hypot(a, b) / amplitude)));
        spurious = std::max(spurious, std::sqrt(2 * residual / double(last - margin)) / amplitude);
        Check(std::abs(b / amplitude) < 2e-5, "tone is not aligned with the source");
    }
    if (to < from)
        for (int i = 0; i <= 40; ++i) { // every tone here would alias
            const double hz = 0.5 * to + (0.5 * from - 0.5 * to) * i / 40;
            const auto out = Run(Make(from, 1, 32, Tone(hz / from, amplitude, frames)), Rate(to)).audio;
            const std::size_t margin = 95;
            double power = 0;
            for (std::size_t n = margin; n < out.samples.size() - margin; ++n) power += double(out.samples[n]) * out.samples[n];
            alias = std::max(alias, std::sqrt(2 * power / double(out.samples.size() - 2 * margin)) / amplitude);
        }
    std::printf("sweep %u -> %u: ripple %.7f dB, spurious %.1f dB, alias %.1f dB\n", from, to, ripple, Db(spurious), to < from ? Db(alias) : -999.0);
    Check(ripple <= fx::passbandRippleDb, "tone gain");
    Check(Db(spurious) <= -fx::stopbandAttenuationDb, "images or aliases of a passband tone");
    Check(Db(alias) <= -fx::stopbandAttenuationDb, "alias rejection");
}
void ResamplerDetails() {
    // DC is exact away from the edges, in both coefficient modes.
    for (const auto& [from, to] : {std::pair{44100u, 48000u}, {48000u, 44100u}, {44100u, 44101u}, {768000u, 8000u}, {8000u, 383999u}}) {
        const auto frames = static_cast<std::size_t>(300ull * from / std::min(from, to));
        const auto out = Run(Make(from, 1, 16, std::vector<std::int32_t>(frames, 12345)), Rate(to)).audio;
        const std::size_t margin = static_cast<std::size_t>(95ull * to / std::min(from, to));
        for (std::size_t n = margin; n < out.samples.size() - margin; ++n) Check(out.samples[n] == 12345, "DC gain");
    }
    // Channels are independent: each channel of a multichannel file equals its mono conversion.
    const auto wide = Noise(44100, 3, 16, 30000);
    for (const std::uint32_t to : {48000u, 16000u, 44099u}) {
        const auto all = Run(wide, Rate(to));
        Check(all.audio.channelMask == wide.channelMask && all.outcome.clippedSamples > 0, "full-scale noise must saturate");
        std::uint64_t clipped = 0;
        for (std::uint32_t c = 0; c < 3; ++c) {
            std::vector<std::int32_t> one;
            for (std::size_t f = 0; f < wide.frames; ++f) one.push_back(wide.samples[f * 3 + c]);
            const auto mono = Run(Make(44100, 1, 16, one), Rate(to));
            clipped += mono.outcome.clippedSamples;
            for (std::size_t f = 0; f < mono.audio.frames; ++f) Check(mono.audio.samples[f] == all.audio.samples[f * 3 + c], "channel leakage or block seam");
        }
        Check(clipped == all.outcome.clippedSamples, "clip count per channel");
        Check(Run(wide, Rate(to)).audio.samples == all.audio.samples, "resampling is not deterministic");
    }
    // Block boundaries leave no seam: a shift by whole periods of the ratio shifts the output exactly.
    const auto base = Noise(48000, 1, 24, 40000);
    auto shifted = base;
    shifted.samples.insert(shifted.samples.begin(), 1600, 0);
    shifted.frames += 1600;
    const auto a = Run(base, Rate(44100)).audio, b = Run(shifted, Rate(44100)).audio;
    for (std::size_t n = 0; n < a.samples.size(); ++n) Check(a.samples[n] == b.samples[n + 1470], "block seam");
    // Combined steps: mono to 5.1, resampled, 24 to 16 bits with dither.
    fx::Settings all;
    all.sampleRate = 44100; all.channels = 6; all.bitDepth = 16; all.dither = fx::Dither::tpdf;
    const auto mixed = Run(base, all);
    Check(mixed.audio.channels == 6 && mixed.audio.bitsPerSample == 16 && mixed.audio.channelMask == 0x3fu && mixed.outcome.dithered, "combined settings");
    for (std::size_t f = 0; f < mixed.audio.frames; ++f) {
        const auto* s = mixed.audio.samples.data() + f * 6;
        Check(!s[2] && !s[3] && !s[4] && !s[5] && std::abs(s[0] - s[1]) <= 3, "combined channels");
        Check(std::abs(s[0] - a.samples[f] / 256.0) <= 1.5 || a.samples[f] == 8388607, "combined value");
    }
    // Empty audio stays empty.
    Check(Run(Make(44100, 2, 16, {}), Rate(48000)).audio.frames == 0, "empty audio");
}
void Rejections() {
    const auto audio = Noise(44100, 2, 16, 100);
    const auto fails = [](const Audio& value, const fx::Settings& settings, fx::Error error, const fx::Limits& limits = {}) {
        const auto result = fx::Process(value, settings, limits);
        Check(result.error == error && result.audio.samples.empty() && !result.audio.frames, "expected " + std::string(fx::ErrorCode(error)));
    };
    fails(audio, Rate(7999), fx::Error::invalid_option);
    fails(audio, Rate(384001), fx::Error::invalid_option);
    fails(audio, Rate(0), fx::Error::invalid_option);
    fails(audio, Channels(0), fx::Error::invalid_option);
    fails(audio, Channels(9), fx::Error::invalid_option);
    fails(audio, Bits(12), fx::Error::invalid_option);
    auto bad = audio; bad.samples[5] = 32768;
    fails(bad, Bits(8), fx::Error::invalid_audio);
    bad = audio; bad.samples.pop_back();
    fails(bad, Bits(8), fx::Error::invalid_audio);
    bad = audio; bad.frames = ~std::uint64_t(0);
    fails(bad, Bits(8), fx::Error::sample_limit);
    bad = audio; bad.channels = 0;
    fails(bad, Bits(8), fx::Error::channel_limit);
    bad = audio; bad.channels = 65;
    fails(bad, Bits(8), fx::Error::channel_limit);
    bad = audio; bad.bitsPerSample = 33;
    fails(bad, Bits(8), fx::Error::unsupported_bit_depth);
    bad = audio; bad.bitsPerSample = 3;
    fails(bad, Bits(8), fx::Error::unsupported_bit_depth);
    bad = audio; bad.sampleRate = 0;
    fails(bad, Bits(8), fx::Error::sample_rate_limit);
    bad = audio; bad.sampleRate = 768001;
    fails(bad, Rate(48000), fx::Error::sample_rate_limit);
    Check(Run(bad, Bits(8)).audio.sampleRate == 768001, "depth change must not care about the rate");
    fx::Limits limits;
    limits.maximumTotalSamples = 200;
    Check(bool(fx::Process(audio, Bits(8), limits)), "exact source limit refused");
    limits.maximumTotalSamples = 199;
    fails(audio, Bits(8), fx::Error::sample_limit, limits);
    limits.maximumTotalSamples = 400;
    Check(bool(fx::Process(audio, Rate(88200), limits)), "exact result limit refused");
    limits.maximumTotalSamples = 399;
    fails(audio, Rate(88200), fx::Error::sample_limit, limits);
    // A one-hertz source would expand 384000 times: refused by the limit before allocation.
    fails(Make(1, 1, 8, std::vector<std::int32_t>(1000, 1)), Rate(384000), fx::Error::sample_limit);
    // Large results are also bounded relative to the source, whatever the sample limit admits.
    fails(Make(1, 1, 16, std::vector<std::int32_t>(130, 77)), Rate(384000), fx::Error::sample_limit);
    limits.maximumTotalSamples = 1ull << 40;
    fails(Make(3999, 1, 8, std::vector<std::int32_t>(44000, 1)), Rate(384000), fx::Error::sample_limit, limits);
    Check(Run(Make(4000, 1, 8, std::vector<std::int32_t>(44000, 1)), Rate(384000), limits).audio.frames == 44000 * 96, "documented expansion refused");
    Check(Run(Make(1, 1, 16, std::vector<std::int32_t>(10, 77)), Rate(384000)).audio.frames == 3840000, "small expansion refused");
    for (std::uint32_t e = 0; e <= static_cast<std::uint32_t>(fx::Error::allocation_failed); ++e)
        Check(fx::ErrorCode(static_cast<fx::Error>(e)) != "unknown" && !fx::ErrorMessage(static_cast<fx::Error>(e)).empty(), "error text");
    // Many-channel sources keep their channels through rate and depth changes.
    fx::Settings both = Rate(48000);
    both.bitDepth = 24;
    Check(Run(Noise(44100, 64, 16, 200), both).audio.channels == 64, "64-channel source");
}
void RandomSettings() {
    Random random{77};
    unsigned accepted = 0, refused = 0;
    for (int i = 0; i < 1500; ++i) {
        const std::uint32_t rate = random() % 3 ? static_cast<std::uint32_t>(1 + random() % 768000) : (random() % 2 ? 44100 : 48000);
        auto audio = Noise(rate, static_cast<std::uint32_t>(1 + random() % 9), static_cast<std::uint32_t>(4 + random() % 29), random() % 200, random());
        if (random() % 4 == 0) audio.channelMask = static_cast<std::uint32_t>(random());
        fx::Settings settings;
        if (random() % 2) settings.sampleRate = random() % 2 ? 48000 : static_cast<std::uint32_t>(7990 + random() % 376020);
        if (random() % 2) settings.channels = static_cast<std::uint32_t>(random() % 10);
        if (random() % 2) settings.bitDepth = static_cast<std::uint32_t>(random() % 5 * 8);
        if (random() % 2) settings.dither = fx::Dither::tpdf;
        if (random() % 2) settings.downmix = fx::Downmix::unity;
        fx::Limits limits;
        limits.maximumTotalSamples = 40000;
        const auto result = fx::Process(audio, settings, limits);
        if (!result) { ++refused; Check(result.audio.samples.empty(), "partial failure"); continue; }
        ++accepted;
        const auto& out = result.audio;
        const std::int64_t high = (std::int64_t(1) << (out.bitsPerSample - 1)) - 1;
        Check(out.samples.size() == out.frames * out.channels && out.samples.size() <= 40000, "result size");
        Check(std::all_of(out.samples.begin(), out.samples.end(), [&](std::int32_t s) { return s <= high && s >= -high - 1; }), "result range");
        Check(fx::Process(audio, settings, limits).audio.samples == out.samples, "not deterministic");
    }
    std::printf("random settings: %u accepted, %u typed failures\n", accepted, refused);
    Check(accepted > 200 && refused > 200, "sweep is one-sided");
}
std::string Value(const registry::Report& report, const std::string& name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "(absent)";
}
void Registry() {
    registry::Registry formats;
    arken_fmt_audiofx_register(formats);
    Check(formats.formats().empty() && formats.samples().empty() && formats.filters().size() == 1, "the capsule registers only a filter");
    arken_fmt_au_register(formats);
    const auto run = [&](const std::vector<std::byte>& bytes, std::initializer_list<std::pair<const char*, const char*>> values, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert("au", "au", bytes, options, limits);
    };
    for (const auto& sample : formats.samples()) {
        const auto plain = run(sample.bytes, {});
        Check(plain && plain.route == "decode:audio:encode" && !plain.lossy, "filter ran without options");
        const auto converted = run(sample.bytes, {{"sample_rate", "48000"}, {"channels", "2"}, {"bit_depth", "24"}, {"dither", "tpdf"}});
        Check(converted && converted.route == "decode:audio:filter:encode" && converted.lossy, "sample route");
        const auto decoded = arken::fmt::au::Decode(converted.bytes);
        Check(decoded && decoded.audio.frames == 24 && decoded.audio.channels == 2 && decoded.audio.bitsPerSample == 24 && decoded.audio.sampleRate == 48000, "sample result");
        const auto& r = converted.report;
        Check(Value(r, "resampled_from") == "8000" && Value(r, "resampled_to") == "48000" && Value(r, "channels_from") == "1" && Value(r, "channels_to") == "2"
            && Value(r, "bit_depth_from") == "16" && Value(r, "bit_depth_to") == "24" && Value(r, "dither") == "tpdf"
            && Value(r, "resampler_passband_hz") == "3628" && Value(r, "audio_processing_exact") == "false" && Value(r, "clipped_samples") != "(absent)", "report");
        const auto same = run(sample.bytes, {{"dither", "tpdf"}, {"bit_depth", "16"}});
        Check(same && same.bytes == plain.bytes && Value(same.report, "dither") == "not_needed" && Value(same.report, "audio_processing_exact") == "true"
            && Value(same.report, "clipped_samples") == "0", "identity route");
    }
    const auto surround = arken::fmt::au::Encode(Noise(44100, 6, 16, 500)).bytes;
    const auto mixed = run(surround, {{"channels", "2"}, {"downmix", "unity"}});
    Check(mixed && Value(mixed.report, "channel_layout_assumed") == "5.1" && Value(mixed.report, "lfe_channel_dropped") == "true"
        && Value(mixed.report, "downmix") == "unity" && std::stoul(Value(mixed.report, "clipped_samples")) > 0, "downmix report");
    Check(run(surround, {{"channels", "1"}}).failure->code == "unsupported_channel_mapping", "5.1 to mono");
    const std::pair<const char*, const char*> invalid[] = {{"sample_rate", "7999"}, {"sample_rate", "384001"}, {"sample_rate", "44100.5"}, {"sample_rate", ""},
        {"sample_rate", "-48000"}, {"channels", "0"}, {"channels", "9"}, {"bit_depth", "12"}, {"bit_depth", "16 "}, {"dither", "yes"}, {"downmix", "1"}};
    for (const auto& option : invalid) Check(run(surround, {option}).failure->code == "invalid_options", "invalid option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 500 * 6 * 4;
    Check(bool(run(surround, {{"bit_depth", "24"}}, limits)), "model limit boundary");
    Check(run(surround, {{"sample_rate", "44200"}}, limits).failure->code == "sample_limit", "model limit ignored");
    // Truncated and mutated sources through the filter: a typed failure or a valid file.
    unsigned accepted = 0, refused = 0;
    const auto source = arken::fmt::au::Encode(Noise(44100, 2, 16, 64)).bytes;
    const auto probe = [&](const std::vector<std::byte>& bytes) {
        registry::Limits small;
        small.maximumModelBytes = 1 << 18;
        const auto result = run(bytes, {{"sample_rate", "48000"}, {"bit_depth", "8"}, {"dither", "tpdf"}}, small);
        if (result) { ++accepted; Check(bool(arken::fmt::au::Decode(result.bytes)), "invalid output"); }
        else { ++refused; Check(!result.failure->code.empty() && result.bytes.empty(), "untyped failure"); }
    };
    for (std::size_t cut = 0; cut < source.size(); ++cut) probe({source.begin(), source.begin() + static_cast<std::ptrdiff_t>(cut)});
    Random random{5};
    for (int i = 0; i < 2000; ++i) {
        auto mutated = source;
        for (std::uint64_t k = 0; k <= random() % 3; ++k) mutated[random() % (random() % 2 ? 24 : mutated.size())] = std::byte(random() & 0xff);
        probe(mutated);
    }
    std::printf("truncation and mutation: %u accepted, %u typed failures\n", accepted, refused);
    Check(accepted > 100 && refused > 100, "mutation sweep is one-sided");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(fx::revision).c_str()); return 0; }
    try {
        FrameCounts(); IdentityAndDepth(); Matrices(); DitherStatistics();
        ImpulseResponse(8000, 384000); ImpulseResponse(48000, 192000); ImpulseResponse(44100, 384000); ImpulseResponse(8000, 383999);
        for (const auto& [from, to] : {std::pair{44100u, 48000u}, {48000u, 44100u}, {96000u, 44100u}, {192000u, 48000u}, {44100u, 8000u}, {8000u, 44100u},
                 {44100u, 44101u}, {48000u, 47999u}, {88200u, 47999u}, {22050u, 384000u}, {384000u, 8000u}, {768000u, 8000u}})
            Sweep(from, to);
        ResamplerDetails(); Rejections(); RandomSettings(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Audio filter checks passed: %u\n", checks);
    return 0;
}
