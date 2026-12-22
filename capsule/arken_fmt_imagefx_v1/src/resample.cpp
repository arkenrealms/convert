#include "resample.hpp"
#include "srgb_tables.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::imagefx {
namespace {
constexpr std::int64_t FloorDivide(std::int64_t a, std::int64_t b) { // b > 0
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

// First code value whose bucket can hold a linear value of at least i/4096.
constexpr std::size_t encodeSteps = 4096;
constexpr auto encodeStart = [] {
    std::array<std::uint8_t, encodeSteps + 1> start{};
    std::size_t code = 0;
    for (std::size_t i = 0; i <= encodeSteps; ++i) {
        const double value = static_cast<double>(i) / static_cast<double>(encodeSteps);
        while (code < srgbThreshold.size() && value >= srgbThreshold[code]) ++code;
        start[i] = static_cast<std::uint8_t>(code);
    }
    return start;
}();

// sin(pi x) for |x| <= 3 from +, - and * alone, so that it is the same everywhere: libm is not.
double SinPi(double x) {
    const int turns = static_cast<int>(x < 0 ? x - 0.5 : x + 0.5);
    const double t = (x - turns) * 0x1.921fb54442d18p+1; // |t| <= pi/2
    const double s = t * t;
    double sum = 0;
    // Taylor series to t^21; the first omitted term is below 2e-18.
    for (int k = 10; k >= 1; --k) sum = (1.0 + sum) * (-s / static_cast<double>((2 * k) * (2 * k + 1)));
    const double value = t + t * sum;
    return turns % 2 ? -value : value;
}
double Sinc(double x) { return x == 0 ? 1.0 : SinPi(x) / (x * 0x1.921fb54442d18p+1); }
double Kernel(ResizeFilter filter, double t) {
    if (filter == ResizeFilter::lanczos3) return Sinc(t) * Sinc(t / 3.0);
    if (filter == ResizeFilter::bilinear) return t < 0 ? 1.0 + t : 1.0 - t;
    return 1.0;
}

// Normalized weights of the source samples [begin, end) that make up each output sample.
struct Weights {
    struct Window {
        std::uint32_t begin = 0, end = 0;
        std::size_t at = 0;
    };
    std::vector<Window> windows;
    std::vector<double> values;
    std::uint32_t longest = 0; // largest window
    std::uint32_t overlap = 0; // most windows that contain one source sample
};
Weights Weigh(const Axis& axis, ResizeFilter filter) {
    Weights result;
    result.windows.resize(axis.target);
    // When shrinking, the kernel widens with the scale (an area filter); otherwise it spans source samples.
    const std::int64_t unit = std::max(axis.p, axis.q), divisor = 2 * unit, step = 2 * axis.q;
    std::int64_t reach = filter == ResizeFilter::box ? unit : filter == ResizeFilter::bilinear ? divisor : 3 * divisor;
    // On an unscaled axis with a whole-sample offset every other kernel value is exactly zero.
    if (axis.p == axis.q && axis.origin % step == 0) reach = unit;
    for (std::uint32_t x = 0; x < axis.target; ++x) {
        const std::int64_t centre = axis.origin + (2 * std::int64_t(x) + 1) * axis.p;
        // Source sample i lies at (2i+1)*q in the same units. Its kernel argument is the exact
        // rational ((2i+1)*q - centre) / divisor, rounded once. Box admits (-1/2, 1/2].
        std::int64_t first = FloorDivide(centre - reach - axis.q, step) + 1;
        std::int64_t last = FloorDivide(centre + reach - axis.q - (filter == ResizeFilter::box ? 0 : 1), step);
        first = std::max<std::int64_t>(first, 0);
        last = std::min<std::int64_t>(last, std::int64_t(axis.source) - 1);
        const auto weight = [&](std::int64_t i) {
            return Kernel(filter, static_cast<double>((2 * i + 1) * axis.q - centre) / static_cast<double>(divisor));
        };
        const std::size_t at = result.values.size();
        double sum = 0;
        for (std::int64_t i = first; i <= last; ++i) {
            result.values.push_back(weight(i));
            sum += result.values.back();
        }
        for (std::size_t i = at; i < result.values.size(); ++i) result.values[i] /= sum;
        result.windows[x] = {static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(last + 1), at};
        result.longest = std::max(result.longest, static_cast<std::uint32_t>(last + 1 - first));
    }
    // Both window edges never move backwards, so two cursors count the overlap.
    std::uint32_t oldest = 0;
    for (std::uint32_t x = 0; x < axis.target; ++x) {
        while (result.windows[oldest].end <= result.windows[x].begin) ++oldest;
        result.overlap = std::max(result.overlap, x - oldest + 1);
    }
    return result;
}

template <std::size_t channels> void ResampleRow(const double* source, double* target, const Weights& weights) {
    for (const auto& window : weights.windows) {
        double sum[channels] = {};
        const double* weight = weights.values.data() + window.at;
        const double* sample = source + std::size_t(window.begin) * channels;
        for (std::uint32_t i = window.begin; i < window.end; ++i, ++weight, sample += channels)
            for (std::size_t c = 0; c < channels; ++c) sum[c] += *weight * sample[c];
        for (std::size_t c = 0; c < channels; ++c) *target++ = sum[c];
    }
}

// Vertical pass over rows of `width` doubles. load(y, row) fills source row y, called once per
// needed row in ascending order; emit(y, row) receives finished rows in ascending order. Keeps
// either the last few source rows or the few unfinished output rows, whichever is less; the
// additions happen in the same order both ways, so the choice never shows in the result.
template <class Load, class Emit>
void ResampleColumns(const Weights& weights, std::size_t width, const Load& load, const Emit& emit) {
    const auto& windows = weights.windows;
    const bool keepSource = weights.longest <= weights.overlap;
    const std::size_t kept = keepSource ? weights.longest : weights.overlap;
    std::vector<double> rows(kept * width, 0.0), scratch(width);
    const auto row = [&](std::size_t index) { return rows.data() + (index % kept) * width; };
    std::size_t done = 0, open = 0; // output rows [done, open) are unfinished
    for (std::uint32_t y = windows.front().begin; y < windows.back().end; ++y) {
        double* loaded = keepSource ? row(y) : scratch.data();
        load(y, loaded);
        if (!keepSource) {
            while (open < windows.size() && windows[open].begin <= y) std::fill_n(row(open++), width, 0.0);
            for (std::size_t o = done; o < open; ++o) {
                const double weight = weights.values[windows[o].at + (y - windows[o].begin)];
                double* target = row(o);
                for (std::size_t i = 0; i < width; ++i) target[i] += weight * loaded[i];
            }
        }
        for (; done < windows.size() && windows[done].end <= y + 1; ++done) {
            if (!keepSource) {
                emit(done, row(done));
                continue;
            }
            std::fill(scratch.begin(), scratch.end(), 0.0);
            for (std::uint32_t i = windows[done].begin; i < windows[done].end; ++i) {
                const double weight = weights.values[windows[done].at + (i - windows[done].begin)];
                const double* sample = row(i);
                for (std::size_t j = 0; j < width; ++j) scratch[j] += weight * sample[j];
            }
            emit(done, scratch.data());
        }
    }
}

// Linear light, premultiplied by alpha when channels == 4; opaque pictures use 3 channels.
template <std::size_t channels> void Linearize(const std::uint8_t* source, std::size_t pixels, double* target) {
    for (std::size_t i = 0; i < pixels; ++i, source += 4, target += channels) {
        if constexpr (channels == 3) {
            for (std::size_t c = 0; c < 3; ++c) target[c] = srgbLinear[source[c]];
        } else {
            const double alpha = source[3]; // in code values, so that averages of alpha start from exact integers
            for (std::size_t c = 0; c < 3; ++c) target[c] = srgbLinear[source[c]] * alpha;
            target[3] = alpha;
        }
    }
}
template <std::size_t channels> void Finish(const double* source, std::size_t pixels, std::uint8_t* target) {
    for (std::size_t i = 0; i < pixels; ++i, source += channels, target += 4) {
        if constexpr (channels == 3) {
            for (std::size_t c = 0; c < 3; ++c) target[c] = EncodeSrgb(source[c]);
            target[3] = 255;
        } else {
            // Halves round up; the slack absorbs weights that are not binary fractions (1/6, 1/10).
            const double alpha = source[3];
            const auto code = static_cast<std::uint8_t>(std::clamp(alpha, 0.0, 255.0) + 0.5 + 1e-9);
            // Divide by the alpha before clamping: Lanczos overshoots colour and alpha alike, and the
            // clamped alpha would brighten the rim of a shape that has a single colour.
            for (std::size_t c = 0; c < 3; ++c) target[c] = code ? EncodeSrgb(source[c] / alpha) : std::uint8_t{0};
            target[3] = code;
        }
    }
}

template <std::size_t channels>
void ResampleLinear(const std::uint8_t* source, std::uint8_t* target, const Axis& columns, const Axis& rows, ResizeFilter filter) {
    const auto horizontal = Weigh(columns, filter), vertical = Weigh(rows, filter);
    const std::size_t sourceWidth = columns.source, targetWidth = columns.target;
    // The cheaper order of the two passes; it keeps the work proportional to the larger picture.
    const std::uint64_t rowsFirst = std::uint64_t(rows.source) * horizontal.values.size()
        + std::uint64_t(targetWidth) * vertical.values.size();
    const std::uint64_t columnsFirst = std::uint64_t(sourceWidth) * vertical.values.size()
        + std::uint64_t(rows.target) * horizontal.values.size();
    const auto line = [&](std::size_t y) { return source + y * sourceWidth * 4; };
    const auto out = [&](std::size_t y) { return target + y * targetWidth * 4; };
    if (rowsFirst <= columnsFirst) {
        std::vector<double> linear(sourceWidth * channels);
        ResampleColumns(vertical, targetWidth * channels, [&](std::size_t y, double* row) {
            Linearize<channels>(line(y), sourceWidth, linear.data());
            ResampleRow<channels>(linear.data(), row, horizontal);
        }, [&](std::size_t y, const double* row) { Finish<channels>(row, targetWidth, out(y)); });
    } else {
        std::vector<double> finished(targetWidth * channels);
        ResampleColumns(vertical, sourceWidth * channels, [&](std::size_t y, double* row) {
            Linearize<channels>(line(y), sourceWidth, row);
        }, [&](std::size_t y, const double* row) {
            ResampleRow<channels>(row, finished.data(), horizontal);
            Finish<channels>(finished.data(), targetWidth, out(y));
        });
    }
}

void ResampleNearest(const std::uint8_t* source, std::uint8_t* target, const Axis& columns, const Axis& rows) {
    const auto pick = [](const Axis& axis, std::uint32_t x) { // the sample that contains the centre
        const auto at = FloorDivide(axis.origin + (2 * std::int64_t(x) + 1) * axis.p, 2 * axis.q);
        return static_cast<std::size_t>(std::clamp<std::int64_t>(at, 0, std::int64_t(axis.source) - 1));
    };
    std::vector<std::size_t> offsets(columns.target);
    for (std::uint32_t x = 0; x < columns.target; ++x) offsets[x] = pick(columns, x) * 4;
    for (std::uint32_t y = 0; y < rows.target; ++y) {
        const std::uint8_t* line = source + pick(rows, y) * columns.source * 4;
        for (const auto offset : offsets) {
            std::memcpy(target, line + offset, 4);
            target += 4;
        }
    }
}
}

std::uint8_t EncodeSrgb(double linear) noexcept {
    if (!(linear > 0)) return 0;
    if (linear >= 1) return 255;
    std::size_t code = encodeStart[static_cast<std::size_t>(linear * static_cast<double>(encodeSteps))];
    while (code < srgbThreshold.size() && linear >= srgbThreshold[code]) ++code;
    return static_cast<std::uint8_t>(code);
}

void Resample(std::span<const std::uint8_t> source, std::span<std::uint8_t> target,
              const Axis& columns, const Axis& rows, ResizeFilter filter) {
    if (filter == ResizeFilter::nearest) return ResampleNearest(source.data(), target.data(), columns, rows);
    bool opaque = true;
    for (std::size_t i = 3; i < source.size() && opaque; i += 4) opaque = source[i] == 255;
    if (opaque) ResampleLinear<3>(source.data(), target.data(), columns, rows, filter);
    else ResampleLinear<4>(source.data(), target.data(), columns, rows, filter);
}
} // namespace arken::fmt::imagefx
