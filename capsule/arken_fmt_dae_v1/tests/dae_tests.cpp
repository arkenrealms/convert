#include "arken_fmt_dae_v1/dae.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
namespace dae = arken::fmt::dae;
namespace mesh = arken::fmt::mesh;
namespace registry = arken::file_conversion::v1::registry;
using Text = std::string;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::span<const std::byte> Bytes(std::string_view s) { return std::as_bytes(std::span(s)); }
mesh::ReadResult Read(const Text& s, const dae::Options& options = {}, const dae::Limits& limits = {}) { return dae::Read(Bytes(s), options, limits); }
Text Reported(const mesh::ReadResult& r, std::string_view name) {
    for (const auto& [key, value] : r.report)
        if (key == name) return value;
    return "";
}
mesh::ReadResult Good(const Text& s, const std::string& what, const dae::Options& options = {}) {
    auto r = Read(s, options);
    Check(bool(r), what + ": " + (r.failure ? r.failure->code + " " + r.failure->message : ""));
    Check(!mesh::Validate(r.mesh), what + ": invalid mesh");
    return r;
}
void Bad(const Text& s, std::string_view code, const std::string& what, const dae::Limits& limits = {}) {
    const auto r = Read(s, {}, limits);
    Check(!r && r.failure->code == code, what + ": expected " + Text(code) + ", got " + (r.failure ? r.failure->code + " " + r.failure->message : "success"));
    Check(r.mesh.positions.empty() && r.mesh.triangles.empty() && r.report.empty(), what + ": partial result");
}
void Positions(const mesh::ReadResult& r, const std::vector<float>& expected, const std::string& what) {
    bool same = r.mesh.positions.size() == expected.size();
    for (std::size_t i = 0; same && i < expected.size(); ++i) same = std::fabs(r.mesh.positions[i] - expected[i]) < 1e-6f;
    if (!same)
        for (const auto v : r.mesh.positions) std::fprintf(stderr, "%g ", static_cast<double>(v));
    Check(same, what + ": wrong positions");
}
Text Replace(Text s, const Text& from, const Text& to) {
    const auto at = s.find(from);
    Check(at != Text::npos, "test text not found: " + from);
    return s.replace(at, from.size(), to);
}

// --- Document builder ---

Text Source(const Text& id, const Text& values, const Text& params, const Text& accessor = "") {
    Text s = "<source id=\"" + id + "\"><float_array id=\"" + id + "-a\">" + values + "</float_array><technique_common><accessor source=\"#" + id + "-a\" "
           + (accessor.empty() ? "stride=\"" + std::to_string(params.size()) + "\"" : accessor) + ">";
    for (const char c : params) s += c == '_' ? Text("<param type=\"float\"/>") : Text("<param name=\"") + c + "\" type=\"float\"/>";
    return s + "</accessor></technique_common></source>";
}
const Text corners = Source("p", "0 0 0 1 0 0 0 1 0 1 1 0 2 0 0", "XYZ") + "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/></vertices>";
const Text vertexInput = "<input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/>";
Text Geometry(const Text& body, const Text& id = "g") { return "<geometry id=\"" + id + "\" name=\"Shape " + id + "\"><mesh>" + body + "</mesh></geometry>"; }
Text Document(const Text& geometries, const Text& nodes = "", const Text& asset = "", const Text& libraries = "") {
    Text s = "<?xml version=\"1.0\"?>\n<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\"><asset>" + asset + "</asset>"
           + "<library_geometries>" + geometries + "</library_geometries>" + libraries;
    if (!nodes.empty())
        s += "<library_visual_scenes><visual_scene id=\"s\" name=\"World\">" + nodes + "</visual_scene></library_visual_scenes>"
             "<scene><instance_visual_scene url=\"#s\"/></scene>";
    return s + "</COLLADA>";
}
const Text one = "<triangles count=\"1\">" + vertexInput + "<p>0 1 2</p></triangles>";
const Text simple = Geometry(corners + one);
const Text use = "<instance_geometry url=\"#g\"/>";
Text Placed(const Text& transforms) { return Document(simple, "<node id=\"n\">" + transforms + use + "</node>"); }

void Primitives() {
    using Indices = std::vector<std::uint32_t>;
    const auto shape = [](const Text& primitive) { return Document(Geometry(corners + primitive)); };
    auto r = Good(shape(one), "triangles");
    Positions(r, {0, 0, 0, 1, 0, 0, 0, 1, 0}, "triangles");
    Check(r.mesh.triangles == Indices{0, 1, 2} && r.mesh.normals.empty() && r.mesh.uvs.empty() && r.mesh.colors.empty(), "triangles");
    Check(r.mesh.name == "Shape g" && Reported(r, "unreferenced_positions_dropped") == "2" && Reported(r, "scene_used") == "false", "name and report");

    r = Good(shape("<triangles count=\"2\">" + vertexInput + "<p>0 1 2</p><p>2 1 3</p></triangles>"), "two index lists");
    Check(r.mesh.triangles == Indices{0, 1, 2, 2, 1, 3} && r.mesh.vertexCount() == 4 && Reported(r, "count_mismatches").empty(), "two index lists");

    r = Good(shape("<polylist count=\"3\">" + vertexInput + "<vcount>4 2 3</vcount><p>0 1 3 2 0 1 1 4 3</p></polylist>"), "polylist");
    Check(r.mesh.triangles == Indices{0, 1, 2, 0, 2, 3, 1, 4, 2} && Reported(r, "polygons_fan_triangulated") == "1"
              && Reported(r, "polygons_below_three_corners_dropped") == "1", "polylist");
    r = Good(shape("<polygons count=\"2\">" + vertexInput + "<p>0 1 3 2</p><p>1 4 3</p></polygons>"), "polygons");
    Check(r.mesh.triangles == Indices{0, 1, 2, 0, 2, 3, 1, 4, 2}, "polygons");
    r = Good(shape("<tristrips count=\"2\">" + vertexInput + "<p>0 1 2 3</p><p>0 1 1 4 3</p></tristrips>"), "strips");
    Check(r.mesh.triangles == Indices{0, 1, 2, 2, 1, 3, 1, 4, 3} && Reported(r, "degenerate_strip_triangles_dropped") == "2", "strips");
    r = Good(shape("<trifans count=\"1\">" + vertexInput + "<p>0 1 4 3 2</p></trifans>"), "fan");
    Check(r.mesh.triangles == Indices{0, 1, 2, 0, 2, 3, 0, 3, 4}, "fan");
    r = Good(shape(one + "<lines count=\"1\">" + vertexInput + "<p>0 1</p></lines><linestrips count=\"0\"/>" + "<polylist count=\"0\">" + vertexInput
                   + "<vcount/><p/></polylist>"), "lines");
    Check(Reported(r, "line_primitives_dropped") == "2" && r.mesh.triangleCount() == 1, "lines");
    Good(Replace(shape(one), "<mesh>", "<convex_mesh>").replace(Replace(shape(one), "<mesh>", "<convex_mesh>").find("</mesh>"), 7, "</convex_mesh>"), "convex mesh");
}

void Attributes() {
    // Every role with its own offset, two texture sets, an unknown input; a second primitive without attributes.
    const Text sources = corners + Source("n", "0 0 1 0 1 0", "XYZ") + Source("t0", "0.25 0.5 1 1", "ST") + Source("t1", "9 9", "UV")
        + Source("c", "1 0 0.5 0.2 0 2 0 1", "RGBA");
    const Text full = "<triangles count=\"1\">" + vertexInput + "<input semantic=\"NORMAL\" source=\"#n\" offset=\"1\"/><input semantic=\"TEXCOORD\" source=\"#t1\" offset=\"2\" set=\"1\"/>"
        "<input semantic=\"TEXCOORD\" source=\"#t0\" offset=\"3\" set=\"0\"/><input semantic=\"COLOR\" source=\"#c\" offset=\"1\"/><input semantic=\"TANGENT\" source=\"#n\" offset=\"1\"/>"
        "<p>0 0 0 0  1 0 0 1  2 1 0 0</p></triangles>";
    auto r = Good(Document(Geometry(sources + full)), "attributes");
    Check(r.mesh.normals == std::vector<float>{0, 0, 1, 0, 0, 1, 0, 1, 0}, "normals");
    Check(r.mesh.uvs == std::vector<float>{0.25f, 0.5f, 1, 1, 0.25f, 0.5f}, "texture coordinates");
    Check(r.mesh.colors == std::vector<std::uint8_t>{255, 0, 128, 51, 255, 0, 128, 51, 0, 255, 0, 255}, "colours");
    Check(Reported(r, "extra_attribute_sets_dropped") == "1" && Reported(r, "inputs_ignored") == "1" && Reported(r, "colors_clamped") == "1", "attribute report");

    r = Good(Document(Geometry(sources + full + "<triangles count=\"1\">" + vertexInput + "<p>1 3 2</p></triangles>")), "mixed primitives");
    Check(r.mesh.vertexCount() == 6 && Reported(r, "normals_computed") == "3" && Reported(r, "texture_coordinates_missing") == "3"
              && Reported(r, "colors_missing") == "3" && r.mesh.normals[9 + 2] == 1 && r.mesh.colors.back() == 255, "mixed primitives");

    // The same position with another normal is another vertex.
    r = Good(Document(Geometry(sources + "<triangles count=\"2\">" + vertexInput + "<input semantic=\"NORMAL\" source=\"#n\" offset=\"1\"/><p>0 0 1 0 2 0 2 0 1 1 3 0</p></triangles>")), "seam");
    Check(r.mesh.vertexCount() == 5 && r.mesh.triangles == std::vector<std::uint32_t>{0, 1, 2, 2, 3, 4}, "seam");

    // Attributes on the vertices element share the VERTEX offset.
    const Text shared = Source("p", "0 0 0 1 0 0 0 1 0", "XYZ") + Source("n", "0 0 1 0 0 1 0 0 1", "XYZ") + Source("t", "0 0 5 1 0 5 0 1 5", "STP")
        + "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/><input semantic=\"NORMAL\" source=\"#n\"/><input semantic=\"TEXCOORD\" source=\"#t\"/></vertices>" + one;
    r = Good(Document(Geometry(shared)), "vertex attributes");
    Check(r.mesh.normals.size() == 9 && r.mesh.uvs == std::vector<float>{0, 0, 1, 0, 0, 1}, "vertex attributes");

    // Accessors: offset, stride above the parameters, unnamed parameters, reordered names, no parameters, two dimensions.
    const auto source = [](const Text& s) { return Document(Geometry(s + "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/></vertices>" + one)); };
    const std::vector<float> triangle{0, 0, 0, 1, 0, 0, 0, 1, 0};
    Positions(Good(source(Source("p", "7 7 0 0 0 9 1 0 0 9 0 1 0", "XYZ", "offset=\"2\" stride=\"4\" count=\"3\"")), "stride"), triangle, "stride");
    Positions(Good(source(Source("p", "9 0 0 0 9 1 0 0 9 0 1 0", "_XYZ")), "unnamed parameter"), triangle, "unnamed parameter");
    Positions(Good(source(Source("p", "0 0 0 0 0 1 0 1 0", "ZYX")), "reordered"), triangle, "reordered");
    Positions(Good(source(Source("p", "0 0 0 1 0 0 0 1 0", "", "stride=\"3\"")), "no parameters"), triangle, "no parameters");
    Positions(Good(source(Source("p", "0 0 0 1 0 0 0 1 0", "ABC")), "unknown names"), triangle, "unknown names");
    auto flat = Good(source(Source("p", "0 0 1 0 0 1", "XY")), "flat");
    Positions(flat, triangle, "flat");
    Check(Reported(flat, "flat_positions") == "3", "flat report");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1 0", "XYZ", "stride=\"2\"")), "invalid_syntax", "short stride");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1 0", "XYZ", "stride=\"0\"")), "invalid_syntax", "zero stride");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1 0", "XYZ", "stride=\"-3\"")), "index_range", "negative stride");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1", "XYZ")), "index_range", "short array");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1 0", "XYZ", "stride=\"3\" count=\"2\"")), "index_range", "small accessor count");
    Bad(source(Source("p", "0 0 0 1 0 0 0 1 0", "XYZ", "stride=\"3\" offset=\"2147483647\"")), "index_range", "huge offset");

    // Numbers.
    auto commas = Good(source(Source("p", "0,0 0 0 1,0e0 0 0 -0,0 +1 0", "XYZ")), "decimal commas");
    Positions(commas, triangle, "decimal commas");
    Check(Reported(commas, "decimal_commas_read") == "3", "decimal comma report");
    Bad(source(Source("p", "0 0 0 1,0,0 0 0 0 1 0", "XYZ")), "invalid_syntax", "two commas");
    Bad(source(Source("p", "0 0 0 one 0 0 0 1 0", "XYZ")), "invalid_syntax", "word");
    Bad(source(Source("p", "0 0 0 INF 0 0 0 1 0", "XYZ")), "non_finite_coordinate", "infinite position");
    Bad(source(Source("p", "0 0 0 1e39 0 0 0 1 0", "XYZ")), "non_finite_coordinate", "position above float");
    Bad(source(Source("p", "0 0 0 1e999 0 0 0 1 0", "XYZ")), "non_finite_coordinate", "position above double");
    Bad(source(Source("p", "0 0 0 -1.#IND 0 0 0 1 0", "XYZ")), "non_finite_coordinate", "Microsoft NaN");
    Positions(Good(source(Source("p", "1e-999 0 0 1 0 0 0 1 0 NaN 0 0", "XYZ")), "unused NaN"), triangle, "unused NaN");
    r = Good(Document(Geometry(Replace(shared, "0 0 1 0 0 1 0 0 1", "0 0 NaN 0 0 1 0 0 1"))), "NaN normal");
    Check(Reported(r, "non_finite_attributes_replaced") == "1" && r.mesh.normals[2] == 0, "NaN normal");
}

void Scenes() {
    const auto place = [](const Text& transforms, const std::vector<float>& expected, const std::string& what) {
        auto r = Good(Placed(transforms), what);
        Positions(r, expected, what);
        return r;
    };
    place("<translate>1 2 3</translate>", {1, 2, 3, 2, 2, 3, 1, 3, 3}, "translate");
    place("<scale>2 3 4</scale>", {0, 0, 0, 2, 0, 0, 0, 3, 0}, "scale");
    const auto turned = place("<rotate>0 0 2 90</rotate>", {0, 0, 0, 0, 1, 0, -1, 0, 0}, "rotate");
    Check(turned.mesh.positions[3] == 0.0f, "quarter turns are exact");
    place("<rotate>0 0 1 -45</rotate>", {0, 0, 0, 0.70710678f, -0.70710678f, 0, 0.70710678f, 0.70710678f, 0}, "eighth turn");
    place("<rotate>0 0 0 90</rotate>", {0, 0, 0, 1, 0, 0, 0, 1, 0}, "rotation without axis");
    place("<translate>1 0 0</translate><scale>2 2 2</scale>", {1, 0, 0, 3, 0, 0, 1, 2, 0}, "translate then scale");
    place("<scale>2 2 2</scale><translate>1 0 0</translate>", {2, 0, 0, 4, 0, 0, 2, 2, 0}, "scale then translate");
    place("<matrix>1 0 0 5\n0 1 0 6\n0 0 1 7\n0 0 0 1</matrix>", {5, 6, 7, 6, 6, 7, 5, 7, 7}, "matrix");
    Check(Reported(place("<matrix>1 0 0 0 0 1 0 0 0 0 1 0 5 6 7 1</matrix>", {0, 0, 0, 1, 0, 0, 0, 1, 0}, "bottom row"), "matrix_bottom_rows_ignored") == "1", "bottom row");
    place("<lookat>0 0 0 0 0 -10 0 1 0</lookat>", {0, 0, 0, 1, 0, 0, 0, 1, 0}, "lookat along -z");
    place("<lookat>1 2 3 11 2 3 0 1 0</lookat>", {1, 2, 3, 1, 2, 4, 1, 3, 3}, "lookat along x");
    Check(Reported(place("<lookat>1 2 3 1 9 3 0 1 0</lookat>", {1, 2, 3, 2, 2, 3, 1, 3, 3}, "blind lookat"), "lookats_without_direction") == "1", "blind lookat");
    place("<skew>45 0 0 1 1 0 0</skew>", {0, 0, 0, 1, 0, 1, 0, 1, 0}, "skew");
    Bad(Placed("<translate>1 2</translate>"), "invalid_syntax", "short translate");
    Bad(Placed("<translate>1 2 3 4</translate>"), "invalid_syntax", "long translate");
    Bad(Placed("<matrix/>"), "invalid_syntax", "empty matrix");
    Bad(Placed("<scale>NaN 1 1</scale>"), "non_finite_coordinate", "NaN scale");
    Bad(Placed("<scale>1e300 1 1</scale><scale>1e300 1 1</scale>"), "non_finite_coordinate", "overflow");

    // A mirrored instance: front faces stay counter-clockwise, normals follow; non-uniform scale tilts normals.
    const Text lit = Geometry(corners + Source("n", "1 1 0", "XYZ") + "<triangles count=\"1\">" + vertexInput
        + "<input semantic=\"NORMAL\" source=\"#n\" offset=\"1\"/><p>0 0 1 0 2 0</p></triangles>");
    auto r = Good(Document(lit, "<node><scale>-1 2 1</scale>" + use + "</node>"), "mirror");
    Check(r.mesh.triangles == std::vector<std::uint32_t>{0, 2, 1} && Reported(r, "triangles_rewound") == "1", "mirror");
    Check(std::fabs(r.mesh.normals[0] + 0.89442719f) < 1e-6f && std::fabs(r.mesh.normals[1] - 0.44721360f) < 1e-6f && r.mesh.normals[2] == 0, "mirrored normal");

    // Hierarchy, instanced nodes, several scenes.
    const Text nodes = "<library_nodes><node id=\"leaf\"><translate>0 0 1</translate>" + use + "</node></library_nodes>";
    r = Good(Document(simple, "<node id=\"a\"><translate>10 0 0</translate><node><scale>2 2 2</scale><instance_node url=\"#leaf\"/></node><instance_node url=\"#leaf\"/></node>"
        "<node><instance_camera url=\"#c\"/></node>", "", nodes + "<library_cameras><camera/><camera/></library_cameras>"), "hierarchy");
    Positions(r, {10, 0, 2, 12, 0, 2, 10, 2, 2, 10, 0, 1, 11, 0, 1, 10, 1, 1}, "hierarchy");
    Check(Reported(r, "geometry_instances") == "2" && Reported(r, "geometries") == "1" && Reported(r, "cameras_ignored") == "2", "hierarchy report");
    Bad(Document(simple, "<node id=\"a\"><node><instance_node url=\"#a\"/></node></node>"), "cyclic_reference", "node cycle");
    Bad(Document(simple, "<node><instance_node url=\"#a\"/></node>", "", "<library_nodes><node id=\"a\"><instance_node url=\"#b\"/></node><node id=\"b\"><instance_node url=\"#a\"/></node></library_nodes>"),
        "cyclic_reference", "mutual node cycle");
    Bad(Document(simple, "<node><instance_node url=\"#zzz\"/></node>"), "broken_reference", "missing node");
    Bad(Document(simple, "<node><instance_geometry url=\"#zzz\"/></node>"), "broken_reference", "missing geometry");
    Bad(Document(simple, "<node><instance_geometry/></node>"), "broken_reference", "no url");
    r = Good(Document(simple, "<node>" + use + "<instance_geometry url=\"other.dae#x\"/></node>"), "other file");
    Check(Reported(r, "external_references_ignored") == "1", "other file");
    Bad(Document("", "<node><instance_geometry url=\"other.dae#x\"/></node>"), "unsupported_variant", "only other files");
    Good(Document(simple, "<node><instance_geometry url=\"g\"/></node>"), "url without hash");
    Good(Document(Geometry(corners + one, "a b"), "<node><instance_geometry url=\"#a%20b\"/></node>"), "escaped url");
    Text two = Document(simple + Geometry(corners + one + one, "h"), "<node>" + use + "</node>");
    two = Replace(two, "<library_visual_scenes>", "<library_visual_scenes><visual_scene id=\"other\"><node><instance_geometry url=\"#h\"/></node></visual_scene>");
    r = Good(two, "selected scene");
    Check(r.mesh.triangleCount() == 1 && Reported(r, "visual_scenes_ignored") == "1" && Reported(r, "geometries_not_instanced") == "1", "selected scene");
    r = Good(Replace(Document(simple, "<node>" + use + "</node>", "", "<library_formulas><formula/></library_formulas>"), "</visual_scene>", "</visual_scene><visual_scene/><visual_scene/>"), "scenes without id");
    Check(Reported(r, "visual_scenes_ignored") == "2" && Reported(r, "formulas_ignored") == "1", "scenes without id");
    Check(Good(Replace(two, "<scene><instance_visual_scene url=\"#s\"/></scene>", ""), "first scene").mesh.triangleCount() == 2, "first scene");
    Bad(Replace(two, "url=\"#s\"", "url=\"#none\""), "broken_reference", "missing scene");

    // Exponential instancing stops at the step limit.
    Text bomb = "<library_nodes>";
    for (int i = 0; i < 40; ++i)
        bomb += "<node id=\"b" + std::to_string(i) + "\"><instance_node url=\"#b" + std::to_string(i + 1) + "\"/><instance_node url=\"#b" + std::to_string(i + 1) + "\"/></node>";
    bomb += "<node id=\"b40\"/></library_nodes>";
    Bad(Document(simple, "<node><instance_node url=\"#b0\"/></node>", "", bomb), "limit_exceeded", "instance bomb");
}

void Controllers() {
    const Text skin = "<library_controllers><controller id=\"k\"><skin source=\"#m\"><bind_shape_matrix>1 0 0 0 0 1 0 0 0 0 1 9 0 0 0 1</bind_shape_matrix></skin></controller>"
        "<controller id=\"m\"><morph source=\"#g\"/></controller></library_controllers>";
    const Text node = "<node><translate>1 0 0</translate><instance_controller url=\"#k\"/></node>";
    const auto r = Good(Document(simple, node, "", skin), "skin of a morph");
    Positions(r, {1, 0, 9, 2, 0, 9, 1, 1, 9}, "skin of a morph");
    Check(Reported(r, "controllers_in_bind_pose") == "1" && Reported(r, "skins_reduced") == "1" && Reported(r, "morphs_reduced") == "1", "controller report");
    Bad(Document(simple, node, "", Replace(skin, "source=\"#g\"", "source=\"#k\"")), "cyclic_reference", "controller cycle");
    Bad(Document(simple, node, "", Replace(skin, "source=\"#g\"", "source=\"#x\"")), "broken_reference", "missing skin geometry");
    Bad(Document(simple, node, "", Replace(skin, "<morph source=\"#g\"/>", "")), "unsupported_variant", "empty controller");
}

void Assets() {
    const Text node = "<node>" + use + "</node>";
    const auto asset = [](const Text& up) { return "<unit name=\"inch\" meter=\"0.0254\"/><up_axis> " + up + "\n</up_axis>"; };
    const Text tall = Geometry(Source("p", "1 2 3 0 0 0 0 1 0", "XYZ") + "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/></vertices>" + one);
    auto r = Good(Document(tall, node, asset("Z_UP")), "z up");
    Positions(r, {1, 3, -2, 0, 0, 0, 0, 0, -1}, "z up");
    Check(Reported(r, "up_axis") == "Z_UP" && Reported(r, "up_axis_converted") == "true" && Reported(r, "unit_meter") == "0.0254" && Reported(r, "unit_name") == "inch", "asset report");
    Check(!std::signbit(r.mesh.positions[3 + 2]), "negative zero");
    Positions(Good(Document(tall, node, asset("X_UP")), "x up"), {-2, 1, 3, 0, 0, 0, -1, 0, 0}, "x up");
    Positions(Good(Document(tall, node, asset("Y_UP")), "y up"), {1, 2, 3, 0, 0, 0, 0, 1, 0}, "y up");
    dae::Options keep;
    keep.convertUpAxis = false;
    r = Good(Document(tall, node, asset("Z_UP")), "kept axis", keep);
    Positions(r, {1, 2, 3, 0, 0, 0, 0, 1, 0}, "kept axis");
    Check(Reported(r, "up_axis_converted") == "false", "kept axis");
    Positions(Good(Document(tall, "", asset("Z_UP")), "z up without scene"), {1, 3, -2, 0, 0, 0, 0, 0, -1}, "z up without scene");
    r = Good(Document(tall, node, "<unit meter=\"zero\"/><up_axis>UP</up_axis>"), "odd asset");
    Check(Reported(r, "asset_values_ignored") == "2" && Reported(r, "unit_meter") == "1", "odd asset");

    // The asset counts wherever it stands: behind the libraries, and behind the children of a node.
    const Text empty = "<asset></asset>", inches = "<asset>" + asset("Z_UP") + "</asset>";
    r = Good(Replace(Replace(Document(tall, node), empty, ""), "</COLLADA>", inches + "</COLLADA>"), "late asset");
    Positions(r, {1, 3, -2, 0, 0, 0, 0, 0, -1}, "late asset");
    Check(Reported(r, "up_axis") == "Z_UP" && Reported(r, "nested_assets_applied").empty(), "late asset");
    r = Good(Document(tall, "<node><node>" + use + "</node><asset><up_axis>Z_UP</up_axis></asset></node>"), "late node asset");
    Positions(r, {1, 3, -2, 0, 0, 0, 0, 0, -1}, "late node asset");

    // Assets below the root, as in the conformance test suite: they cover what is instanced inside.
    const Text local = "<asset><unit meter=\"0.254\"/><up_axis>Z_UP</up_axis></asset>";
    const std::vector<float> scaled{10, 30, -20, 0, 0, 0, 0, 0, -10};
    r = Good(Document(Replace(tall, "<mesh>", local + "<mesh>"), node, asset("Y_UP")), "geometry asset");
    Positions(r, scaled, "geometry asset");
    Check(Reported(r, "nested_assets_applied") == "1", "geometry asset");
    Positions(Good(Document(tall, "<node>" + local + use + "</node>", asset("Y_UP")), "node asset"), scaled, "node asset");
    Positions(Good(Document(tall, local + node, asset("Y_UP")), "scene asset"), scaled, "scene asset");
    Positions(Good(Document(Replace(tall, "<mesh>", local + "<mesh>"), local + node, asset("X_UP")), "same asset twice"), scaled, "same asset twice");
}

void Xml() {
    const Text good = Placed("");
    const auto base = Good(good, "plain");
    const auto same = [&](const Text& s, const std::string& what) {
        const auto r = Good(s, what);
        Check(r.mesh.positions == base.mesh.positions && r.mesh.triangles == base.mesh.triangles, what);
        return r;
    };
    same("\xef\xbb\xbf" + good, "byte order mark");
    for (const bool big : {false, true})
        for (const bool mark : {false, true}) {
            Text wide;
            const auto put = [&](unsigned unit) {
                const char high = static_cast<char>(unit >> 8), low = static_cast<char>(unit & 0xff);
                wide += big ? high : low;
                wide += big ? low : high;
            };
            if (mark) put(0xfeff);
            const auto text = Replace(good, "Shape g", "Shape @");
            for (const char c : text) {
                if (c != '@') { put(static_cast<unsigned char>(c)); continue; }
                put(0xd83d);
                put(0xde00);
            }
            Check(same(wide, "UTF-16").mesh.name == "Shape \xf0\x9f\x98\x80", "UTF-16 name");
            Check(dae::Sniff(Bytes(wide)), "UTF-16 sniff");
            Bad(wide.substr(0, wide.size() - 1), "truncated", "odd UTF-16");
        }
    const auto latin = Replace(Replace(good, "\"1.0\"", "\"1.0\" encoding=\"ISO-8859-1\""), "Shape g", "Sh\xe4pe g");
    Check(same(latin, "ISO-8859-1").mesh.name == "Sh\xc3\xa4pe g", "ISO-8859-1 name");
    Bad(Replace(latin, "ISO-8859-1", "Shift_JIS"), "unsupported_variant", "other encoding");
    Check(same(Replace(good, "Shape g", "Sh\xe4pe g"), "invalid UTF-8").mesh.name == "Sh?pe g", "invalid UTF-8 name");
    Check(same(Replace(good, "Shape g", "A&amp;B &#x41;&#66;&lt;"), "references").mesh.name == "A&B AB<", "references");
    same(Replace(good, "<p>0 1 2</p>", "<p><!-- a > b -->0 <![CDATA[1]]><!-- --> <?pi ?>&#50;</p>"), "mixed text");
    same(Replace(good, "<p>0 1 2</p>", "<p\n>\t0\r\n1 2 </p\n>"), "white space");
    Text prefixed;
    for (std::size_t i = 0; i < good.size(); ++i) {
        prefixed += good[i];
        if (good[i] == '<' && good[i + 1] != '?' && good[i + 1] != '/') prefixed += "c:";
        if (good[i] == '/' && good[i - 1] == '<') prefixed += "c:";
    }
    same(Replace(prefixed, "xmlns=", "xmlns:c="), "namespace prefix");
    Check(dae::Sniff(Bytes(prefixed)) && dae::Sniff(Bytes(good)) && !dae::Sniff(Bytes("<svg>COLLADA</svg>")) && !dae::Sniff({}), "sniff");
    same(good + "\n<!-- end -->\n", "trailing comment");
    same(Replace(good, "<library_geometries>", "<extra><library_geometries><geometry id=\"g\"><spline/></geometry></library_geometries></extra><library_geometries>"), "extra is foreign");

    Bad("", "truncated", "empty");
    Bad("solid x", "wrong_magic", "not XML");
    Bad("<svg/>", "wrong_magic", "other root");
    Bad(Text("PK\3\4aaaa"), "unsupported_variant", "zae");
    Bad(Replace(good, "1.4.1", "1.3.1"), "unsupported_variant", "old version");
    same(Replace(good, " version=\"1.4.1\"", ""), "no version");
    Bad(Replace(good, "<COLLADA", "<!DOCTYPE COLLADA [<!ENTITY a \"b\">]><COLLADA"), "unsupported_variant", "document type");
    Bad(Replace(good, "Shape g", "&a;"), "invalid_syntax", "unknown entity");
    Bad(Replace(good, "Shape g", "&#0;"), "invalid_syntax", "NUL reference");
    Bad(Replace(good, "Shape g", "&#xD800;"), "invalid_syntax", "surrogate reference");
    Bad(Replace(good, "Shape g", "a & b"), "invalid_syntax", "bare ampersand");
    Bad(Replace(good, "</p>", "</q>"), "invalid_syntax", "wrong end tag");
    Bad(good + "<a/>", "invalid_syntax", "second root");
    Bad(good + "text", "invalid_syntax", "trailing text");
    Bad(good + "</COLLADA>", "invalid_syntax", "extra end tag");
    Bad(Replace(good, "count=\"1\"", "count=\"1\" count=\"1\""), "invalid_syntax", "repeated attribute");
    Bad(Replace(good, "count=\"1\"", "count=1"), "invalid_syntax", "unquoted attribute");
    Bad(Replace(good, "count=\"1\"", "count"), "invalid_syntax", "attribute without value");
    Bad(Replace(good, "0 1 2</p>", Text("0 1 \0 2</p>", 11)), "invalid_syntax", "NUL");
}

void Rejections() {
    const auto shape = [](const Text& primitive) { return Document(Geometry(corners + primitive)); };
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<p>0 1 5</p></triangles>"), "index_range", "index above range");
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<p>0 1 -1</p></triangles>"), "index_range", "negative index");
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<p>0 1 99999999999999999999</p></triangles>"), "index_range", "huge index");
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<p>0 1 2.5</p></triangles>"), "invalid_syntax", "fractional index");
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<p>0 1</p></triangles>"), "size_mismatch", "two corners");
    Bad(shape("<triangles count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"1\"/><p>0 0 0 1 0</p></triangles>"), "size_mismatch", "half a tuple");
    Bad(shape("<polylist count=\"1\">" + vertexInput + "<vcount>4</vcount><p>0 1 2</p></polylist>"), "size_mismatch", "short polylist");
    Bad(shape("<polylist count=\"1\">" + vertexInput + "<vcount>3</vcount><p>0 1 2 3</p></polylist>"), "size_mismatch", "long polylist");
    Bad(shape("<polylist count=\"1\">" + vertexInput + "<vcount>3</vcount></polylist>"), "size_mismatch", "polylist without indices");
    Bad(shape("<polylist count=\"1\">" + vertexInput + "<vcount>-3</vcount><p>0 1 2</p></polylist>"), "invalid_syntax", "negative vcount");
    Bad(shape("<polygons count=\"1\">" + vertexInput + "<ph><p>0 1 4 2</p><h>0 1 3</h></ph></polygons>"), "unsupported_variant", "holes");
    Bad(shape("<triangles count=\"1\"><input semantic=\"NORMAL\" source=\"#p\" offset=\"0\"/><p>0 1 2</p></triangles>"), "unsupported_variant", "no positions");
    Bad(shape("<triangles count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"256\"/><p>0 1 2</p></triangles>"), "limit_exceeded", "huge input offset");
    Bad(shape("<triangles count=\"1\">" + vertexInput + "<input semantic=\"NORMAL\" source=\"#zz\" offset=\"0\"/><p>0 1 2</p></triangles>"), "broken_reference", "missing source");
    Bad(shape(""), "no_triangles", "vertices only");
    Bad(shape("<lines count=\"1\">" + vertexInput + "<p>0 1</p></lines>"), "no_triangles", "lines only");
    Bad(Document(""), "no_triangles", "nothing");
    Bad(Document("<geometry id=\"g\"><spline/></geometry>"), "unsupported_variant", "spline");
    Bad(Document("<geometry id=\"g\"><brep/></geometry>"), "unsupported_variant", "boundary representation");
    Bad(Document("<geometry id=\"g\"><convex_mesh convex_hull_of=\"#x\"/></geometry>"), "unsupported_variant", "convex hull");
    Bad(Document(Geometry(one)), "broken_reference", "no vertices");
    Check(Reported(Good(Document(Geometry(Replace(corners, "id=\"v\"", "id=\"w\"") + one)), "renamed vertices"), "vertices_references_repaired") == "1", "renamed vertices");
    Check(Reported(Good(shape(Replace(one, "count=\"1\"", "count=\"9\"")), "wrong count"), "count_mismatches") == "1", "wrong count");
}

// Many elements that refer to one expensive element must not multiply the work.
void SharedWork() {
    const auto many = [](const Text& s, std::size_t n) {
        Text all;
        for (std::size_t i = 0; i < n; ++i) all += s;
        return all;
    };
    const Text junk = Replace(corners, "<vertices id=\"v\">", "<vertices id=\"v\">" + many("<a/>", 50'000));
    Good(Document(Geometry(junk + many(one, 50))), "a few primitives");
    Bad(Document(Geometry(junk + many(one, 3'000))), "limit_exceeded", "crowded vertices");
    const Text huge(1'000'000, 'q');
    const Text named = Replace(Replace(corners, "id=\"p\"", "id=\"" + huge + "\""), "#p\"/>", "#" + huge + "\"/>");
    Good(Document(Geometry(named + many(one, 50))), "long name");
    Bad(Document(Geometry(named + many(one, 1'000))), "limit_exceeded", "long name read for every primitive");
    const Text wide = Geometry(Source("p", "0 0 0", "XYZ").insert(Source("p", "0 0 0", "XYZ").find("</accessor>"), many("<param/>", 50'000)), "w");
    const Text wider = Replace(wide, "stride=\"3\"", "stride=\"50003\"");
    const Text reader = "<geometry><mesh><vertices id=\"v\"><input semantic=\"POSITION\" source=\"#p\"/></vertices><triangles>" + vertexInput + "<p>0 0 0</p></triangles></mesh></geometry>";
    Good(Document(wider + many(reader, 10)), "shared accessor");
    Bad(Document(wider + many(reader, 2'000)), "limit_exceeded", "crowded accessor read for every geometry");
}

void LimitChecks(const Text& text) {
    const auto full = Good(text, "limits");
    const auto at = [&](auto member, std::uint64_t enough, const std::string& what) {
        dae::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(enough);
        const auto r = Read(text, {}, limits);
        Check(bool(r) && r.mesh.positions == full.mesh.positions, what + " at the limit: " + (r.failure ? r.failure->message : ""));
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(enough - 1);
        Bad(text, what == "source" ? "source_limit" : "limit_exceeded", what + " below the limit", limits);
    };
    at(&dae::Limits::maximumSourceBytes, text.size(), "source");
    at(&dae::Limits::maximumVertices, full.mesh.vertexCount(), "vertices");
    at(&dae::Limits::maximumTriangles, full.mesh.triangleCount(), "triangles");
    std::uint64_t elements = 0;
    for (std::size_t i = 0; i + 1 < text.size(); ++i) elements += text[i] == '<' && text[i + 1] != '/' && text[i + 1] != '?' ? 1u : 0u;
    at(&dae::Limits::maximumElements, elements, "elements");
    at(&dae::Limits::maximumFloats, 60, "floats");      // arrays 12 + 3 + 8 + 6, components 12 + 3 + 8 + 2 x 4
    at(&dae::Limits::maximumSceneSteps, 7, "steps");    // children of the scene and of its nodes
    at(&dae::Limits::maximumSceneDepth, 3, "scene depth");
    at(&dae::Limits::maximumDepth, 8, "XML depth");
}

void Sweeps(const Text& text) {
    const auto end = text.rfind("</COLLADA>") + 10;
    for (std::size_t cut = 0; cut < end; ++cut) {
        const auto r = Read(text.substr(0, cut));
        Check(!r && r.mesh.positions.empty(), "prefix accepted");
        if (cut > 1 && r.failure->code != "truncated") Check(r.failure->code == "wrong_magic", "prefix of " + std::to_string(cut) + ": " + r.failure->code);
    }
    std::uint32_t seed = 20261222;
    const auto next = [&] { return seed = seed * 1664525u + 1013904223u, seed >> 8; };
    static constexpr std::string_view pieces[] = {"<", ">", "/", "\"", "&", "#", "-", "9", "0", " ", ".", "e", "<p>", "</p>", "<!--", "]]>", "1e308", "NaN", "\xff", "=", "id", "s"};
    unsigned accepted = 0;
    for (int round = 0; round < 12000; ++round) {
        auto bad = text;
        for (auto edits = 1 + next() % 4; edits > 0; --edits) {
            const auto at = next() % bad.size();
            switch (next() % 4) {
            case 0: bad[at] = static_cast<char>(next() & 0xff); break;
            case 1: bad.erase(at, 1 + next() % 12); break;
            case 2: bad.insert(at, pieces[next() % std::size(pieces)]); break;
            default: bad.insert(at, bad.substr(next() % bad.size(), next() % 60)); break;
            }
        }
        const auto r = Read(bad);
        Check(r ? !mesh::Validate(r.mesh) : !r.failure->code.empty() && r.mesh.positions.empty(), "mutation");
        accepted += r ? 1u : 0u;
    }
    Check(accepted > 0, "no mutation was accepted");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_mesh_register(formats);
    arken_fmt_dae_register(formats);
    Check(formats.format("dae") && formats.formatForFileName("Model.DAE") == formats.format("dae"), "format lookup");
    Check(formats.format("dae")->mediaType == "model/vnd.collada+xml" && formats.format("dae")->family == "model" && !formats.canConvert("stl", "dae"), "format entry");
    unsigned samples = 0;
    for (const auto& sample : formats.samples()) {
        if (sample.format != "dae") continue;
        ++samples;
        Check(formats.format("dae")->sniff(sample.bytes), "sniff rejected a sample");
        for (const auto* target : {"stl", "obj", "ply", "off"}) {
            const auto a = formats.convert("dae", target, sample.bytes), b = formats.convert("dae", target, sample.bytes);
            Check(bool(a) && !a.bytes.empty() && a.bytes == b.bytes && a.report == b.report, std::string("sample to ") + target);
        }
        const Text text(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size());
        Sweeps(text);
        if (sample.name != "polylist-scene") continue;
        const auto r = Good(text, "sample");
        Positions(r, {2, 0, 0, 2, 0, -1, 1, 0, -1, 1, 0, 0, 2, 0, 0, 2, 0, 1, 1, 0, 1, 1, 0, 0}, "sample");
        Check(r.mesh.normals == std::vector<float>{0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0}, "sample normals");
        Check(r.mesh.triangles == std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6}, "sample triangles");
        LimitChecks(text);
        registry::Options options;
        options.set("convert_up_axis", "false");
        Check(formats.convert("dae", "ply", sample.bytes, options).bytes != formats.convert("dae", "ply", sample.bytes).bytes, "option ignored");
        options.set("convert_up_axis", "yes");
        Check(formats.convert("dae", "ply", sample.bytes, options).failure->code == "invalid_options", "bad option value");
        options = {};
        options.set("unit", "meter");
        Check(formats.convert("dae", "ply", sample.bytes, options).failure->code == "invalid_options", "unknown option");
        registry::Limits limits;
        limits.maximumModelBytes = 400;
        Check(formats.convert("dae", "ply", sample.bytes, {}, limits).failure->code == "limit_exceeded", "model limit ignored");
    }
    Check(samples == 2, "samples");
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(dae::revision).c_str());
            return 0;
        }
    try {
        Primitives();
        Attributes();
        Scenes();
        Controllers();
        Assets();
        Xml();
        Rejections();
        SharedWork();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("COLLADA checks passed: %u\n", checks);
    return 0;
}
