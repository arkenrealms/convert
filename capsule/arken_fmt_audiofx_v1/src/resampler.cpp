#include "resampler.hpp"
#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace arken::fmt::audiofx {
namespace {
// Kaiser's formulas: length (A - 7.95) / (2.285 * transition), beta 0.1102 (A - 8.7).
// 125 dB over a transition of 0.0465 cycles needs 175.4 periods of the lower rate.
constexpr double designAttenuationDb = 125.0;
constexpr std::uint64_t halfWidth = 88; // periods of the lower rate on each side
constexpr double beta = 0.1102 * (designAttenuationDb - 8.7);
constexpr double cutoff = (passbandEdge + stopbandEdge) / 2; // cycles per period of the lower rate
// Rows kept for ratios whose phase count is too large to tabulate. 1024 rows per period of
// the lower rate with cubic interpolation leave an error near 1e-12 of full scale.
constexpr std::uint64_t gridDensity = 1024;
constexpr std::uint64_t maximumBankValues = 1024 * 1024; // 8 MiB

double BesselI0(double x) {
    const double quarter = x * x / 4;
    double term = 1, sum = 1;
    for (int k = 1; k < 100; ++k) {
        term *= quarter / (double(k) * k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}
double Prototype(double periods) { // not normalized; the row sum is
    const double ratio = periods / double(halfWidth);
    if (ratio >= 1) return 0;
    const double angle = 2 * std::numbers::pi * cutoff * periods;
    const double sinc = angle < 1e-9 ? 1.0 : std::sin(angle) / angle;
    return sinc * BesselI0(beta * std::sqrt(1 - ratio * ratio));
}
}

Resampler::Resampler(std::uint32_t from, std::uint32_t to) {
    const std::uint32_t common = std::gcd(from, to);
    up_ = to / common;
    down_ = from / common;
    const std::uint64_t slower = std::max(up_, down_); // one period of the lower rate = slower/up_ input frames
    reach_ = (halfWidth * slower + up_ - 1) / up_ + 1;
    taps_ = static_cast<std::size_t>(2 * reach_ + 2);
    exactBank_ = up_ <= maximumBankValues / taps_;
    if (exactBank_) {
        bank_.resize(static_cast<std::size_t>(up_) * taps_);
        ready_.resize(static_cast<std::size_t>(up_));
    } else {
        gridSteps_ = (gridDensity * up_ + slower - 1) / slower;
        bank_.resize(static_cast<std::size_t>(gridSteps_ + 3) * taps_);
        for (std::uint64_t i = 0; i < gridSteps_ + 3; ++i)
            evaluate(i, gridSteps_, -1, bank_.data() + static_cast<std::size_t>(i) * taps_);
        scratch_.resize(taps_);
    }
}

// Fills the row for the fractional position (numerator + shift) / denominator.
void Resampler::evaluate(std::uint64_t numerator, std::uint64_t denominator, std::int64_t shift, double* out) const {
    const auto position = static_cast<std::int64_t>(numerator) + shift;
    const auto unit = static_cast<std::int64_t>(denominator);
    const double periodsPerFrame = double(up_) / double(std::max(up_, down_));
    double sum = 0;
    for (std::size_t j = 0; j < taps_; ++j) {
        const std::int64_t frame = static_cast<std::int64_t>(j) - static_cast<std::int64_t>(reach_);
        const std::int64_t distance = frame * unit - position;
        out[j] = Prototype(double(distance < 0 ? -distance : distance) / double(unit) * periodsPerFrame);
        sum += out[j];
    }
    for (std::size_t j = 0; j < taps_; ++j) out[j] /= sum;
}

const double* Resampler::row(std::uint64_t phase) {
    if (exactBank_) {
        const auto index = static_cast<std::size_t>(phase);
        double* values = bank_.data() + index * taps_;
        if (!ready_[index]) {
            evaluate(phase, up_, 0, values);
            ready_[index] = 1;
        }
        return values;
    }
    // Cubic Lagrange interpolation between rows cell-1 .. cell+2 (stored from row -1).
    const std::uint64_t scaled = phase * gridSteps_;
    const double t = double(scaled % up_) / double(up_);
    const double* r0 = bank_.data() + static_cast<std::size_t>(scaled / up_) * taps_;
    const double* r1 = r0 + taps_;
    const double* r2 = r1 + taps_;
    const double* r3 = r2 + taps_;
    const double w0 = -t * (t - 1) * (t - 2) / 6, w1 = (t + 1) * (t - 1) * (t - 2) / 2;
    const double w2 = -(t + 1) * t * (t - 2) / 2, w3 = (t + 1) * t * (t - 1) / 6;
    double* out = scratch_.data();
    for (std::size_t j = 0; j < taps_; ++j) out[j] = w0 * r0[j] + w1 * r1[j] + w2 * r2[j] + w3 * r3[j];
    return out;
}
} // namespace arken::fmt::audiofx
