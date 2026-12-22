#pragma once
#include <cstdint>
#include <vector>

namespace arken::fmt::audiofx {
// Coefficient source for exact rational conversion by L/M. Output frame n sits at input
// time n*M/L: input frame `base` = floor(n*M/L) plus the exact phase (n*M mod L)/L.
// The continuous prototype is a Kaiser-windowed sinc centred on that time (linear phase,
// zero latency). Each coefficient row sums to one, so DC gain is exactly unity.
class Resampler {
public:
    // Both rates nonzero, different, and from/to at most 96 (Process checks the ranges).
    Resampler(std::uint32_t from, std::uint32_t to);
    [[nodiscard]] std::uint64_t up() const noexcept { return up_; }
    [[nodiscard]] std::uint64_t down() const noexcept { return down_; }
    // Row element j weights input frame base - reach() + j.
    [[nodiscard]] std::uint64_t reach() const noexcept { return reach_; }
    [[nodiscard]] std::size_t taps() const noexcept { return taps_; }
    // Valid until the next call.
    [[nodiscard]] const double* row(std::uint64_t phase);

private:
    void evaluate(std::uint64_t numerator, std::uint64_t denominator, std::int64_t shift, double* out) const;
    std::uint64_t up_ = 1, down_ = 1, reach_ = 0, gridSteps_ = 0;
    std::size_t taps_ = 0;
    bool exactBank_ = true;
    std::vector<double> bank_;    // exactBank_: one row per phase, filled on first use;
                                  // otherwise a grid of rows, interpolated between
    std::vector<char> ready_;
    std::vector<double> scratch_;
};
} // namespace arken::fmt::audiofx
