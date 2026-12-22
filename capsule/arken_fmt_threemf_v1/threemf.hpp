#pragma once
#include "arken_fmt_mesh_v1/mesh.hpp"

// 3MF and AMF, the 3D printing formats, over the mesh model of arken_fmt_mesh_v1.
// Every object instance is placed and merged into one mesh in millimetres.
// Memory-only and bounded. Functions report failures as values; only std::bad_alloc can escape.
namespace arken::fmt::threemf {
inline constexpr std::string_view revision = "arken-fmt-threemf-v1-r1";
using mesh::Bytes;
using mesh::Mesh;
using mesh::ReadResult;
using mesh::WriteResult;

struct Limits {
    // Vertices and triangles are bounded twice with the same numbers: as stored in the file, and
    // after every instance has been placed.
    mesh::Limits mesh;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // sum of all inflated parts; also XML while writing
    std::uint64_t maximumItems = 1'000'000;                    // objects + components + build items, and placements visited
};
[[nodiscard]] Limits BoundedBy(const arken::file_conversion::v1::registry::Limits&) noexcept;

[[nodiscard]] ReadResult Read3mf(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadAmf(Bytes, const Limits& = {});
// A core-specification package with one object in millimetres. The mesh must have a triangle.
[[nodiscard]] WriteResult Write3mf(const Mesh&, const Limits& = {});
// Plain (uncompressed) XML in millimetres.
[[nodiscard]] WriteResult WriteAmf(const Mesh&, const Limits& = {});

// Plausibility only: the ZIP directory or the root element.
[[nodiscard]] bool Looks3mf(Bytes);
[[nodiscard]] bool LooksAmf(Bytes);
} // namespace arken::fmt::threemf

// Registers threemf and amf (family "model") with the converter's registry.
void arken_fmt_threemf_register(arken::file_conversion::v1::registry::Registry&);
