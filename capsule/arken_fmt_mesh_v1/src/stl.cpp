#include "common.hpp"

// STL. Binary: 80-byte header, u32 count, then 50 bytes per facet (normal, three vertices, u16).
// ASCII: solid / facet normal / outer loop / vertex ... text, possibly several solids.
namespace arken::fmt::mesh {
namespace {
using namespace detail;
std::uint32_t Le32(Bytes b, std::size_t at) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(b[at + i]) << (8 * i);
    return v;
}
ReadResult TooMany() { return ReadFailure("limit_exceeded", "The STL file has more triangles than this conversion admits."); }
ReadResult NotFinite() { return ReadFailure("non_finite_coordinate", "The STL file has a vertex coordinate that is not a finite number."); }

ReadResult Welded(ReadResult&& result, std::vector<float>& corners, const Limits& limits) {
    if (corners.empty()) return ReadFailure("empty_mesh", "The STL file has no triangles.");
    auto weld = WeldPositions(corners);
    AddCount(result.report, "corners_welded", (corners.size() - weld.positions.size()) / 3);
    result.mesh.positions = std::move(weld.positions);
    result.mesh.triangles = std::move(weld.remap);
    return Finish(std::move(result), limits);
}
ReadResult ReadBinary(Bytes source, const Limits& limits) {
    const std::uint64_t count = Le32(source, 80), expected = 84 + count * 50;
    if (source.size() < expected) return ReadFailure("truncated", "The binary STL file is shorter than its triangle count requires.");
    // Less than one facet of padding is tolerated; more means that the count is wrong.
    if (source.size() - expected >= 50) return ReadFailure("size_mismatch", "The binary STL file is longer than its triangle count allows.");
    if (count > limits.maximumTriangles) return TooMany();
    ReadResult result;
    std::vector<float> corners;
    corners.reserve(static_cast<std::size_t>(count) * 9);
    std::uint64_t attributes = 0;
    for (std::size_t facet = 0; facet < count; ++facet) {
        const std::size_t at = 84 + facet * 50;
        for (std::size_t i = 0; i < 9; ++i) {
            const float value = std::bit_cast<float>(Le32(source, at + 12 + i * 4));
            if (!std::isfinite(value)) return NotFinite();
            corners.push_back(value);
        }
        attributes += source[at + 48] != std::byte{0} || source[at + 49] != std::byte{0};
    }
    const auto header = TextOf(source.first(80));
    result.report.emplace_back("source_encoding", "binary");
    if (std::any_of(header.begin(), header.end(), [](char c) { return c != 0 && c != ' '; }))
        result.report.emplace_back("header_text_ignored", "true");
    result.report.emplace_back("facet_normals_ignored", std::to_string(count));
    AddCount(result.report, "facet_attributes_dropped", attributes); // vendor colour extensions
    AddCount(result.report, "trailing_bytes_ignored", source.size() - expected);
    return Welded(std::move(result), corners, limits);
}
ReadResult ReadAscii(Bytes source, const Limits& limits) {
    const auto truncated = [] { return ReadFailure("truncated", "The ASCII STL file ends before its last solid is closed."); };
    const auto invalid = [] { return ReadFailure("invalid_syntax", "The ASCII STL text does not follow the solid/facet/loop/vertex structure."); };
    Scanner scan(TextOf(source), false, false);
    ReadResult result;
    std::vector<float> corners;
    std::uint64_t solids = 0, facets = 0, polygons = 0;
    std::string_view word;
    const auto expect = [&](std::string_view keyword) { return scan.tokenAcrossLines(word) && EqualsIgnoreCase(word, keyword); };
    // A mismatch at the end of the text is a truncation.
    const auto broken = [&] { return scan.remaining() == 0 ? truncated() : invalid(); };
    while (scan.tokenAcrossLines(word)) {
        if (!EqualsIgnoreCase(word, "solid")) return invalid();
        ++solids;
        const auto name = CleanName(scan.restOfLine());
        if (result.mesh.name.empty()) result.mesh.name = name;
        for (;;) {
            if (!scan.tokenAcrossLines(word)) return truncated();
            if (EqualsIgnoreCase(word, "endsolid")) { scan.restOfLine(); break; }
            if (!EqualsIgnoreCase(word, "facet")) return broken();
            if (!expect("normal")) return broken();
            // The normal is ignored whatever it says (nan is common for degenerate facets).
            int components = 0;
            for (;; ++components) {
                if (!scan.tokenAcrossLines(word)) return truncated();
                if (EqualsIgnoreCase(word, "outer")) break;
                if (components == 3) return broken();
            }
            if (!expect("loop")) return broken();
            float first[3]{}, previous[3]{};
            std::size_t vertices = 0;
            for (;;) {
                if (!scan.tokenAcrossLines(word)) return truncated();
                if (EqualsIgnoreCase(word, "endloop")) break;
                if (!EqualsIgnoreCase(word, "vertex")) return broken();
                float p[3];
                for (float& value : p) {
                    if (!scan.tokenAcrossLines(word)) return truncated();
                    if (!ParseFloat(word, value)) return broken();
                    if (!std::isfinite(value)) return NotFinite();
                }
                if (++vertices >= 3) {
                    if (corners.size() / 9 >= limits.maximumTriangles) return TooMany();
                    corners.insert(corners.end(), first, first + 3);
                    corners.insert(corners.end(), previous, previous + 3);
                    corners.insert(corners.end(), p, p + 3);
                }
                std::copy(p, p + 3, vertices == 1 ? first : previous);
            }
            if (vertices < 3) return ReadFailure("invalid_syntax", "An STL facet has fewer than three vertices.");
            if (!expect("endfacet")) return broken();
            ++facets;
            polygons += vertices > 3;
        }
    }
    result.report = {{"source_encoding", "ascii"}, {"facet_normals_ignored", std::to_string(facets)}};
    if (solids > 1) result.report.emplace_back("solids_merged", std::to_string(solids));
    AddCount(result.report, "polygons_triangulated", polygons);
    return Welded(std::move(result), corners, limits);
}
} // namespace

ReadResult ReadStl(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return ReadFailure("source_limit", "The STL file is larger than this conversion admits.");
    // An exact size match decides: text can never satisfy it, because four text bytes read as a
    // count of at least 0x09090909 facets (7 GB). Binary files whose header starts with "solid" are common.
    if (source.size() >= 84 && source.size() == 84 + std::uint64_t{Le32(source, 80)} * 50) return ReadBinary(source, limits);
    const auto text = TextOf(source);
    Scanner scan(text, false, false);
    std::string_view word;
    const bool solid = scan.tokenAcrossLines(word) && EqualsIgnoreCase(word, "solid");
    if (solid && text.substr(0, 1024).find('\0') == std::string_view::npos) return ReadAscii(source, limits);
    if (source.size() < 84) return ReadFailure("invalid_syntax", "The file is neither ASCII STL nor long enough for binary STL.");
    return ReadBinary(source, limits);
}

WriteResult WriteStl(const Mesh& mesh, bool ascii, const Limits& limits) {
    WriteResult failed;
    if (auto failure = Validate(mesh)) { failed.failure = std::move(failure); return failed; }
    if (mesh.triangles.empty()) {
        failed.failure = Failure{"no_triangles", "The mesh is a point cloud without triangles, which STL cannot hold."};
        return failed;
    }
    const std::uint64_t count = mesh.triangleCount();
    Writer out(limits.maximumOutputBytes);
    // An ASCII facet takes at least 82 bytes.
    if (count > 0xffffffffu) out.fail(); // the count field is 32-bit
    if (!out.reserve(ascii ? count * 82 : 84 + count * 50)) return out.take({});
    const auto normals = FaceNormals(mesh);
    const auto vertex = [&](std::size_t corner, std::size_t axis) {
        return mesh.positions[std::size_t{mesh.triangles[corner]} * 3 + axis];
    };
    if (ascii) {
        const auto triple = [&](std::string_view label, auto&& value) {
            out.text(label);
            for (std::size_t k = 0; k < 3; ++k) { out.text(" "); out.number(value(k)); }
            out.text("\n");
        };
        const std::string name = mesh.name.empty() ? "" : " " + mesh.name;
        out.text("solid" + name + "\n");
        for (std::size_t i = 0; i < count && !out.full(); ++i) {
            triple("facet normal", [&](std::size_t k) { return normals[i * 3 + k]; });
            out.text("outer loop\n");
            for (std::size_t c = 0; c < 3; ++c) triple("vertex", [&](std::size_t k) { return vertex(i * 3 + c, k); });
            out.text("endloop\nendfacet\n");
        }
        out.text("endsolid" + name + "\n");
    } else {
        std::string header = "binary STL"; // must not start with "solid"
        header.resize(80, ' ');
        out.text(header);
        out.u32(static_cast<std::uint32_t>(count));
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t k = 0; k < 3; ++k) out.f32(normals[i * 3 + k]);
            for (std::size_t c = 0; c < 3; ++c)
                for (std::size_t k = 0; k < 3; ++k) out.f32(vertex(i * 3 + c, k));
            out.u16(0);
        }
    }
    auto report = DropReport(mesh, {false, false, false, false, ascii}, false);
    std::vector<bool> used(mesh.vertexCount());
    for (const auto index : mesh.triangles) used[index] = true;
    AddCount(report, "unused_vertices_dropped", static_cast<std::uint64_t>(std::count(used.begin(), used.end(), false)));
    report.emplace_back("facet_normals_computed", std::to_string(count));
    report.emplace_back("output_encoding", ascii ? "ascii" : "binary");
    return out.take(std::move(report));
}
} // namespace arken::fmt::mesh
