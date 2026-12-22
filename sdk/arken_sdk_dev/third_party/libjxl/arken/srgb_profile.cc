// Arken adapter (not an upstream file); see arken_jxl_srgb.h.
#include "arken_jxl_srgb.h"

#include "lib/jxl/color_encoding_internal.h"

std::vector<uint8_t> ArkenJxlSrgbProfile() {
  const auto& icc = jxl::ColorEncoding::SRGB(/*is_gray=*/false).ICC();
  return std::vector<uint8_t>(icc.begin(), icc.end());
}
