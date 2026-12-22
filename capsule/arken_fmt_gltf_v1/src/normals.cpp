#include "json.hpp"
#include <cmath>

namespace arken::fmt::gltf::detail {
std::uint64_t ComputeNormals(mesh::Mesh& m, const std::vector<bool>& wanted, const float (&fallback)[3]) {
    std::vector<double> sums(m.positions.size());
    for (std::size_t i = 0; i + 2 < m.triangles.size(); i += 3) {
        const std::size_t v[3] = {m.triangles[i], m.triangles[i + 1], m.triangles[i + 2]};
        if (!wanted[v[0]] && !wanted[v[1]] && !wanted[v[2]]) continue;
        double a[3], b[3];
        for (std::size_t k = 0; k < 3; ++k) {
            const double origin = m.positions[v[0] * 3 + k];
            a[k] = m.positions[v[1] * 3 + k] - origin;
            b[k] = m.positions[v[2] * 3 + k] - origin;
        }
        const double n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        for (const auto corner : v)
            for (std::size_t k = 0; k < 3; ++k) sums[corner * 3 + k] += n[k];
    }
    std::uint64_t missing = 0;
    for (std::size_t v = 0; v < m.vertexCount(); ++v) {
        if (!wanted[v]) continue;
        const double* n = &sums[v * 3];
        const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        const bool usable = length > 0 && std::isfinite(length);
        missing += !usable;
        for (std::size_t k = 0; k < 3; ++k) m.normals[v * 3 + k] = usable ? static_cast<float>(n[k] / length) + 0.0f : fallback[k];
    }
    return missing;
}
} // namespace arken::fmt::gltf::detail
