#include "common.hpp"

// Object File Format, ASCII: [ST][C][N]OFF, counts, vertices, polygons. '#' starts a comment.
namespace arken::fmt::mesh {
namespace {
using namespace detail;
struct Header { bool texture = false, colors = false, normals = false; };
// Splits "STCNOFF" style keywords; `rest` is text glued to the keyword ("OFF8 6 12").
// 0: not OFF, 1: read, 2: a recognized variant that is not read (4OFF, nOFF).
int ParseKeyword(std::string_view word, Header& header, std::string_view& rest) {
    const auto take = [&](std::string_view prefix) {
        if (!word.starts_with(prefix)) return false;
        word.remove_prefix(prefix.size());
        return true;
    };
    header.texture = take("ST");
    header.colors = take("C");
    header.normals = take("N");
    const bool four = take("4"), any = take("n");
    const bool higher = four || any;
    if (!take("OFF")) return 0;
    if (!word.empty() && (word[0] < '0' || word[0] > '9')) return 0;
    rest = word;
    return higher ? 2 : 1;
}
} // namespace

ReadResult ReadOff(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return ReadFailure("source_limit", "The OFF file is larger than this conversion admits.");
    const auto truncated = [] { return ReadFailure("truncated", "The OFF file ends before all of its vertices and faces."); };
    const auto invalid = [](const char* what) { return ReadFailure("invalid_syntax", std::string("The OFF file has a malformed ") + what + "."); };
    Scanner scan(TextOf(source), true, false);
    Header header;
    std::string_view word, rest;
    const int variant = scan.tokenAcrossLines(word) ? ParseKeyword(word, header, rest) : 0;
    if (variant == 0) return ReadFailure("wrong_magic", "The file does not start with an OFF keyword.");
    if (variant == 2) return ReadFailure("unsupported_variant", "Four- and n-dimensional OFF files are not supported.");
    if (!rest.empty()) scan.seek(scan.position() - rest.size());
    // Vertices, faces, edges. The edge count is never used and some writers leave it out, so on a
    // later line it is only taken when it stands alone there: a vertex line has at least three values.
    const auto edgesAlone = [&] {
        const auto at = scan.position();
        std::string_view next;
        std::int64_t value = 0;
        if (scan.tokenAcrossLines(word) && ParseInteger(word, value) && !scan.token(next)) return true;
        scan.seek(at);
        return false;
    };
    std::int64_t counts[3]{};
    for (int i = 0; i < 3; ++i) {
        if (i == 2 ? !scan.token(word) && !edgesAlone() : !scan.tokenAcrossLines(word)) {
            if (i == 2) break;
            return truncated();
        }
        if (i == 0 && word == "BINARY") return ReadFailure("unsupported_variant", "Binary OFF files are not supported.");
        if (!ParseInteger(word, counts[i]) || counts[i] < 0) return invalid("count line");
    }
    const auto vertices = static_cast<std::uint64_t>(counts[0]), faces = static_cast<std::uint64_t>(counts[1]);
    if (vertices > limits.maximumVertices || faces > limits.maximumTriangles)
        return ReadFailure("limit_exceeded", "The OFF file has more vertices or faces than this conversion admits.");
    // A vertex takes at least six bytes and a face at least two.
    if (vertices > (scan.remaining() + 1) / 6 || faces > (scan.remaining() + 1) / 2) return truncated();
    if (vertices == 0) return ReadFailure("empty_mesh", "The OFF file has no vertices.");

    ReadResult result;
    auto& mesh = result.mesh;
    mesh.positions.reserve(static_cast<std::size_t>(vertices) * 3);
    std::vector<float> colors;
    std::uint64_t replaced = 0, uncolored = 0, extras = 0, faceColors = 0, polygons = 0, smallFaces = 0;
    for (std::uint64_t i = 0; i < vertices; ++i) {
        float p[6]{};
        for (int k = 0; k < (header.normals ? 6 : 3); ++k) {
            if (!scan.tokenAcrossLines(word)) return truncated();
            if (!ParseFloat(word, p[k])) return invalid("vertex");
            if (k < 3 && !std::isfinite(p[k])) return ReadFailure("non_finite_coordinate", "The OFF file has a vertex coordinate that is not a finite number.");
        }
        mesh.positions.insert(mesh.positions.end(), p, p + 3);
        if (header.normals)
            for (int k = 3; k < 6; ++k) mesh.normals.push_back(Attribute(p[k], replaced));
        // What is left on the line: colour (3 or 4 values), then texture coordinates.
        float tail[6];
        std::size_t size = 0;
        while (scan.token(word)) {
            if (size == 6 || !ParseFloat(word, tail[size])) return invalid("vertex");
            ++size;
        }
        if (header.texture) {
            if (size < 2) return invalid("vertex");
            size -= 2;
            for (std::size_t k = 0; k < 2; ++k) mesh.uvs.push_back(Attribute(tail[size + k], replaced));
        }
        if (header.colors) {
            const bool present = size == 3 || size == 4;
            if (!present && size > 1) return invalid("vertex colour");
            uncolored += !present; // absent, or an index into a colour map kept elsewhere
            for (std::size_t k = 0; k < 4; ++k)
                colors.push_back(!present || k >= size ? absentColor : std::isfinite(tail[k]) ? tail[k] : std::numeric_limits<float>::quiet_NaN());
        } else {
            extras += size;
        }
    }
    for (std::uint64_t i = 0; i < faces; ++i) {
        std::int64_t size = 0;
        if (!scan.tokenAcrossLines(word)) return truncated();
        if (!ParseInteger(word, size) || size < 0) return invalid("face");
        if (static_cast<std::uint64_t>(size) > (scan.remaining() + 1) / 2) return truncated();
        if (size > 2 && static_cast<std::uint64_t>(size - 2) > limits.maximumTriangles - mesh.triangleCount())
            return ReadFailure("limit_exceeded", "The OFF file has more triangles than this conversion admits.");
        std::uint32_t first = 0, previous = 0;
        for (std::int64_t k = 0; k < size; ++k) {
            std::int64_t index = 0;
            if (!scan.tokenAcrossLines(word)) return truncated();
            if (!ParseInteger(word, index)) return invalid("face");
            if (index < 0 || static_cast<std::uint64_t>(index) >= vertices)
                return ReadFailure("index_range", "An OFF face refers to a vertex that does not exist.");
            const auto current = static_cast<std::uint32_t>(index);
            if (k == 0) first = current;
            if (k >= 2) mesh.triangles.insert(mesh.triangles.end(), {first, previous, current});
            previous = current;
        }
        polygons += size > 3;
        smallFaces += size < 3;
        bool colored = false;
        for (float value = 0; scan.token(word); colored = true)
            if (!ParseFloat(word, value)) return invalid("face colour");
        faceColors += colored;
    }
    std::uint64_t trailing = 0;
    while (scan.tokenAcrossLines(word)) trailing += word.size();

    auto& report = result.report;
    if (header.colors) {
        const bool automatic[4] = {true, true, true, true};
        if (uncolored < vertices) {
            if (FinishColors(colors, automatic, mesh.colors, replaced)) report.emplace_back("color_scale", "255");
        }
        AddCount(report, "vertices_without_color", uncolored); // white
    }
    AddCount(report, "polygons_triangulated", polygons);
    AddCount(report, "faces_below_three_corners_dropped", smallFaces);
    AddCount(report, "face_colors_dropped", faceColors);
    AddCount(report, "vertex_extra_values_dropped", extras);
    AddCount(report, "attribute_values_replaced", replaced);
    AddCount(report, "trailing_bytes_ignored", trailing);
    return Finish(std::move(result), limits);
}

WriteResult WriteOff(const Mesh& mesh, const Limits& limits) {
    if (auto failure = Validate(mesh)) {
        WriteResult failed;
        failed.failure = std::move(failure);
        return failed;
    }
    const std::size_t vertices = mesh.vertexCount();
    Writer out(limits.maximumOutputBytes);
    // "0 0 0" and "3 0 0 0" are the shortest lines.
    if (!out.reserve(std::uint64_t{vertices} * 6 + std::uint64_t{mesh.triangleCount()} * 8)) return out.take({});
    out.text(mesh.colors.empty() ? "OFF\n" : "COFF\n");
    out.number(std::uint64_t{vertices});
    out.text(" ");
    out.number(std::uint64_t{mesh.triangleCount()});
    out.text(" 0\n");
    // Bytes that never exceed 1 would read back as the unit scale (1 = full), so such colours are
    // written as fractions; readers tell the two scales apart by value.
    const bool fractions = !mesh.colors.empty() && *std::max_element(mesh.colors.begin(), mesh.colors.end()) == 1;
    for (std::size_t i = 0; i < vertices && !out.full(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            if (k) out.text(" ");
            out.number(mesh.positions[i * 3 + k]);
        }
        for (std::size_t k = 0; k < 4 && !mesh.colors.empty(); ++k) {
            out.text(" ");
            if (fractions) out.number(static_cast<float>(mesh.colors[i * 4 + k]) / 255.0f);
            else out.number(std::uint64_t{mesh.colors[i * 4 + k]});
        }
        out.text("\n");
    }
    for (std::size_t i = 0; i < mesh.triangles.size() && !out.full(); ++i) {
        out.text(i % 3 ? " " : "3 ");
        out.number(std::uint64_t{mesh.triangles[i]});
        if (i % 3 == 2) out.text("\n");
    }
    return out.take(DropReport(mesh, {false, false, true, true, false}, true));
}
} // namespace arken::fmt::mesh
