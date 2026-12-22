#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::xcf::detail {
namespace {
constexpr auto L = Space::linear, P = Space::perceptual;
constexpr Mode Old(std::string_view name, Operation operation) {
    return {name, operation, operation != Operation::normal, P, P,
            operation == Operation::normal ? Region::unite : Region::clipToBackdrop, false};
}
constexpr Mode New(std::string_view name, Operation operation, Space blend, bool follows = false) {
    return {name, operation, false, blend, L, operation == Operation::normal ? Region::unite : Region::clipToBackdrop, follows};
}
constexpr auto no = Operation::unsupported;
// Indexed by the number stored in the mode property. Names are GIMP's own, lower case.
constexpr std::array<Mode, 62> modes{{
    Old("normal (legacy)", Operation::normal), // 0
    New("dissolve", no, L),
    Old("behind (legacy)", no),
    Old("multiply (legacy)", Operation::multiply),
    Old("screen (legacy)", Operation::screen),
    Old("overlay (legacy)", Operation::softLight), // GIMP's old overlay always used the soft light formula
    Old("difference (legacy)", Operation::difference),
    Old("addition (legacy)", Operation::addition),
    Old("subtract (legacy)", Operation::subtract),
    Old("darken only (legacy)", Operation::darken),
    Old("lighten only (legacy)", Operation::lighten), // 10
    Old("hsv hue (legacy)", Operation::hsvHue),
    Old("hsv saturation (legacy)", Operation::hsvSaturation),
    Old("hsl color (legacy)", Operation::hslColor),
    Old("hsv value (legacy)", Operation::hsvValue),
    Old("divide (legacy)", Operation::divide),
    Old("dodge (legacy)", Operation::dodge),
    Old("burn (legacy)", Operation::burn),
    Old("hard light (legacy)", Operation::hardLight),
    Old("soft light (legacy)", Operation::softLight),
    Old("grain extract (legacy)", Operation::grainExtract), // 20
    Old("grain merge (legacy)", Operation::grainMerge),
    Old("color erase (legacy)", no),
    New("overlay", Operation::overlay, P),
    New("lch hue", no, L),
    New("lch chroma", no, L),
    New("lch color", no, L),
    New("lch lightness", no, L),
    New("normal", Operation::normal, L),
    New("behind", no, L),
    New("multiply", Operation::multiply, L), // 30
    New("screen", Operation::screen, P),
    New("difference", Operation::difference, P),
    New("addition", Operation::addition, L),
    New("subtract", Operation::subtract, L),
    New("darken only", Operation::darken, L, true),
    New("lighten only", Operation::lighten, L, true),
    New("hsv hue", Operation::hsvHue, P),
    New("hsv saturation", Operation::hsvSaturation, P),
    New("hsl color", Operation::hslColor, P),
    New("hsv value", Operation::hsvValue, P), // 40
    New("divide", Operation::divide, L),
    New("dodge", Operation::dodge, P),
    New("burn", Operation::burn, P),
    New("hard light", Operation::hardLight, P),
    New("soft light", Operation::softLight, P),
    New("grain extract", Operation::grainExtract, P),
    New("grain merge", Operation::grainMerge, P),
    New("vivid light", Operation::vividLight, P),
    New("pin light", Operation::pinLight, P),
    New("linear light", Operation::linearLight, P), // 50
    New("hard mix", Operation::hardMix, P),
    New("exclusion", Operation::exclusion, P),
    New("linear burn", Operation::linearBurn, P),
    New("luma darken only", Operation::lumaDarken, L),
    New("luma lighten only", Operation::lumaLighten, L),
    New("luminance", Operation::luminance, L),
    New("color erase", no, L),
    New("erase", no, L),
    New("merge", no, L),
    New("split", no, L), // 60
    New("pass through", Operation::normal, L),
}};
float Unit(float v) noexcept { return v > 0.0f ? std::min(v, 1.0f) : 0.0f; } // not-a-number becomes 0
// Quotients of the current modes: zero over anything is zero and the result stays within a million.
float Ratio(float a, float b) noexcept {
    if (std::fabs(a) <= 1e-6f) return 0.0f;
    if (b == 0.0f) return std::signbit(a) == std::signbit(b) ? 1e6f : -1e6f;
    return std::clamp(a / b, -1e6f, 1e6f);
}
float SoftLight(float b, float s) noexcept {
    const float screened = 1.0f - (1.0f - b) * (1.0f - s);
    return (1.0f - b) * (b * s) + b * screened;
}
// b: backdrop, s: layer (source).
float Blend(Operation operation, float b, float s) noexcept {
    switch (operation) {
    case Operation::normal:
    case Operation::unsupported: return s;
    case Operation::multiply: return b * s;
    case Operation::screen: return 1.0f - (1.0f - b) * (1.0f - s);
    case Operation::overlay: return b < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - s) * (1.0f - b);
    case Operation::difference: return std::fabs(b - s);
    case Operation::addition: return b + s;
    case Operation::subtract: return b - s;
    case Operation::darken: return std::min(b, s);
    case Operation::lighten: return std::max(b, s);
    case Operation::divide: return Ratio(b, s);
    case Operation::dodge: return Ratio(b, 1.0f - s);
    case Operation::burn: return 1.0f - Ratio(1.0f - b, s);
    case Operation::hardLight:
        return std::min(1.0f, s > 0.5f ? 1.0f - (1.0f - b) * (1.0f - (s - 0.5f) * 2.0f) : b * (s * 2.0f));
    case Operation::softLight: return SoftLight(b, s);
    case Operation::grainExtract: return b - s + 0.5f;
    case Operation::grainMerge: return b + s - 0.5f;
    case Operation::vividLight:
        return s <= 0.5f ? std::max(0.0f, 1.0f - Ratio(1.0f - b, 2.0f * s)) : std::min(1.0f, Ratio(b, 2.0f * (1.0f - s)));
    case Operation::pinLight: return s > 0.5f ? std::max(b, 2.0f * (s - 0.5f)) : std::min(b, 2.0f * s);
    case Operation::linearLight: return b + 2.0f * s - 1.0f;
    case Operation::hardMix: return b + s < 1.0f ? 0.0f : 1.0f;
    case Operation::exclusion: return 0.5f - 2.0f * (b - 0.5f) * (s - 0.5f);
    case Operation::linearBurn: return b + s - 1.0f;
    default: return s; // whole-pixel operations are handled by BlendPixel
    }
    return s;
}
// The GIMP 2.8 variants work on 8-bit values: mid-grey is 128/255 and results are clamped.
float BlendLegacy(Operation operation, float b, float s) noexcept {
    constexpr float mid = 128.0f / 255.0f;
    switch (operation) {
    case Operation::hardLight:
        return Unit(s > mid ? 1.0f - (1.0f - b) * (1.0f - (s - mid) * 2.0f) : b * (s * 2.0f));
    case Operation::grainExtract: return Unit(b - s + mid);
    case Operation::grainMerge: return Unit(b + s - mid);
    case Operation::divide: return s > 0.0f ? Unit(b / s) : (b > 0.0f ? 1.0f : 0.0f);
    case Operation::dodge: return s < 1.0f ? Unit(b / (1.0f - s)) : (b > 0.0f ? 1.0f : 0.0f);
    case Operation::burn: return s > 0.0f ? Unit(1.0f - (1.0f - b) / s) : (b < 1.0f ? 0.0f : 1.0f);
    default: return Unit(Blend(operation, b, s));
    }
}
// Operations that mix the three channels. b: backdrop, s: layer.
Pixel BlendPixel(Operation operation, Pixel b, Pixel s, bool legacy) noexcept {
    const auto highest = [](const Pixel& p) { return std::max({p.r, p.g, p.b}); };
    const auto lowest = [](const Pixel& p) { return std::min({p.r, p.g, p.b}); };
    const auto linear = [](const Pixel& p, float scale, float offset) {
        return Pixel{p.r * scale + offset, p.g * scale + offset, p.b * scale + offset, 1.0f};
    };
    const auto luma = [](const Pixel& p) { return 0.22248840f * p.r + 0.71690369f * p.g + 0.06060791f * p.b; };
    constexpr float tiny = 1e-6f;
    const float bMax = highest(b), bMin = lowest(b), sMax = highest(s), sMin = lowest(s);
    switch (operation) {
    case Operation::hsvHue: { // hue of the layer, saturation and value of the backdrop
        if (sMax - sMin <= tiny) return b;
        const float ratio = (bMax - bMin) / (sMax - sMin);
        return linear(s, ratio, bMax - sMax * ratio);
    }
    case Operation::hsvSaturation: {
        const float saturation = sMax > 0.0f ? (sMax - sMin) / sMax : 0.0f;
        if (bMax - bMin <= tiny) // grey has no hue; GIMP 2.8 took it for red
            return legacy ? Pixel{bMax, bMax * (1.0f - saturation), bMax * (1.0f - saturation), 1.0f} : Pixel{bMax, bMax, bMax, 1.0f};
        const float ratio = saturation * bMax / (bMax - bMin);
        return linear(b, ratio, (1.0f - ratio) * bMax);
    }
    case Operation::hsvValue:
        if (std::fabs(bMax) <= tiny) return {sMax, sMax, sMax, 1.0f};
        return linear(b, sMax / bMax, 0.0f);
    case Operation::hslColor: { // hue and saturation of the layer, lightness of the backdrop
        const float target = (bMax + bMin) / 2.0f, own = (sMax + sMin) / 2.0f;
        if (std::fabs(own) <= tiny || std::fabs(1.0f - own) <= tiny) return {target, target, target, 1.0f};
        // Chroma scales with the distance of the lightness from its nearer end.
        const float ratio = std::min(target, 1.0f - target) / std::min(own, 1.0f - own);
        return linear(s, ratio, target - own * ratio);
    }
    case Operation::lumaDarken: return luma(b) <= luma(s) ? b : s;
    case Operation::lumaLighten: return luma(b) >= luma(s) ? b : s;
    case Operation::luminance: return linear(b, Ratio(luma(s), luma(b)), 0.0f);
    default: return s;
    }
}
constexpr bool WholePixel(Operation operation) noexcept {
    return operation >= Operation::hsvHue && operation <= Operation::luminance;
}
float Mix(float from, float to, float amount) noexcept { return from + (to - from) * amount; }
}

const Mode* FindMode(std::uint32_t id) noexcept { return id < modes.size() ? &modes[id] : nullptr; }

float ToLinear(float v) noexcept {
    return v > 0.04045f ? std::pow((v + 0.055f) / 1.055f, 2.4f) : v / 12.92f;
}
float ToPerceptual(float v) noexcept {
    if (v == 1.0f) return 1.0f; // the rounded formula falls just short, which thresholds such as hard mix would see
    return v > 0.0031308f ? 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f : v * 12.92f;
}
Pixel Convert(Pixel p, Space from, Space to) noexcept {
    if (from == to) return p;
    if (to == Space::linear) return {ToLinear(p.r), ToLinear(p.g), ToLinear(p.b), p.a};
    return {ToPerceptual(p.r), ToPerceptual(p.g), ToPerceptual(p.b), p.a};
}

Pixel Composite(const Mode& mode, Pixel backdrop, Pixel layer, float coverage) noexcept {
    const auto each = [](Pixel a, Pixel b, float alpha, auto&& f) { return Pixel{f(a.r, b.r), f(a.g, b.g), f(a.b, b.b), alpha}; };
    if (mode.legacy) {
        const float amount = std::min(backdrop.a, layer.a) * coverage;
        const float reach = backdrop.a + (1.0f - backdrop.a) * amount;
        if (!(amount > 0.0f) || !(reach > 0.0f)) return backdrop;
        const float ratio = amount / reach;
        if (WholePixel(mode.operation))
            return each(backdrop, BlendPixel(mode.operation, backdrop, layer, true), backdrop.a,
                        [&](float b, float m) { return Mix(b, Unit(m), ratio); });
        return each(backdrop, layer, backdrop.a,
                    [&](float b, float s) { return Mix(b, BlendLegacy(mode.operation, b, s), ratio); });
    }
    const float la = layer.a * coverage, ba = backdrop.a;
    Pixel mixed = layer;
    if (mode.operation != Operation::normal && la > 0.0f && ba > 0.0f) {
        const Space space = mode.blendFollowsComposite ? mode.composite : mode.blend;
        const Pixel b = Convert(backdrop, mode.composite, space), s = Convert(layer, mode.composite, space);
        const Pixel blended = WholePixel(mode.operation)
            ? BlendPixel(mode.operation, b, s, false)
            : each(b, s, 1.0f, [&](float x, float y) { return Blend(mode.operation, x, y); });
        mixed = Convert(blended, space, mode.composite);
    }
    switch (mode.region) {
    case Region::unite: {
        const float alpha = la + (1.0f - la) * ba;
        if (!(la > 0.0f) || !(alpha > 0.0f)) return backdrop;
        if (!(ba > 0.0f)) return {layer.r, layer.g, layer.b, la};
        if (mode.operation == Operation::normal && la >= 1.0f) return {layer.r, layer.g, layer.b, alpha};
        const float ratio = la / alpha;
        const Pixel top = each(layer, mixed, 1.0f, [&](float s, float m) { return Mix(s, m, ba); });
        return each(backdrop, top, alpha, [&](float b, float t) { return Mix(b, t, ratio); });
    }
    case Region::clipToBackdrop:
        if (!(la > 0.0f) || !(ba > 0.0f)) return backdrop;
        return each(backdrop, mixed, ba, [&](float b, float m) { return Mix(b, m, la); });
    case Region::clipToLayer:
        if (!(la > 0.0f)) return {backdrop.r, backdrop.g, backdrop.b, 0.0f};
        return each(layer, mixed, la, [&](float s, float m) { return Mix(s, m, ba); });
    case Region::intersection: return {mixed.r, mixed.g, mixed.b, ba * la};
    }
    return backdrop;
}
} // namespace arken::fmt::xcf::detail
