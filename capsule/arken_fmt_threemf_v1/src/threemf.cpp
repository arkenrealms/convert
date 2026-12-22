#include "scene.hpp"
#include "xml.hpp"
#include "zip.hpp"
#include <map>
#include <optional>

namespace arken::fmt::threemf {
namespace detail {
namespace {
constexpr std::string_view family = "http://schemas.microsoft.com/3dmanufacturing/";
constexpr std::string_view coreSpace = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02";
constexpr std::string_view productionSpace = "http://schemas.microsoft.com/3dmanufacturing/production/2015/06";
constexpr std::string_view modelRelation = "http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel";
constexpr std::string_view defaultModel = "3D/3dmodel.model";

double UnitOf(std::string_view name) {
    if (name.empty() || name == "millimeter") return 1;
    if (name == "micron") return 0.001;
    if (name == "centimeter") return 10;
    if (name == "inch") return 25.4;
    if (name == "foot") return 304.8;
    if (name == "meter") return 1000;
    throw Fail("invalid_syntax", "The model names an unknown unit.");
}
Transform TransformOf(const Xml& xml) {
    Transform transform;
    std::string_view text;
    if (!xml.raw("transform", text) || Trim(text).empty()) return transform;
    std::size_t count = 0;
    while (!(text = Trim(text)).empty()) {
        const auto end = std::min(text.find_first_of(" \t\r\n"), text.size());
        if (count == 12) { ++count; break; }
        transform.m[count++] = Number(text.substr(0, end));
        text.remove_prefix(end);
    }
    if (count != 12) throw Fail("invalid_syntax", "A transform does not have twelve numbers.");
    return transform;
}
std::uint32_t Required(const Xml& xml, std::string_view name) {
    std::string_view text;
    if (!xml.raw(name, text)) throw Fail("invalid_syntax", "The model has an object, reference or triangle without its number.");
    return Index(text);
}
double Coordinate(const Xml& xml, std::string_view name) {
    std::string_view text;
    if (!xml.raw(name, text)) throw Fail("invalid_syntax", "A vertex does not have three coordinates.");
    return Number(text);
}
// "/3D/a.model", "3D/a.model" and "./3D/x/../a.model" all name the member "3D/a.model".
std::string PartName(std::string_view target) {
    std::vector<std::string_view> segments;
    while (!target.empty()) {
        const auto slash = std::min(target.find_first_of("/\\"), target.size());
        const auto segment = target.substr(0, slash);
        target.remove_prefix(std::min(slash + 1, target.size()));
        if (segment == "..") {
            if (segments.empty()) throw Fail("invalid_package", "The package refers to a part outside itself.");
            segments.pop_back();
        } else if (!segment.empty() && segment != ".") {
            segments.push_back(segment);
        }
    }
    std::string name;
    for (const auto segment : segments) {
        if (!name.empty()) name += '/';
        name += segment;
    }
    return name;
}
std::string PercentDecoded(std::string_view name) {
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        unsigned code = 0;
        if (name[i] == '%' && name.size() - i > 2 && std::from_chars(name.data() + i + 1, name.data() + i + 3, code, 16).ptr == name.data() + i + 3) {
            out += static_cast<char>(code);
            i += 2;
        } else {
            out += name[i];
        }
    }
    return out;
}

class Reader {
public:
    Reader(Bytes source, const Limits& limits) : limits_(limits), zip_(TextOf(source), limits.maximumExpandedBytes), budget_(limits) {}
    ReadResult read() {
        (void)part(rootName()); // becomes parts_[0]
        // Parts are appended while their references are read.
        for (std::size_t i = 0; i < parts_.size(); ++i) readPart(i);
        link();
        std::uint64_t outside = 0;
        const bool emptyBuild = scene_.roots.empty();
        for (std::size_t i = 0; i < scene_.objects.size(); ++i) {
            if (scene_.objects[i].referenced) continue;
            // A package without build items is a library of objects: they are placed as stored.
            if (emptyBuild) scene_.roots.push_back({i, {}});
        }
        const auto cycle = [] { return Fail("component_cycle", "An object of the model contains itself."); };
        if (scene_.roots.empty() && !scene_.objects.empty()) throw cycle();
        ReadResult result;
        try {
            result.mesh = Merge(scene_, limits_);
        } catch (const Fail& fail) {
            if (fail.failure.code != "no_triangles" || !hidden()) throw;
            throw Fail("unsupported_variant", "The model has no triangles of its own, only beams or other shapes that this reader does not support.");
        }
        for (const auto& object : scene_.objects) outside += !object.placed;
        // In a library only members of a cycle are out of reach.
        if (emptyBuild && outside) throw cycle();
        auto& report = result.report;
        report = {{"vertices", std::to_string(result.mesh.vertexCount())}, {"triangles", std::to_string(result.mesh.triangleCount())},
            {"unit", unit_}, {"objects", std::to_string(scene_.objects.size())}, {"instances", std::to_string(scene_.instances)}};
        if (scene_.millimetres != 1) report.emplace_back("converted_to_millimetres", "true");
        AddCount(report, "mirrored_instances", scene_.mirrored);
        if (parts_.size() > 1) AddCount(report, "model_parts", parts_.size());
        AddCount(report, "part_unit_conflicts", unitConflicts_);
        if (emptyBuild) report.emplace_back("empty_build", "true");
        AddCount(report, "objects_not_built", outside);
        AddCount(report, "support_objects", supports_);
        AddCount(report, "metadata_ignored", metadata_);
        AddCount(report, "materials_ignored", materials_);
        AddCount(report, "colors_ignored", colors_);
        AddCount(report, "textures_ignored", textures_);
        AddCount(report, "property_groups_ignored", groups_);
        AddCount(report, "colored_triangles", coloured_);
        AddCount(report, "slice_stacks_ignored", slices_);
        AddCount(report, "beam_lattices_ignored", lattices_);
        AddCount(report, "beams_ignored", beams_);
        AddCount(report, "triangle_sets_ignored", sets_);
        AddCount(report, "unsupported_shapes_ignored", shapes_);
        AddCount(report, "extension_elements_ignored", other_);
        std::uint64_t unread = 0;
        for (const auto& entry : zip_.entries()) unread += !entry.directory();
        const auto used = parts_.size() + zipRelations_ + (zip_.find("[Content_Types].xml") != nullptr);
        AddCount(report, "package_parts_ignored", unread > used ? unread - used : 0);
        if (hidden() || coloured_) report.emplace_back("lossy_output", "true");
        return result;
    }

private:
    struct Pending { std::size_t owner; std::size_t part; std::uint32_t id; Transform transform; };
    static constexpr std::size_t build = static_cast<std::size_t>(-1);

    [[nodiscard]] bool hidden() const noexcept { return lattices_ || beams_ || shapes_; }
    std::string rootName() {
        const auto* relations = zip_.find("_rels/.rels");
        if (!relations) {
            if (!zip_.find(defaultModel)) throw Fail("missing_part", "The ZIP package has no 3D model; it is not a 3MF file.");
            return std::string(defaultModel);
        }
        zipRelations_ = 1;
        const auto document = zip_.read(*relations);
        Xml xml(document);
        xml.root();
        std::optional<std::string> found;
        while (xml.child()) {
            if (xml.name() == "Relationship" && xml.attribute("Type") == modelRelation) {
                if (Lowered(xml.attribute("TargetMode")) == "external") throw Fail("unsupported_variant", "The 3D model is outside the package.");
                auto name = PartName(xml.attribute("Target"));
                if (found && Lowered(*found) != Lowered(name)) throw Fail("invalid_package", "The package names more than one 3D model.");
                found = std::move(name);
            }
            xml.skip();
        }
        xml.finish();
        if (!found) throw Fail("missing_part", "The ZIP package has no 3D model; it is not a 3MF file.");
        return *found;
    }
    // Index of a model part, which is queued on first use.
    std::size_t part(const std::string& name) {
        const auto* entry = zip_.find(name);
        if (!entry) entry = zip_.find(PercentDecoded(name));
        if (!entry || entry->directory()) throw Fail("missing_part", "The package refers to a 3D model part that it does not have.");
        const auto [it, added] = partIndex_.try_emplace(entry, parts_.size());
        if (added) parts_.push_back(entry);
        return it->second;
    }
    void readPart(std::size_t index) {
        const auto document = zip_.read(*parts_[index]);
        // The secure content extension encrypts whole parts and marks them; others stay readable.
        if (document.starts_with("%3McF")) throw Fail("encrypted", "A model part of the package is encrypted.");
        Xml xml(document);
        xml.root();
        core_ = xml.space();
        if (xml.name() != "model" || !(core_.empty() || core_.starts_with(family)))
            throw Fail("unsupported_variant", "The 3D model part is not a 3MF model.");
        extensions(xml);
        const auto unit = xml.attribute("unit");
        const auto scale = UnitOf(unit);
        if (index == 0) {
            scene_.millimetres = scale;
            unit_ = unit.empty() ? "millimeter" : unit;
        } else if (scale != scene_.millimetres) {
            ++unitConflicts_; // the unit of the root part governs the package
        }
        while (xml.child()) {
            if (is(xml, "resources")) {
                while (xml.child()) resource(xml, index);
            } else if (is(xml, "build")) {
                if (index == 0) items(xml, index);
                else xml.skip(); // only the root part is built
            } else if (is(xml, "metadata")) {
                const bool title = index == 0 && xml.attribute("name") == "Title";
                ++metadata_;
                const auto text = xml.text();
                if (title && scene_.title.empty()) scene_.title = CleanName(text);
            } else {
                ++other_;
                xml.skip();
            }
        }
        xml.finish();
    }
    // Content that a required extension would change must not be read as if it were plain.
    static void extensions(const Xml& xml) {
        const auto list = xml.attribute("requiredextensions");
        std::string_view rest = list;
        while (!(rest = Trim(rest)).empty()) {
            const auto end = std::min(rest.find_first_of(" \t\r\n"), rest.size());
            const auto space = xml.resolve(rest.substr(0, end));
            rest.remove_prefix(end);
            if (space.empty()) throw Fail("invalid_syntax", "The model requires an extension that it does not declare.");
            bool known = space == coreSpace;
            for (const std::string_view name : {"production/", "material/", "slice/", "beamlattice/", "trianglesets/", "securecontent/"})
                known = known || (space.starts_with(family) && space.substr(family.size()).starts_with(name));
            if (!known) throw Fail("unsupported_variant", "The model requires an extension that this reader does not support, such as boolean, volumetric or displacement shapes.");
        }
    }
    [[nodiscard]] bool is(const Xml& xml, std::string_view name) const noexcept { return xml.name() == name && xml.space() == core_; }

    void resource(Xml& xml, std::size_t index) {
        const auto name = xml.name();
        if (is(xml, "object")) return object(xml, index);
        const auto children = [&](std::string_view wanted) {
            std::uint64_t count = 0;
            while (xml.child()) {
                count += xml.name() == wanted;
                xml.skip();
            }
            return count;
        };
        if (name == "basematerials") materials_ += children("base");
        else if (name == "colorgroup") colors_ += children("color");
        else if (name == "texture2d") { ++textures_; xml.skip(); }
        else if (name == "texture2dgroup" || name == "compositematerials" || name == "multiproperties" || name.ends_with("displayproperties")) { ++groups_; xml.skip(); }
        else if (name == "slicestack") { ++slices_; xml.skip(); }
        else { ++other_; xml.skip(); }
    }
    void object(Xml& xml, std::size_t index) {
        budget_.item();
        const auto self = scene_.objects.size();
        if (!objects_.try_emplace({index, Required(xml, "id")}, self).second) throw Fail("duplicate_object", "Two objects of the model have the same number.");
        scene_.objects.emplace_back();
        // Overlong names are cut here, not kept a million times.
        scene_.objects.back().name = CleanName(xml.attribute("name"));
        const auto type = xml.attribute("type");
        supports_ += type == "support" || type == "solidsupport";
        std::string_view ignored;
        const bool coloured = xml.raw("pid", ignored);
        bool shaped = false;
        while (xml.child()) {
            if (is(xml, "mesh") || is(xml, "components")) {
                if (shaped) throw Fail("invalid_syntax", "An object of the model has more than one shape.");
                shaped = true;
                if (xml.name() == "mesh") mesh(xml, self, coloured);
                else components(xml, self, index);
            } else if (is(xml, "metadatagroup")) {
                while (xml.child()) {
                    ++metadata_;
                    xml.skip();
                }
            } else {
                const auto name = xml.name();
                if (name == "booleanshape" || name == "displacementmesh" || name == "levelset" || name == "implicitfunction") ++shapes_;
                else ++other_;
                xml.skip();
            }
        }
    }
    void mesh(Xml& xml, std::size_t self, bool coloured) {
        auto& positions = scene_.objects[self].positions;
        auto& triangles = scene_.objects[self].triangles;
        while (xml.child()) {
            if (is(xml, "vertices")) {
                while (xml.child()) {
                    if (!is(xml, "vertex")) { ++other_; xml.skip(); continue; }
                    budget_.vertex();
                    for (const std::string_view axis : {"x", "y", "z"}) positions.push_back(Coordinate(xml, axis));
                    xml.skip();
                }
            } else if (is(xml, "triangles")) {
                while (xml.child()) {
                    if (!is(xml, "triangle")) { ++other_; xml.skip(); continue; }
                    budget_.triangle();
                    for (const std::string_view corner : {"v1", "v2", "v3"}) triangles.push_back(Required(xml, corner));
                    std::string_view ignored;
                    coloured_ += coloured || xml.raw("pid", ignored) || xml.raw("p1", ignored);
                    xml.skip();
                }
            } else if (xml.name() == "trianglesets") {
                while (xml.child()) {
                    ++sets_;
                    xml.skip();
                }
            } else if (xml.name() == "beamlattice") {
                ++lattices_;
                while (xml.child()) {
                    const bool beams = xml.name() == "beams";
                    while (xml.child()) {
                        beams_ += beams;
                        xml.skip();
                    }
                }
            } else {
                ++other_;
                xml.skip();
            }
        }
        for (const auto index : triangles)
            if (index >= positions.size() / 3) throw Fail("index_range", "A triangle refers to a vertex that does not exist.");
    }
    // A component or build item: remembered until every part has been read.
    void reference(Xml& xml, std::size_t owner, std::size_t index) {
        budget_.item();
        Pending pending{owner, index, Required(xml, "objectid"), TransformOf(xml)};
        if (const auto path = xml.attribute(productionSpace, "path"); !path.empty()) pending.part = part(PartName(path));
        pending_.push_back(pending);
    }
    void components(Xml& xml, std::size_t self, std::size_t index) {
        while (xml.child()) {
            if (is(xml, "component")) reference(xml, self, index);
            else ++other_;
            xml.skip();
        }
    }
    void items(Xml& xml, std::size_t index) {
        while (xml.child()) {
            if (!is(xml, "item")) { ++other_; xml.skip(); continue; }
            reference(xml, build, index);
            while (xml.child()) {
                if (is(xml, "metadatagroup")) {
                    while (xml.child()) {
                        ++metadata_;
                        xml.skip();
                    }
                } else {
                    ++other_;
                    xml.skip();
                }
            }
        }
    }
    void link() {
        for (const auto& pending : pending_) {
            const auto it = objects_.find({pending.part, pending.id});
            if (it == objects_.end()) throw Fail("missing_object", "The model refers to an object that it does not have.");
            scene_.objects[it->second].referenced = true;
            auto& target = pending.owner == build ? scene_.roots : scene_.objects[pending.owner].parts;
            target.push_back({it->second, pending.transform});
        }
        pending_ = {};
    }

    Limits limits_;
    Zip zip_;
    Budget budget_;
    Scene scene_;
    std::string unit_, core_;
    std::vector<const Zip::Entry*> parts_;
    std::map<const Zip::Entry*, std::size_t> partIndex_;
    std::map<std::pair<std::size_t, std::uint32_t>, std::size_t> objects_;
    std::vector<Pending> pending_;
    std::uint64_t zipRelations_ = 0, unitConflicts_ = 0, supports_ = 0, metadata_ = 0, materials_ = 0, colors_ = 0, textures_ = 0, groups_ = 0,
                  coloured_ = 0, slices_ = 0, lattices_ = 0, beams_ = 0, sets_ = 0, shapes_ = 0, other_ = 0;
};
} // namespace
} // namespace detail

ReadResult Read3mf(Bytes source, const Limits& limits) {
    return detail::Guard<ReadResult>([&] {
        if (source.size() > limits.mesh.maximumSourceBytes) throw detail::Fail("source_limit", "The source file is larger than this conversion admits.");
        return detail::Reader(source, limits).read();
    });
}
WriteResult Write3mf(const Mesh& mesh, const Limits& limits) {
    return detail::Guard<WriteResult>([&] {
        WriteResult result;
        detail::CheckWritable(mesh, result.report);
        // The XML shrinks when it is packed, so it has its own bound.
        detail::Text xml(std::min(limits.maximumExpandedBytes, detail::maximumMemberBytes / 2));
        xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"" << detail::coreSpace
            << "\">\n<resources>\n<object id=\"1\" type=\"model\"";
        if (!mesh.name.empty()) {
            if (detail::ValidUtf8(mesh.name)) xml << " name=\"" << detail::Escape(mesh.name) << "\"";
            else result.report.emplace_back("name_dropped", "true");
        }
        xml << ">\n<mesh>\n<vertices>\n";
        for (std::size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
            xml << "<vertex x=\"" << mesh.positions[i] << "\" y=\"" << mesh.positions[i + 1] << "\" z=\"" << mesh.positions[i + 2] << "\"/>\n";
        xml << "</vertices>\n<triangles>\n";
        (void)detail::EachTriangle(mesh, [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            xml << "<triangle v1=\"" << a << "\" v2=\"" << b << "\" v3=\"" << c << "\"/>\n";
        });
        xml << "</triangles>\n</mesh>\n</object>\n</resources>\n<build>\n<item objectid=\"1\"/>\n</build>\n</model>\n";
        const detail::Member members[] = {
            {"[Content_Types].xml",
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
                "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
                "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>\n</Types>\n"},
            {"_rels/.rels",
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
                "<Relationship Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\" Target=\"/3D/3dmodel.model\"/>\n</Relationships>\n"},
            {detail::defaultModel, xml.text()}};
        result.bytes = detail::WriteZip(members, limits.mesh.maximumOutputBytes);
        return result;
    });
}
bool Looks3mf(Bytes source) {
    if (!detail::LooksZip(detail::TextOf(source))) return false;
    try {
        const detail::Zip zip(detail::TextOf(source), 0);
        for (const auto& entry : zip.entries()) {
            const auto name = detail::Lowered(entry.name);
            if (name == "3d/3dmodel.model" || (name.ends_with(".model") && zip.find("_rels/.rels"))) return true;
        }
    } catch (const detail::Fail&) {
    }
    return false;
}
} // namespace arken::fmt::threemf
