#include "skcms_names.hpp"
#include "colour.hpp"
#include <bit>
#include <cmath>
#include <skcms_public.h>

namespace arken::fmt::psd::detail {
namespace {
constexpr std::size_t maximumProfileBytes = 16u * 1024 * 1024;
}
struct ProfileTransform::State {
    std::vector<std::byte> bytes; // the parsed profile points into this
    skcms_ICCProfile profile{};
};
ProfileTransform::ProfileTransform() = default;
ProfileTransform::~ProfileTransform() = default;

bool ProfileTransform::open(Bytes source, Mode mode, bool linear) {
    state_.reset();
    if (source.size() < 132 || source.size() > maximumProfileBytes) return false;
    const std::size_t declared = Be32(source, 0);
    if (declared < 132 || declared > source.size()) return false;
    auto state = std::make_unique<State>();
    state->bytes.reserve(declared + 4);
    state->bytes.assign(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(declared));
    state->bytes.resize(declared + 4); // skcms reads slightly past the last table entry
    auto& profile = state->profile;
    if (!skcms_Parse(state->bytes.data(), declared, &profile)) return false;
    const auto space = profile.data_color_space;
    if (mode == Mode::cmyk) {
        if (space != skcms_Signature_CMYK || !profile.has_A2B) return false;
    } else if (mode == Mode::gray) {
        if (space != skcms_Signature_Gray) return false;
    } else if (space != skcms_Signature_RGB) {
        return false;
    }
    if (linear) {
        if (!profile.has_toXYZD50) return false;
        const auto matrix = profile.toXYZD50;
        skcms_Init(&profile);
        skcms_SetXYZD50(&profile, &matrix);
        skcms_SetTransferFunction(&profile, skcms_Identity_TransferFunction());
    }
    // A profile can parse and still describe no usable transform: prove it on one pixel.
    const std::uint8_t probe[4] = {1, 2, 3, 4};
    std::uint8_t ignored[4];
    if (!skcms_Transform(probe, skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, &profile, ignored,
                         skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, skcms_sRGB_profile(), 1))
        return false;
    state_ = std::move(state);
    return true;
}
bool ProfileTransform::apply(const void* source, std::uint32_t bits, std::uint8_t* rgba, std::size_t pixels) const {
    if (!state_) return false;
    constexpr bool little = std::endian::native == std::endian::little;
    const auto format = bits == 32 ? skcms_PixelFormat_RGBA_ffff
        : bits == 16 ? (little ? skcms_PixelFormat_RGBA_16161616LE : skcms_PixelFormat_RGBA_16161616BE)
                     : skcms_PixelFormat_RGBA_8888;
    return skcms_Transform(source, format, skcms_AlphaFormat_Unpremul, &state_->profile, rgba,
                           skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, skcms_sRGB_profile(), pixels);
}

std::uint8_t EncodeSrgb(double linear) noexcept {
    if (!(linear > 0)) return 0; // also NaN
    if (linear >= 1) return 255;
    const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    return static_cast<std::uint8_t>(encoded * 255 + 0.5);
}
void LabToSrgb(double lightness, double a, double b, std::uint8_t* rgb) noexcept {
    const auto invert = [](double t) {
        constexpr double delta = 6.0 / 29.0;
        return t > delta ? t * t * t : 3 * delta * delta * (t - 4.0 / 29.0);
    };
    const double fy = (lightness + 16) / 116;
    // The ICC D50 white point (0.9642, 1, 0.8249).
    const double x = 0.9642 * invert(fy + a / 500), y = invert(fy), z = 0.8249 * invert(fy - b / 200);
    // XYZ (D50) to linear sRGB: the sRGB primaries Bradford-adapted from D65 to D50.
    rgb[0] = EncodeSrgb(3.1338561 * x - 1.6168667 * y - 0.4906146 * z);
    rgb[1] = EncodeSrgb(-0.9787684 * x + 1.9161415 * y + 0.0334540 * z);
    rgb[2] = EncodeSrgb(0.0719453 * x - 0.2289914 * y + 1.4052427 * z);
}
} // namespace arken::fmt::psd::detail
