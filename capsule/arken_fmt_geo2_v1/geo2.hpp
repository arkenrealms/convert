#pragma once
#include "arken_fmt_geo_v1/geo.hpp"

// Garmin TCX, Garmin FIT, KMZ, TopoJSON and Well-Known Text over the model of arken_fmt_geo_v1:
// a GeoJSON FeatureCollection whose positions are [longitude, latitude, elevation?], with the
// values that vary along a line in the property "coordinateProperties" (times, hr, cad, ...).
// Memory-only and bounded; no DTD, no external entity, no network link is ever followed.
namespace arken::fmt::geo2 {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
inline constexpr std::string_view revision = "arken-fmt-geo2-v1-r1";

using geo::DecodeOptions; // flattenPoints
using geo::DecodeResult;
using geo::EncodeResult;

[[nodiscard]] DecodeResult DecodeTcx(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeFit(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeKmz(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeTopoJson(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeWkt(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;

// The value may be any GeoJSON object, or an array of flat objects with latitude and longitude.
[[nodiscard]] EncodeResult EncodeTcx(const models::Value&, const registry::Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeWkt(const models::Value&, const registry::Limits& = {}) noexcept;
} // namespace arken::fmt::geo2

// Registers tcx, fit, kmz, topojson and wkt with their decoders, encoders and samples.
void arken_fmt_geo2_register(arken::file_conversion::v1::registry::Registry&);
