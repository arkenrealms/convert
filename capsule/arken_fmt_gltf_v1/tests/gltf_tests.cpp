#include "arken_fmt_gltf_v1/gltf.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace {
namespace gltf = arken::fmt::gltf;
namespace mesh = arken::fmt::mesh;
namespace registry = arken::file_conversion::v1::registry;
using mesh::Mesh;
using Floats = std::vector<float>;
using Indices = std::vector<std::uint32_t>;
using Colors = std::vector<std::uint8_t>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
mesh::Bytes Raw(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::string Value(const mesh::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
std::string Replace(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    Check(at != std::string::npos, "test text not found: " + std::string(from));
    return text.replace(at, from.size(), to);
}

// --- Building files ---
std::string Le(std::uint64_t v, int size) {
    std::string out;
    for (int i = 0; i < size; ++i) out += static_cast<char>(v >> (8 * i) & 0xff);
    return out;
}
std::string F(std::initializer_list<float> values) {
    std::string out;
    for (const float v : values) out += Le(std::bit_cast<std::uint32_t>(v), 4);
    return out;
}
std::string Ints(std::initializer_list<int> values, int size) {
    std::string out;
    for (const int v : values) out += Le(static_cast<std::uint64_t>(static_cast<std::int64_t>(v)), size);
    return out;
}
std::string Base64(std::string_view in) {
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 3) {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) v = v << 8 | (i + k < in.size() ? static_cast<unsigned char>(in[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += i + k <= in.size() ? alphabet[v >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}
std::string Container(std::string json, std::string_view binary, bool withBinary = true) {
    while (json.size() % 4) json += ' ';
    std::string body = Le(json.size(), 4) + "JSON" + json;
    if (withBinary) body += Le(binary.size(), 4) + std::string("BIN\0", 4) + std::string(binary);
    return "glTF" + Le(2, 4) + Le(12 + body.size(), 4) + body;
}
struct Builder {
    std::string binary, views, accessors, primitives, rest = R"("nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0)";
    int viewCount = 0, accessorCount = 0;
    int view(std::string_view bytes, int stride = 0) {
        while (binary.size() % 4) binary += '\0';
        views += (views.empty() ? "" : ",") + ("{\"buffer\":0,\"byteOffset\":" + std::to_string(binary.size())) + ",\"byteLength\":" + std::to_string(bytes.size())
            + (stride ? ",\"byteStride\":" + std::to_string(stride) : "") + "}";
        binary += bytes;
        return viewCount++;
    }
    int accessor(std::string_view record) {
        accessors += (accessors.empty() ? "" : ",") + std::string(record);
        return accessorCount++;
    }
    int accessor(int view, int type, int count, std::string_view shape, std::string_view more = "") {
        return accessor("{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(type) + ",\"count\":" + std::to_string(count) + ",\"type\":\""
            + std::string(shape) + "\"" + std::string(more) + "}");
    }
    void primitive(std::string_view attributes, std::string_view more = "") {
        primitives += (primitives.empty() ? "" : ",") + ("{\"attributes\":{" + std::string(attributes)) + "}" + std::string(more) + "}";
    }
    [[nodiscard]] std::string json(std::string_view uri = "") const {
        return "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":" + std::to_string(binary.size()) + std::string(uri) + "}],\"bufferViews\":[" + views
            + "],\"accessors\":[" + accessors + "],\"meshes\":[{\"name\":\"m\",\"primitives\":[" + primitives + "]}]," + rest + "}";
    }
    [[nodiscard]] std::string embedded() const { return json(",\"uri\":\"data:application/octet-stream;base64," + Base64(binary) + "\""); }
    [[nodiscard]] std::string glb() const { return Container(json(), binary); }
};
const std::initializer_list<float> square = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
Builder Square(std::string_view more = "") { // four corners; POSITION is accessor 0
    Builder b;
    b.accessor(b.view(F(square)), 5126, 4, "VEC3");
    if (!more.empty()) b.primitive("\"POSITION\":0", more);
    return b;
}

// Both containers must agree, so every positive case runs through both.
mesh::ReadResult Reads(const Builder& b) {
    auto result = gltf::ReadGlb(Raw(b.glb()));
    Check(bool(result), "rejected: " + (result ? "" : result.failure->message) + " " + b.json());
    Check(!mesh::Validate(result.mesh), "reader broke an invariant");
    const auto other = gltf::ReadGltf(Raw(b.embedded()));
    Check(other && other.report == result.report && other.mesh.positions == result.mesh.positions && other.mesh.normals == result.mesh.normals
        && other.mesh.uvs == result.mesh.uvs && other.mesh.colors == result.mesh.colors && other.mesh.triangles == result.mesh.triangles, "GLB and glTF differ");
    return result;
}
void Failed(const mesh::ReadResult& result, std::string_view code, std::string_view shown) {
    Check(!result, "accepted instead of " + std::string(code) + ": " + std::string(shown.substr(0, 900)));
    Check(result.failure->code == code, "expected " + std::string(code) + " but got " + result.failure->code + ": " + std::string(shown.substr(0, 900)));
    Check(!result.failure->message.empty() && result.mesh.positions.empty() && result.report.empty(), "partial failure result");
}
void Fails(const Builder& b, std::string_view code, const gltf::Limits& limits = {}) {
    Failed(gltf::ReadGlb(Raw(b.glb()), limits), code, b.json());
    Failed(gltf::ReadGltf(Raw(b.embedded()), limits), code, b.json());
}
void FailsText(std::string_view json, std::string_view code) { Failed(gltf::ReadGltf(Raw(json)), code, json); }

std::uint32_t Next(std::uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 7;
}
bool SameBits(const Floats& a, const Floats& b) { return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(float))); }
bool Near(const Floats& a, const Floats& b, float tolerance = 1e-6f) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!(std::fabs(a[i] - b[i]) <= tolerance)) return false;
    return true;
}
Mesh Make(unsigned attributes, std::size_t vertices, std::uint32_t seed) {
    Mesh m;
    m.name = "caf\xc3\xa9 \"q\" \\";
    for (std::size_t v = 0; v < vertices; ++v) {
        for (int k = 0; k < 3; ++k) m.positions.push_back(std::ldexp(static_cast<float>(Next(seed)) - 1.6e7f, static_cast<int>(Next(seed) % 200) - 120));
        if (attributes & 1) {
            double n[3], length = 0;
            for (auto& x : n) x = static_cast<double>(Next(seed)) - 1.6e7;
            for (const auto x : n) length += x * x;
            for (const auto x : n) m.normals.push_back(static_cast<float>(x / std::sqrt(length)));
        }
        for (int k = 0; k < 2 && (attributes & 2); ++k) m.uvs.push_back(static_cast<float>(Next(seed) % 65537) / 65536.0f);
        for (int k = 0; k < 4 && (attributes & 4); ++k) m.colors.push_back(static_cast<std::uint8_t>(Next(seed)));
    }
    m.positions[0] = std::numeric_limits<float>::max();
    m.positions[1] = std::numeric_limits<float>::denorm_min();
    m.positions[2] = -0.0f;
    if (attributes & 8) return m;
    for (std::size_t i = 0; i < vertices + vertices / 2 * 3; ++i) m.triangles.push_back(static_cast<std::uint32_t>(i < vertices ? i : Next(seed) % vertices));
    m.triangles.resize(m.triangles.size() / 3 * 3);
    return m;
}
void RoundTrips() {
    for (unsigned attributes = 0; attributes < 16; ++attributes)
        for (const std::size_t vertices : {3u, 90u, 91u, 65535u, 65536u}) {
            if (vertices > 100 && attributes % 7) continue;
            const auto m = Make(attributes, vertices, 11 + attributes);
            for (const bool container : {true, false}) {
                const auto written = container ? gltf::WriteGlb(m) : gltf::WriteGltf(m);
                Check(bool(written) && written.report.empty(), "write failed");
                const auto text = Text(written.bytes);
                const auto back = container ? gltf::ReadGlb(written.bytes) : gltf::ReadGltf(written.bytes);
                Check(bool(back), "own output rejected");
                Check(SameBits(back.mesh.positions, m.positions) && SameBits(back.mesh.normals, m.normals) && back.mesh.uvs == m.uvs && back.mesh.colors == m.colors
                    && back.mesh.triangles == m.triangles && back.mesh.name == m.name, "round trip changed the mesh");
                Check((container ? gltf::WriteGlb(back.mesh) : gltf::WriteGltf(back.mesh)).bytes == written.bytes, "output is not deterministic");
                if (!m.triangles.empty()) Check((text.find("\"componentType\":5125") != std::string::npos) == (vertices > 65535), "index width");
                Check((text.find("\"mode\":0") != std::string::npos) == m.triangles.empty(), "drawing mode");
                Check(!container || text.size() % 4 == 0, "GLB alignment");
            }
        }
}
void Writer() {
    Mesh m;
    m.positions = {0, -1, 2, 1.5f, 0, 0, 0, 1, 0.1f};
    m.triangles = {0, 1, 2};
    const auto text = Text(gltf::WriteGltf(m).bytes);
    Check(text.starts_with(R"({"asset":{"version":"2.0","generator":"arken convert"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"mode":4}]}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,-1,0],"max":[1.5,1,2]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},{"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],"buffers":[{"byteLength":44,"uri":"data:application/octet-stream;base64,)")
        && text.ends_with("AAABAAIAAAA=\"}]}\n"), "document text: " + text);
    // Normals: rescaled, computed from the triangle, or arbitrary for a vertex without one.
    m.positions.insert(m.positions.end(), {5, 5, 5});
    m.normals = {0, 0, 2, 0, 0, 0, 0.0f, 1.0005f, 0, 0, 0, 0};
    m.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0, 5, 5, 5};
    const auto fixed = gltf::WriteGlb(m);
    Check(Value(fixed.report, "vertex_normals_rescaled") == "1" && Value(fixed.report, "vertex_normals_computed_for_output") == "1"
        && Value(fixed.report, "vertex_normals_arbitrary") == "1", "normal repair report");
    Check(gltf::ReadGlb(fixed.bytes).mesh.normals == Floats({0, 0, 1, 0, 0, 1, 0, 1.0005f, 0}), "normal repair");
    m.name = "a\xff";
    Check(Value(gltf::WriteGlb(m).report, "name_characters_replaced") == "true", "invalid UTF-8 name not reported");
    Check(gltf::ReadGlb(gltf::WriteGlb(m).bytes).mesh.name == "a?", "invalid UTF-8 name");
    auto bad = m;
    bad.triangles[0] = 4;
    Check(gltf::WriteGlb(bad).failure->code == "invalid_mesh" && gltf::WriteGltf(bad).failure->code == "invalid_mesh", "invalid mesh written");
    Check(gltf::WriteGlb(Mesh{}).failure->code == "empty_mesh", "empty mesh written");
    for (const bool container : {true, false}) {
        const auto write = [&](const mesh::Limits& limits) { return container ? gltf::WriteGlb(m, limits) : gltf::WriteGltf(m, limits); };
        mesh::Limits limits;
        limits.maximumOutputBytes = write({}).bytes.size();
        Check(bool(write(limits)), "output at the limit rejected");
        --limits.maximumOutputBytes;
        const auto over = write(limits);
        Check(!over && over.failure->code == "output_limit" && over.bytes.empty(), "output limit ignored");
        limits.maximumOutputBytes = 1;
        Check(write(limits).failure->code == "output_limit", "tiny output limit");
    }
}

void Accessors() {
    // Every component type, plain and normalized, as POSITION, NORMAL, TEXCOORD_0 and COLOR_0.
    struct Case { int type, size; double scale; bool isSigned; };
    for (const auto& c : {Case{5120, 1, 127, true}, Case{5121, 1, 255, false}, Case{5122, 2, 32767, true}, Case{5123, 2, 65535, false}, Case{5125, 4, 4294967295.0, false}})
        for (const bool normalized : {false, true}) {
            const int low = c.isSigned ? -(1 << (8 * c.size - 1)) : 0, high = c.isSigned ? (1 << (8 * c.size - 1)) - 1 : c.size == 4 ? -1 : (1 << (8 * c.size)) - 1;
            const int stride = c.size == 1 ? 4 : c.size == 2 ? 8 : 12;
            std::string data;
            for (const auto& v : {std::array{low, 1, 2}, std::array{high, 0, 3}, std::array{0, 100, high}}) {
                data += Ints({v[0], v[1], v[2]}, c.size);
                data.resize((data.size() + static_cast<std::size_t>(stride) - 1) / static_cast<std::size_t>(stride) * static_cast<std::size_t>(stride));
            }
            Builder b;
            const std::string flag = normalized ? ",\"normalized\":true" : "";
            const int view = b.view(data, stride);
            b.accessor(view, c.type, 3, "VEC3", flag);
            b.accessor(view, c.type, 3, "VEC2", flag);
            b.primitive("\"POSITION\":0,\"NORMAL\":0,\"TEXCOORD_0\":1,\"COLOR_0\":0");
            const auto r = Reads(b);
            const double top = c.size == 4 ? 4294967295.0 : high;
            const auto of = [&](double v) { return static_cast<float>(normalized ? std::max(v / c.scale, -1.0) : v); };
            const Floats expected{of(low), of(1), of(2), of(top), of(0), of(3), of(0), of(100), of(top)};
            Check(r.mesh.positions == expected && r.mesh.normals == expected, "integer accessor " + std::to_string(c.type));
            Check(r.mesh.uvs == Floats({of(low), 1.0f - of(1), of(top), 1.0f - of(0), of(0), 1.0f - of(100)}), "integer texture coordinates");
            const auto byte = [&](double v) { return static_cast<std::uint8_t>(std::lround(std::min(1.0, std::max(v / c.scale, 0.0)) * 255)); };
            Check(r.mesh.colors == Colors({byte(low), byte(1), byte(2), 255, 255, 0, byte(3), 255, 0, byte(100), 255, 255}), "integer colours");
            Check(Value(r.report, "integer_colors_without_normalized_flag") == (normalized ? "" : "1"), "colour flag report");
        }
    // Float attributes, interleaved, with values that must be repaired.
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    Builder b;
    const int view = b.view(F({0, 0, 0, 0, 0, 1, 0.25f, 0.25f, 0.5f, 2, 0, 0.5f, 1, 0, 0, nan, 0, 1, inf, 1, 1, -1, nan, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0}), 48);
    b.accessor(view, 5126, 3, "VEC3");
    b.accessor(view, 5126, 3, "VEC3", ",\"byteOffset\":12");
    b.accessor(view, 5126, 3, "VEC2", ",\"byteOffset\":24");
    b.accessor(view, 5126, 3, "VEC4", ",\"byteOffset\":32");
    b.primitive("\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"COLOR_0\":3,\"TANGENT\":3,\"_X\":3");
    auto r = Reads(b);
    Check(r.mesh.positions == Floats({0, 0, 0, 1, 0, 0, 0, 1, 0}) && r.mesh.normals == Floats({0, 0, 1, 0, 0, 1, 0, 1, 0})
        && r.mesh.uvs == Floats({0.25f, 0.75f, 0, 0, 1, 1}) && r.mesh.colors == Colors({128, 255, 0, 128, 255, 0, 255, 255, 0, 0, 0, 0}), "interleaved floats");
    Check(Value(r.report, "attribute_values_replaced") == "2" && Value(r.report, "color_values_clamped") == "3" && Value(r.report, "attributes_ignored") == "2", "repair counts");

    // Sparse, over a view and over zeros, for vertices and for indices.
    b = Square();
    const int at = b.view(Ints({1, 3}, 2)), values = b.view(F({9, 8, 7, 6, 5, 4}));
    const auto sparse = [&](std::string_view head) {
        return std::string(head) + ",\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"sparse\":{\"count\":2,\"indices\":{\"bufferView\":" + std::to_string(at)
            + ",\"componentType\":5123},\"values\":{\"bufferView\":" + std::to_string(values) + "}}}";
    };
    const int patched = b.accessor(sparse("{\"bufferView\":0")), sparseOnly = b.accessor(sparse("{\"byteOffset\":0"));
    b.primitive("\"POSITION\":" + std::to_string(patched), ",\"mode\":5");
    b.primitive("\"POSITION\":" + std::to_string(sparseOnly), ",\"mode\":5");
    r = Reads(b);
    Check(r.mesh.positions == Floats({0, 0, 0, 9, 8, 7, 1, 1, 0, 6, 5, 4, 0, 0, 0, 9, 8, 7, 0, 0, 0, 6, 5, 4}), "sparse accessors");
    for (const int size : {1, 2, 4}) {
        Builder s = Square();
        const int where = s.view(Ints({1, 2, 5}, size)), what = s.view(Ints({1, 2, 3}, size));
        const auto type = std::to_string(size == 1 ? 5121 : size == 2 ? 5123 : 5125);
        const int list = s.accessor("{\"componentType\":" + type + ",\"count\":6,\"type\":\"SCALAR\",\"sparse\":{\"count\":3,\"indices\":{\"bufferView\":" + std::to_string(where)
            + ",\"componentType\":" + type + "},\"values\":{\"bufferView\":" + std::to_string(what) + "}}}");
        s.primitive("\"POSITION\":0", ",\"indices\":" + std::to_string(list));
        Check(Reads(s).mesh.triangles == Indices({0, 1, 2, 0, 0, 3}), "sparse indices");
    }
    auto text = b.embedded();
    for (const auto& [from, to] : {std::pair{"\"sparse\":{\"count\":2", "\"sparse\":{\"count\":0"}, {"\"sparse\":{\"count\":2", "\"sparse\":{\"count\":5"}, {"\"componentType\":5123},", "\"componentType\":5122},"}})
        FailsText(Replace(text, from, to), "invalid_accessor");
    FailsText(Replace(text, "\"values\":", "\"x\":"), "invalid_accessor");
    Builder unordered = Square();
    const int bad = unordered.view(Ints({3, 3}, 2)), outside = unordered.view(Ints({1, 4}, 2)), v = unordered.view(F({9, 8, 7, 6, 5, 4}));
    for (const int which : {bad, outside}) {
        auto copy = unordered;
        const int a = copy.accessor("{\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"sparse\":{\"count\":2,\"indices\":{\"bufferView\":" + std::to_string(which)
            + ",\"componentType\":5123},\"values\":{\"bufferView\":" + std::to_string(v) + "}}}");
        copy.primitive("\"POSITION\":" + std::to_string(a));
        Fails(copy, "invalid_accessor");
    }
}
void Primitives() {
    auto b = Square();
    b.accessor(b.view(Ints({0, 1, 3, 2, 0}, 1)), 5121, 5, "SCALAR");
    const auto triangles = [&](std::string_view more) {
        auto copy = b;
        copy.primitive("\"POSITION\":0", more);
        return Reads(copy);
    };
    Check(triangles(",\"indices\":1,\"mode\":5").mesh.triangles == Indices({0, 1, 3, 1, 2, 3, 3, 2, 0}), "strip");
    Check(triangles(",\"indices\":1,\"mode\":6").mesh.triangles == Indices({1, 3, 0, 3, 2, 0, 2, 0, 0}), "fan");
    Check(triangles(",\"mode\":6").mesh.triangles == Indices({1, 2, 0, 2, 3, 0}), "fan without indices");
    auto r = triangles(",\"indices\":1");
    Check(r.mesh.triangles == Indices({0, 1, 2}) && r.mesh.positions == Floats({0, 0, 0, 1, 0, 0, 0, 1, 0}) && Value(r.report, "primitives_with_incomplete_triangle") == "1"
        && Value(r.report, "unused_vertices_dropped") == "1", "incomplete list");

    // Points and lines are counted beside triangles; points alone make a point cloud; lines alone nothing.
    auto mixed = Square(",\"mode\":0");
    for (const int mode : {1, 2, 3, 4}) mixed.primitive("\"POSITION\":0", ",\"mode\":" + std::to_string(mode));
    mixed.primitive("\"NORMAL\":0");
    r = Reads(mixed);
    Check(r.mesh.triangleCount() == 1 && Value(r.report, "point_primitives_skipped") == "1" && Value(r.report, "line_primitives_skipped") == "3"
        && Value(r.report, "primitives_without_positions_skipped") == "1", "skipped primitives");
    r = Reads(Square(",\"mode\":0"));
    Check(r.mesh.triangles.empty() && r.mesh.positions == Floats(square) && Value(r.report, "point_primitives") == "1", "point cloud");
    Fails(Square(",\"mode\":1"), "empty_mesh");
    Fails(Square(",\"mode\":7"), "invalid_document");

    // Primitives that share accessors share vertices. Missing attributes are filled in and counted.
    b = Square();
    b.accessor(b.view(Ints({0, 1, 2}, 4)), 5125, 3, "SCALAR");
    b.accessor(b.view(Ints({0, 2, 3}, 2)), 5123, 3, "SCALAR");
    b.accessor(b.view(F({0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0})), 5126, 4, "VEC3");
    b.accessor(b.view(F({0, 0, 0, 0, 0, 0, 0, 0})), 5126, 4, "VEC2");
    b.accessor(b.view(Ints({1, 2, 3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 10, 11, 12, 0}, 1), 4), 5121, 4, "VEC3", ",\"normalized\":true");
    b.primitive("\"POSITION\":0", ",\"indices\":1");
    b.primitive("\"POSITION\":0,\"NORMAL\":3,\"TEXCOORD_0\":4,\"COLOR_0\":5", ",\"indices\":2,\"material\":0");
    b.primitive("\"POSITION\":0", ",\"indices\":2,\"targets\":[{},{}]");
    b.rest += ",\"materials\":[{}],\"cameras\":[{},{}],\"animations\":[{}],\"skins\":[{}],\"textures\":[{}],\"images\":[{\"uri\":\"data:,\"},{\"bufferView\":0}]";
    r = Reads(b);
    Check(r.mesh.vertexCount() == 7 && r.mesh.triangles == Indices({0, 1, 2, 0, 2, 3, 4, 5, 6}), "shared vertices");
    Check(r.mesh.normals == Floats({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0}) && Value(r.report, "vertex_normals_computed") == "4", "filled normals");
    Check(r.mesh.uvs == Floats({0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1}) && Value(r.report, "vertices_without_texture_coordinate") == "4", "filled coordinates");
    Check(r.mesh.colors[15] == 255 && r.mesh.colors[16] == 1 && r.mesh.colors[19] == 255 && r.mesh.colors[26] == 12 && Value(r.report, "vertices_without_color") == "4", "filled colours");
    Check(Value(r.report, "morph_targets_ignored") == "2" && Value(r.report, "materials_ignored") == "1" && Value(r.report, "cameras_ignored") == "2"
        && Value(r.report, "animations_ignored") == "1" && Value(r.report, "skins_ignored") == "1" && Value(r.report, "textures_ignored") == "1"
        && Value(r.report, "images_ignored") == "2", "ignored content");
    // A few triangles from the end of a long accessor of zeros.
    Builder sparse = Square();
    const int far = sparse.accessor("{\"componentType\":5126,\"count\":4000000000,\"type\":\"VEC3\"}");
    sparse.accessor(sparse.view(Ints({-300000000, -300000001, 7}, 4)), 5125, 3, "SCALAR");
    sparse.primitive("\"POSITION\":" + std::to_string(far), ",\"indices\":2");
    Check(Reads(sparse).mesh.triangles == Indices({2, 1, 0}), "distant vertices");
    sparse = Square();
    sparse.accessor("{\"componentType\":5126,\"count\":4000000000,\"type\":\"VEC3\"}");
    sparse.primitive("\"POSITION\":1");
    Fails(sparse, "limit_exceeded");
    sparse.primitives.clear();
    sparse.primitive("\"POSITION\":1", ",\"mode\":0");
    Fails(sparse, "limit_exceeded");
}
void Scenes() {
    auto b = Square(",\"mode\":6");
    b.accessor(b.view(F({0, 0, 1, 0, 0, 1, 0, 0.6f, 0.8f, 0, 0, 0})), 5126, 4, "VEC3");
    b.primitives.clear();
    b.primitive("\"POSITION\":0,\"NORMAL\":1", ",\"mode\":6");
    const auto with = [&](std::string_view rest) {
        auto copy = b;
        copy.rest = rest;
        return copy;
    };
    // Parent rotation about z by 90 degrees after a child translation; then the same as a matrix.
    auto r = Reads(with(R"("nodes":[{"rotation":[0,0,1,1],"children":[1]},{"mesh":0,"translation":[10,0,0],"scale":[1,1,2]}],"scenes":[{"nodes":[0]}])"));
    const Floats turned{0, 10, 0, 0, 11, 0, -1, 11, 0, -1, 10, 0};
    Check(Near(r.mesh.positions, turned, 1e-5f) && r.mesh.triangles == Indices({1, 2, 0, 2, 3, 0}), "composed transform");
    const float s = 1.0f / std::sqrt(0.36f + 0.16f);
    Check(Near(r.mesh.normals, {0, 0, 1, 0, 0, 1, -0.6f * s, 0, 0.4f * s, 0, 0, 0}), "transformed normals");
    r = Reads(with(R"("nodes":[{"matrix":[0,1,0,0,-1,0,0,0,0,0,1,0,0,0,0,1],"children":[1]},{"mesh":0,"matrix":[1,0,0,0,0,1,0,0,0,0,2,0,10,0,0,1]}],"scenes":[{"nodes":[0]}])"));
    Check(r.mesh.positions == turned, "matrix transform");
    r = Reads(with(R"("nodes":[{"mesh":0,"scale":[1,1,-1]},{"mesh":0,"scale":[0,1,1]},{"mesh":0,"rotation":[0,0,0,0],"name":"n"}],"scenes":[{"nodes":[0,1,2]}])"));
    Check(r.mesh.triangles == Indices({1, 0, 2, 2, 0, 3, 5, 6, 4, 6, 7, 4, 9, 10, 8, 10, 11, 8}), "mirrored winding");
    Check(r.mesh.normals[2] == -1 && r.mesh.normals[14] == 0 && Value(r.report, "zero_rotations_ignored") == "1" && Value(r.report, "mesh_instances") == "3" && r.mesh.name == "m",
        "mirrored normals");

    // Scene choice.
    const std::string nodes = R"("nodes":[{"mesh":0},{"mesh":0,"translation":[5,0,0]},{"translation":[0,7,0],"children":[0]}])";
    r = Reads(with(nodes + R"(,"scenes":[{"nodes":[2]},{"nodes":[1]}],"scene":1)"));
    Check(r.mesh.positions[0] == 5 && Value(r.report, "scenes_ignored") == "1" && Value(r.report, "nodes_outside_scene") == "2", "default scene");
    Check(Reads(with(nodes + R"(,"scenes":[{"nodes":[2]},{"nodes":[1]}])")).mesh.positions[1] == 7, "first scene");
    r = Reads(with(nodes));
    Check(r.mesh.vertexCount() == 8 && r.mesh.positions[0] == 5 && r.mesh.positions[13] == 7, "root nodes");
    Check(Reads(with("\"extras\":{}")).mesh.vertexCount() == 4, "meshes without nodes");
    Fails(with(nodes + R"(,"scenes":[{"nodes":[2]}],"scene":1)"), "index_range");
    Fails(with(nodes + R"(,"scenes":[{"nodes":[3]}])"), "index_range");
    Fails(with(nodes + R"(,"scenes":[{"nodes":[0,2]}])"), "invalid_hierarchy");
    Fails(with(nodes + R"(,"scenes":[{}])"), "empty_mesh");
    Fails(with(R"("nodes":[{"mesh":0,"children":[1]},{"children":[0]}],"scenes":[{"nodes":[0]}])"), "invalid_hierarchy");
    Fails(with(R"("nodes":[{"mesh":0,"children":[1]},{"children":[0]}])"), "invalid_hierarchy");
    Fails(with(R"("nodes":[{"mesh":1}])"), "index_range");
    Fails(with(R"("nodes":[{"mesh":0,"scale":[1,1]}])"), "invalid_document");
    Fails(with(R"("nodes":[{"mesh":0,"matrix":[1,0,0,1,0,1,0,0,0,0,1,0,0,0,0,1]}])"), "unsupported_variant");
    Fails(with(R"("nodes":[{"mesh":0,"scale":[1e200,1,1]}])"), "non_finite_coordinate");
    Fails(with(R"("nodes":[{"mesh":0,"scale":[1e999,1,1]}])"), "invalid_document");
    // A chain of nodes at and beyond the depth limit.
    for (const int depth : {1024, 1025}) {
        std::string chain = "\"nodes\":[";
        for (int i = 0; i + 1 < depth; ++i) chain += "{\"children\":[" + std::to_string(i + 1) + "]},";
        const auto deep = with(chain + "{\"mesh\":0}]");
        if (depth == 1024) Check(Reads(deep).mesh.vertexCount() == 4, "deep hierarchy");
        else Fails(deep, "limit_exceeded");
    }
    // Instances from accessors.
    auto many = b;
    const int t = many.accessor(many.view(F({1, 0, 0, 2, 0, 0})), 5126, 2, "VEC3"), q = many.accessor(many.view(Ints({0, 0, 127, 0, 0, 0, 0, 127}, 1)), 5120, 2, "VEC4", ",\"normalized\":true");
    many.rest = "\"nodes\":[{\"mesh\":0,\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":" + std::to_string(t) + ",\"ROTATION\":" + std::to_string(q)
        + "}}}}],\"extensionsUsed\":[\"EXT_mesh_gpu_instancing\",\"KHR_materials_unlit\"],\"extensionsRequired\":[\"EXT_mesh_gpu_instancing\"]";
    r = Reads(many);
    Check(r.mesh.vertexCount() == 8 && Near(r.mesh.positions, {1, 0, 0, 0, 0, 0, 0, -1, 0, 1, -1, 0, 2, 0, 0, 3, 0, 0, 3, 1, 0, 2, 1, 0})
        && Value(r.report, "extensions_ignored") == "1" && Value(r.report, "mesh_instances") == "2", "instanced node");
    auto tagged = many;
    tagged.rest = Replace(many.rest, "\"TRANSLATION\"", "\"_FEATURE_ID_0\":0,\"TRANSLATION\"");
    const auto tags = Reads(tagged);
    Check(tags.mesh.positions == r.mesh.positions && Value(r.report, "attributes_ignored").empty() && Value(tags.report, "attributes_ignored") == "1", "instance attribute ignored without a report");
    many.rest = Replace(many.rest, "\"ROTATION\":" + std::to_string(q), "\"SCALE\":0");
    Fails(many, "invalid_accessor");
    r = Reads(with(R"("nodes":[{"mesh":0,"skin":0,"extensions":{"KHR_node_visibility":{"visible":false}}}])"));
    Check(Value(r.report, "hidden_nodes_included") == "1" && Value(r.report, "skinned_meshes_in_bind_shape") == "1", "hidden and skinned");
}
void Rejections() {
    const auto good = Square(",\"mode\":5").embedded();
    Check(bool(gltf::ReadGltf(Raw(good))) && bool(gltf::ReadGltf(Raw("\xef\xbb\xbf \r\n\t" + good + "\n"))), "plain file");
    const auto swap = [&](std::string_view from, std::string_view to, std::string_view code) { FailsText(Replace(good, from, to), code); };
    swap("\"2.0\"", "\"1.0\"", "unsupported_variant");
    swap("\"version\":\"2.0\"", "\"version\":\"2.0\",\"minVersion\":\"2.1\"", "unsupported_variant");
    swap("\"version\"", "\"verSion\"", "invalid_document");
    swap("{\"asset\":{\"version\":\"2.0\"},", "{", "invalid_document");
    swap("\"byteLength\":48,\"uri\"", "\"byteLength\":49,\"uri\"", "truncated");
    swap("\"byteLength\":48}", "\"byteLength\":49}", "invalid_accessor");
    swap("\"byteOffset\":0", "\"byteOffset\":4", "invalid_accessor");
    swap("\"byteOffset\":0", "\"byteOffset\":9007199254740992", "invalid_accessor");
    swap("\"byteOffset\":0", "\"byteOffset\":-1", "invalid_document");
    swap("\"byteOffset\":0", "\"byteOffset\":0.5", "invalid_document");
    swap("\"byteOffset\":0", "\"byteStride\":8", "invalid_accessor");
    swap("\"byteOffset\":0", "\"byteStride\":256", "invalid_accessor");
    swap("\"count\":4", "\"count\":5", "invalid_accessor");
    swap("\"count\":4", "\"count\":0", "invalid_accessor");
    swap("\"count\":4", "\"count\":4,\"byteOffset\":1", "invalid_accessor");
    swap("\"count\":4", "\"count\":1e300", "invalid_document");
    swap("\"count\":4", "\"count\":4294967295", "limit_exceeded");
    swap("5126", "5130", "unsupported_variant");
    swap("VEC3", "VEC2", "invalid_accessor");
    swap("VEC3", "MAT4", "invalid_accessor");
    swap("\"buffer\":0", "\"buffer\":1", "index_range");
    swap("\"bufferView\":0", "\"bufferView\":1", "index_range");
    swap("\"POSITION\":0", "\"POSITION\":1", "index_range");
    swap("\"POSITION\":0", "\"POSITION\":\"0\"", "invalid_document");
    swap("\"meshes\":[{", "\"meshes\":[1,{", "invalid_document");
    swap("\"meshes\":[", "\"meshes\":{},\"x\":[", "invalid_document");
    swap(";base64", "", "unsupported_variant");
    swap(";base64,", ";base64", "invalid_data_uri");
    swap(";base64,", ";base64,*", "invalid_data_uri");
    swap(";base64,A", ";base64,", "truncated");
    swap("\"uri\":\"data:", "\"uri\":\"box.bin?", "external_resource");
    swap("\"scene\":0", "\"images\":[{\"uri\":\"a.png\"}]", "external_resource");
    swap("\"uri\"", "\"url\"", "missing_buffer");
    swap("\"scene\":0", "\"scene\":0,\"scene\":0", "invalid_json");
    swap("\"scene\":0", "\"scene\":0,\"sc\\u0065ne\":0", "invalid_json"); // the same key, spelled differently
    Check(bool(gltf::ReadGltf(Raw(Replace(good, "data:application/octet", "DATA:application\\/octet")))), "escaped data URI");
    // Keys may be spelled with escapes; both a required and an optional one must be recognised.
    Check(bool(gltf::ReadGltf(Raw(Replace(good, "\"POSITION\"", "\"POSITI\\u004fN\"")))), "escaped attribute name");
    FailsText(Replace(good, "\"scene\":0", "\"sc\\u0065ne\":1"), "index_range");
    for (const std::string_view name : {"KHR_draco_mesh_compression", "EXT_meshopt_compression", "KHR_meshopt_compression", "ACME_new_geometry"}) {
        const auto r = gltf::ReadGltf(Raw(Replace(good, "\"scene\":0", "\"extensionsRequired\":[\"" + std::string(name) + "\"]")));
        Check(!r && r.failure->code == "unsupported_extension" && (r.failure->message.find(name) != std::string::npos) == !name.starts_with("ACME"), "required extension");
    }
    for (const std::string_view name : {"KHR_mesh_quantization", "KHR_texture_transform", "KHR_materials_unlit"})
        Check(bool(gltf::ReadGltf(Raw(Replace(good, "\"scene\":0", "\"extensionsRequired\":[\"" + std::string(name) + "\"]")))), "harmless extension rejected");
    // Compression without a fallback, though not declared as required; and with one, which is used.
    const std::string compressed = Replace(good, "\"mode\":5", "\"mode\":5,\"extensions\":{\"KHR_draco_mesh_compression\":{}}");
    Check(bool(gltf::ReadGltf(Raw(compressed))), "uncompressed fallback");
    FailsText(Replace(compressed, "\"bufferView\":0,", ""), "unsupported_extension");
    FailsText(Replace(Replace(good, "\"uri\"", "\"url\""), "\"byteOffset\":0", "\"extensions\":{\"EXT_meshopt_compression\":{}}"), "unsupported_extension");

    // JSON syntax.
    for (const std::string_view bad : {"[]", "\"a\"", "x"}) FailsText(bad, "invalid_json");
    for (const std::string_view cut : {" ", "{", "{\"a", "{\"a\"", "{\"a\":", "{\"a\":1", "{\"a\":[", "{\"a\":\"\\", "{\"a\":\"\\u12", "{\"a\":-", "{\"a\":1.", "{\"a\":1e", "{\"a\":tru"}) FailsText(cut, "truncated");
    for (const std::string_view bad : {"{\"a\":01}", "{\"a\":+1}", "{\"a\":.5}", "{\"a\":1.}", "{\"a\":1e}", "{\"a\":nul}", "{\"a\":nan}", "{\"a\":1,}", "{\"a\":[1,]}", "{\"a\":[1 2]}", "{a:1}", "{\"a\" 1}",
             "{\"a\":\"\\x\"}", "{\"a\":\"\\u12g4\"}", "{\"a\":\"\n\"}", "{}x", "{} {}", "{\"a\":1 \"b\":2}", "{,}", "{'a':1}", "{\"a\":1]"})
        FailsText(bad, "invalid_json");
    FailsText("{}", "invalid_document");
    for (const int depth : {127, 128}) // the root object is one level
        FailsText("{\"a\":" + std::string(static_cast<std::size_t>(depth), '[') + std::string(static_cast<std::size_t>(depth), ']') + "}", depth == 127 ? "invalid_document" : "limit_exceeded");
    FailsText("{\"a\":" + std::string(1'000'000, '['), "limit_exceeded");
    const auto named = gltf::ReadGltf(Raw(Replace(good, "\"name\":\"m\"", R"("name":" \u0041\n\"\\\/\ud83d\ude00\ud800 \u00e9\u20ac\t")")));
    Check(named && named.mesh.name == "A \"\\/\xf0\x9f\x98\x80\xef\xbf\xbd \xc3\xa9\xe2\x82\xac", "name escapes: " + named.mesh.name);
    const auto longName = gltf::ReadGltf(Raw(Replace(good, "\"name\":\"m\"", "\"name\":\"a" + std::string(300, '\xc3') + "\"")));
    Check(longName && longName.mesh.name == "a" + std::string(199, '?'), "long invalid name");
    std::string wide = "a";
    for (int i = 0; i < 150; ++i) wide += "\xc3\xa9";
    Check(gltf::ReadGltf(Raw(Replace(good, "\"name\":\"m\"", "\"name\":\"" + wide + "\""))).mesh.name == wide.substr(0, 199), "name cut at a character");

    // Non-finite coordinates, foreign vertices, mismatched attributes, bad index types.
    Builder b;
    b.accessor(b.view(F({0, 0, 0, std::numeric_limits<float>::infinity(), 0, 0, 0, 0, 0})), 5126, 3, "VEC3");
    b.primitive("\"POSITION\":0");
    Fails(b, "non_finite_coordinate");
    b = Square();
    b.accessor(b.view(Ints({0, 1, 4}, 2)), 5123, 3, "SCALAR");
    b.accessor(b.view(Ints({0, 1, 2}, 2)), 5122, 3, "SCALAR");
    b.accessor(b.view(F({0, 0, 1, 0, 0, 1, 0, 0, 1})), 5126, 3, "VEC3");
    const auto primitive = [&](std::string_view attributes, std::string_view more) {
        auto copy = b;
        copy.primitive(attributes, more);
        return copy;
    };
    Fails(primitive("\"POSITION\":0", ",\"indices\":1"), "index_range");
    Fails(primitive("\"POSITION\":0", ",\"indices\":2"), "invalid_accessor");
    Fails(primitive("\"POSITION\":0", ",\"indices\":0"), "invalid_accessor");
    Fails(primitive("\"POSITION\":0,\"NORMAL\":3", ""), "invalid_accessor");
}
void Containers() {
    const auto b = Square(",\"mode\":5");
    const auto good = b.glb();
    const auto fails = [](const std::string& file, std::string_view code) { Failed(gltf::ReadGlb(Raw(file)), code, file); };
    auto r = gltf::ReadGlb(Raw(good + "tail"));
    Check(r && Value(r.report, "trailing_bytes_ignored") == "4", "trailing bytes");
    auto extra = good + Le(4, 4) + "XTRA" + "abcd";
    extra.replace(8, 4, Le(extra.size(), 4));
    r = gltf::ReadGlb(Raw(extra));
    Check(r && Value(r.report, "unknown_chunks_skipped") == "1", "unknown chunk");
    // JSON padded with zeros, a binary chunk longer than the buffer, and a data URI inside a GLB.
    auto zeroPadded = b.json();
    zeroPadded.append(8 - zeroPadded.size() % 4, '\0');
    Check(bool(gltf::ReadGlb(Raw(Container(zeroPadded, b.binary + "12")))), "padding");
    Check(bool(gltf::ReadGlb(Raw(Container(b.embedded(), "", false)))), "GLB with a data URI");
    fails(Container(b.json(), "", false), "missing_buffer");
    fails(Container(b.json(), b.binary.substr(1)), "truncated");
    FailsText(good, "wrong_magic");
    fails(b.embedded(), "wrong_magic");
    fails(Replace(good, std::string("glTF\2", 5), std::string("glTF\1", 5)), "unsupported_variant");
    fails(Replace(good, "JSON", "BIN\1"), "invalid_container");
    fails("glTF" + Le(2, 4) + Le(12, 4), "invalid_container");
    auto cut = good;
    cut.replace(8, 4, Le(good.size() - 4, 4));
    fails(cut, "invalid_container");
    cut.replace(8, 4, Le(good.size() + 1, 4));
    fails(cut, "truncated");
    cut = good;
    cut.replace(12, 4, Le(0xffffffffu, 4));
    fails(cut, "invalid_container");
    cut = good + "abc";
    cut.replace(8, 4, Le(cut.size(), 4));
    fails(cut, "invalid_container");
}
void LimitBoundaries() {
    auto b = Square(",\"mode\":5"); // 4 vertices and 2 triangles each, drawn twice
    b.rest = R"("nodes":[{"mesh":0},{"mesh":0}])";
    const auto probe = [&](auto member, std::uint64_t enough) {
        gltf::Limits limits;
        member(limits) = static_cast<std::remove_reference_t<decltype(member(limits))>>(enough);
        Check(bool(gltf::ReadGltf(Raw(b.embedded()), limits)), "rejected at a limit");
        member(limits) = static_cast<std::remove_reference_t<decltype(member(limits))>>(enough - 1);
        Failed(gltf::ReadGltf(Raw(b.embedded()), limits), "limit_exceeded", "limit");
    };
    probe([](gltf::Limits& l) -> auto& { return l.mesh.maximumVertices; }, 8);
    probe([](gltf::Limits& l) -> auto& { return l.mesh.maximumTriangles; }, 4);
    probe([](gltf::Limits& l) -> auto& { return l.maximumPrimitiveVisits; }, 4);
    probe([](gltf::Limits& l) -> auto& { return l.maximumJsonDepth; }, 6);
    probe([](gltf::Limits& l) -> auto& { return l.maximumJsonValues; }, 31);
    gltf::Limits limits;
    limits.mesh.maximumSourceBytes = b.glb().size();
    Check(bool(gltf::ReadGlb(Raw(b.glb()), limits)), "source at the limit rejected");
    --limits.mesh.maximumSourceBytes;
    Failed(gltf::ReadGlb(Raw(b.glb()), limits), "source_limit", "source limit");
    // Two million one-triangle primitives, as one group and as many, take linear time.
    for (const bool grouped : {true, false}) {
        auto tiny = Square();
        for (int i = 0; i < 1000; ++i) {
            const int own = grouped ? 0 : tiny.accessor(0, 5126, 4, "VEC3");
            tiny.primitive("\"POSITION\":" + std::to_string(own));
        }
        const int moves = tiny.accessor("{\"componentType\":5126,\"count\":2000,\"type\":\"VEC3\"}");
        tiny.rest = "\"nodes\":[{\"mesh\":0,\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":" + std::to_string(moves) + "}}}}]";
        Check(gltf::ReadGlb(Raw(tiny.glb())).mesh.triangleCount() == 2'000'000, "many tiny primitives");
    }
    // Expansion through instances is refused before it is carried out.
    auto bomb = Square();
    const int zeros = bomb.accessor("{\"componentType\":5126,\"count\":3000000,\"type\":\"VEC3\"}");
    for (int i = 0; i < 1000; ++i) bomb.primitive("\"POSITION\":" + std::to_string(zeros));
    Fails(bomb, "limit_exceeded");
    bomb = Square(",\"mode\":0");
    const int instances = bomb.accessor("{\"componentType\":5126,\"count\":4000000000,\"type\":\"VEC3\"}");
    bomb.rest = "\"nodes\":[{\"mesh\":0,\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":" + std::to_string(instances) + "}}}}]";
    Fails(bomb, "limit_exceeded");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_mesh_register(formats);
    arken_fmt_gltf_register(formats);
    Check(formats.formats().size() == 6 && formats.format("glb") && formats.format("gltf"), "registrations");
    Check(formats.formatForFileName("Part.GLB") == formats.format("glb") && formats.formatForFileName("a.gltf") == formats.format("gltf"), "format lookup");
    unsigned own = 0;
    for (const auto& sample : formats.samples()) {
        const bool ours = sample.format == "glb" || sample.format == "gltf";
        own += ours;
        for (const auto& info : formats.formats()) {
            if (ours || info.id.starts_with("gl")) Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniffer of " + info.id + " on " + sample.format);
            const auto converted = formats.convert(sample.format, info.id, sample.bytes);
            Check(converted && converted.mediaType == info.mediaType && converted.route == "decode:mesh:encode", sample.format + " to " + info.id);
            Check(formats.convert(sample.format, info.id, sample.bytes).bytes == converted.bytes, "not deterministic");
            for (std::size_t i = 0; i < converted.report.size(); ++i)
                for (std::size_t j = 0; j < i; ++j) Check(converted.report[i].first != converted.report[j].first, "repeated report entry " + converted.report[i].first);
            const auto again = formats.convert(info.id, info.id, converted.bytes);
            Check(again && again.bytes == converted.bytes, "output is not a fixed point");
        }
        if (!ours) continue;
        registry::Options options;
        options.set("ascii", "true");
        Check(formats.convert(sample.format, "glb", sample.bytes, options).failure->code == "invalid_options", "undeclared option accepted");
        registry::Limits limits;
        limits.maximumModelBytes = 100;
        Check(formats.convert(sample.format, "glb", sample.bytes, {}, limits).failure->code == "limit_exceeded", "model limit ignored");
        const auto read = sample.format == "glb" ? gltf::ReadGlb : gltf::ReadGltf;
        const auto text = Text(sample.bytes);
        const auto end = text.find_last_not_of('\n') + 1;
        for (std::size_t n = 0; n < end; ++n) Failed(read(Raw(std::string_view(text).substr(0, n)), {}), "truncated", "prefix");
        std::uint32_t seed = 99;
        for (int round = 0; round < 12000; ++round) {
            auto bytes = text;
            for (auto edits = Next(seed) % 4 + 1; edits; --edits) {
                const auto at = Next(seed) % bytes.size();
                switch (Next(seed) % 5) {
                    case 0: bytes[at] = static_cast<char>(Next(seed)); break;
                    case 1: bytes[at] = "0123456789-.,:{}[]\"e"[Next(seed) % 20]; break; // keeps more of the JSON well-formed
                    case 2: bytes.erase(at, Next(seed) % 8 + 1); break;
                    case 3: bytes.insert(at, bytes.substr(Next(seed) % bytes.size(), Next(seed) % 16)); break;
                    default: bytes[at] = static_cast<char>(bytes[at] ^ (1 << Next(seed) % 8)); break;
                }
                if (bytes.empty()) bytes = "{";
            }
            const auto r = read(Raw(bytes), {});
            Check(r ? !mesh::Validate(r.mesh) : !r.failure->code.empty() && r.mesh.positions.empty(), "mutation");
            if (r) Check(bool(gltf::ReadGlb(gltf::WriteGlb(r.mesh).bytes)), "mutated mesh does not survive writing");
        }
    }
    Check(own == 3, "samples");
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(gltf::revision).c_str());
            return 0;
        }
    try {
        RoundTrips();
        Writer();
        Accessors();
        Primitives();
        Scenes();
        Rejections();
        Containers();
        LimitBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("glTF format checks passed: %u\n", checks);
    return 0;
}
