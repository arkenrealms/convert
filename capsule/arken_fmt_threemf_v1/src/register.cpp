#include "arken_fmt_threemf_v1/threemf.hpp"
#include "scene.hpp"
#include "zip.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace threemf = arken::fmt::threemf;
namespace mesh = arken::fmt::mesh;

void AddFormat(registry::Registry& target, const char* id, const char* name, const char* extension, const char* media, bool (*sniff)(registry::Bytes)) {
    registry::FormatInfo info;
    info.id = id;
    info.name = name;
    info.family = "model";
    info.extensions = {extension};
    info.mediaType = media;
    info.sniff = sniff;
    target.addFormat(std::move(info));
}
void AddDecoder(registry::Registry& target, const char* format, threemf::ReadResult (*read)(registry::Bytes, const threemf::Limits&), const char* notes) {
    registry::Decoder decoder;
    decoder.format = format;
    decoder.model = std::string(mesh::kind);
    decoder.notes = notes;
    decoder.run = [read](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto result = read(source, threemf::BoundedBy(limits));
        if (!result) return registry::DecodeFailure(std::move(result.failure->code), std::move(result.failure->message));
        registry::Decoded decoded;
        decoded.report = std::move(result.report);
        decoded.model = registry::MakeModel(mesh::kind, std::move(result.mesh));
        return decoded;
    };
    target.addDecoder(std::move(decoder));
}
void AddEncoder(registry::Registry& target, const char* format, threemf::WriteResult (*write)(const threemf::Mesh&, const threemf::Limits&), const char* notes) {
    registry::Encoder encoder;
    encoder.format = format;
    encoder.model = std::string(mesh::kind);
    encoder.notes = notes;
    encoder.run = [write](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        auto result = write(registry::ModelAs<threemf::Mesh>(model), threemf::BoundedBy(limits));
        if (!result) return registry::EncodeFailure(std::move(result.failure->code), std::move(result.failure->message));
        registry::Encoded encoded;
        encoded.bytes = std::move(result.bytes);
        encoded.report = std::move(result.report);
        return encoded;
    };
    target.addEncoder(std::move(encoder));
}
void AddSample(registry::Registry& target, const char* format, const char* name, std::vector<std::byte> bytes) {
    target.addSample({format, name, std::move(bytes)});
}
std::vector<std::byte> BytesOf(std::string_view text) {
    const auto bytes = std::as_bytes(std::span(text));
    return {bytes.begin(), bytes.end()};
}
} // namespace

void arken_fmt_threemf_register(registry::Registry& target) {
    AddFormat(target, "threemf", "3D Manufacturing Format (3MF)", "3mf", "model/3mf", threemf::Looks3mf);
    AddFormat(target, "amf", "Additive Manufacturing File (AMF)", "amf", "application/x-amf", threemf::LooksAmf);
    AddDecoder(target, "threemf", threemf::Read3mf,
        "Core-specification packages, stored or deflated, with the production extension's model parts inside the same package. Every build item and "
        "component is placed and merged into one mesh in millimetres. Materials, colours, textures, slices and beam lattices are ignored and counted. "
        "Encrypted packages and models that require boolean, volumetric or displacement shapes are rejected.");
    AddDecoder(target, "amf", threemf::ReadAmf,
        "Plain and ZIP-compressed AMF. Objects, volumes and (nested) constellations are placed and merged into one mesh in millimetres. Materials, "
        "colours, textures and curvature (vertex normals and edges) are ignored and counted.");
    AddEncoder(target, "threemf", threemf::Write3mf,
        "A core-specification package with one object in millimetres. Normals, texture coordinates and colours are dropped and reported; triangles that "
        "use a vertex twice are not valid in 3MF and are dropped and counted. A point cloud is rejected.");
    AddEncoder(target, "amf", threemf::WriteAmf,
        "Plain XML with one object in millimetres. Normals, texture coordinates and colours are dropped and reported; triangles that use a vertex twice "
        "are dropped and counted. A point cloud is rejected.");

    threemf::Mesh wedge;
    wedge.name = "wedge";
    wedge.positions = {0, 0, 0, 10, 0, 0, 0, 10, 0, 0, 0, 10};
    wedge.triangles = {0, 2, 1, 0, 1, 3, 1, 2, 3, 2, 0, 3};
    AddSample(target, "threemf", "tetrahedron", threemf::Write3mf(wedge).bytes);
    // The production extension: the root part places an object of another part twice, in inches.
    constexpr std::string_view relations =
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r\" "
        "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\" Target=\"/3D/3dmodel.model\"/></Relationships>";
    constexpr std::string_view assembly =
        "<model unit=\"inch\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" requiredextensions=\"p\" "
        "xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\"><resources>"
        "<basematerials id=\"5\"><base name=\"PLA\" displaycolor=\"#FF0000\"/></basematerials>"
        "<object id=\"1\" name=\"pair\"><components><component p:path=\"/3D/part.model\" objectid=\"7\"/>"
        "<component p:path=\"/3D/part.model\" objectid=\"7\" transform=\"0 1 0 -1 0 0 0 0 1 5 0 0\"/></components></object>"
        "</resources><build><item objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 0 0 2\"/></build></model>";
    constexpr std::string_view part =
        "<model unit=\"inch\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources><object id=\"7\" pid=\"5\" pindex=\"0\"><mesh>"
        "<vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"1\" z=\"0\"/></vertices>"
        "<triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh></object></resources></model>";
    const threemf::detail::Member members[] = {{"_rels/.rels", relations}, {"3D/3dmodel.model", assembly}, {"3D/part.model", part}};
    AddSample(target, "threemf", "production-assembly", threemf::detail::WriteZip(members, 1 << 20));

    AddSample(target, "amf", "tetrahedron", threemf::WriteAmf(wedge).bytes);
    constexpr std::string_view constellation =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<amf unit=\"inch\"><metadata type=\"name\">Pair</metadata><object id=\"1\"><mesh><vertices>"
        "<vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex><vertex><coordinates><x>1</x><y>0</y><z>0</z></coordinates></vertex>"
        "<vertex><coordinates><x>0</x><y>1</y><z>0</z></coordinates><color><r>1</r><g>0</g><b>0</b></color></vertex></vertices>"
        "<volume materialid=\"2\"><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume></mesh></object>"
        "<constellation id=\"3\"><instance objectid=\"1\"><deltax>2</deltax></instance><instance objectid=\"1\"><rz>90</rz></instance></constellation>"
        "<material id=\"2\"/></amf>";
    AddSample(target, "amf", "constellation", BytesOf(constellation));
    const threemf::detail::Member compressed[] = {{"pair.amf", constellation}};
    AddSample(target, "amf", "compressed", threemf::detail::WriteZip(compressed, 1 << 20));
}
