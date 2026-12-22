#pragma once
#include "arken_image_codecs_v1/api.hpp"
#include <cstdint>
#include <span>

// Seeded pictures shared by the tests and by oracle/reference.cpp, which prints the size and
// digest the reference encoder gives for each (reference_golden.hpp).
namespace arken::fmt::qoi::tests {
struct Random {
    std::uint64_t state;
    std::uint32_t operator()(std::uint32_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<std::uint32_t>((state >> 24) % bound);
    }
};
inline constexpr std::uint32_t pictureCount = 48;
// style 0 noise, 1 small steps (DIFF), 2 medium steps (LUMA), 3 few colours (INDEX, RUN),
// 4 long runs, 5 a mixture; odd rounds have alpha.
inline arken::image::v1::Image Picture(std::uint32_t number) {
    Random random{0x9e3779b97f4a7c15ull * (number + 1)};
    const std::uint32_t style = number % 6;
    const bool alpha = number / 6 % 2;
    arken::image::v1::Image image;
    image.width = 1 + random(97);
    image.height = 1 + random(61);
    std::uint8_t p[4] = {0, 0, 0, 255};
    std::uint32_t hold = 0;
    for (std::uint32_t i = 0; i < image.width * image.height; ++i) {
        const std::uint32_t kind = style == 5 ? random(5) : style;
        if (hold) --hold;
        else if (kind == 0) for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(random(256));
        else if (kind == 1) for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(p[c] + random(5) - 2);
        else if (kind == 2) {
            const std::uint32_t green = random(68) - 34;
            p[0] = static_cast<std::uint8_t>(p[0] + green + random(18) - 9);
            p[1] = static_cast<std::uint8_t>(p[1] + green);
            p[2] = static_cast<std::uint8_t>(p[2] + green + random(18) - 9);
        } else if (kind == 3) for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(random(3) * 127);
        else {
            p[random(3)] ^= static_cast<std::uint8_t>(random(256));
            hold = random(200);
        }
        if (alpha && !hold && random(4) == 0) p[3] = static_cast<std::uint8_t>(random(3) * 100 + random(2) * 55);
        image.rgba8.insert(image.rgba8.end(), p, p + 4);
    }
    return image;
}
inline std::uint64_t Digest(std::span<const std::byte> bytes) { // FNV-1a
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const auto b : bytes) hash = (hash ^ std::to_integer<std::uint8_t>(b)) * 0x100000001b3ull;
    return hash;
}
} // namespace arken::fmt::qoi::tests
