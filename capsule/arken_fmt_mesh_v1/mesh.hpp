#pragma once
#include "arken_file_conversion_v1/registry.hpp"

// Indexed triangle meshes and the STL, Wavefront OBJ, PLY and OFF codecs over them.
// Memory-only and bounded. Functions report failures as values; only std::bad_alloc can escape.
namespace arken::fmt::mesh {
inline constexpr std::string_view revision = "arken-fmt-mesh-v1-r1";
// Registry model kind whose Model::value is a Mesh.
inline constexpr std::string_view kind = "mesh";

// Invariants (checked by Validate, guaranteed by every reader, required by every writer):
//  - positions holds x, y, z per vertex, all finite, for at least one vertex and fewer than 2^32;
//  - normals is empty or has x, y, z per vertex, all finite, not necessarily unit length
//    (0, 0, 0 means "no direction");
//  - uvs is empty or has u, v per vertex, all finite, origin at the lower left;
//  - colors is empty or has r, g, b, a per vertex (straight alpha, 255 is opaque);
//  - triangles holds three vertex indices per triangle, each below the vertex count. Front faces
//    are counter-clockwise. Degenerate triangles are allowed. No triangles means a point cloud.
//  - name is free text without control characters, at most 200 bytes.
struct Mesh {
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> uvs;
    std::vector<std::uint8_t> colors;
    std::vector<std::uint32_t> triangles;
    std::string name;
    [[nodiscard]] std::size_t vertexCount() const noexcept { return positions.size() / 3; }
    [[nodiscard]] std::size_t triangleCount() const noexcept { return triangles.size() / 3; }
};

using Bytes = std::span<const std::byte>;
using arken::file_conversion::v1::registry::Failure;
using arken::file_conversion::v1::registry::Report;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumVertices = 7'000'000; // also bounds OBJ vt and vn records
    std::uint64_t maximumTriangles = 7'000'000;
};
// Half of the model budget for vertices (36 bytes with every attribute) and half for triangles,
// at 36 bytes each so that the readers' per-corner work arrays fit the same budget.
[[nodiscard]] Limits BoundedBy(const arken::file_conversion::v1::registry::Limits&) noexcept;

struct ReadResult {
    std::optional<Failure> failure;
    Mesh mesh;     // empty on failure
    Report report; // counts, and everything that was ignored, dropped or replaced
    explicit operator bool() const noexcept { return !failure; }
};
struct WriteResult {
    std::optional<Failure> failure;
    std::vector<std::byte> bytes; // empty on failure
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};

[[nodiscard]] ReadResult ReadStl(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadObj(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadPly(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadOff(Bytes, const Limits& = {});
[[nodiscard]] WriteResult WriteStl(const Mesh&, bool ascii, const Limits& = {});
[[nodiscard]] WriteResult WriteObj(const Mesh&, const Limits& = {});
[[nodiscard]] WriteResult WritePly(const Mesh&, bool ascii, const Limits& = {});
[[nodiscard]] WriteResult WriteOff(const Mesh&, const Limits& = {});

// --- Helpers other capsules can link ---

// The first broken invariant, or nullopt for a usable mesh.
[[nodiscard]] std::optional<Failure> Validate(const Mesh&);
// Unit normal of each triangle (three floats each) by the right-hand rule; 0, 0, 0 when degenerate.
// The mesh must be valid.
[[nodiscard]] std::vector<float> FaceNormals(const Mesh&);
struct Weld {
    std::vector<float> positions;     // distinct positions in order of first appearance
    std::vector<std::uint32_t> remap; // old vertex -> new vertex
};
// Merges vertices whose finite x, y and z compare equal (-0 equals 0). No tolerance.
[[nodiscard]] Weld WeldPositions(std::span<const float> positions);
} // namespace arken::fmt::mesh

// Registers stl, obj, ply and off (family "model") with the converter's registry.
void arken_fmt_mesh_register(arken::file_conversion::v1::registry::Registry&);
