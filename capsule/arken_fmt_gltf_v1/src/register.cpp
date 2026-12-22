#include "arken_fmt_gltf_v1/gltf.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace gltf = arken::fmt::gltf;
namespace mesh = arken::fmt::mesh;

std::string_view TextOf(registry::Bytes b) noexcept { return {reinterpret_cast<const char*>(b.data()), b.size()}; }
bool SniffGlb(registry::Bytes bytes) { return TextOf(bytes).starts_with(std::string_view("glTF\2\0\0\0", 8)); }
// A JSON object that mentions an asset with a version, and something only glTF has.
bool SniffGltf(registry::Bytes bytes) {
    auto text = TextOf(bytes);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos || text[begin] != '{') return false;
    const auto has = [&](std::string_view word) { return text.find(word) != std::string_view::npos; };
    return has("\"asset\"") && has("\"version\"") && (has("\"meshes\"") || has("\"nodes\"") || has("\"scenes\"") || has("\"bufferViews\""));
}
gltf::Limits Bounded(const registry::Limits& limits) noexcept {
    gltf::Limits bounded;
    bounded.mesh = mesh::BoundedBy(limits);
    bounded.maximumJsonValues = std::min(bounded.maximumJsonValues, limits.maximumModelBytes / 64);
    return bounded;
}
std::vector<std::byte> BytesOf(std::string_view text) {
    const auto* p = reinterpret_cast<const std::byte*>(text.data());
    return {p, p + text.size()};
}
} // namespace

void arken_fmt_gltf_register(registry::Registry& target) {
    const auto add = [&](const char* id, const char* name, const char* media, bool (*sniff)(registry::Bytes),
                         mesh::ReadResult (*read)(mesh::Bytes, const gltf::Limits&),
                         mesh::WriteResult (*write)(const mesh::Mesh&, const mesh::Limits&), const char* readNotes, const char* writeNotes) {
        registry::FormatInfo info;
        info.id = id;
        info.name = name;
        info.family = "model";
        info.extensions = {id};
        info.mediaType = media;
        info.sniff = sniff;
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = id;
        decoder.model = std::string(mesh::kind);
        decoder.notes = std::string(readNotes)
            + " The triangles of the default scene are merged into one mesh in world space, with normals, the first texture coordinates and the first "
              "vertex colours. Materials, textures, skins, morph targets, animations, cameras, lines and points are left out and counted. "
              "Draco and meshopt compression and references to other files are rejected.";
        decoder.run = [read](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
            auto result = read(source, Bounded(limits));
            if (!result) return registry::DecodeFailure(std::move(result.failure->code), std::move(result.failure->message));
            registry::Decoded decoded;
            decoded.report = std::move(result.report);
            decoded.model = registry::MakeModel(mesh::kind, std::move(result.mesh));
            return decoded;
        };
        target.addDecoder(std::move(decoder));

        registry::Encoder encoder;
        encoder.format = id;
        encoder.model = std::string(mesh::kind);
        encoder.notes = std::string(writeNotes)
            + " One mesh with positions, normals, texture coordinates, colours and indices, as far as the source has them. No material. "
              "Normals are brought to unit length, as glTF requires.";
        encoder.run = [write](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
            auto result = write(registry::ModelAs<mesh::Mesh>(model), mesh::BoundedBy(limits));
            if (!result) return registry::EncodeFailure(std::move(result.failure->code), std::move(result.failure->message));
            registry::Encoded encoded;
            encoded.bytes = std::move(result.bytes);
            encoded.report = std::move(result.report);
            return encoded;
        };
        target.addEncoder(std::move(encoder));
    };
    add("glb", "Binary glTF 2.0 (GLB)", "model/gltf-binary", SniffGlb, gltf::ReadGlb, gltf::WriteGlb, "GLB version 2.", "Binary container.");
    add("gltf", "glTF 2.0 with embedded data", "model/gltf+json", SniffGltf, gltf::ReadGltf, gltf::WriteGltf,
        "glTF 2.0 JSON whose buffers are data URIs.", "JSON with the buffer as a base64 data URI.");

    // Two instances of an indexed quad with every attribute: one moved, one mirrored.
    mesh::Mesh quad;
    quad.name = "quad";
    quad.positions = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
    quad.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    quad.uvs = {0, 0, 1, 0, 1, 1, 0, 1};
    quad.colors = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 128, 255, 255, 255, 255};
    quad.triangles = {0, 1, 2, 0, 2, 3};
    target.addSample({"glb", "quad", gltf::WriteGlb(quad).bytes});
    auto scene = std::string(TextOf(gltf::WriteGltf(quad).bytes));
    constexpr std::string_view plain = R"([{"nodes":[0]}],"nodes":[{"mesh":0}])";
    if (const auto at = scene.find(plain); at != std::string::npos)
        scene.replace(at, plain.size(), R"([{"nodes":[0]}],"nodes":[{"children":[1,2]},{"mesh":0,"translation":[2,0,0],"rotation":[0,0,0.70710678,0.70710678]},{"mesh":0,"scale":[-1,1,2]}])");
    target.addSample({"gltf", "instanced-quad", BytesOf(scene)});
    // A square as a triangle strip without indices.
    target.addSample({"gltf", "strip", BytesOf(
        R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":48,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAACAPwAAgD8AAAAA"}],)"
        R"("bufferViews":[{"buffer":0,"byteLength":48}],"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],)"
        R"("meshes":[{"name":"strip","primitives":[{"attributes":{"POSITION":0},"mode":5}]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})")});
}
