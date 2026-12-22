#pragma once
#include "arken_fmt_mesh_v1/mesh.hpp"

// glTF 2.0 over the triangle mesh model: the GLB container and self-contained .gltf JSON.
// Memory-only and bounded. Functions report failures as values; only std::bad_alloc can escape.
namespace arken::fmt::gltf {
inline constexpr std::string_view revision = "arken-fmt-gltf-v1-r1";
using mesh::Bytes;
using mesh::ReadResult;
using mesh::WriteResult;

struct Limits {
    mesh::Limits mesh;                               // source, output, vertices and triangles of the merged mesh
    std::uint64_t maximumJsonValues = 2'000'000;     // 32 bytes each
    std::uint64_t maximumPrimitiveVisits = 4'000'000; // primitives times the nodes and instances that use them
    std::uint32_t maximumJsonDepth = 128;
    std::uint32_t maximumNodeDepth = 1024;
};

// All triangles of the default scene, in world space, as one mesh. A scene that has points but no
// triangles becomes a point cloud.
[[nodiscard]] ReadResult ReadGlb(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadGltf(Bytes, const Limits& = {});
// One buffer, one mesh, one node. A mesh without triangles is written as points.
[[nodiscard]] WriteResult WriteGlb(const mesh::Mesh&, const mesh::Limits& = {});
[[nodiscard]] WriteResult WriteGltf(const mesh::Mesh&, const mesh::Limits& = {});
} // namespace arken::fmt::gltf

// Registers glb and gltf (family "model") with the converter's registry.
void arken_fmt_gltf_register(arken::file_conversion::v1::registry::Registry&);
