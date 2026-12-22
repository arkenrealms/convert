#include "quantise.hpp"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <limits>

namespace arken::fmt::gifw::detail {
void ColourSet::Seal() noexcept {
    std::uint32_t total = 0;
    for (std::size_t i = 0; i < words_.size(); ++i) {
        before_[i] = total;
        total += static_cast<std::uint32_t>(std::popcount(words_[i]));
    }
    size_ = total;
}
std::uint32_t ColourSet::Rank(std::uint32_t colour) const noexcept {
    const std::uint64_t below = (std::uint64_t(1) << (colour & 63u)) - 1;
    return before_[colour >> 6] + static_cast<std::uint32_t>(std::popcount(words_[colour >> 6] & below));
}
std::vector<Rgb> ColourSet::Members() const {
    std::vector<Rgb> members;
    members.reserve(size_);
    for (std::size_t i = 0; i < words_.size(); ++i)
        for (std::uint64_t word = words_[i]; word; word &= word - 1)
            members.push_back(Unpack(static_cast<std::uint32_t>(i * 64 + static_cast<std::size_t>(std::countr_zero(word)))));
    return members;
}

namespace {
std::uint8_t Channel(const Rgb& c, int axis) noexcept { return axis == 0 ? c.r : axis == 1 ? c.g : c.b; }
std::uint8_t Mean(std::uint64_t sum, std::uint64_t count) noexcept {
    return static_cast<std::uint8_t>((sum + count / 2) / count);
}
// A contiguous range of points with its split already chosen. A box depends only on the set
// of points it holds, never on their order, so std::partition cannot affect the result.
struct Box {
    std::size_t first = 0, last = 0;
    double error = 0;     // weighted squared error along the split axis; 0 when it cannot split
    int axis = 0;
    std::uint8_t cut = 0; // points with channel <= cut go to the lower half
    Rgb mean;
};
Box Measure(const std::vector<Point>& points, std::size_t first, std::size_t last) {
    std::array<std::array<std::uint64_t, 256>, 3> histogram{};
    std::uint64_t count = 0;
    for (std::size_t i = first; i < last; ++i) {
        const auto& point = points[i];
        histogram[0][point.colour.r] += point.count;
        histogram[1][point.colour.g] += point.count;
        histogram[2][point.colour.b] += point.count;
        count += point.count;
    }
    Box box;
    box.first = first; box.last = last;
    std::array<std::uint8_t, 3> mean{};
    for (int axis = 0; axis < 3; ++axis) {
        const auto& bins = histogram[static_cast<std::size_t>(axis)];
        std::uint64_t sum = 0, squares = 0;
        unsigned low = 255, high = 0;
        for (unsigned v = 0; v < 256; ++v) {
            if (!bins[v]) continue;
            low = std::min(low, v); high = std::max(high, v);
            sum += bins[v] * v; squares += bins[v] * v * v;
        }
        mean[static_cast<std::size_t>(axis)] = Mean(sum, count);
        if (low == high) continue;
        const double error = weights[static_cast<std::size_t>(axis)]
            * (static_cast<double>(squares) - static_cast<double>(sum) * static_cast<double>(sum) / static_cast<double>(count));
        // An axis with two values can always split, whatever rounding does to its error.
        if (!(std::max(error, 1e-9) > box.error)) continue;
        box.error = std::max(error, 1e-9);
        box.axis = axis;
        // Weighted median, kept below the maximum so both halves are non-empty.
        std::uint64_t seen = 0;
        unsigned cut = low;
        for (unsigned v = low; v < high; ++v) {
            if (!bins[v]) continue;
            cut = v;
            seen += bins[v];
            if (seen * 2 >= count) break;
        }
        box.cut = static_cast<std::uint8_t>(cut);
    }
    box.mean = {mean[0], mean[1], mean[2]};
    return box;
}
void Normalise(std::vector<Rgb>& palette) {
    std::sort(palette.begin(), palette.end());
    palette.erase(std::unique(palette.begin(), palette.end()), palette.end());
}
}

std::vector<Rgb> MedianCut(std::vector<Point>& points, std::uint32_t colours) {
    std::vector<Box> boxes{Measure(points, 0, points.size())};
    boxes.reserve(colours);
    while (boxes.size() < colours) {
        std::size_t widest = 0;
        for (std::size_t i = 1; i < boxes.size(); ++i)
            if (boxes[i].error > boxes[widest].error) widest = i;
        const Box box = boxes[widest];
        if (!(box.error > 0)) break;
        const auto begin = points.begin();
        const auto middle = std::partition(begin + static_cast<std::ptrdiff_t>(box.first), begin + static_cast<std::ptrdiff_t>(box.last),
            [&](const Point& point) { return Channel(point.colour, box.axis) <= box.cut; });
        const auto split = static_cast<std::size_t>(middle - begin);
        boxes[widest] = Measure(points, box.first, split);
        boxes.push_back(Measure(points, split, box.last));
    }
    std::vector<Rgb> palette;
    palette.reserve(boxes.size());
    for (const auto& box : boxes) palette.push_back(box.mean);
    Normalise(palette);
    // Each round moves every entry to the mean of the points nearest to it.
    for (int round = 0; round < 3; ++round) {
        struct Sum { std::uint64_t r = 0, g = 0, b = 0, count = 0; };
        std::vector<Sum> sums(palette.size());
        Matcher matcher(palette);
        for (const auto& point : points) {
            auto& sum = sums[matcher.Nearest(point.colour)];
            sum.r += std::uint64_t(point.colour.r) * point.count;
            sum.g += std::uint64_t(point.colour.g) * point.count;
            sum.b += std::uint64_t(point.colour.b) * point.count;
            sum.count += point.count;
        }
        for (std::size_t i = 0; i < palette.size(); ++i)
            if (const auto& sum = sums[i]; sum.count)
                palette[i] = {Mean(sum.r, sum.count), Mean(sum.g, sum.count), Mean(sum.b, sum.count)};
        Normalise(palette);
    }
    return palette;
}

Matcher::Matcher(const std::vector<Rgb>& palette) : cache_(1u << 14) {
    entries_.reserve(palette.size());
    for (std::uint32_t i = 0; i < palette.size(); ++i) entries_.push_back({palette[i].r, palette[i].g, palette[i].b, i});
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
        return a.g != b.g ? a.g < b.g : a.index < b.index;
    });
    std::uint32_t at = 0;
    for (std::int32_t green = 0; green < 256; ++green) {
        while (at < entries_.size() && entries_[at].g < green) ++at;
        start_[static_cast<std::size_t>(green)] = at;
    }
}
std::uint32_t Matcher::Nearest(Rgb colour) noexcept {
    const std::uint32_t key = Pack(colour);
    auto& cached = cache_[(key * 2654435761u) >> 18];
    if (cached.key == key) return cached.index;
    std::uint32_t best = std::numeric_limits<std::uint32_t>::max(), index = 0;
    // Walks outwards from the colour's green; a side ends once green alone is too far away.
    const auto closer = [&](const Entry& entry) {
        const std::int32_t dr = entry.r - colour.r, dg = entry.g - colour.g, db = entry.b - colour.b;
        const std::uint32_t green = weights[1] * static_cast<std::uint32_t>(dg * dg);
        if (green > best) return false;
        const std::uint32_t distance = green + weights[0] * static_cast<std::uint32_t>(dr * dr)
            + weights[2] * static_cast<std::uint32_t>(db * db);
        if (distance < best || (distance == best && entry.index < index)) { best = distance; index = entry.index; }
        return true;
    };
    std::size_t up = start_[colour.g], down = up;
    bool rising = true, falling = true;
    while (rising || falling) {
        rising = rising && up < entries_.size() && closer(entries_[up]);
        if (rising) ++up;
        falling = falling && down > 0 && closer(entries_[down - 1]);
        if (falling) --down;
    }
    cached = {key, index};
    return index;
}
} // namespace arken::fmt::gifw::detail
