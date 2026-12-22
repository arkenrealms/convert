#include "common.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace mesh = arken::fmt::mesh;
using mesh::detail::EqualsIgnoreCase;
using mesh::detail::TextOf;

bool SniffStl(registry::Bytes bytes) {
    if (bytes.size() >= 84) {
        std::uint64_t count = 0;
        for (std::size_t i = 0; i < 4; ++i) count |= std::to_integer<std::uint64_t>(bytes[80 + i]) << (8 * i);
        if (count > 0 && bytes.size() == 84 + count * 50) return true;
    }
    mesh::detail::Scanner scan(TextOf(bytes).substr(0, 4096), false, false);
    std::string_view word;
    if (!scan.tokenAcrossLines(word) || !EqualsIgnoreCase(word, "solid")) return false;
    scan.restOfLine();
    return scan.tokenAcrossLines(word) && (EqualsIgnoreCase(word, "facet") || EqualsIgnoreCase(word, "endsolid"));
}
// Every statement in the first 8 KiB is an OBJ keyword and one of them is a vertex.
bool SniffObj(registry::Bytes bytes) {
    const auto text = TextOf(bytes).substr(0, 8192);
    if (text.find('\0') != std::string_view::npos) return false;
    mesh::detail::Scanner scan(text, true, true);
    bool vertex = false;
    do {
        std::string_view word;
        if (!scan.token(word)) continue;
        if (word == "v") {
            float value = 0;
            for (int i = 0; i < 3; ++i)
                if (!scan.token(word) || !mesh::detail::ParseFloat(word, value)) return vertex;
            vertex = true;
        } else if (word != "vt" && word != "vn" && word != "f" && word != "o" && word != "g" && word != "s" && word != "l"
                   && word != "p" && word != "usemtl" && word != "mtllib") {
            return false;
        }
        if (vertex) return true;
    } while (scan.nextLine());
    return false;
}
bool SniffPly(registry::Bytes bytes) {
    const auto text = TextOf(bytes);
    return text.starts_with("ply\n") || text.starts_with("ply\r");
}
bool SniffOff(registry::Bytes bytes) {
    mesh::detail::Scanner scan(TextOf(bytes).substr(0, 4096), true, false);
    std::string_view word;
    if (!scan.tokenAcrossLines(word)) return false;
    for (const std::string_view keyword : {"OFF", "COFF", "NOFF", "CNOFF", "STOFF", "STCOFF", "STNOFF", "STCNOFF"})
        if (word == keyword) return true;
    return false;
}

registry::Decoded Decoded(mesh::ReadResult&& read) {
    if (!read) return registry::DecodeFailure(std::move(read.failure->code), std::move(read.failure->message));
    registry::Decoded result;
    result.report = std::move(read.report);
    result.model = registry::MakeModel(mesh::kind, std::move(read.mesh));
    return result;
}
registry::Encoded Encoded(mesh::WriteResult&& written) {
    if (!written) return registry::EncodeFailure(std::move(written.failure->code), std::move(written.failure->message));
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    result.report = std::move(written.report);
    return result;
}
void AddDecoder(registry::Registry& target, std::string format, mesh::ReadResult (*read)(mesh::Bytes, const mesh::Limits&), std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(mesh::kind);
    decoder.notes = std::move(notes);
    decoder.run = [read](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        return Decoded(read(source, mesh::BoundedBy(limits)));
    };
    target.addDecoder(std::move(decoder));
}
template <class Write>
void AddEncoder(registry::Registry& target, std::string format, bool asciiOption, bool lossy, Write write, std::string notes) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(mesh::kind);
    encoder.lossy = lossy;
    encoder.notes = std::move(notes);
    if (asciiOption) encoder.options = {{"ascii", "boolean", "false", "Write the text variant instead of the smaller binary one."}};
    encoder.run = [write](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        bool ascii = false;
        if (!options.boolean("ascii", ascii)) return registry::EncodeFailure("invalid_options", "Option 'ascii' must be true or false.");
        return Encoded(write(registry::ModelAs<mesh::Mesh>(model), ascii, mesh::BoundedBy(limits)));
    };
    target.addEncoder(std::move(encoder));
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    const auto* p = reinterpret_cast<const std::byte*>(text.data());
    sample.bytes.assign(p, p + text.size());
    target.addSample(std::move(sample));
}
} // namespace

void arken_fmt_mesh_register(registry::Registry& target) {
    const auto format = [&](const char* id, const char* name, const char* media, bool (*sniff)(registry::Bytes)) {
        registry::FormatInfo info;
        info.id = id;
        info.name = name;
        info.family = "model";
        info.extensions = {id};
        info.mediaType = media;
        info.sniff = sniff;
        target.addFormat(std::move(info));
    };
    format("stl", "STL triangle mesh", "model/stl", SniffStl);
    format("obj", "Wavefront OBJ mesh", "model/obj", SniffObj);
    format("ply", "PLY polygon file", "model/ply", SniffPly);
    format("off", "Object File Format mesh", "model/off", SniffOff);

    AddDecoder(target, "stl", mesh::ReadStl,
        "Binary and ASCII STL, told apart by structure. Facet normals are ignored, corners at exactly equal positions are welded, "
        "several solids are merged, and vendor colour attributes are dropped and counted.");
    AddDecoder(target, "obj", mesh::ReadObj,
        "Polygonal OBJ: v (with colours), vt, vn and f with every index form. Polygons are fan-triangulated. Objects and groups are "
        "merged; materials, lines, points and free-form surfaces are ignored and counted. Referenced files are never opened.");
    AddDecoder(target, "ply", mesh::ReadPly,
        "ASCII, binary little-endian and binary big-endian PLY 1.0: positions, normals, texture coordinates (per vertex or per face corner), "
        "colours, polygon faces and triangle strips. Other elements and properties are skipped and counted.");
    AddDecoder(target, "off", mesh::ReadOff,
        "Text OFF with optional ST, C and N prefixes. Polygons are fan-triangulated and face colours dropped and counted. "
        "Binary, four- and n-dimensional files are rejected.");
    AddEncoder(target, "stl", true, true, mesh::WriteStl,
        "Binary by default. Facet normals are recomputed from the triangles. Shared vertices, vertex normals, texture coordinates and colours "
        "are not representable. A point cloud is rejected.");
    AddEncoder(target, "obj", false, false, [](const mesh::Mesh& m, bool, const mesh::Limits& l) { return mesh::WriteObj(m, l); },
        "v (with red, green, blue when the mesh has colours), vt, vn and f. No material file. Alpha is dropped and counted.");
    AddEncoder(target, "ply", true, false, mesh::WritePly,
        "Binary little-endian by default: positions, normals, s and t, RGBA colours and triangles. The mesh name is not carried.");
    AddEncoder(target, "off", false, false, [](const mesh::Mesh& m, bool, const mesh::Limits& l) { return mesh::WriteOff(m, l); },
        "OFF, or COFF with 0..255 RGBA when the mesh has colours. Normals, texture coordinates and the mesh name are dropped and reported.");

    // Two facets sharing an edge.
    constexpr std::string_view asciiStl =
        "solid wedge\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nendfacet\n"
        "facet normal 0 0 1\nouter loop\nvertex 1 0 0\nvertex 1 1 0.5\nvertex 0 1 0\nendloop\nendfacet\nendsolid wedge\n";
    const auto wedge = mesh::ReadStl(std::as_bytes(std::span(asciiStl)));
    const auto binary = mesh::WriteStl(wedge.mesh, false);
    AddSample(target, "stl", "binary", TextOf(binary.bytes));
    AddSample(target, "stl", "ascii", asciiStl);
    constexpr std::string_view obj =
        "# quad with texture seam\nmtllib quad.mtl\no quad\nv 0 0 0 1 0 0\nv 1 0 0 0 1 0\nv 1 1 0 0 0 1\nv 0 1 0 1 1 1\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 1\nusemtl paint\nf 1/1/1 2/2/1 3/3/1 4/4/1\nf -4/4 \\\n -2/3 -3/2\n";
    AddSample(target, "obj", "textured-colored", obj);
    constexpr std::string_view ply =
        "ply\nformat ascii 1.0\ncomment sample\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
        "property float nx\nproperty float ny\nproperty float nz\nproperty float s\nproperty float t\n"
        "property uchar red\nproperty uchar green\nproperty uchar blue\nproperty uchar alpha\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
        "0 0 0 0 0 1 0 0 255 0 0 255\n1 0 0 0 0 1 1 0 0 255 0 255\n1 1 0 0 0 1 1 1 0 0 255 128\n0 1 0 0 0 1 0 1 9 8 7 255\n4 0 1 2 3\n";
    AddSample(target, "ply", "ascii", ply);
    const auto quad = mesh::ReadPly(std::as_bytes(std::span(ply)));
    AddSample(target, "ply", "binary", TextOf(mesh::WritePly(quad.mesh, false).bytes));
    AddSample(target, "off", "polygon", "OFF\n# square\n4 1 4\n0 0 0\n1 0 0\n1 1 0\n0 1 0\n4 0 1 2 3 255 0 0\n");
    AddSample(target, "off", "colored", "COFF\n3 1 0\n0 0 0 255 0 0 255\n1 0 0 0 255 0 255\n0 1 0 0 0 255 128\n3 0 1 2\n");
}
