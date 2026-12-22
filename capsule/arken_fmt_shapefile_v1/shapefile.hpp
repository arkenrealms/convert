#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Esri shapefiles -> a "data" tree shaped as a GeoJSON FeatureCollection:
//   {"type": "FeatureCollection", "features": [
//     {"type": "Feature", "geometry": {"type": ..., "coordinates": ...} | null, "properties": {...} | null}]}
// Memory-only, bounded, decode only. See NOTES.md for the profile.
namespace arken::fmt::shapefile {
inline constexpr std::string_view revision = "arken-fmt-shapefile-v1-r1";
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;    // decoded tree, estimated before each allocation
    std::uint64_t maximumNodes = 1'000'000;                    // values in the tree
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // all ZIP members read, together
    std::uint64_t maximumZipEntries = 100'000;
    std::uint64_t maximumAssemblySteps = 1'000'000'000;        // edge and box tests spent assigning holes, per file
};
enum class Encoding : std::uint8_t { automatic, utf8, windows1252, windows1250, windows1251, cp437, latin1 };
enum class Winding : std::uint8_t {
    source, // rings keep the order of the file (outer clockwise)
    rfc7946 // outer rings counterclockwise, holes clockwise
};
struct Options {
    Winding winding = Winding::source;
    Encoding encoding = Encoding::automatic; // DecodeZip only; automatic = .cpg, then the .dbf language driver
    std::string layer;                       // DecodeZip only; base name or path without extension, empty = first by name
};
struct DecodeResult {
    std::optional<registry::Failure> failure;
    models::Value collection;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
// The main file (.shp) alone: every feature has an empty properties object.
[[nodiscard]] DecodeResult DecodeShp(std::span<const std::byte>, const Options& = {}, const Limits& = {});
// A ZIP holding one or more shapefiles; one layer is decoded.
[[nodiscard]] DecodeResult DecodeZip(std::span<const std::byte>, const Options& = {}, const Limits& = {});
// Cheap checks for format detection.
[[nodiscard]] bool LooksLikeShp(std::span<const std::byte>) noexcept;
[[nodiscard]] bool LooksLikeShapefileZip(std::span<const std::byte>) noexcept;
} // namespace arken::fmt::shapefile

// Registers the formats shp and shapezip with the converter's registry.
void arken_fmt_shapefile_register(arken::file_conversion::v1::registry::Registry&);
