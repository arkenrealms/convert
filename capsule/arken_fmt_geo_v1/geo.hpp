#pragma once
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// GeoJSON (RFC 7946), KML 2.x and GPX 1.0/1.1. The shared model is a models::Value tree shaped
// as a GeoJSON FeatureCollection: positions are [longitude, latitude, elevation?] in WGS 84.
// Values that vary along a line (time, heart rate, ...) are held in the property
// "coordinateProperties": one array per name, parallel to the line's coordinates.
// Memory-only and bounded; no DTD, no external entity, no network link is ever followed.
namespace arken::fmt::geo {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
inline constexpr std::string_view revision = "arken-fmt-geo-v1-r1";

struct DecodeOptions {
    bool flattenPoints = false; // an array of flat {lat, lon, ele, properties...} rows instead of the collection
};
struct EncodeOptions {
    bool pretty = false;        // GeoJSON: two-space indentation
    bool linesAsRoutes = false; // GPX: write a LineString as <rte> instead of <trk>
};
struct DecodeResult {
    std::optional<registry::Failure> failure;
    models::Value value;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct EncodeResult {
    std::optional<registry::Failure> failure;
    std::vector<std::byte> bytes;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] DecodeResult DecodeGeoJson(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeKml(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeGpx(registry::Bytes, const registry::Limits& = {}, const DecodeOptions& = {}) noexcept;

// The value may be any GeoJSON object, or an array of flat objects with latitude and longitude
// members (the flatten_points shape, or rows of a table), each of which becomes a Point.
[[nodiscard]] EncodeResult EncodeGeoJson(const models::Value&, const registry::Limits& = {}, const EncodeOptions& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeKml(const models::Value&, const registry::Limits& = {}, const EncodeOptions& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeGpx(const models::Value&, const registry::Limits& = {}, const EncodeOptions& = {}) noexcept;
} // namespace arken::fmt::geo

// Registers geojson, kml and gpx with their decoders, encoders and samples.
void arken_fmt_geo_register(arken::file_conversion::v1::registry::Registry&);
