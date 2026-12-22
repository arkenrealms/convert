// Arken adapter for libjxl 0.11.2 (not an upstream file): the public API can describe an
// output profile only as ICC bytes, so this returns libjxl's own sRGB (D65, relative
// colorimetric) profile for use with JxlGetDefaultCms().
#ifndef ARKEN_JXL_SRGB_H_
#define ARKEN_JXL_SRGB_H_
#include <cstdint>
#include <vector>
// Empty on failure.
std::vector<uint8_t> ArkenJxlSrgbProfile();
#endif
