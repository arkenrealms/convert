#include "common.hpp"

// Wavefront OBJ: polygonal subset. v (with colours), vt, vn and f define the mesh; everything else
// is recognized, ignored and counted.
namespace arken::fmt::mesh {
namespace {
using namespace detail;
struct Ignored {
    std::uint64_t objects = 0, groups = 0, smoothing = 0, materials = 0, lines = 0, points = 0, freeform = 0, display = 0, unknown = 0;
};
void CountIgnored(std::string_view keyword, Ignored& ignored) {
    const auto in = [&](std::initializer_list<std::string_view> names) {
        return std::find(names.begin(), names.end(), keyword) != names.end();
    };
    if (keyword == "g") ++ignored.groups;
    else if (keyword == "s") ++ignored.smoothing;
    else if (in({"usemtl", "mtllib", "usemap", "maplib"})) ++ignored.materials;
    else if (keyword == "l") ++ignored.lines;
    else if (keyword == "p") ++ignored.points;
    else if (in({"vp", "cstype", "deg", "bmat", "step", "curv", "curv2", "surf", "parm", "trim", "hole", "scrv", "sp", "end",
                 "con", "bzp", "bsp", "cdc", "cdp", "res"})) ++ignored.freeform;
    else if (in({"mg", "bevel", "c_interp", "d_interp", "lod", "shadow_obj", "trace_obj", "ctech", "stech"})) ++ignored.display;
    else ++ignored.unknown;
}
// One of "a", "a/b", "a//c", "a/b/c"; a trailing slash means an absent index.
// Relative indices are resolved against the records read so far. false: malformed or zero.
bool ParseCorner(std::string_view token, const std::uint64_t (&counts)[3], Corner& corner, bool& inRange) {
    std::uint32_t* const targets[3] = {&corner.v, &corner.t, &corner.n};
    for (std::size_t part = 0;; ++part) {
        if (part == 3) return false;
        const auto slash = token.find('/');
        const auto text = token.substr(0, slash);
        if (text.empty()) {
            if (part == 0) return false;
        } else {
            std::int64_t index = 0;
            if (!ParseInteger(text, index) || index == 0) return false;
            // counts and valid indices are far below 2^32, so nothing here can overflow.
            if (index < 0) index = index < -std::int64_t{absent} ? -1 : static_cast<std::int64_t>(counts[part]) + index;
            else --index;
            if (index < 0 || index >= std::int64_t{absent}) {
                inRange = false;
                index = 0;
            }
            *targets[part] = static_cast<std::uint32_t>(index);
        }
        if (slash == std::string_view::npos) return true;
        token.remove_prefix(slash + 1);
    }
}
std::uint64_t Unused(const std::vector<Corner>& corners, std::uint32_t Corner::*member, std::size_t count) {
    std::vector<bool> used(count);
    for (const auto& corner : corners)
        if (corner.*member != absent) used[corner.*member] = true;
    return static_cast<std::uint64_t>(std::count(used.begin(), used.end(), false));
}
// Area-weighted smooth normal at every source vertex, for corners that name none.
std::vector<float> SmoothNormals(const std::vector<float>& positions, const std::vector<Corner>& corners,
                                 const std::vector<std::uint32_t>& triangles) {
    std::vector<double> sums(positions.size());
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        double p[3][3];
        for (std::size_t c = 0; c < 3; ++c)
            for (std::size_t k = 0; k < 3; ++k) p[c][k] = positions[std::size_t{corners[triangles[i + c]].v} * 3 + k];
        for (std::size_t k = 0; k < 3; ++k) {
            const std::size_t a = (k + 1) % 3, b = (k + 2) % 3;
            const double n = (p[1][a] - p[0][a]) * (p[2][b] - p[0][b]) - (p[1][b] - p[0][b]) * (p[2][a] - p[0][a]);
            for (std::size_t c = 0; c < 3; ++c) sums[std::size_t{corners[triangles[i + c]].v} * 3 + k] += n;
        }
    }
    std::vector<float> normals(positions.size());
    for (std::size_t i = 0; i < sums.size(); i += 3) {
        const double length = std::sqrt(sums[i] * sums[i] + sums[i + 1] * sums[i + 1] + sums[i + 2] * sums[i + 2]);
        if (!(length > 0) || !std::isfinite(length)) continue;
        for (std::size_t k = 0; k < 3; ++k) normals[i + k] = static_cast<float>(sums[i + k] / length);
    }
    return normals;
}
} // namespace

ReadResult ReadObj(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return ReadFailure("source_limit", "The OBJ file is larger than this conversion admits.");
    if (const auto text = TextOf(source); text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff"))
        return ReadFailure("unsupported_variant", "The OBJ file is UTF-16 text; only UTF-8 and ASCII are supported.");
    const auto tooMany = [] { return ReadFailure("limit_exceeded", "The OBJ file has more vertices or triangles than this conversion admits."); };
    const auto invalid = [](const char* what) { return ReadFailure("invalid_syntax", std::string("The OBJ file has a malformed ") + what + " statement."); };
    ReadResult result;
    auto& mesh = result.mesh;
    std::vector<float> positions, texture, normals, colors;
    std::vector<Corner> corners;
    std::vector<std::uint32_t> triangles; // corner numbers
    Ignored ignored;
    std::uint64_t polygons = 0, smallFaces = 0, replaced = 0, weights = 0, depths = 0, colored = 0, paint = 0;
    bool inRange = true;

    Scanner scan(TextOf(source), true, true);
    do {
        std::string_view keyword, token;
        const auto lineStart = scan.position();
        if (!scan.token(keyword)) {
            // ZBrush stores vertex colours in comments; they are not read, but they are counted.
            paint += TextOf(source).substr(lineStart).starts_with("#MRGB");
            continue;
        }
        // Reads up to `capacity` numbers; -1 when one is malformed or there are more.
        const auto numbers = [&](float* out, int capacity) {
            int count = 0;
            while (scan.token(token)) {
                if (count == capacity || !ParseFloat(token, out[count])) return -1;
                ++count;
            }
            return count;
        };
        float f[7];
        if (keyword == "v") {
            const int count = numbers(f, 7);
            if (count != 3 && count != 4 && count != 6 && count != 7) return invalid("v");
            if (positions.size() / 3 >= limits.maximumVertices) return tooMany();
            for (int k = 0; k < 3; ++k)
                if (!std::isfinite(f[k])) return ReadFailure("non_finite_coordinate", "The OBJ file has a vertex coordinate that is not a finite number.");
            positions.insert(positions.end(), f, f + 3);
            weights += count == 4 && f[3] != 1.0f; // w only matters to rational curves
            if (count >= 6) {
                colors.resize((positions.size() / 3 - 1) * 4, absentColor);
                for (int k = 3; k < 6; ++k) colors.push_back(std::isfinite(f[k]) ? f[k] : std::numeric_limits<float>::quiet_NaN());
                colors.push_back(count == 6 ? absentColor : std::isfinite(f[6]) ? f[6] : std::numeric_limits<float>::quiet_NaN());
                ++colored;
            }
        } else if (keyword == "vt") {
            const int count = numbers(f, 3);
            if (count < 1) return invalid("vt");
            if (texture.size() / 2 >= limits.maximumVertices) return tooMany();
            texture.push_back(Attribute(f[0], replaced));
            texture.push_back(count > 1 ? Attribute(f[1], replaced) : 0.0f);
            depths += count == 3 && f[2] != 0.0f;
        } else if (keyword == "vn") {
            if (numbers(f, 3) != 3) return invalid("vn");
            if (normals.size() / 3 >= limits.maximumVertices) return tooMany();
            for (int k = 0; k < 3; ++k) normals.push_back(Attribute(f[k], replaced));
        } else if (keyword == "f" || keyword == "fo") {
            const std::uint64_t counts[3] = {positions.size() / 3, texture.size() / 2, normals.size() / 3};
            const std::size_t first = corners.size();
            while (scan.token(token)) {
                Corner corner;
                if (!ParseCorner(token, counts, corner, inRange)) return invalid("f");
                corners.push_back(corner);
                const std::size_t size = corners.size() - first;
                if (size < 3) continue;
                if (triangles.size() / 3 >= limits.maximumTriangles) return tooMany();
                for (const auto at : {first, first + size - 2, first + size - 1}) triangles.push_back(static_cast<std::uint32_t>(at));
            }
            const std::size_t size = corners.size() - first;
            polygons += size > 3;
            if (size < 3) {
                corners.resize(first);
                ++smallFaces;
            }
        } else if (keyword == "o") {
            if (++ignored.objects == 1) mesh.name = CleanName(scan.restOfLine());
        } else {
            CountIgnored(keyword, ignored);
            while (scan.token(token)) {} // follows continuations
        }
    } while (scan.nextLine());

    const std::size_t vertices = positions.size() / 3;
    if (vertices == 0) return ReadFailure("empty_mesh", "The OBJ file has no vertices.");
    // Exporters that skip a record kind may still number it: with no vt (or vn) in the whole file
    // those references carry nothing. Any other dangling reference is an error.
    std::uint64_t noTextureRecord = 0, noNormalRecord = 0;
    bool anyTexture = false, anyNormal = false;
    for (auto& corner : corners) {
        if (texture.empty() && corner.t != absent) { corner.t = absent; ++noTextureRecord; }
        if (normals.empty() && corner.n != absent) { corner.n = absent; ++noNormalRecord; }
        inRange = inRange && corner.v < vertices && (corner.t == absent || corner.t < texture.size() / 2)
               && (corner.n == absent || corner.n < normals.size() / 3);
        anyTexture = anyTexture || corner.t != absent;
        anyNormal = anyNormal || corner.n != absent;
    }
    if (!inRange) return ReadFailure("index_range", "An OBJ face refers to a vertex, texture coordinate or normal that does not exist.");

    auto& report = result.report;
    std::vector<std::uint8_t> bytes;
    if (colored) {
        colors.resize(vertices * 4, absentColor);
        const bool automatic[4] = {true, true, true, true};
        if (FinishColors(colors, automatic, bytes, replaced)) report.emplace_back("color_scale", "255");
        AddCount(report, "vertices_without_color", vertices - colored); // white
        colors = {};
    }
    if (!anyTexture && !anyNormal) {
        // Plain indices (or a point cloud): vertices stay exactly as listed.
        for (auto& index : triangles) index = corners[index].v;
        mesh.colors = std::move(bytes);
        // Scanner point clouds list one vn (and vt) per v without any face.
        const bool cloud = triangles.empty();
        if (cloud && normals.size() == positions.size()) mesh.normals = std::move(normals);
        else AddCount(report, "unused_normals_dropped", normals.size() / 3);
        if (cloud && texture.size() / 2 == vertices) mesh.uvs = std::move(texture);
        else AddCount(report, "unused_texture_coordinates_dropped", texture.size() / 2);
        if (!mesh.normals.empty() || !mesh.uvs.empty()) report.emplace_back("attributes_paired_by_order", "true");
        mesh.positions = std::move(positions);
        mesh.triangles = std::move(triangles);
    } else {
        AddCount(report, "unused_vertices_dropped", Unused(corners, &Corner::v, vertices));
        AddCount(report, "unused_texture_coordinates_dropped", Unused(corners, &Corner::t, texture.size() / 2));
        AddCount(report, "unused_normals_dropped", Unused(corners, &Corner::n, normals.size() / 3));
        std::vector<std::uint32_t> indices;
        const auto distinct = Unify(corners, indices);
        if (distinct.size() > limits.maximumVertices) return tooMany();
        std::vector<float> smooth;
        if (anyNormal && std::any_of(distinct.begin(), distinct.end(), [](const Corner& c) { return c.n == absent; }))
            smooth = SmoothNormals(positions, corners, triangles);
        std::uint64_t noTexture = 0, noNormal = 0;
        mesh.positions.reserve(distinct.size() * 3);
        for (const auto& corner : distinct) {
            const auto* p = positions.data() + std::size_t{corner.v} * 3;
            mesh.positions.insert(mesh.positions.end(), p, p + 3);
            if (!bytes.empty()) {
                const auto* c = bytes.data() + std::size_t{corner.v} * 4;
                mesh.colors.insert(mesh.colors.end(), c, c + 4);
            }
            if (anyTexture) {
                const bool present = corner.t != absent;
                noTexture += !present;
                for (std::size_t k = 0; k < 2; ++k) mesh.uvs.push_back(present ? texture[std::size_t{corner.t} * 2 + k] : 0.0f);
            }
            if (anyNormal) {
                const bool present = corner.n != absent;
                noNormal += !present;
                const auto* n = present ? normals.data() + std::size_t{corner.n} * 3 : smooth.data() + std::size_t{corner.v} * 3;
                mesh.normals.insert(mesh.normals.end(), n, n + 3);
            }
        }
        for (auto& index : triangles) index = indices[index];
        mesh.triangles = std::move(triangles);
        AddCount(report, "vertices_without_texture_coordinate", noTexture); // 0, 0
        AddCount(report, "vertex_normals_computed", noNormal);
    }
    AddCount(report, "texture_references_without_record_ignored", noTextureRecord);
    AddCount(report, "normal_references_without_record_ignored", noNormalRecord);
    AddCount(report, "polygons_triangulated", polygons);
    AddCount(report, "faces_below_three_corners_dropped", smallFaces);
    AddCount(report, "attribute_values_replaced", replaced);
    AddCount(report, "vertex_weights_ignored", weights);
    AddCount(report, "texture_depths_dropped", depths);
    if (ignored.objects > 1) report.emplace_back("objects_merged", std::to_string(ignored.objects));
    AddCount(report, "group_statements_ignored", ignored.groups);
    AddCount(report, "smoothing_statements_ignored", ignored.smoothing);
    AddCount(report, "material_statements_ignored", ignored.materials);
    AddCount(report, "line_elements_dropped", ignored.lines);
    AddCount(report, "point_elements_dropped", ignored.points);
    AddCount(report, "freeform_statements_dropped", ignored.freeform);
    AddCount(report, "display_statements_ignored", ignored.display);
    AddCount(report, "unknown_statements_ignored", ignored.unknown);
    AddCount(report, "zbrush_color_comments_dropped", paint);
    return Finish(std::move(result), limits);
}

WriteResult WriteObj(const Mesh& mesh, const Limits& limits) {
    if (auto failure = Validate(mesh)) {
        WriteResult failed;
        failed.failure = std::move(failure);
        return failed;
    }
    const std::size_t vertices = mesh.vertexCount();
    Writer out(limits.maximumOutputBytes);
    // "v 0 0 0" and "f 1 1 1" are the shortest lines.
    if (!out.reserve(std::uint64_t{vertices} * 8 + std::uint64_t{mesh.triangleCount()} * 8)) return out.take({});
    std::uint64_t renamed = 0;
    if (!mesh.name.empty()) {
        std::string name = mesh.name;
        for (auto& c : name)
            if (c == '#' || c == '\\') { c = '_'; ++renamed; } // comment and continuation characters
        out.text("o " + name + "\n");
    }
    const auto line = [&](std::string_view keyword, const float* values, std::size_t count) {
        out.text(keyword);
        for (std::size_t k = 0; k < count; ++k) {
            out.text(" ");
            out.number(values[k]);
        }
    };
    for (std::size_t i = 0; i < vertices && !out.full(); ++i) {
        line("v", mesh.positions.data() + i * 3, 3);
        if (!mesh.colors.empty()) {
            const float rgb[3] = {static_cast<float>(mesh.colors[i * 4]) / 255.0f, static_cast<float>(mesh.colors[i * 4 + 1]) / 255.0f,
                                  static_cast<float>(mesh.colors[i * 4 + 2]) / 255.0f};
            line("", rgb, 3);
        }
        out.text("\n");
    }
    for (std::size_t i = 0; i < mesh.uvs.size() && !out.full(); i += 2) {
        line("vt", mesh.uvs.data() + i, 2);
        out.text("\n");
    }
    for (std::size_t i = 0; i < mesh.normals.size() && !out.full(); i += 3) {
        line("vn", mesh.normals.data() + i, 3);
        out.text("\n");
    }
    for (std::size_t i = 0; i < mesh.triangles.size() && !out.full(); ++i) {
        const std::uint64_t index = std::uint64_t{mesh.triangles[i]} + 1;
        out.text(i % 3 ? " " : "f ");
        out.number(index);
        if (!mesh.uvs.empty()) {
            out.text("/");
            out.number(index);
        }
        if (!mesh.normals.empty()) {
            out.text(mesh.uvs.empty() ? "//" : "/");
            out.number(index);
        }
        if (i % 3 == 2) out.text("\n");
    }
    auto report = DropReport(mesh, {true, true, true, false, true}, true);
    AddCount(report, "name_characters_replaced", renamed);
    return out.take(std::move(report));
}
} // namespace arken::fmt::mesh
