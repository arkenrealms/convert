// The pinned skcms (recipe skcms-f0bbebb-v1), portable scalar build, in this one unit.
#include "skcms_names.hpp"
#define SKCMS_PORTABLE
#include <skcms.cc>
#include <src/skcms_TransformBaseline.cc>

#include "internal.hpp"
#include <bit>

namespace arken::fmt::jp2::detail {
struct IccTransform::State {
    std::vector<std::byte> bytes; // skcms keeps pointers into the profile
    skcms_ICCProfile profile{};
    bool identity = false;
};
IccTransform::IccTransform() = default;
IccTransform::~IccTransform() = default;

Error IccTransform::load(Bytes profile, const Limits& limits, std::uint32_t& colourChannels) {
    if (profile.size() > limits.maximumIccBytes) return Error::icc_profile_limit;
    if (profile.size() < 132) return Error::invalid_icc_profile;
    const std::uint32_t declared = Be32(profile, 0);
    if (declared < 132 || declared > profile.size()) return Error::invalid_icc_profile;
    const std::uint32_t space = Be32(profile, 16);
    if (space == skcms_Signature_CMYK || space == skcms_Signature_CMY) return Error::unsupported_cmyk;
    if (space == skcms_Signature_Lab) return Error::unsupported_lab;
    if (space != skcms_Signature_RGB && space != skcms_Signature_Gray) return Error::unsupported_icc_profile;
    auto state = std::make_unique<State>();
    state->bytes.reserve(std::size_t(declared) + 2);
    state->bytes.assign(profile.begin(), profile.begin() + declared);
    state->bytes.resize(std::size_t(declared) + 2); // skcms documents two readable padding bytes
    if (!skcms_Parse(state->bytes.data(), declared, &state->profile)) return Error::invalid_icc_profile;
    // A matrix profile whose primaries are missing or collinear maps every colour onto a plane.
    skcms_Matrix3x3 inverse;
    if (space == skcms_Signature_RGB && !state->profile.has_A2B
        && (!state->profile.has_toXYZD50 || !skcms_Matrix3x3_invert(&state->profile.toXYZD50, &inverse))) return Error::invalid_icc_profile;
    // Every source this accepts must be evaluable: probe one pixel.
    const std::uint8_t probe[4] = {128, 128, 128, 255};
    std::uint8_t out[4] = {};
    state_ = std::move(state);
    if (!run(probe, out, 1)) {
        state_.reset();
        return Error::unsupported_icc_profile;
    }
    colourChannels = space == skcms_Signature_Gray ? 1 : 3;
    state_->identity = space == skcms_Signature_RGB && skcms_ApproximatelyEqualProfiles(&state_->profile, skcms_sRGB_profile());
    return Error::none;
}
bool IccTransform::identity() const noexcept { return state_ && state_->identity; }
bool IccTransform::run(const std::uint8_t* rgba, std::uint8_t* out, std::size_t pixels) const {
    return state_ && skcms_Transform(rgba, skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, &state_->profile,
        out, skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, skcms_sRGB_profile(), pixels);
}
bool IccTransform::run(const std::uint16_t* rgba, std::uint8_t* out, std::size_t pixels) const {
    static_assert(sizeof(std::uint16_t) == 2);
    const auto format = std::endian::native == std::endian::little ? skcms_PixelFormat_RGBA_16161616LE : skcms_PixelFormat_RGBA_16161616BE;
    return state_ && skcms_Transform(rgba, format, skcms_AlphaFormat_Unpremul, &state_->profile,
        out, skcms_PixelFormat_RGBA_8888, skcms_AlphaFormat_Unpremul, skcms_sRGB_profile(), pixels);
}
} // namespace arken::fmt::jp2::detail
