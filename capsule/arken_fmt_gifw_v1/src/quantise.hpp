#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace arken::fmt::gifw::detail {
struct Rgb {
    std::uint8_t r = 0, g = 0, b = 0;
    friend bool operator==(const Rgb&, const Rgb&) = default;
    friend auto operator<=>(const Rgb&, const Rgb&) = default;
};
[[nodiscard]] constexpr std::uint32_t Pack(Rgb c) noexcept {
    return (std::uint32_t(c.r) << 16) | (std::uint32_t(c.g) << 8) | c.b;
}
[[nodiscard]] constexpr Rgb Unpack(std::uint32_t v) noexcept {
    return {static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
}
// Squared-distance channel weights shared by box selection, palette refinement and matching.
inline constexpr std::array<std::uint32_t, 3> weights{3, 4, 2};

// The set of 24-bit colours seen: a 2 MiB bitmap, whatever the image size. After Seal(),
// Rank() is the position of a member in ascending RGB order.
class ColourSet {
public:
    ColourSet() : words_(1u << 18), before_(1u << 18) {}
    void Add(std::uint32_t colour) noexcept { words_[colour >> 6] |= std::uint64_t(1) << (colour & 63u); }
    void Seal() noexcept;
    [[nodiscard]] std::uint32_t Size() const noexcept { return size_; }
    [[nodiscard]] std::uint32_t Rank(std::uint32_t colour) const noexcept;
    [[nodiscard]] std::vector<Rgb> Members() const;

private:
    std::vector<std::uint64_t> words_;
    std::vector<std::uint32_t> before_;
    std::uint32_t size_ = 0;
};

struct Point {
    Rgb colour;
    std::uint32_t count = 0;
};
inline constexpr std::uint32_t maximumPoints = 1u << 18;

// At most `colours` (>= 1) distinct entries in ascending RGB order. `points` must hold
// 1..maximumPoints entries with non-zero counts; it is reordered.
[[nodiscard]] std::vector<Rgb> MedianCut(std::vector<Point>& points, std::uint32_t colours);

// Exact nearest palette entry under `weights`; ties go to the lowest index. A direct-mapped
// cache keyed on the whole colour makes repeats cheap and never changes a result.
class Matcher {
public:
    explicit Matcher(const std::vector<Rgb>& palette);
    [[nodiscard]] std::uint32_t Nearest(Rgb colour) noexcept;

private:
    struct Entry { std::int32_t r, g, b; std::uint32_t index; };
    struct Cached { std::uint32_t key = 0xffffffffu, index = 0; };
    std::vector<Entry> entries_;            // ascending green
    std::array<std::uint32_t, 256> start_{}; // first entry whose green is at least the subscript
    std::vector<Cached> cache_;
};
} // namespace arken::fmt::gifw::detail
