#include "arken_fmt_dae_v1/dae.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace dae = arken::fmt::dae;
namespace mesh = arken::fmt::mesh;

void AddSample(registry::Registry& target, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = "dae";
    sample.name = std::move(name);
    const auto bytes = std::as_bytes(std::span(text));
    sample.bytes.assign(bytes.begin(), bytes.end());
    target.addSample(std::move(sample));
}
} // namespace

void arken_fmt_dae_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "dae";
    info.name = "COLLADA";
    info.family = "model";
    info.extensions = {"dae"};
    info.mediaType = "model/vnd.collada+xml";
    info.sniff = dae::Sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "dae";
    decoder.model = std::string(mesh::kind);
    decoder.options = {{"convert_up_axis", "boolean", "true", "Rotate X_UP and Z_UP documents so that Y is up."}};
    decoder.notes =
        "COLLADA 1.4 and 1.5: the triangles, polylist, polygons, tristrips and trifans of the default scene with positions, normals, the first "
        "texture coordinate set and colours, placed by the node hierarchy and merged into one mesh. Skinned and morphed models are read in their "
        "bind pose. Polygons are fan-triangulated; units are reported, not applied. Materials, animations, cameras and lights are ignored and "
        "counted. Polygons with holes, splines, boundary representations, other files and .zae archives are not read.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        dae::Options chosen;
        if (!options.boolean("convert_up_axis", chosen.convertUpAxis))
            return registry::DecodeFailure("invalid_options", "Option 'convert_up_axis' must be true or false.");
        auto read = dae::Read(source, chosen, dae::BoundedBy(limits));
        if (!read) return registry::DecodeFailure(std::move(read.failure->code), std::move(read.failure->message));
        registry::Decoded result;
        result.report = std::move(read.report);
        result.model = registry::MakeModel(mesh::kind, std::move(read.mesh));
        return result;
    };
    target.addDecoder(std::move(decoder));

    // A Z-up quad with every attribute, instanced twice (once mirrored).
    AddSample(target, "polylist-scene", R"(<?xml version="1.0" encoding="utf-8"?>
<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">
<asset><unit name="centimeter" meter="0.01"/><up_axis>Z_UP</up_axis></asset>
<library_geometries><geometry id="quad" name="Quad"><mesh>
<source id="quad-p"><float_array id="quad-pa" count="12">0 0 0 1 0 0 1 1 0 0 1 0</float_array><technique_common>
<accessor source="#quad-pa" count="4" stride="3"><param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/></accessor></technique_common></source>
<source id="quad-n"><float_array id="quad-na" count="3">0 0 1</float_array><technique_common>
<accessor source="#quad-na" count="1" stride="3"><param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/></accessor></technique_common></source>
<source id="quad-t"><float_array id="quad-ta" count="8">0 0 1 0 1 1 0 1</float_array><technique_common>
<accessor source="#quad-ta" count="4" stride="2"><param name="S" type="float"/><param name="T" type="float"/></accessor></technique_common></source>
<source id="quad-c"><float_array id="quad-ca" count="6">1 0 0 0 0.5 1</float_array><technique_common>
<accessor source="#quad-ca" count="2" stride="3"><param name="R" type="float"/><param name="G" type="float"/><param name="B" type="float"/></accessor></technique_common></source>
<vertices id="quad-v"><input semantic="POSITION" source="#quad-p"/></vertices>
<polylist count="1"><input semantic="VERTEX" source="#quad-v" offset="0"/><input semantic="NORMAL" source="#quad-n" offset="1"/>
<input semantic="TEXCOORD" source="#quad-t" offset="2" set="0"/><input semantic="COLOR" source="#quad-c" offset="3"/>
<vcount>4</vcount><p>0 0 0 0 1 0 1 1 2 0 2 0 3 0 3 1</p></polylist>
</mesh></geometry></library_geometries>
<library_visual_scenes><visual_scene id="scene"><node id="a"><translate>2 0 0</translate><rotate>0 0 1 90</rotate><instance_geometry url="#quad"/>
<node><scale>-1 1 2</scale><instance_geometry url="#quad"/></node></node></visual_scene></library_visual_scenes>
<scene><instance_visual_scene url="#scene"/></scene>
</COLLADA>
)");
    AddSample(target, "strip", R"(<COLLADA version="1.5.0"><library_geometries><geometry id="g"><mesh>
<source id="p"><float_array id="a" count="12">0 0 0 1 0 0 0 1 0 1 1 1</float_array><technique_common>
<accessor source="#a" count="4" stride="3"><param name="X"/><param name="Y"/><param name="Z"/></accessor></technique_common></source>
<vertices id="v"><input semantic="POSITION" source="#p"/></vertices>
<tristrips count="1"><input semantic="VERTEX" source="#v" offset="0"/><p>0 1 2 3</p></tristrips>
</mesh></geometry></library_geometries></COLLADA>
)");
}
