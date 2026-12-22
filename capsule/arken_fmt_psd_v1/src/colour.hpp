#pragma once
#include "container.hpp"

// Colour conversion to sRGB: embedded ICC profiles through skcms, CIE Lab and linear light.
namespace arken::fmt::psd::detail {
class ProfileTransform {
public:
    ProfileTransform();
    ~ProfileTransform();
    ProfileTransform(const ProfileTransform&) = delete;
    ProfileTransform& operator=(const ProfileTransform&) = delete;
    // `linear`: the samples are linear light whatever the profile's curves say (32-bit documents).
    // False when the profile cannot be used for this colour mode; the object then stays unusable.
    [[nodiscard]] bool open(Bytes profile, Mode mode, bool linear);
    [[nodiscard]] bool usable() const noexcept { return state_ != nullptr; }
    // Four interleaved samples per pixel: R G B x, Y Y Y x or C M Y K as Photoshop stores them
    // (0 = full ink). `bits` is 8 (uint8), 16 (native uint16) or 32 (float). The fourth output
    // byte is unspecified: the caller stores the alpha.
    [[nodiscard]] bool apply(const void* source, std::uint32_t bits, std::uint8_t* rgba, std::size_t pixels) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
// Linear light 0..1 to an sRGB byte.
[[nodiscard]] std::uint8_t EncodeSrgb(double linear) noexcept;
// CIE L* (0..100), a*, b* relative to D50.
void LabToSrgb(double lightness, double a, double b, std::uint8_t* rgb) noexcept;
} // namespace arken::fmt::psd::detail
