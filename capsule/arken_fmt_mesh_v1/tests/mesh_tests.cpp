#include "arken_fmt_mesh_v1/mesh.hpp"
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace mesh = arken::fmt::mesh;
namespace registry = arken::file_conversion::v1::registry;
using mesh::Mesh;
using Reader = mesh::ReadResult (*)(mesh::Bytes, const mesh::Limits&);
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
void Fails(Reader read, std::string_view text, std::string_view code, const mesh::Limits& limits = {}) {
    const auto result = read(Raw(text), limits);
    const auto shown = std::string(text.substr(0, 60));
    Check(!result, "accepted instead of " + std::string(code) + ": " + shown);
    Check(result.failure->code == code, "expected " + std::string(code) + " but got " + result.failure->code + ": " + shown);
    Check(!result.failure->message.empty() && result.mesh.positions.empty() && result.report.empty(), "partial failure result");
}
mesh::ReadResult Reads(Reader read, std::string_view text) {
    auto result = read(Raw(text), {});
    Check(bool(result), "rejected (" + (result ? "" : result.failure->message) + "): " + std::string(text.substr(0, 60)));
    Check(!mesh::Validate(result.mesh), "reader broke an invariant");
    return result;
}
using Floats = std::vector<float>;
using Indices = std::vector<std::uint32_t>;
using Colors = std::vector<std::uint8_t>;

std::uint32_t Next(std::uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 7;
}
// Every kind of finite float, including subnormals, extremes and negative zero.
float AnyFloat(std::uint32_t& seed) {
    for (;;) {
        const auto high = Next(seed) << 12;
        const float value = std::bit_cast<float>(high ^ Next(seed));
        if (std::isfinite(value)) return value;
    }
}
Mesh Make(unsigned attributes, std::size_t vertices, std::size_t triangles, std::uint32_t seed) {
    Mesh m;
    for (std::size_t i = 0; i < vertices; ++i) {
        for (int k = 0; k < 3; ++k) m.positions.push_back(AnyFloat(seed));
        for (int k = 0; k < 3 && (attributes & 1); ++k) m.normals.push_back(AnyFloat(seed));
        for (int k = 0; k < 2 && (attributes & 2); ++k) m.uvs.push_back(AnyFloat(seed));
        for (int k = 0; k < 4 && (attributes & 4); ++k) m.colors.push_back(static_cast<std::uint8_t>(k == 3 && !(attributes & 8) ? 255 : Next(seed)));
    }
    // Every vertex is used, in order, so that OBJ and STL keep the numbering.
    for (std::size_t i = 0; i < triangles * 3; ++i)
        m.triangles.push_back(static_cast<std::uint32_t>(i < vertices ? i : Next(seed) % vertices));
    m.positions[0] = -0.0f;
    m.positions[1] = std::numeric_limits<float>::max();
    m.positions[2] = std::numeric_limits<float>::denorm_min();
    return m;
}
bool SameBits(const Floats& a, const Floats& b) {
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(float)));
}
void RoundTrips() {
    for (unsigned attributes = 0; attributes < 16; ++attributes) {
        const auto m = Make(attributes, 90, 41, 7 + attributes);
        for (const bool ascii : {false, true}) {
            const auto ply = mesh::WritePly(m, ascii);
            Check(bool(ply), "PLY write failed");
            const auto back = mesh::ReadPly(ply.bytes);
            Check(back && SameBits(back.mesh.positions, m.positions) && SameBits(back.mesh.normals, m.normals)
                && SameBits(back.mesh.uvs, m.uvs) && back.mesh.colors == m.colors && back.mesh.triangles == m.triangles, "PLY round trip changed the mesh");
            Check(mesh::WritePly(back.mesh, ascii).bytes == ply.bytes, "PLY output is not deterministic");
            const auto stl = mesh::WriteStl(m, ascii);
            const auto welded = mesh::ReadStl(stl.bytes);
            Check(welded && SameBits(welded.mesh.positions, m.positions) && welded.mesh.triangles == m.triangles, "STL round trip changed the triangles");
            Check(mesh::WriteStl(welded.mesh, ascii).bytes == stl.bytes, "STL output is not deterministic");
            Check((Value(stl.report, "vertex_normals_dropped") == "true") == bool(attributes & 1), "STL normals not reported");
        }
        const auto obj = mesh::WriteObj(m);
        const auto back = mesh::ReadObj(obj.bytes);
        auto expected = m.colors;
        for (std::size_t i = 3; i < expected.size(); i += 4) expected[i] = 255;
        Check(back && SameBits(back.mesh.positions, m.positions) && SameBits(back.mesh.normals, m.normals) && SameBits(back.mesh.uvs, m.uvs)
            && back.mesh.colors == expected && back.mesh.triangles == m.triangles, "OBJ round trip changed the mesh");
        Check((Value(obj.report, "vertex_alpha_dropped") != "") == ((attributes & 12) == 12), "OBJ alpha not reported");
        Check(Value(obj.report, "lossy_output") == ((attributes & 12) == 12 ? "true" : ""), "OBJ loss flag");
        const auto off = mesh::WriteOff(m);
        const auto offBack = mesh::ReadOff(off.bytes);
        Check(offBack && SameBits(offBack.mesh.positions, m.positions) && offBack.mesh.colors == m.colors
            && offBack.mesh.triangles == m.triangles, "OFF round trip changed the mesh");
        Check(Value(off.report, "lossy_output") == ((attributes & 3) ? "true" : ""), "OFF loss flag");
    }
}
void Helpers() {
    Mesh m;
    Check(mesh::Validate(m)->code == "empty_mesh", "empty mesh accepted");
    m.positions = {0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 0};
    m.triangles = {0, 1, 2, 2, 1, 0, 0, 3, 1};
    Check(!mesh::Validate(m), "valid mesh rejected");
    Check(mesh::FaceNormals(m) == Floats({0, 0, 1, 0, 0, -1, 0, 0, 0}), "face normals");
    Check(mesh::FaceNormals(Mesh{{0, 0, 0, 1e38f, 0, 0, 0, 1e38f, 0}, {}, {}, {}, {0, 1, 2}, ""}) == Floats({0, 0, 1}), "large face normal");
    Check(mesh::FaceNormals(Mesh{{0, 0, 0, 1e-40f, 0, 0, 0, 1e-40f, 0}, {}, {}, {}, {0, 1, 2}, ""}) == Floats({0, 0, 1}), "tiny face normal");
    const Floats repeated{1, 2, 3, 0, 0, 0, 1, 2, 3, -0.0f, 0, 0, 1, 2, 4};
    const auto weld = mesh::WeldPositions(repeated);
    Check(weld.positions == Floats({1, 2, 3, 0, 0, 0, 1, 2, 4}) && weld.remap == Indices({0, 1, 0, 1, 2}), "weld");
    Check(mesh::WeldPositions({}).remap.empty(), "empty weld");
    const auto broken = [&](auto&& change) {
        auto bad = m;
        change(bad);
        Check(mesh::Validate(bad).has_value(), "broken mesh accepted");
        for (const auto& result : {mesh::WriteStl(bad, false), mesh::WriteObj(bad), mesh::WritePly(bad, false), mesh::WriteOff(bad)})
            Check(!result && result.failure->code == "invalid_mesh" && result.bytes.empty(), "broken mesh written");
    };
    broken([](Mesh& b) { b.triangles[4] = 4; });
    broken([](Mesh& b) { b.triangles.pop_back(); });
    broken([](Mesh& b) { b.positions.pop_back(); });
    broken([](Mesh& b) { b.positions[3] = std::numeric_limits<float>::quiet_NaN(); });
    broken([](Mesh& b) { b.normals = {0, 0, 1}; });
    broken([](Mesh& b) { b.uvs = {0, 0, 1}; });
    broken([](Mesh& b) { b.colors = {0, 0, 1}; });
    broken([](Mesh& b) { b.name = "a\nb"; });
    broken([](Mesh& b) { b.name = std::string(201, 'a'); });
    m.triangles.clear();
    Check(mesh::WriteStl(m, false).failure->code == "no_triangles", "point cloud written as STL");
    Check(mesh::WriteObj(m) && mesh::WritePly(m, true) && mesh::WriteOff(m), "point cloud rejected");
    Check(mesh::ReadOff(mesh::WriteOff(m).bytes).mesh.positions == m.positions, "OFF point cloud");
}

constexpr std::string_view oneFacet = "facet normal nan nan nan\n outer loop\n vertex 0 0 0\n vertex 1 0 0\n vertex 0 1 0\n endloop\nendfacet\n";
std::string BinaryStl(std::uint32_t count, std::size_t facets, std::string header = "solid but binary") {
    header.resize(80, '\0');
    for (int s = 0; s < 32; s += 8) header.push_back(static_cast<char>((count >> s) & 0xff));
    for (std::size_t f = 0; f < facets; ++f) {
        const float values[12] = {9, 9, 9, 0, 0, static_cast<float>(f), 1, 0, 0, 0, 1, 0};
        for (const float v : values)
            for (int s = 0; s < 32; s += 8) header.push_back(static_cast<char>((std::bit_cast<std::uint32_t>(v) >> s) & 0xff));
        header += std::string(1, f == 1 ? '\x01' : '\0') + std::string(1, '\0');
    }
    return header;
}
void Stl() {
    const auto facet = std::string(oneFacet);
    auto r = Reads(mesh::ReadStl, "solid  my part \r\n" + facet + "endsolid my part\n");
    Check(r.mesh.name == "my part" && r.mesh.positions == Floats({0, 0, 0, 1, 0, 0, 0, 1, 0}) && r.mesh.triangles == Indices({0, 1, 2}), "ASCII STL");
    r = Reads(mesh::ReadStl, "\n SOLID\nFACET NORMAL 0 0 1 OUTER LOOP VERTEX +1.5e0 .5 -2. VERTEX 1 0 0 VERTEX 0 1 0 ENDLOOP ENDFACET\nENDSOLID");
    Check(r.mesh.positions[0] == 1.5f && r.mesh.positions[1] == 0.5f && r.mesh.positions[2] == -2.0f, "upper-case STL");
    r = Reads(mesh::ReadStl, "solid a\n" + facet + "endsolid a\nsolid b\n" + facet + "endsolid b");
    Check(Value(r.report, "solids_merged") == "2" && r.mesh.triangleCount() == 2 && r.mesh.vertexCount() == 3
        && Value(r.report, "corners_welded") == "3" && r.mesh.name == "a", "several solids");
    r = Reads(mesh::ReadStl, "solid\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 1 1 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid");
    Check(r.mesh.triangles == Indices({0, 1, 2, 0, 2, 3}) && Value(r.report, "polygons_triangulated") == "1", "quad facet");
    Fails(mesh::ReadStl, "solid a\nendsolid a", "empty_mesh");
    Fails(mesh::ReadStl, "solid a\n" + facet, "truncated");
    Fails(mesh::ReadStl, "solid a\n" + facet + "endsolid\nrubbish", "invalid_syntax");
    Fails(mesh::ReadStl, "solid a\nfacet normal 0 0 1 2 outer loop", "invalid_syntax");
    Fails(mesh::ReadStl, "solid a\nfacet normal 0 0 1 outer loop vertex 0 0 0 vertex 1 1 1 endloop endfacet endsolid", "invalid_syntax");
    Fails(mesh::ReadStl, "solid a\nfacet normal 0 0 1 outer loop vertex 0,5 0 0 vertex 1 1 1 endloop endfacet endsolid", "invalid_syntax");
    Fails(mesh::ReadStl, "solid a\nfacet normal 0 0 1 outer loop vertex nan 0 0 vertex 1 1 1", "non_finite_coordinate");
    Fails(mesh::ReadStl, "solid a\nfacet normal 0 0 1 outer loop vertex 1e39 0 0 vertex 1 1 1", "non_finite_coordinate");
    Fails(mesh::ReadStl, "not a mesh", "invalid_syntax");

    r = Reads(mesh::ReadStl, BinaryStl(3, 3));
    Check(r.mesh.triangleCount() == 3 && r.mesh.vertexCount() == 5 && r.mesh.name.empty() && Value(r.report, "source_encoding") == "binary"
        && Value(r.report, "facet_attributes_dropped") == "1" && Value(r.report, "header_text_ignored") == "true", "binary STL that starts with solid");
    r = Reads(mesh::ReadStl, BinaryStl(1, 1, "") + std::string(49, 'x'));
    Check(Value(r.report, "trailing_bytes_ignored") == "49" && Value(r.report, "header_text_ignored").empty(), "padding");
    Fails(mesh::ReadStl, BinaryStl(1, 2), "size_mismatch");
    Fails(mesh::ReadStl, BinaryStl(3, 2), "truncated");
    Fails(mesh::ReadStl, BinaryStl(0xffffffffu, 2), "truncated");
    Fails(mesh::ReadStl, BinaryStl(0, 0), "empty_mesh");
    auto bad = BinaryStl(1, 1);
    bad[84 + 12 + 2] = '\x80';
    bad[84 + 12 + 3] = '\x7f';
    Fails(mesh::ReadStl, bad, "non_finite_coordinate");
    const auto written = Text(mesh::WriteStl(Reads(mesh::ReadStl, "solid x\n" + facet + "endsolid x").mesh, true).bytes);
    Check(written == "solid x\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid x\n", "ASCII STL text");
}
void Obj() {
    const std::string square = "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n";
    auto r = Reads(mesh::ReadObj, "\xef\xbb\xbf# c\n" + square + "f 1 2 3 4 # quad\nf -4 -2 \\\r\n -1\r\n");
    Check(r.mesh.triangles == Indices({0, 1, 2, 0, 2, 3, 0, 2, 3}) && r.mesh.vertexCount() == 4 && Value(r.report, "polygons_triangulated") == "1", "OBJ faces");
    // Two triangles sharing positions but not every vt/vn: distinct (v, vt, vn) become vertices.
    r = Reads(mesh::ReadObj, square + "v 9 9 9\nvt 0 0\nvt 0.5\nvt 1 1 0.25\nvn 0 0 1\nvn 0 1 0\nf 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/2 4/-1/-2\n");
    Check(r.mesh.vertexCount() == 5 && r.mesh.triangles == Indices({0, 1, 2, 0, 3, 4}), "distinct triples");
    Check(r.mesh.uvs == Floats({0, 0, 0.5f, 0, 1, 1, 1, 1, 1, 1}) && r.mesh.normals == Floats({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 1}), "attributes");
    Check(Value(r.report, "unused_vertices_dropped") == "1" && Value(r.report, "texture_depths_dropped") == "1", "OBJ counts");
    r = Reads(mesh::ReadObj, square + "vt 1 1\nvn 0 0 2\nf 1//1 2//1 3//1\nf 1/ 3/1 4//\n");
    Check(r.mesh.vertexCount() == 6 && Value(r.report, "vertices_without_texture_coordinate") == "5" && Value(r.report, "vertex_normals_computed") == "3"
        && r.mesh.normals == Floats({0, 0, 2, 0, 0, 1, 0, 0, 2, 0, 0, 1, 0, 0, 2, 0, 0, 1}), "mixed index forms");
    r = Reads(mesh::ReadObj, "v 0 0 0 1 0.5 0\nv 1 0 0 nan 0 0\nv 0 1 0\nv 0 1 1 0 0 2.0 0.5\n");
    Check(r.mesh.colors == Colors({1, 1, 0, 255, 255, 0, 0, 255, 255, 255, 255, 255, 0, 0, 2, 1}) && Value(r.report, "color_scale") == "255"
        && Value(r.report, "vertices_without_color") == "1" && Value(r.report, "attribute_values_replaced") == "1", "byte-scaled colours");
    r = Reads(mesh::ReadObj, "v 0 0 0 1 0.5 0\nv 1 0 0 0 0 0.25 0.5\nv 1 1 1 -1 0 0\n");
    Check(r.mesh.colors == Colors({255, 128, 0, 255, 0, 0, 64, 128, 0, 0, 0, 255}) && Value(r.report, "attribute_values_replaced") == "1", "unit colours");
    r = Reads(mesh::ReadObj, "mtllib a.mtl\no first # one\no second\ng a b\ns 1\nusemtl x\n" + square
        + "v 1 1 1 0.5\nl 1 2 3\np 1\ncstype bezier\nlod 1\nwhatever 1 \\\nstill whatever\n#MRGB ffff\nf 1 2\nf\nf 1 2 3");
    Check(r.mesh.name == "first # one" && Value(r.report, "objects_merged") == "2" && Value(r.report, "group_statements_ignored") == "1"
        && Value(r.report, "smoothing_statements_ignored") == "1" && Value(r.report, "material_statements_ignored") == "2"
        && Value(r.report, "line_elements_dropped") == "1" && Value(r.report, "point_elements_dropped") == "1"
        && Value(r.report, "freeform_statements_dropped") == "1" && Value(r.report, "display_statements_ignored") == "1"
        && Value(r.report, "unknown_statements_ignored") == "1" && Value(r.report, "zbrush_color_comments_dropped") == "1"
        && Value(r.report, "faces_below_three_corners_dropped") == "2" && Value(r.report, "vertex_weights_ignored") == "1", "ignored statements");
    Check(Text(mesh::WriteObj(r.mesh).bytes).starts_with("o first _ one\nv 0 0 0\n"), "OBJ name");
    r = Reads(mesh::ReadObj, "v 0 0 0\nvn 0 0 1\nvt 1 0\nv 1 0 0\nvn 0 1 0\nvt 0 1\n");
    Check(r.mesh.normals == Floats({0, 0, 1, 0, 1, 0}) && r.mesh.uvs == Floats({1, 0, 0, 1}) && Value(r.report, "attributes_paired_by_order") == "true", "point cloud");
    r = Reads(mesh::ReadObj, square + "vt 0 0\nf 1//1 2//2 3//3");
    Check(r.mesh.normals.empty() && Value(r.report, "normal_references_without_record_ignored") == "3"
        && Value(r.report, "unused_texture_coordinates_dropped") == "1", "references without records");
    r = Reads(mesh::ReadObj, "v 1e-50 -1e-400 0.3\rv 1 0 0\rv 0 1 0\rf 1 2 3\r");
    Check(r.mesh.positions[0] == 0 && r.mesh.positions[1] == 0 && r.mesh.positions[2] == 0.3f && r.mesh.triangleCount() == 1, "CR lines and underflow");
    for (const auto* face : {"f 1 2 0", "f 1 2 x", "f 1 2 3.0", "f 1/1/1/1 2 3", "f /1 2 3", "f 1 2 99999999999999999999"})
        Fails(mesh::ReadObj, square + face, "invalid_syntax");
    for (const auto* face : {"f 1 2 5", "f 1 2 -5", "f 1 2 4294967296", "f 1 2 -9223372036854775808", "vt 0 0\nf 1/2 2/1 3/1", "vn 0 0 1\nf 1//2 2//1 3//1", "vt 0 0\nf 1/-2 2/1 3/1"})
        Fails(mesh::ReadObj, square + face, "index_range");
    for (const auto* line : {"v 1 2", "v 1 2 3 4 5", "v 1 2 3 4 5 6 7 8", "v 1 2 z", "vt", "vt 1 2 3 4", "vn 1 2", "vn 1 2 3 4"})
        Fails(mesh::ReadObj, square + line, "invalid_syntax");
    Fails(mesh::ReadObj, "v 1 inf 3", "non_finite_coordinate");
    Fails(mesh::ReadObj, "v 1 -1e400 3", "non_finite_coordinate");
    Fails(mesh::ReadObj, "o nothing\n", "empty_mesh");
    Fails(mesh::ReadObj, std::string_view("\xff\xfev\0", 4), "unsupported_variant");
}
std::string PlyHeader(std::string_view format, std::string_view body, std::string_view ending = "\n") {
    std::string text = "ply\nformat " + std::string(format) + " 1.0\n" + std::string(body) + "end_header\n", out;
    for (const char c : text) {
        if (c == '\n') out += ending;
        else out += c;
    }
    return out;
}
constexpr std::string_view xyz = "property float x\nproperty float y\nproperty float z\n";
void Ply() {
    const std::string v3 = "element vertex 3\n" + std::string(xyz), faces = "element face 1\nproperty list uchar int vertex_indices\n";
    const std::string points = "0 0 0\n1 0 0\n0 1 0\n";
    for (const auto* ending : {"\n", "\r", "\r\n"})
        Check(Reads(mesh::ReadPly, PlyHeader("ascii", "comment c\nobj_info o\n" + v3 + faces, ending) + points + "3 0 1 2").mesh.triangles == Indices({0, 1, 2}), "ASCII PLY");
    // Big endian with every type, skipped lists and elements, declared before and after.
    const auto big = [](std::string& out, std::uint64_t value, int width) {
        for (int s = width * 8 - 8; s >= 0; s -= 8) out.push_back(static_cast<char>((value >> s) & 0xff));
    };
    std::string data = PlyHeader("binary_big_endian", "element junk 2\nproperty list ushort double a\nproperty int8 b\n"
        "element vertex 3\nproperty double x\nproperty short y\nproperty uint z\nproperty list int float w\nproperty ushort red\nproperty uint8 green\nproperty float blue\n"
        "element face 2\nproperty uchar flags\nproperty list uint ushort vertex_index\nproperty list char char n\nelement empty 0\n");
    for (int i = 0; i < 2; ++i) {
        big(data, static_cast<std::uint64_t>(i), 2);
        for (int k = 0; k < i; ++k) big(data, 7, 8);
        big(data, 1, 1);
    }
    for (int i = 0; i < 3; ++i) {
        big(data, std::bit_cast<std::uint64_t>(0.1 * i), 8);
        big(data, static_cast<std::uint16_t>(-300 * i), 2);
        big(data, 4000000000u, 4);
        big(data, 1, 4);
        big(data, 0, 4);
        big(data, i == 1 ? 65535 : 0, 2);
        big(data, 77, 1);
        big(data, std::bit_cast<std::uint32_t>(0.2f), 4);
    }
    for (const std::uint32_t size : {3u, 4u}) {
        big(data, 1, 1);
        big(data, size, 4);
        for (std::uint32_t k = 0; k < size; ++k) big(data, k % 3, 2);
        big(data, 0, 1);
    }
    auto r = Reads(mesh::ReadPly, data + "tail");
    Check(r.mesh.positions == Floats({0, 0, 4e9f, 0.1f, -300, 4e9f, 0.2f, -600, 4e9f}) && r.mesh.triangles == Indices({0, 1, 2, 0, 1, 2, 0, 2, 0}), "big-endian PLY");
    Check(r.mesh.colors == Colors({0, 77, 51, 255, 255, 77, 51, 255, 0, 77, 51, 255}), "mixed colour types");
    Check(Value(r.report, "elements_skipped") == "2" && Value(r.report, "element_rows_skipped") == "2" && Value(r.report, "vertex_properties_skipped") == "1"
        && Value(r.report, "face_properties_skipped") == "2" && Value(r.report, "trailing_bytes_ignored") == "4"
        && Value(r.report, "double_precision_reduced_to_single") == "true", "PLY counts");
    for (std::size_t cut = 0; cut < data.size(); ++cut) Check(!mesh::ReadPly(Raw(data).first(cut)), "truncated PLY accepted");
    // Face before vertex; attribute aliases; a lone "s" is not a texture coordinate.
    r = Reads(mesh::ReadPly, PlyHeader("ascii", faces + v3 + "property float u\nproperty float v\nproperty float s\nproperty float normal_x\nproperty float normal_y\n"
        "property float normal_z\nproperty uchar diffuse_red\nproperty uchar diffuse_green\nproperty uchar diffuse_blue\n") + "3 0 1 2\n0 0 0 .5 1 8 0 0 1 1 2 3\n1 0 0 nan 1 8 0 0 1 1 2 3\n0 1 0 .5 1 8 0 0 1 1 2 3\n");
    Check(r.mesh.uvs == Floats({0.5f, 1, 0, 1, 0.5f, 1}) && r.mesh.normals.size() == 9 && r.mesh.colors.size() == 12 && r.mesh.colors[2] == 3
        && Value(r.report, "vertex_properties_skipped") == "1" && Value(r.report, "attribute_values_replaced") == "1", "aliases");
    // Per-corner coordinates split only the vertices on a seam.
    r = Reads(mesh::ReadPly, PlyHeader("ascii", "element vertex 5\n" + std::string(xyz) + "property uchar red\nproperty uchar green\nproperty uchar blue\n"
        "element face 3\nproperty list uchar int vertex_indices\nproperty list uchar float texcoord\n")
        + "0 0 0 1 1 1\n1 0 0 2 2 2\n1 1 0 3 3 3\n0 1 0 4 4 4\n5 5 5 5 5 5\n3 0 1 2 6 0 0 1 0 1 1\n3 0 2 3 6 0 0 .5 .5 0 1\n3 0 2 3 0\n");
    Check(r.mesh.triangles.size() == 9 && Value(r.report, "vertices_split_at_texture_seams") == "4" && r.mesh.vertexCount() == 9
        && r.mesh.positions[24] == 5 && r.mesh.colors[32] == 5, "wedge texture coordinates");
    // Triangle strips with a restart and a stitch.
    r = Reads(mesh::ReadPly, PlyHeader("ascii", "element vertex 5\n" + std::string(xyz) + "element tristrips 1\nproperty list int int vertex_indices\n")
        + "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 2 0\n10 0 1 2 3 -1 2 3 4 4 0");
    Check(r.mesh.triangles == Indices({0, 1, 2, 2, 1, 3, 2, 3, 4}) && Value(r.report, "strip_stitches_skipped") == "2", "strips");
    r = Reads(mesh::ReadPly, PlyHeader("ascii", v3) + points);
    Check(r.mesh.triangles.empty() && Value(r.report, "triangles") == "0", "PLY point cloud");
    r = Reads(mesh::ReadPly, PlyHeader("ascii", "Created by someone\n" + v3 + faces) + points + "3.0 0 1 2.0");
    Check(r.mesh.triangleCount() == 1 && Value(r.report, "unknown_header_lines_ignored") == "1", "old Blender header");
    r = Reads(mesh::ReadPly, PlyHeader("ascii", v3 + "element face 2\nproperty list uchar int vertex_indices\n") + points + "2 0 1\n0\n");
    Check(Value(r.report, "faces_below_three_corners_dropped") == "2", "small faces");

    const auto ascii = [&](std::string_view header, std::string_view body, std::string_view code) {
        Fails(mesh::ReadPly, PlyHeader("ascii", header) + std::string(body), code);
    };
    Fails(mesh::ReadPly, "plywood\n", "wrong_magic");
    Fails(mesh::ReadPly, "ply\nelement vertex 1\n", "truncated");
    Fails(mesh::ReadPly, "ply\nelement vertex 1\nproperty float x\nend_header\n1", "invalid_header");
    Fails(mesh::ReadPly, "ply\nformat ascii 2.0\nend_header\n", "unsupported_variant");
    Fails(mesh::ReadPly, PlyHeader("ebcdic", v3), "unsupported_variant");
    Fails(mesh::ReadPly, "ply\n" + std::string(1100000, 'x'), "invalid_header");
    ascii(v3 + "nonsense\n", points, "invalid_header");
    ascii(v3 + v3, points, "invalid_header");
    ascii("property float x\n", points, "invalid_header");
    ascii("element vertex -1\n", points, "invalid_header");
    ascii("element vertex 3\n", points, "invalid_header");
    ascii(v3 + "property list float int q\n", points, "invalid_header");
    ascii(v3 + "property quad q\n", points, "unsupported_variant");
    ascii("element vertex 3\nproperty float x\n", points, "unsupported_variant");
    ascii(faces, "3 0 1 2", "unsupported_variant");
    ascii(v3 + "element face 1\nproperty int q\n", points + "1", "unsupported_variant");
    ascii("element vertex 0\n" + std::string(xyz), "", "empty_mesh");
    ascii(v3 + faces, points + "3 0 1 3", "index_range");
    ascii(v3 + faces, points + "3 0 1 -1", "index_range");
    ascii(v3 + faces, points + "-3 0 1 2", "invalid_syntax");
    ascii(v3 + faces, points + "3 0 1 x", "invalid_syntax");
    ascii(v3 + faces, points + "3 0 1 1.5", "invalid_syntax");
    ascii(v3 + faces, points + "200 0 1", "truncated");
    ascii(v3 + faces, "0 0 0\n1 0 inf\n0 1 0\n3 0 1 2", "non_finite_coordinate");
    ascii("element vertex 9223372036854775807\n" + std::string(xyz), points, "limit_exceeded");
    ascii("element vertex 5000000\n" + std::string(xyz), points, "truncated");
    ascii(v3 + "element junk 9223372036854775807\nproperty list uchar int a\n", points, "truncated");
    std::string many;
    for (int i = 0; i < 300; ++i) many += "element e" + std::to_string(i) + " 0\n";
    ascii(many, "", "invalid_header");
    Fails(mesh::ReadPly, PlyHeader("binary_little_endian", v3 + "element junk 1\nproperty list uint double a\n") + std::string(36, '\0') + "\xff\xff\xff\xff" + std::string(64, '\0'), "truncated");
}
void ReviewRegressions() {
    // One component just above 1 must not turn a 0..1 file black.
    auto r = Reads(mesh::ReadObj, "v 0 0 0 1.000001 0.5 0\nv 1 0 0 0 1 0\n");
    Check(r.mesh.colors == Colors({255, 128, 0, 255, 0, 255, 0, 255}) && Value(r.report, "color_scale").empty()
        && Value(r.report, "attribute_values_replaced") == "1", "unit colours slightly above 1");
    // Wedge coordinates that do not match the polygon are reported.
    r = Reads(mesh::ReadPly, "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 1\n"
        "property list uchar int vertex_indices\nproperty list uchar float texcoord\nend_header\n0 0 0\n1 0 0\n0 1 0\n3 0 1 2 4 .1 .2 .3 .4\n");
    Check(r.mesh.uvs.empty() && Value(r.report, "faces_with_unusable_texture_coordinates") == "1", "mismatched wedge coordinates");
    r.mesh.name = "a#b\\c";
    const auto obj = mesh::WriteObj(r.mesh);
    Check(Text(obj.bytes).starts_with("o a_b_c\n") && Value(obj.report, "name_characters_replaced") == "2", "OBJ name characters");
}
void Off() {
    auto r = Reads(mesh::ReadOff, "# lead\n OFF4 2 0 # counts\n0 0 0\n\n1 0 0#x\n1 1 0 9\n0 1 0\n4 0 1 2 3 0.5 0 0 1\n3 0 1 2\nrest");
    Check(r.mesh.triangles == Indices({0, 1, 2, 0, 2, 3, 0, 1, 2}) && Value(r.report, "face_colors_dropped") == "1"
        && Value(r.report, "vertex_extra_values_dropped") == "1" && Value(r.report, "trailing_bytes_ignored") == "4", "OFF");
    r = Reads(mesh::ReadOff, "OFF\r\n3 1\r\n0 0 0\r\n1 0 0\r\n0 1 0\r\n3\r\n0 1 2");
    Check(r.mesh.triangleCount() == 1, "OFF without an edge count");
    // The edge count on its own line must not become a coordinate.
    for (const auto* counts : {"3\n1\n7\n", "3 1\n7 # edges\n", "3 1 7\n", "3 1\n"}) {
        r = Reads(mesh::ReadOff, std::string("OFF\n") + counts + "4 0 0\n1 0 0\n0 1 0\n3 0 1 2\n");
        Check(r.mesh.positions == Floats({4, 0, 0, 1, 0, 0, 0, 1, 0}) && Value(r.report, "vertex_extra_values_dropped").empty(), "OFF count lines");
    }
    // Bytes of at most 1 are ambiguous in COFF and must survive our own round trip.
    r.mesh.colors = {1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1};
    Check(mesh::ReadOff(mesh::WriteOff(r.mesh).bytes).mesh.colors == r.mesh.colors, "darkest COFF colours");
    r = Reads(mesh::ReadOff, "COFF 3 1 0\n0 0 0 1 0 0.5\n1 0 0 0 0 0 0.5\n0 1 0\n3 0 1 2");
    Check(r.mesh.colors == Colors({255, 0, 128, 255, 0, 0, 0, 128, 255, 255, 255, 255}) && Value(r.report, "vertices_without_color") == "1", "unit COFF");
    r = Reads(mesh::ReadOff, "STCNOFF 1 0 0\n1 2 3  0 0 1  10 20 30 40  0.25 0.75\n");
    Check(r.mesh.normals == Floats({0, 0, 1}) && r.mesh.colors == Colors({10, 20, 30, 40}) && r.mesh.uvs == Floats({0.25f, 0.75f}), "STCNOFF");
    r = Reads(mesh::ReadOff, "NOFF 1 1 0\n1 2 3 0 0 1\n2 0 0\n");
    Check(Value(r.report, "faces_below_three_corners_dropped") == "1" && r.mesh.normals.size() == 3, "NOFF");
    const std::string head = "OFF\n3 1 0\n0 0 0\n1 0 0\n0 1 0\n";
    for (const auto* text : {"", "3 1 0", "OFFICE", "XOFF 1 1 1", "FFO"}) Fails(mesh::ReadOff, text, "wrong_magic");
    for (const auto* text : {"4OFF 1 0 0\n0 0 0 0", "nOFF 3 1 0 0", "OFF BINARY\n", "C4OFF 1 0 0"}) Fails(mesh::ReadOff, text, "unsupported_variant");
    for (const auto* text : {"OFF", "OFF 3", "OFF 5 0 0\n0 0 0", "OFF 1 900 0\n0 0 0\n"}) Fails(mesh::ReadOff, text, "truncated");
    Fails(mesh::ReadOff, head, "truncated");
    Fails(mesh::ReadOff, head + "3 0 1", "truncated");
    Fails(mesh::ReadOff, head + "9000000000 0 1", "truncated");
    Fails(mesh::ReadOff, head + "3 0 1 3", "index_range");
    Fails(mesh::ReadOff, head + "3 0 1 -1", "index_range");
    Fails(mesh::ReadOff, head + "3 0 1 b", "invalid_syntax");
    Fails(mesh::ReadOff, head + "3 0 1 2 red", "invalid_syntax");
    Fails(mesh::ReadOff, "OFF x 1 0", "invalid_syntax");
    Fails(mesh::ReadOff, "OFF 1 0 -1", "invalid_syntax");
    Fails(mesh::ReadOff, "COFF 1 0 0\n0 0 0 1 2", "invalid_syntax");
    Fails(mesh::ReadOff, "STOFF 1 0 0\n0 0 0 1", "invalid_syntax");
    Fails(mesh::ReadOff, "OFF 1 0 0\n0 0 0 1 2 3 4 5 6 7", "invalid_syntax");
    Fails(mesh::ReadOff, "OFF 1 0 0\n0 nan 0", "non_finite_coordinate");
    Fails(mesh::ReadOff, "OFF 0 0 0", "empty_mesh");
    Fails(mesh::ReadOff, "OFF 99999999 0 0", "limit_exceeded");
}
void LimitBoundaries() {
    const auto m = Make(15, 12, 10, 3);
    struct Case { Reader read; std::vector<std::byte> bytes; };
    std::vector<Case> cases;
    for (const bool ascii : {false, true}) {
        cases.push_back({mesh::ReadStl, mesh::WriteStl(m, ascii).bytes});
        cases.push_back({mesh::ReadPly, mesh::WritePly(m, ascii).bytes});
    }
    cases.push_back({mesh::ReadObj, mesh::WriteObj(m).bytes});
    cases.push_back({mesh::ReadOff, mesh::WriteOff(m).bytes});
    for (const auto& c : cases) {
        mesh::Limits limits;
        limits.maximumSourceBytes = c.bytes.size();
        limits.maximumVertices = 12;
        limits.maximumTriangles = 10;
        Check(bool(c.read(c.bytes, limits)), "exact limits rejected");
        auto tight = limits;
        --tight.maximumSourceBytes;
        Fails(c.read, Text(c.bytes), "source_limit", tight);
        tight = limits;
        --tight.maximumVertices;
        Fails(c.read, Text(c.bytes), "limit_exceeded", tight);
        tight = limits;
        --tight.maximumTriangles;
        Fails(c.read, Text(c.bytes), "limit_exceeded", tight);
    }
    // One polygon is bounded by its triangles as well.
    mesh::Limits few;
    few.maximumTriangles = 2;
    const std::string v = "v 0 0 0\nv 1 0 0\nv 0 1 0\n";
    Check(bool(mesh::ReadObj(Raw(v + "f 1 2 3 1"), few)), "polygon at the limit rejected");
    Fails(mesh::ReadObj, v + "f 1 2 3 1 2", "limit_exceeded", few);
    Fails(mesh::ReadOff, "OFF 3 1 0\n0 0 0\n1 0 0\n0 1 0\n5 0 1 2 0 1", "limit_exceeded", few);
    Fails(mesh::ReadPly, PlyHeader("ascii", "element vertex 3\n" + std::string(xyz) + "element face 1\nproperty list uchar int vertex_indices\n") + "0 0 0 1 0 0 0 1 0 5 0 1 2 0 1", "limit_exceeded", few);
    // Output limits: exact fits, one byte less does not.
    const auto output = [&](auto&& write) {
        mesh::Limits limits;
        const auto size = write(limits).bytes.size();
        limits.maximumOutputBytes = size;
        Check(write(limits).bytes.size() == size, "exact output limit rejected");
        for (const std::uint64_t less : {size - 1, size / 2, std::size_t{0}}) {
            limits.maximumOutputBytes = less;
            const auto result = write(limits);
            Check(!result && result.failure->code == "output_limit" && result.bytes.empty(), "output limit ignored");
        }
    };
    for (const bool ascii : {false, true}) {
        output([&](const mesh::Limits& l) { return mesh::WriteStl(m, ascii, l); });
        output([&](const mesh::Limits& l) { return mesh::WritePly(m, ascii, l); });
    }
    output([&](const mesh::Limits& l) { return mesh::WriteObj(m, l); });
    output([&](const mesh::Limits& l) { return mesh::WriteOff(m, l); });
}
Reader ReaderFor(std::string_view format) {
    return format == "stl" ? static_cast<Reader>(mesh::ReadStl) : format == "obj" ? static_cast<Reader>(mesh::ReadObj)
         : format == "ply" ? static_cast<Reader>(mesh::ReadPly) : static_cast<Reader>(mesh::ReadOff);
}
void Exercise(const registry::Registry& formats) {
    for (const auto& sample : formats.samples()) {
        const auto read = ReaderFor(sample.format);
        // Every prefix: a typed failure or a valid mesh (text formats without an end marker).
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut) {
            const auto r = read(std::span(sample.bytes).first(cut), {});
            Check(r ? !mesh::Validate(r.mesh) : !r.failure->code.empty(), "truncation broke an invariant");
            const bool ends = sample.format == "stl" || sample.format == "ply";
            // The closing keyword (STL) and the last digit (text) may be complete before the last byte.
            if (ends && cut + (sample.name == "ascii" ? 8 : 0) < sample.bytes.size()) Check(!r, "truncated " + sample.format + " accepted");
        }
        std::uint32_t seed = 99;
        const std::string_view tokens[] = {" ", "\n", "-1", "0", "9999999999", "nan", "1e999", "/", "\\\n", "#", "3", "\xff"};
        for (int round = 0; round < 6000; ++round) {
            auto bytes = sample.bytes;
            for (std::uint32_t edits = 1 + Next(seed) % 4; edits > 0 && !bytes.empty(); --edits) {
                const std::size_t at = Next(seed) % bytes.size();
                const auto choice = Next(seed) % 5;
                if (choice == 0) bytes[at] = static_cast<std::byte>(Next(seed) & 0xff);
                else if (choice == 1) bytes[at] ^= static_cast<std::byte>(1u << (Next(seed) % 8));
                else if (choice == 2) bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at));
                else if (choice == 3) bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(Next(seed) % bytes.size()));
                else {
                    const auto token = Raw(tokens[Next(seed) % std::size(tokens)]);
                    bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(at), token.begin(), token.end());
                }
            }
            const auto r = read(bytes, {});
            Check(r ? !mesh::Validate(r.mesh) : !r.failure->message.empty() && r.mesh.positions.empty(), "mutation broke an invariant");
            if (r) Check(bool(mesh::WritePly(r.mesh, round % 2)) && bool(mesh::WriteObj(r.mesh)), "valid mesh not writable");
        }
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_mesh_register(formats);
    Check(formats.formats().size() == 4 && formats.samples().size() == 7, "registrations");
    Check(formats.formatForFileName("Part.STL") == formats.format("stl"), "format lookup");
    for (const auto& sample : formats.samples()) {
        for (const auto& info : formats.formats()) {
            Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniffer of " + info.id + " on " + sample.format);
            const auto converted = formats.convert(sample.format, info.id, sample.bytes);
            Check(converted && converted.mediaType == "model/" + info.id && converted.route == "decode:mesh:encode", sample.format + " to " + info.id);
            Check(formats.convert(sample.format, info.id, sample.bytes).bytes == converted.bytes, "not deterministic");
            for (std::size_t i = 0; i < converted.report.size(); ++i)
                for (std::size_t j = 0; j < i; ++j) Check(converted.report[i].first != converted.report[j].first, "repeated report entry " + converted.report[i].first);
            const auto again = formats.convert(info.id, info.id, converted.bytes);
            Check(again && again.bytes == converted.bytes, "output is not a fixed point");
        }
        registry::Options options;
        options.set("ascii", "true");
        Check(formats.convert(sample.format, "stl", sample.bytes, options).bytes.at(0) == std::byte{'s'}, "ASCII STL option");
        Check(Text(formats.convert(sample.format, "ply", sample.bytes, options).bytes).starts_with("ply\nformat ascii"), "ASCII PLY option");
        Check(formats.convert(sample.format, "obj", sample.bytes, options).failure->code == "invalid_options", "undeclared option accepted");
        options.set("ascii", "yes");
        Check(formats.convert(sample.format, "stl", sample.bytes, options).failure->code == "invalid_options", "malformed option accepted");
    }
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(formats.convert("stl", "obj", formats.samples().front().bytes, {}, limits).failure->code == "limit_exceeded", "model limit ignored");
    limits = {};
    limits.maximumSourceBytes = 8;
    Check(formats.convert("stl", "obj", formats.samples().front().bytes, {}, limits).failure->code == "source_limit", "source limit ignored");
    Exercise(formats);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(mesh::revision).c_str());
            return 0;
        }
    try {
        RoundTrips();
        Helpers();
        Stl();
        Obj();
        Ply();
        Off();
        ReviewRegressions();
        LimitBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Mesh format checks passed: %u\n", checks);
    return 0;
}
