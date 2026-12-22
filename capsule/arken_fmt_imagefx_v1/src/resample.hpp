#pragma once
#include "arken_fmt_imagefx_v1/imagefx.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace arken::fmt::imagefx {
// One axis of a resize in exact integers: the centre of output sample x lies at
// (origin + (2x+1)*p) / (2q) source samples, so p/q is the number of source samples per
// output sample and origin/(2q) the start of the source window (0 unless cropped).
struct Axis {
    std::uint32_t source = 0, target = 0;
    std::int64_t p = 1, q = 1, origin = 0;
};
// `source` holds columns.source * rows.source RGBA8 pixels and `target` columns.target *
// rows.target. The caller has checked every dimension and the output size.
void Resample(std::span<const std::uint8_t> source, std::span<std::uint8_t> target,
              const Axis& columns, const Axis& rows, ResizeFilter filter);

[[nodiscard]] std::uint8_t EncodeSrgb(double linear) noexcept; // clamps to 0..1, nearest code value
} // namespace arken::fmt::imagefx
