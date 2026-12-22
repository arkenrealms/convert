#include "arken_fmt_threemf_v1/threemf.hpp"
#include "arken_fmt_threemf_v1/src/zip.hpp"
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace mesh = arken::fmt::mesh;
namespace threemf = arken::fmt::threemf;
namespace registry = arken::file_conversion::v1::registry;
using mesh::Mesh;
using threemf::detail::Member;
using Reader = mesh::ReadResult (*)(mesh::Bytes, const threemf::Limits&);
using Floats = std::vector<float>;
using Indices = std::vector<std::uint32_t>;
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
std::string Zip(std::initializer_list<Member> members) { return Text(threemf::detail::WriteZip({members.begin(), members.size()}, 1 << 26)); }

constexpr std::string_view relations =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r\" "
    "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\" Target=\"/3D/3dmodel.model\"/></Relationships>";
constexpr std::string_view core = " xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"";
constexpr std::string_view spaces =
    " xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\" xmlns:m=\"http://schemas.microsoft.com/3dmanufacturing/material/2015/02\""
    " xmlns:b=\"http://schemas.microsoft.com/3dmanufacturing/beamlattice/2017/02\" xmlns:s=\"http://schemas.microsoft.com/3dmanufacturing/slice/2015/07\""
    " xmlns:o=\"http://schemas.microsoft.com/3dmanufacturing/booleanoperations/2023/07\" xmlns:v=\"urn:vendor\"";
std::string Model(std::string_view attributes, std::string_view body) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model" + std::string(core) + std::string(spaces) + std::string(attributes) + ">" + std::string(body) + "</model>";
}
std::string Package(std::string_view model) { return Zip({{"_rels/.rels", relations}, {"3D/3dmodel.model", model}}); }
constexpr std::string_view triangleMesh =
    "<mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"2\" z=\"0\"/></vertices>"
    "<triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh>";
std::string Object(int id, std::string_view body = triangleMesh) { return "<object id=\"" + std::to_string(id) + "\">" + std::string(body) + "</object>"; }
std::string Simple(std::string_view objects, std::string_view items, std::string_view attributes = "") {
    return Package(Model(attributes, "<resources>" + std::string(objects) + "</resources><build>" + std::string(items) + "</build>"));
}

void Fails(Reader read, std::string_view source, std::string_view code, const threemf::Limits& limits = {}) {
    const auto result = read(Raw(source), limits);
    const auto shown = std::string(code) + ": " + std::string(source.substr(0, 1200));
    Check(!result, "accepted instead of " + shown);
    Check(result.failure->code == code, "got " + result.failure->code + " (" + result.failure->message + ") instead of " + shown);
    Check(!result.failure->message.empty() && result.mesh.positions.empty() && result.report.empty(), "partial failure result");
}
mesh::ReadResult Reads(Reader read, std::string_view source) {
    auto result = read(Raw(source), {});
    Check(bool(result), "rejected (" + (result ? "" : result.failure->message) + "): " + std::string(source.substr(0, 1200)));
    Check(!mesh::Validate(result.mesh), "reader broke an invariant");
    Check(Value(result.report, "vertices") == std::to_string(result.mesh.vertexCount()), "vertex report");
    return result;
}
void Is(const mesh::ReadResult& result, const Floats& positions, const Indices& triangles, const std::string& what) {
    Check(result.mesh.positions == positions, what + ": positions");
    Check(result.mesh.triangles == triangles, what + ": triangles");
}

std::uint32_t Next(std::uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 7;
}
float AnyFloat(std::uint32_t& seed) {
    for (;;) {
        const auto high = Next(seed) << 12;
        const float value = std::bit_cast<float>(high ^ Next(seed));
        if (std::isfinite(value)) return value;
    }
}
Mesh Make(std::size_t vertices, std::size_t triangles, std::uint32_t seed) {
    Mesh m;
    for (std::size_t i = 0; i < vertices * 3; ++i) m.positions.push_back(AnyFloat(seed));
    for (std::size_t i = 0; i < triangles; ++i) {
        const auto a = static_cast<std::uint32_t>(Next(seed) % vertices);
        for (const std::uint32_t k : {0u, 1u, 2u}) m.triangles.push_back(static_cast<std::uint32_t>((a + k) % vertices));
    }
    m.positions[0] = -0.0f;
    m.positions[1] = std::numeric_limits<float>::max();
    m.positions[2] = std::numeric_limits<float>::denorm_min();
    return m;
}
bool SameBits(const Floats& a, const Floats& b) { return a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size() * sizeof(float)); }

using Writer = mesh::WriteResult (*)(const Mesh&, const threemf::Limits&);
struct Codec { const char* name; Reader read; Writer write; };
constexpr Codec codecs[] = {{"3MF", threemf::Read3mf, threemf::Write3mf}, {"AMF", threemf::ReadAmf, threemf::WriteAmf}};

void RoundTrips() {
    for (const auto& codec : codecs) {
        for (std::uint32_t seed = 1; seed <= 40; ++seed) {
            auto m = Make(3 + seed * 7, 1 + seed * 11, seed);
            m.name = seed % 2 ? "a <b> & \"c\" \xc3\xa9" : "";
            const auto written = codec.write(m, {});
            Check(bool(written) && written.report.empty(), "write failed or reported a loss");
            const auto back = codec.read(written.bytes, {});
            Check(back && SameBits(back.mesh.positions, m.positions) && back.mesh.triangles == m.triangles && back.mesh.name == m.name, std::string(codec.name) + " round trip");
            Check(codec.write(back.mesh, {}).bytes == written.bytes, "not deterministic");
        }
        Mesh m = Make(4, 2, 5);
        m.normals.assign(12, 1.0f);
        m.uvs.assign(8, 0.5f);
        m.colors.assign(16, 9);
        m.triangles.insert(m.triangles.end(), {1, 1, 2});
        const auto written = codec.write(m, {});
        for (const char* name : {"vertex_normals_dropped", "texture_coordinates_dropped", "vertex_colors_dropped", "lossy_output"}) Check(Value(written.report, name) == "true", name);
        Check(Value(written.report, "degenerate_triangles_dropped") == "1", "degenerate triangle report");
        Check(codec.read(written.bytes, {}).mesh.triangleCount() == 2, "degenerate triangle written");
        m.triangles = {1, 1, 2};
        Check(codec.write(m, {}).failure->code == "no_triangles", "degenerate mesh written");
        m.triangles.clear();
        Check(codec.write(m, {}).failure->code == "no_triangles", "point cloud written");
        m.triangles = {0, 1, 9};
        Check(codec.write(m, {}).failure->code == "invalid_mesh", "invalid mesh written");
        Check(codec.write({}, {}).failure->code == "empty_mesh", "empty mesh written");
        m = Make(3, 1, 1);
        m.name = "\xff";
        Check(Value(codec.write(m, {}).report, "name_dropped") == "true", "name that is not UTF-8");
        m.name = "a\xef\xbf\xbf"; // valid UTF-8, but no XML document may hold U+FFFF
        const auto unnamed = codec.write(m, {});
        Check(Value(unnamed.report, "name_dropped") == "true" && codec.read(unnamed.bytes, {}).mesh.name.empty(), "name that XML cannot hold");
    }
}

void ThreeMf() {
    const auto read = threemf::Read3mf;
    const Floats plain{0, 0, 0, 1, 0, 0, 0, 2, 0};
    const Indices one{0, 1, 2};
    Is(Reads(read, Simple(Object(1), "<item objectid=\"1\"/>")), plain, one, "simple");
    // Units.
    for (const auto& [unit, scale] : {std::pair{"micron", 0.001}, {"millimeter", 1.0}, {"centimeter", 10.0}, {"inch", 25.4}, {"foot", 304.8}, {"meter", 1000.0}}) {
        const auto r = Reads(read, Simple(Object(1), "<item objectid=\"1\"/>", " unit=\"" + std::string(unit) + "\""));
        Is(r, {0, 0, 0, static_cast<float>(scale), 0, 0, 0, static_cast<float>(2 * scale), 0}, one, unit);
        Check(Value(r.report, "unit") == unit && (Value(r.report, "converted_to_millimetres") == "true") == (scale != 1), "unit report");
    }
    Fails(read, Simple(Object(1), "<item objectid=\"1\"/>", " unit=\"parsec\""), "invalid_syntax");
    // Placement: x' = x*m0 + y*m3 + z*m6 + m9; the component's transform comes before the item's, the unit last.
    const auto nested = Object(1) + Object(2, "<components><component objectid=\"1\" transform=\"0 1 0 -1 0 0 0 0 1 10 0 0\"/><component objectid=\"1\"/></components>");
    auto r = Reads(read, Simple(nested, "<item objectid=\"2\" transform=\" 2 0 0  0 2 0 0 0 2\t0 0 5\n\"/><item objectid=\"1\"/>", " unit=\"centimeter\""));
    Is(r, {200, 0, 50, 200, 20, 50, 160, 0, 50, 0, 0, 50, 20, 0, 50, 0, 40, 50, 0, 0, 0, 10, 0, 0, 0, 20, 0}, {0, 1, 2, 3, 4, 5, 6, 7, 8}, "placement");
    Check(Value(r.report, "instances") == "3" && Value(r.report, "objects") == "2", "instance report");
    r = Reads(read, Simple(Object(1), "<item objectid=\"1\" transform=\"-1 0 0 0 1 0 0 0 1 0 0 0\"/>"));
    Is(r, {0, 0, 0, -1, 0, 0, 0, 2, 0}, {0, 2, 1}, "mirror");
    Check(Value(r.report, "mirrored_instances") == "1", "mirror report");
    for (const char* bad : {"1 0 0 0 1 0 0 0 1 0 0", "1 0 0 0 1 0 0 0 1 0 0 0 0", "1 0 0 0 1 0 0 0 x 0 0 0"})
        Fails(read, Simple(Object(1), "<item objectid=\"1\" transform=\"" + std::string(bad) + "\"/>"), "invalid_syntax");
    Fails(read, Simple(Object(1), "<item objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 inf 0 0\"/>"), "non_finite_coordinate");
    Fails(read, Simple(Object(1), "<item objectid=\"1\" transform=\"1e39 0 0 0 1 0 0 0 1 0 0 0\"/>"), "non_finite_coordinate");
    // References.
    Fails(read, Simple(Object(1), "<item objectid=\"3\"/>"), "missing_object");
    Fails(read, Simple(Object(1), "<item/>"), "invalid_syntax");
    Fails(read, Simple(Object(1) + Object(1), "<item objectid=\"1\"/>"), "duplicate_object");
    Fails(read, Simple(Object(1, "<components><component objectid=\"2\"/></components>") + Object(2, "<components><component objectid=\"1\"/></components>"), "<item objectid=\"1\"/>"), "component_cycle");
    Fails(read, Simple(Object(1, std::string(triangleMesh) + "<components/>"), "<item objectid=\"1\"/>"), "invalid_syntax");
    r = Reads(read, Simple(Object(1) + Object(2) + Object(3), "<item objectid=\"1\"/>"));
    Check(Value(r.report, "objects_not_built") == "2" && r.mesh.triangleCount() == 1, "unbuilt objects");
    r = Reads(read, Simple(Object(1) + Object(2), ""));
    Check(Value(r.report, "empty_build") == "true" && r.mesh.triangleCount() == 2, "library package");
    // Nesting: 63 levels of components around a mesh are admitted, 64 are not.
    const auto tower = [](int levels) {
        auto objects = Object(1);
        for (int i = 0; i < levels; ++i) objects += Object(i + 2, "<components><component objectid=\"" + std::to_string(i + 1) + "\"/></components>");
        return Simple(objects, "<item objectid=\"" + std::to_string(levels + 1) + "\"/>");
    };
    Is(Reads(read, tower(63)), plain, one, "deep components");
    Fails(read, tower(64), "limit_exceeded");
    // Doubling 40 times: neither triangles nor empty objects may be visited 2^40 times.
    for (const auto leaf : {triangleMesh, std::string_view("")}) {
        auto objects = Object(1, leaf);
        for (int i = 1; i <= 40; ++i) {
            const auto component = "<component objectid=\"" + std::to_string(i) + "\"/>";
            objects += Object(i + 1, "<components>" + component + component + "</components>");
        }
        Fails(read, Simple(objects, "<item objectid=\"41\"/>"), "limit_exceeded");
    }
    // Mesh errors.
    const auto meshed = [&](std::string_view vertices, std::string_view triangles) {
        return Simple(Object(1, "<mesh><vertices>" + std::string(vertices) + "</vertices><triangles>" + std::string(triangles) + "</triangles></mesh>"), "<item objectid=\"1\"/>");
    };
    const std::string v = "<vertex x=\"+1\" y=\" 1.5e0 \" z=\"-.5\"/><vertex z=\"1\" y=\"2\" x=\"3\"></vertex><vertex x=\"1e-400\" y=\"0\" z=\"0\"/>", t = "<triangle v1=\"0\" v2=\"1\" v3=\"2\"/>";
    Is(Reads(read, meshed(v, t)), {1, 1.5f, -0.5f, 3, 2, 1, 0, 0, 0}, one, "number forms");
    Fails(read, meshed(v, "<triangle v1=\"0\" v2=\"1\" v3=\"3\"/>"), "index_range");
    Fails(read, meshed(v, "<triangle v1=\"0\" v2=\"1\" v3=\"-1\"/>"), "index_range");
    Fails(read, meshed(v, "<triangle v1=\"0\" v2=\"1\" v3=\"99999999999\"/>"), "index_range");
    Fails(read, meshed(v, "<triangle v1=\"0\" v2=\"1\" v3=\"1.5\"/>"), "invalid_syntax");
    Fails(read, meshed(v, "<triangle v1=\"0\" v2=\"1\"/>"), "invalid_syntax");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\"/>", ""), "invalid_syntax");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\" z=\"1,5\"/>", ""), "invalid_syntax");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\" z=\"\"/>", ""), "invalid_syntax");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\" z=\"nan\"/>", ""), "non_finite_coordinate");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\" z=\"1e999\"/>", ""), "non_finite_coordinate");
    Fails(read, meshed("<vertex x=\"1\" y=\"1\" z=\"1e39\"/>" + v, t), "non_finite_coordinate");
    Fails(read, meshed(v, ""), "no_triangles");
    Fails(read, Simple("", ""), "no_triangles");
    // A library, too, must not lose the objects of a cycle.
    const auto loop = Object(2, "<components><component objectid=\"3\"/></components>") + Object(3, "<components><component objectid=\"2\"/></components>");
    Fails(read, Simple(loop, ""), "component_cycle");
    Fails(read, Simple(Object(1) + loop, ""), "component_cycle");
    // Everything that is ignored is counted.
    r = Reads(read, Package(Model(" requiredextensions=\"p m b s\"",
        "<metadata name=\"Title\">A &amp; B</metadata><metadata name=\"Designer\">x</metadata><resources>"
        "<basematerials id=\"10\"><base name=\"a\" displaycolor=\"#FFF\"/><base name=\"b\"/></basematerials><m:colorgroup id=\"11\"><m:color color=\"#FFFFFF\"/></m:colorgroup>"
        "<m:texture2d id=\"12\"/><m:texture2dgroup id=\"13\"><m:tex2coord u=\"0\" v=\"0\"/></m:texture2dgroup><m:multiproperties id=\"14\"/><s:slicestack id=\"15\"><s:slice/></s:slicestack><v:thing/>"
        "<object id=\"1\" type=\"support\" pid=\"10\" pindex=\"0\"><metadatagroup><metadata name=\"v:x\">1</metadata></metadatagroup><mesh>"
        "<vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"2\" z=\"0\"/></vertices><triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\" p1=\"0\"/></triangles>"
        "<b:beamlattice><b:beams><b:beam v1=\"0\" v2=\"1\"/><b:beam v1=\"1\" v2=\"2\"/></b:beams></b:beamlattice></mesh></object>"
        "<object id=\"2\"><o:booleanshape objectid=\"1\"/></object></resources><build><item objectid=\"1\"/></build>")));
    for (const auto& [name, count] : {std::pair{"metadata_ignored", "3"}, {"materials_ignored", "2"}, {"colors_ignored", "1"}, {"textures_ignored", "1"}, {"property_groups_ignored", "2"},
             {"colored_triangles", "1"}, {"slice_stacks_ignored", "1"}, {"beam_lattices_ignored", "1"}, {"beams_ignored", "2"}, {"unsupported_shapes_ignored", "1"},
             {"extension_elements_ignored", "1"}, {"support_objects", "1"}, {"objects_not_built", "1"}, {"lossy_output", "true"}})
        Check(Value(r.report, name) == count, std::string(name) + "=" + Value(r.report, name));
    Check(r.mesh.name == "A & B", "title");
    Fails(read, Simple(Object(1, "<mesh><vertices/><triangles/><b:beamlattice/></mesh>"), "<item objectid=\"1\"/>"), "unsupported_variant");
    Fails(read, Simple(Object(1), "<item objectid=\"1\"/>", " requiredextensions=\"o\""), "unsupported_variant");
    Fails(read, Simple(Object(1), "<item objectid=\"1\"/>", " requiredextensions=\"v\""), "unsupported_variant");
    Fails(read, Simple(Object(1), "<item objectid=\"1\"/>", " requiredextensions=\"q\""), "invalid_syntax");
    // A foreign name whose tail, behind the length of the 3MF prefix, looks like a known extension.
    Fails(read, Simple(Object(1), "<item objectid=\"1\"/>", " requiredextensions=\"q\" xmlns:q=\"http://vendor.example/aaaaaaaaaaaaaaaaaaaaaaamaterial/x\""), "unsupported_variant");
    // An extension's elements do not pass for core ones, and core ones may carry a prefix.
    r = Reads(read, Simple(Object(1) + "<v:object id=\"1\"/>", "<item objectid=\"1\"/><v:item objectid=\"9\"/><u:item/>"));
    Check(r.mesh.triangleCount() == 1 && Value(r.report, "extension_elements_ignored") == "3", "vendor elements");
    std::string prefixed = "<c:model xmlns:c=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><c:resources><c:object id=\"1\"><c:mesh><c:vertices><c:vertex x=\"0\" y=\"0\" z=\"0\"/>"
        "<c:vertex x=\"1\" y=\"0\" z=\"0\"/><c:vertex x=\"0\" y=\"2\" z=\"0\"/></c:vertices><c:triangles><c:triangle v1=\"0\" v2=\"1\" v3=\"2\"/></c:triangles></c:mesh></c:object></c:resources>"
        "<c:build><c:item objectid=\"1\"/></c:build></c:model>";
    Is(Reads(read, Package(prefixed)), plain, one, "prefixed core");
    Fails(read, Package("<model xmlns=\"urn:other\"/>"), "unsupported_variant");
    Fails(read, Package("<amf/>"), "unsupported_variant");
}
void Packages() {
    const auto read = threemf::Read3mf;
    const auto model = Model("", "<resources>" + Object(1) + "</resources><build><item objectid=\"1\"/></build>");
    const auto related = [&](std::string_view target, std::string_view name, std::string_view more = "") {
        auto text = std::string(relations);
        text.replace(text.find("/3D/3dmodel.model"), 17, target);
        text.insert(text.find("</Relationships>"), more);
        return Zip({{"_rels/.rels", text}, {name, model}});
    };
    (void)Reads(read, related("/3D/3dmodel.model", "3d/3DModel.model"));
    (void)Reads(read, related("3D/./x/../a.model", "3D/a.model"));
    (void)Reads(read, related("/3D/a%20b.model", "3D/a b.model"));
    (void)Reads(read, related("/3D/a%20b.model", "3D/a%20b.model"));
    (void)Reads(read, Zip({{"3D/3dmodel.model", model}}));
    (void)Reads(read, related("/3D/3dmodel.model", "3D/3dmodel.model", "<Relationship Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\" Target=\"3D/3dmodel.model\"/>"));
    Fails(read, related("/3D/3dmodel.model", "3D/3dmodel.model", "<Relationship Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\" Target=\"/3D/b.model\"/>"), "invalid_package");
    Fails(read, related("/../a.model", "a.model"), "invalid_package");
    Fails(read, related("/3D/b.model", "3D/a.model"), "missing_part");
    Fails(read, related("http://host/a.model\" TargetMode=\"External", "3D/a.model"), "unsupported_variant");
    Fails(read, Zip({{"_rels/.rels", "<Relationships/>"}, {"3D/a.model", model}}), "missing_part");
    Fails(read, Zip({{"word/document.xml", "<a/>"}}), "missing_part");
    Fails(read, Zip({{"_rels/.rels", relations}, {"3D/3dmodel.model", model}, {"3d/3DMODEL.model", model}}), "invalid_package");
    Fails(read, Zip({{"_rels/.rels", relations}, {"3D/3dmodel.model", "%3McF\1\2\3"}}), "encrypted");
    Fails(read, model, "wrong_magic");

    // Production extension: parts named by items and components, once each, with their own object numbers.
    const auto root = Model(" unit=\"centimeter\"", "<resources>" + Object(1, "<components><component objectid=\"1\" p:path=\"/3D/b.model\"/></components>")
        + "</resources><build><item objectid=\"1\"/><item objectid=\"1\" p:path=\"/3D/b.model\" transform=\"1 0 0 0 1 0 0 0 1 3 0 0\"/></build>");
    auto r = Reads(read, Zip({{"_rels/.rels", relations}, {"3D/3dmodel.model", root}, {"3D/b.model", model}, {"Metadata/x.png", "x"}, {"[Content_Types].xml", "<Types/>"}}));
    Is(r, {0, 0, 0, 10, 0, 0, 0, 20, 0, 30, 0, 0, 40, 0, 0, 30, 20, 0}, {0, 1, 2, 3, 4, 5}, "production");
    Check(Value(r.report, "model_parts") == "2" && Value(r.report, "part_unit_conflicts") == "1" && Value(r.report, "package_parts_ignored") == "1", "production report");
    Fails(read, Zip({{"_rels/.rels", relations}, {"3D/3dmodel.model", root}}), "missing_part");

    // ZIP level: every field that matters, broken one at a time in a stored archive.
    const std::string stored = Zip({{"3D/3dmodel.model", "?"}}); // too short to be deflated
    const auto directory = stored.find("PK\1\2"), end = stored.find("PK\5\6");
    const auto patched = [&](std::size_t at, std::string_view bytes) {
        auto copy = stored;
        return copy.replace(at, bytes.size(), bytes);
    };
    Fails(read, stored, "invalid_syntax"); // the archive itself is fine
    Fails(read, patched(directory + 8, "\1"), "encrypted");
    Fails(read, patched(directory + 10, "\x0c"), "unsupported_variant");
    Fails(read, patched(directory + 16, "\1\1\1\1"), "corrupt_package");
    Fails(read, patched(directory + 24, "\2"), "invalid_package");
    Fails(read, patched(directory + 24, "\xff\xff\xff\x7f"), "limit_exceeded");
    Fails(read, patched(directory + 42, "\1"), "invalid_package");
    Fails(read, patched(directory + 42, "\xff\xff\xff\x7f"), "invalid_package");
    Fails(read, patched(directory + 28, "\xff\xff"), "invalid_package");
    Fails(read, patched(26, "\xff\xff"), "invalid_package");
    Fails(read, patched(directory, "X"), "invalid_package");
    Fails(read, patched(end + 4, "\1"), "unsupported_variant");
    Fails(read, patched(end + 8, "\2\0\2"), "unsupported_variant");
    Fails(read, patched(end + 8, std::string_view("\2\0\2\0", 4)), "invalid_package");
    Fails(read, patched(end + 16, "\xff\xff\xff"), "invalid_package");
    Fails(read, patched(end, "X"), "truncated");
    // Trailing bytes, an archive comment, ZIP64 records and a bomb.
    const auto package = Package(model);
    (void)Reads(read, package + "\r\n");
    auto commented = package;
    commented[commented.size() - 2] = 4;
    (void)Reads(read, commented + "PK\5\6");
    const auto big = [&] {
        auto text = package;
        const auto last = text.find("PK\5\6");
        const auto number = [](std::uint64_t value, int size) {
            std::string out;
            for (int i = 0; i < size; ++i) out += static_cast<char>((value >> (8 * i)) & 0xff);
            return out;
        };
        const auto first = text.find("PK\1\2");
        // The first member moves its sizes and offset to the extra field.
        const auto sizes = text.substr(first + 20, 8), offset = text.substr(first + 42, 4);
        const auto wide = [&](std::string_view four) { return std::string(four) + std::string(4, '\0'); };
        const auto extra = number(1, 2) + number(24, 2) + wide(sizes.substr(4)) + wide(sizes.substr(0, 4)) + wide(offset);
        std::string head = text.substr(first, 46 + 11);
        head.replace(20, 8, 8, '\xff').replace(30, 2, number(extra.size(), 2)).replace(42, 4, 4, '\xff');
        const auto central = head + extra + text.substr(first + 46 + 11, last - first - 46 - 11);
        const auto record = "PK\6\6" + number(44, 8) + number(45, 2) + number(45, 2) + number(0, 8) + number(2, 8) + number(2, 8) + number(central.size(), 8) + number(first, 8);
        return text.substr(0, first) + central + record + "PK\6\7" + number(0, 4) + number(first + central.size(), 8) + number(1, 4)
            + "PK\5\6" + std::string(4, '\0') + std::string(4, '\xff') + std::string(8, '\xff') + std::string(2, '\0');
    }();
    Is(Reads(read, big), {0, 0, 0, 1, 0, 0, 0, 2, 0}, {0, 1, 2}, "ZIP64");
    threemf::Limits limits;
    limits.maximumExpandedBytes = relations.size() + model.size();
    Check(bool(read(Raw(package), limits)), "exact expansion limit rejected");
    --limits.maximumExpandedBytes;
    Fails(read, package, "limit_exceeded", limits);
    // A deflated member that is longer or shorter than declared.
    const auto deflated = Zip({{"3D/3dmodel.model", std::string(5000, ' ') + model}});
    const auto at = deflated.find("PK\1\2") + 24;
    for (const char delta : {1, -1}) {
        auto copy = deflated;
        copy[at] = static_cast<char>(copy[at] + delta);
        Fails(read, copy, "corrupt_package");
    }
}
void Xml() {
    // Through the plain-XML format, where every byte is the document.
    const auto read = threemf::ReadAmf;
    const std::string body = "<object id=\"1\"><mesh><vertices><vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex><vertex><coordinates><x>1</x><y>0</y><z>0</z></coordinates></vertex>"
        "<vertex><coordinates><x>0</x><y>2</y><z>0</z></coordinates></vertex></vertices><volume><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume></mesh></object>";
    const auto amf = [&](std::string_view extra) { return "<amf>" + std::string(extra) + body + "</amf>"; };
    for (const std::string& good : {amf(""), "\xef\xbb\xbf<?xml version='1.0' encoding='utf-8'?>\n<!-- c --><?pi x?>" + amf("") + "\n<!-- end -->\n",
             "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>" + amf(""), amf("<metadata type=\"x\"><![CDATA[ <y> ]]></metadata>"), amf("<a b = '1' c=\"&lt;\" />text&amp;<a></a >"),
             amf(std::string("<v>\0</v>", 8))})
        (void)Reads(read, good);
    Check(Reads(read, amf("<metadata type=\"name\">a<!-- x -->&#x42;<b>no</b><![CDATA[&]]>&#67;</metadata>")).mesh.name == "aB&C", "joined text");
    Check(Reads(read, amf("<metadata type=\"name\">" + std::string(199, 'x') + "\xc3\xa9</metadata>")).mesh.name == std::string(199, 'x'), "long name");
    Check(Reads(read, amf("<metadata type=\"name\">\xe9</metadata>")).mesh.name.empty(), "name that is not UTF-8");
    for (const std::string& bad : {amf("<a>"), amf("</a>"), amf("<a></b>"), amf("<a b></a>"), amf("<a b=1/>"), amf("<a b=\"<\"/>"), amf("<a b=\"1\"c=\"2\"/>"), amf("<a b=\"1\" b=\"2\"/>"),
             amf("<a/ >"), amf("<>"), amf("<!ELEMENT a>"), amf("<:a/>"), amf("<metadata>&nope;</metadata>").replace(5, 10, "<metadata type=\"name\">"), amf("") + "x", amf("") + "<a/>", "x" + amf(""),
             amf("<metadata>&#0;</metadata>"), amf("<metadata>&#xD800;</metadata>"), amf("<metadata>&amp</metadata>")})
        Fails(read, bad, "invalid_syntax");
    Fails(read, "<!DOCTYPE amf [<!ENTITY a \"b\">]>" + amf(""), "unsupported_variant");
    Fails(read, std::string("\xff\xfe<\0a\0", 6), "unsupported_variant");
    Fails(read, std::string("<\0a\0", 4), "unsupported_variant");
    Fails(read, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>" + amf("\xe9"), "unsupported_variant");
    Fails(read, "", "truncated");
    const auto nested = [](std::size_t depth) {
        std::string text;
        for (std::size_t i = 0; i < depth; ++i) text += "<a>";
        for (std::size_t i = 0; i < depth; ++i) text += "</a>";
        return text;
    };
    (void)Reads(read, amf(nested(127)));
    Fails(read, amf(nested(128)), "limit_exceeded");
    Fails(read, amf(nested(100000)), "limit_exceeded");
    const auto many = [](std::string_view name, std::size_t count) {
        std::string text = "<a";
        for (std::size_t i = 0; i < count; ++i) text += " " + std::string(name) + std::to_string(i) + "=\"u\"";
        return text + "/>";
    };
    (void)Reads(read, amf(many("b", 64)));
    Fails(read, amf(many("b", 65)), "limit_exceeded");
    (void)Reads(read, amf(many("xmlns:b", 64)));
}
void Amf() {
    const auto read = threemf::ReadAmf;
    const std::string vertices = "<vertices><vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex><vertex><coordinates><x> 1 </x><y>0</y><z>0</z></coordinates></vertex>"
        "<vertex><coordinates><z>0</z><y>2</y><x>0</x></coordinates></vertex></vertices>";
    const std::string volume = "<volume><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume>";
    const auto object = [&](int id, std::string_view extra = "") { return "<object id=\"" + std::to_string(id) + "\">" + std::string(extra) + "<mesh>" + vertices + volume + "</mesh></object>"; };
    const auto amf = [](std::string_view body, std::string_view attributes = "") { return "<amf" + std::string(attributes) + ">" + std::string(body) + "</amf>"; };
    const Floats plain{0, 0, 0, 1, 0, 0, 0, 2, 0};
    for (const auto& [unit, scale] : {std::pair{"millimeter", 1.0}, {"Inch", 25.4}, {"feet", 304.8}, {"meter", 1000.0}, {"micrometer", 0.001}})
        Is(Reads(read, amf(object(1), " unit=\"" + std::string(unit) + "\"")), {0, 0, 0, static_cast<float>(scale), 0, 0, 0, static_cast<float>(2 * scale), 0}, {0, 1, 2}, unit);
    Fails(read, amf(object(1), " unit=\"cubit\""), "invalid_syntax");
    Fails(read, "<svg/>", "wrong_magic");
    // Two meshes and volumes, indices relative to their mesh.
    auto r = Reads(read, amf("<object id=\"1\"><mesh>" + vertices + volume + volume + "</mesh><mesh>" + vertices + volume + "</mesh></object>"));
    Check(r.mesh.triangles == Indices{0, 1, 2, 0, 1, 2, 3, 4, 5} && Value(r.report, "volumes_merged") == "3", "volumes");
    // Instances: scale, turn about x, y, z, move; constellations nest; the unit comes last.
    const auto placed = [&](std::string_view fields) { return amf(object(1) + "<constellation id=\"2\"><instance objectid=\"1\">" + std::string(fields) + "</instance></constellation>"); };
    Is(Reads(read, placed("")), plain, {0, 1, 2}, "plain instance");
    Is(Reads(read, placed("<deltax>5</deltax><deltay>6</deltay><deltaz>7</deltaz><rz>90</rz>")), {5, 6, 7, 5, 7, 7, 3, 6, 7}, {0, 1, 2}, "turn about z");
    Is(Reads(read, placed("<rx>90</rx>")), {0, 0, 0, 1, 0, 0, 0, 0, 2}, {0, 1, 2}, "turn about x");
    Is(Reads(read, placed("<ry>-270</ry>")), {0, 0, 0, 0, 0, -1, 0, 2, 0}, {0, 1, 2}, "turn about y");
    Is(Reads(read, placed("<rx>90</rx><ry>90</ry>")), {0, 0, 0, 0, 0, -1, 2, 0, 0}, {0, 1, 2}, "x before y");
    Is(Reads(read, placed("<scale>2</scale><mirrorx>-1</mirrorx>")), {0, 0, 0, -2, 0, 0, 0, 4, 0}, {0, 2, 1}, "mirror");
    r = Reads(read, placed("<rz>30</rz>"));
    Check(std::fabs(r.mesh.positions[3] - 0.8660254f) < 1e-6f && std::fabs(r.mesh.positions[4] - 0.5f) < 1e-6f, "thirty degrees");
    Fails(read, placed("<rz>x</rz>"), "invalid_syntax");
    Fails(read, placed("<rz>1</rz><rz>1</rz>"), "invalid_syntax");
    Fails(read, placed("<deltax>1e999</deltax>"), "non_finite_coordinate");
    r = Reads(read, amf("<constellation id=\"9\"><instance objectid=\"8\"><deltax>1</deltax></instance><instance objectid=\"1\"/></constellation><constellation id=\"8\"><instance objectid=\"1\"><deltay>1</deltay></instance></constellation>"
        + object(1) + object(2), " unit=\"meter\""));
    Is(r, {1000, 1000, 0, 2000, 1000, 0, 1000, 3000, 0, 0, 0, 0, 1000, 0, 0, 0, 2000, 0, 0, 0, 0, 1000, 0, 0, 0, 2000, 0}, {0, 1, 2, 3, 4, 5, 6, 7, 8}, "nested constellations");
    Check(Value(r.report, "constellations") == "2" && Value(r.report, "objects") == "2" && Value(r.report, "objects_outside_constellations") == "1", "constellation report");
    Fails(read, amf("<constellation id=\"1\"><instance objectid=\"1\"/></constellation>"), "component_cycle");
    Fails(read, amf(object(3) + "<constellation id=\"1\"><instance objectid=\"2\"/></constellation><constellation id=\"2\"><instance objectid=\"1\"/></constellation>"), "component_cycle");
    Fails(read, amf("<constellation id=\"1\"><instance objectid=\"2\"/></constellation>"), "missing_object");
    Fails(read, amf("<constellation id=\"1\"><instance/></constellation>"), "invalid_syntax");
    Fails(read, amf(object(1) + object(1)), "duplicate_object");
    Fails(read, amf("<object/>"), "invalid_syntax");
    Fails(read, amf(""), "no_triangles");
    const auto meshed = [&](std::string_view v, std::string_view t) { return amf("<object id=\"1\"><mesh><vertices>" + std::string(v) + "</vertices><volume>" + std::string(t) + "</volume></mesh></object>"); };
    const std::string vertex = "<vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex>";
    Fails(read, meshed(vertex, "<triangle><v1>0</v1><v2>0</v2><v3>1</v3></triangle>"), "index_range");
    Fails(read, meshed(vertex, "<triangle><v1>0</v1><v2>0</v2></triangle>"), "invalid_syntax");
    Fails(read, meshed(vertex, "<triangle><v1>0</v1><v2>0</v2><v3></v3></triangle>"), "invalid_syntax");
    for (const char* bad : {"<vertex/>", "<vertex><coordinates><x>0</x><y>0</y></coordinates></vertex>", "<vertex><coordinates><x>0</x><y>0</y><z/></coordinates></vertex>",
             "<vertex><coordinates><x>0</x><x>0</x><y>0</y><z>0</z></coordinates></vertex>"})
        Fails(read, meshed(bad, ""), "invalid_syntax");
    // Curvature, colours and the rest are counted.
    r = Reads(read, amf("<metadata type=\"name\">all</metadata><material id=\"5\"><color/></material><texture id=\"6\">AAAA</texture><v/>"
        "<object id=\"1\"><metadata type=\"name\">part</metadata><color><r>1</r></color><mesh><vertices>"
        "<vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates><normal><nx>0</nx></normal><color/></vertex>" + vertex + vertex + "<edge><v1>0</v1></edge></vertices>"
        "<volume materialid=\"5\"><metadata type=\"slic3r.modifier\">1</metadata><color/><triangle><v1>0</v1><v2>1</v2><v3>2</v3><texmap/><color/></triangle></volume></mesh></object>"));
    for (const auto& [name, count] : {std::pair{"metadata_ignored", "3"}, {"materials_ignored", "1"}, {"textures_ignored", "1"}, {"colors_ignored", "4"}, {"curved_vertex_normals_ignored", "1"},
             {"curved_edges_ignored", "1"}, {"texture_mapped_triangles", "1"}, {"non_part_volumes_included", "1"}, {"extension_elements_ignored", "1"}, {"lossy_output", "true"}})
        Check(Value(r.report, name) == count, std::string(name) + "=" + Value(r.report, name));
    Check(r.mesh.name == "part", "object name");
    // The material of a volume is appearance that is lost; one that nothing uses is not.
    r = Reads(read, amf("<object id=\"1\"><mesh>" + vertices + "<volume materialid=\"5\"><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume></mesh></object><material id=\"5\"/>"));
    Check(Value(r.report, "volumes_with_material") == "1" && Value(r.report, "lossy_output") == "true", "material of a volume");
    Check(Value(Reads(read, amf(object(1) + "<material id=\"5\"/>")).report, "lossy_output").empty(), "unused material");
    // The compressed form.
    const auto document = amf(object(1));
    r = Reads(read, Zip({{"a/x.AMF", document}, {"thumb.png", "x"}}));
    Is(r, plain, {0, 1, 2}, "compressed");
    Check(Value(r.report, "compressed") == "true" && Value(r.report, "package_parts_ignored") == "1", "compressed report");
    (void)Reads(read, Zip({{"model.xml", document}}));
    Fails(read, Zip({{"a.amf", document}, {"b.amf", document}}), "invalid_package");
    Fails(read, Zip({{"a.xml", document}, {"b.xml", document}}), "missing_part");
}
void LimitBoundaries() {
    const auto m = [] {
        Mesh mesh;
        for (int i = 0; i < 12; ++i) mesh.positions.insert(mesh.positions.end(), {static_cast<float>(i), 1, 2});
        for (std::uint32_t i = 0; i < 10; ++i) mesh.triangles.insert(mesh.triangles.end(), {i, i + 1, i + 2});
        return mesh;
    }();
    for (const auto& codec : codecs) {
        const auto bytes = Text(codec.write(m, {}).bytes);
        threemf::Limits limits;
        limits.mesh.maximumSourceBytes = limits.mesh.maximumOutputBytes = bytes.size();
        limits.mesh.maximumVertices = 12;
        limits.mesh.maximumTriangles = 10;
        limits.maximumItems = codec.read == threemf::Read3mf ? 2 : 1;
        Check(bool(codec.read(Raw(bytes), limits)) && Text(codec.write(m, limits).bytes) == bytes, "exact limits rejected");
        auto tight = limits;
        --tight.mesh.maximumSourceBytes;
        Fails(codec.read, bytes, "source_limit", tight);
        tight = limits;
        --tight.mesh.maximumVertices;
        Fails(codec.read, bytes, "limit_exceeded", tight);
        tight = limits;
        --tight.mesh.maximumTriangles;
        Fails(codec.read, bytes, "limit_exceeded", tight);
        tight = limits;
        --tight.maximumItems;
        Fails(codec.read, bytes, "limit_exceeded", tight);
        for (const std::uint64_t less : {std::uint64_t{bytes.size() - 1}, std::uint64_t{bytes.size() / 2}, std::uint64_t{0}}) {
            tight = limits;
            tight.mesh.maximumOutputBytes = less;
            const auto written = codec.write(m, tight);
            Check(!written && written.failure->code == "output_limit" && written.bytes.empty() && written.report.empty(), "output limit ignored");
        }
    }
    // Placed geometry is bounded as well as stored geometry.
    threemf::Limits limits;
    limits.mesh.maximumVertices = 6;
    const auto twice = Simple(Object(1), "<item objectid=\"1\"/><item objectid=\"1\"/>"), thrice = Simple(Object(1), "<item objectid=\"1\"/><item objectid=\"1\"/><item objectid=\"1\"/>");
    Check(bool(threemf::Read3mf(Raw(twice), limits)), "placed vertices at the limit rejected");
    Fails(threemf::Read3mf, thrice, "limit_exceeded", limits);
}
void Exercise(const registry::Registry& formats) {
    for (const auto& sample : formats.samples()) {
        if (sample.format != "amf" && sample.format != "threemf") continue;
        const auto read = sample.format == "amf" ? static_cast<Reader>(threemf::ReadAmf) : static_cast<Reader>(threemf::Read3mf);
        const auto text = Text(sample.bytes);
        // Every prefix fails, except that the final line break of an XML document may be missing.
        const auto needed = text.find_last_not_of("\n") + 1;
        for (std::size_t cut = 0; cut < text.size(); ++cut) {
            const auto r = read(Raw(text).first(cut), {});
            Check(bool(r) == (cut >= needed && !text.starts_with("PK")), "prefix of " + sample.name);
            Check(r || !r.failure->code.empty(), "failure without a code");
        }
        std::uint32_t seed = 99;
        const std::string_view tokens[] = {" ", "<", ">", "/>", "\"", "&", "-1", "9999999999", "nan", "1e999", "<!--", "]]>", "</", "PK\5\6", "\xff\xff\xff\xff", "3"};
        const auto mutate = [&](std::string bytes) {
            for (std::uint32_t edits = 1 + Next(seed) % 4; edits > 0 && !bytes.empty(); --edits) {
                const std::size_t at = Next(seed) % bytes.size();
                const auto choice = Next(seed) % 5;
                if (choice == 0) bytes[at] = static_cast<char>(Next(seed) & 0xff);
                else if (choice == 1) bytes[at] = static_cast<char>(bytes[at] ^ (1 << (Next(seed) % 8)));
                else if (choice == 2) bytes.erase(at, 1 + Next(seed) % 3);
                else if (choice == 3) bytes.insert(at, bytes.substr(Next(seed) % bytes.size(), Next(seed) % 200));
                else bytes.insert(at, tokens[Next(seed) % std::size(tokens)]);
            }
            return bytes;
        };
        const auto survives = [&](std::string_view bytes) {
            const auto r = read(Raw(bytes), {});
            Check(r ? !mesh::Validate(r.mesh) : !r.failure->message.empty() && r.mesh.positions.empty(), "mutation broke an invariant");
            for (const auto& codec : codecs) {
                if (!r) break;
                const auto w = codec.write(r.mesh, {});
                Check(w || w.failure->code == "no_triangles", "valid mesh not writable");
            }
            (void)threemf::Looks3mf(Raw(bytes));
            (void)threemf::LooksAmf(Raw(bytes));
            return bool(r);
        };
        for (int round = 0; round < 6000; ++round) (void)survives(mutate(text));
        // Checksums stop most mutations of a package, so its parts are also mutated inside a sound archive.
        if (!text.starts_with("PK")) continue;
        threemf::detail::Zip zip(text, 1 << 20);
        std::vector<std::string> names, parts;
        for (const auto& entry : zip.entries()) {
            names.push_back(entry.name);
            parts.push_back(zip.read(entry));
        }
        unsigned accepted = 0;
        for (int round = 0; round < 6000; ++round) {
            auto changed = parts;
            const auto which = Next(seed) % changed.size();
            changed[which] = mutate(changed[which]);
            std::vector<Member> members;
            for (std::size_t i = 0; i < names.size(); ++i) members.push_back({names[i], changed[i]});
            accepted += survives(Text(threemf::detail::WriteZip(members, 1 << 20)));
        }
        Check(accepted > 100, "mutations never reach the model");
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_mesh_register(formats);
    const auto others = formats.samples().size();
    arken_fmt_threemf_register(formats);
    Check(formats.formats().size() == 6 && formats.samples().size() == others + 5, "registrations");
    Check(formats.formatForFileName("Part.3MF") == formats.format("threemf") && formats.formatForFileName("a.amf") == formats.format("amf"), "format lookup");
    for (const auto& sample : formats.samples()) {
        Check(!sample.bytes.empty(), "empty sample " + sample.name);
        for (const auto& info : formats.formats()) {
            Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniffer of " + info.id + " on " + sample.format + " " + sample.name);
            const auto converted = formats.convert(sample.format, info.id, sample.bytes);
            Check(converted && converted.mediaType == info.mediaType && converted.route == "decode:mesh:encode", sample.format + " to " + info.id);
            Check(formats.convert(sample.format, info.id, sample.bytes).bytes == converted.bytes, "not deterministic");
            for (std::size_t i = 0; i < converted.report.size(); ++i)
                for (std::size_t j = 0; j < i; ++j)
                    Check(converted.report[i].first != converted.report[j].first || converted.report[i].first == "lossy_output", "repeated report entry " + converted.report[i].first);
            const auto again = formats.convert(info.id, info.id, converted.bytes);
            Check(again && again.bytes == converted.bytes, "output is not a fixed point");
        }
        registry::Options options;
        options.set("ascii", "true");
        Check(formats.convert(sample.format, "threemf", sample.bytes, options).failure->code == "invalid_options", "undeclared option accepted");
    }
    const auto& sample = formats.samples()[others + 1];
    const auto assembled = threemf::Read3mf(sample.bytes, {});
    Is(assembled, {0, 0, 50.8f, 25.4f, 0, 50.8f, 0, 25.4f, 50.8f, 127, 0, 50.8f, 127, 25.4f, 50.8f, 101.6f, 0, 50.8f}, {0, 1, 2, 3, 4, 5}, "production sample");
    Check(assembled.mesh.name == "pair" && !threemf::Looks3mf({}) && !threemf::LooksAmf({}), "production sample name");
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(formats.convert("threemf", "stl", sample.bytes, {}, limits).failure->code == "limit_exceeded", "model limit ignored");
    limits = {};
    limits.maximumSourceBytes = 8;
    Check(formats.convert("threemf", "stl", sample.bytes, {}, limits).failure->code == "source_limit", "source limit ignored");
    limits = {};
    limits.maximumOutputBytes = 50;
    Check(formats.convert("threemf", "amf", sample.bytes, {}, limits).failure->code == "output_limit", "output limit ignored");
    Exercise(formats);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(threemf::revision).c_str());
            return 0;
        }
    try {
        RoundTrips();
        ThreeMf();
        Packages();
        Xml();
        Amf();
        LimitBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("3MF and AMF checks passed: %u\n", checks);
    return 0;
}
