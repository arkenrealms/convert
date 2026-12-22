#pragma once
#include "arken_fmt_mesh_v1/mesh.hpp"

// COLLADA 1.4 and 1.5 (.dae): the geometry of the default scene as one indexed triangle mesh.
// Memory-only and bounded; failures are values. See NOTES.md for the profile.
namespace arken::fmt::dae {
inline constexpr std::string_view revision = "arken-fmt-dae-v1-r1";

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumElements = 2'000'000;   // XML elements; attributes are limited to four times as many
    std::uint32_t maximumDepth = 256;            // XML nesting
    std::uint64_t maximumFloats = 16'000'000;    // numbers read from float arrays plus the components used from them
    std::uint64_t maximumVertices = 7'000'000;   // of the result
    std::uint64_t maximumTriangles = 4'000'000;  // of the result, and of any one geometry
    std::uint64_t maximumSceneSteps = 1'000'000; // scene elements visited, instanced nodes counted every time
    std::uint32_t maximumSceneDepth = 1024;      // nested nodes including instanced ones
};
[[nodiscard]] Limits BoundedBy(const arken::file_conversion::v1::registry::Limits&) noexcept;

struct Options {
    bool convertUpAxis = true; // rotate X_UP and Z_UP documents to Y up
};

// Failure codes: source_limit, limit_exceeded, truncated, invalid_syntax, wrong_magic,
// unsupported_variant, broken_reference, cyclic_reference, index_range, size_mismatch,
// non_finite_coordinate, no_triangles.
[[nodiscard]] mesh::ReadResult Read(std::span<const std::byte>, const Options& = {}, const Limits& = {});
[[nodiscard]] bool Sniff(std::span<const std::byte>);
} // namespace arken::fmt::dae

// Registers dae (family "model", decode only) with the converter's registry.
void arken_fmt_dae_register(arken::file_conversion::v1::registry::Registry&);
