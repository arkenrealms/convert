#include "scene.hpp"
#include "xml.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace arken::fmt::threemf {
Limits BoundedBy(const arken::file_conversion::v1::registry::Limits& limits) noexcept {
    Limits bounded;
    bounded.mesh = mesh::BoundedBy(limits);
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumItems = std::min<std::uint64_t>(limits.maximumItems, 1'000'000);
    return bounded;
}
namespace detail {
namespace {
bool Identity(const Transform& t) noexcept {
    static constexpr Transform identity;
    return std::equal(std::begin(t.m), std::end(t.m), std::begin(identity.m));
}
bool Mirrors(const Transform& t) noexcept {
    const auto* m = t.m;
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]) < 0;
}
float Narrow(double value) {
    constexpr float largest = std::numeric_limits<float>::max();
    if (!(std::fabs(value) <= static_cast<double>(largest))) {
        // The shortest decimal of the largest float is a little above it; up to half a step still rounds to it.
        if (std::fabs(value) < 0x1.ffffffp127) return value < 0 ? -largest : largest;
        throw Fail("non_finite_coordinate", "A placed coordinate is outside the range of single precision.");
    }
    return static_cast<float>(value);
}
// Depth-first over the placements. Recursion is bounded by Scene::maximumDepth and the number of
// visits by maximumItems.
template <class Use> struct Walk {
    Scene& scene;
    std::uint64_t remaining;
    Use use;
    void place(const Placement& placement, const Transform& outer, unsigned depth) {
        if (depth > Scene::maximumDepth) throw Fail("limit_exceeded", "The components of the model are nested too deeply.");
        if (remaining-- == 0) throw Fail("limit_exceeded", "The model has more objects and instances than this conversion admits.");
        auto& object = scene.objects[placement.object];
        if (object.placing) throw Fail("component_cycle", "An object of the model contains itself.");
        const auto transform = Then(placement.transform, outer);
        if (!object.positions.empty()) use(object, transform);
        object.placing = object.placed = true;
        for (const auto& part : object.parts) place(part, transform, depth + 1);
        object.placing = false;
    }
    void all() {
        Transform unit;
        for (const int i : {0, 4, 8}) unit.m[i] = scene.millimetres;
        for (const auto& root : scene.roots) place(root, unit, 1);
    }
};
template <class Use> void EachInstance(Scene& scene, std::uint64_t visits, Use use) { Walk<Use>{scene, visits, std::move(use)}.all(); }
} // namespace

Transform Then(const Transform& first, const Transform& second) noexcept {
    if (Identity(second)) return first;
    if (Identity(first)) return second;
    Transform out;
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t k = 0; k < 3; ++k) {
            const auto* a = first.m + row * 3;
            out.m[row * 3 + k] = a[0] * second.m[k] + a[1] * second.m[3 + k] + a[2] * second.m[6 + k] + (row == 3 ? second.m[9 + k] : 0.0);
        }
    return out;
}

Mesh Merge(Scene& scene, const Limits& limits) {
    std::uint64_t vertices = 0, indices = 0;
    EachInstance(scene, limits.maximumItems, [&](const Object& object, const Transform& transform) {
        vertices += object.positions.size() / 3;
        indices += object.triangles.size();
        if (vertices > limits.mesh.maximumVertices || indices / 3 > limits.mesh.maximumTriangles) Budget::TooLarge();
        ++scene.instances;
        scene.mirrored += Mirrors(transform);
    });
    if (!indices) throw Fail("no_triangles", "The model has no triangles.");
    Mesh mesh;
    mesh.positions.reserve(static_cast<std::size_t>(vertices * 3));
    mesh.triangles.reserve(static_cast<std::size_t>(indices));
    EachInstance(scene, limits.maximumItems, [&](const Object& object, const Transform& transform) {
        const auto base = static_cast<std::uint32_t>(mesh.positions.size() / 3);
        const bool plain = Identity(transform);
        const auto* m = transform.m;
        for (std::size_t i = 0; i + 2 < object.positions.size(); i += 3) {
            const auto* p = object.positions.data() + i;
            for (std::size_t k = 0; k < 3; ++k)
                mesh.positions.push_back(Narrow(plain ? p[k] : p[0] * m[k] + p[1] * m[3 + k] + p[2] * m[6 + k] + m[9 + k]));
        }
        // A mirrored instance turns its triangles around, so that front faces stay in front.
        const std::size_t second = Mirrors(transform) ? 2 : 1;
        for (std::size_t i = 0; i + 2 < object.triangles.size(); i += 3)
            for (const auto corner : {std::size_t{0}, second, 3 - second}) mesh.triangles.push_back(base + object.triangles[i + corner]);
    });
    if (scene.roots.size() == 1) mesh.name = CleanName(scene.objects[scene.roots.front().object].name);
    if (mesh.name.empty()) mesh.name = CleanName(scene.title);
    if (auto failure = mesh::Validate(mesh)) throw Fail(std::move(failure->code), std::move(failure->message));
    return mesh;
}

std::string CleanName(std::string_view name) {
    if (!ValidUtf8(name)) return {};
    std::string clean(name);
    for (auto& c : clean)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    name = Trim(clean);
    if (name.size() > 200) {
        std::size_t cut = 200;
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xc0) == 0x80) --cut;
        name = Trim(name.substr(0, cut));
    }
    return std::string(name);
}

void CheckWritable(const Mesh& mesh, mesh::Report& report) {
    if (auto failure = mesh::Validate(mesh)) throw Fail(std::move(failure->code), std::move(failure->message));
    const auto degenerate = EachTriangle(mesh, [](auto, auto, auto) {});
    if (degenerate == mesh.triangleCount()) throw Fail("no_triangles", "The mesh has no triangles to print; a point cloud cannot be written.");
    const auto drop = [&](bool present, const char* name) {
        if (present) report.emplace_back(name, "true");
    };
    drop(!mesh.normals.empty(), "vertex_normals_dropped");
    drop(!mesh.uvs.empty(), "texture_coordinates_dropped");
    drop(!mesh.colors.empty(), "vertex_colors_dropped");
    AddCount(report, "degenerate_triangles_dropped", degenerate);
    if (!report.empty()) report.emplace_back("lossy_output", "true");
}
} // namespace detail
} // namespace arken::fmt::threemf
