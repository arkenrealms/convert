#include "scene.hpp"
#include "xml.hpp"
#include "zip.hpp"
#include <cmath>
#include <map>
#include <numbers>
#include <optional>

namespace arken::fmt::threemf {
namespace detail {
namespace {
double UnitOf(std::string_view name) {
    if (name.empty() || name == "millimeter" || name == "millimeters" || name == "mm") return 1;
    if (name == "inch") return 25.4;
    if (name == "feet" || name == "foot") return 304.8;
    if (name == "meter") return 1000;
    if (name == "centimeter") return 10;
    if (name == "micrometer" || name == "micron") return 0.001;
    throw Fail("invalid_syntax", "The model names an unknown unit.");
}
// The member that holds the model: the only .amf file, or else the only file.
const Zip::Entry& ModelOf(const Zip& zip) {
    const Zip::Entry *named = nullptr, *any = nullptr;
    std::size_t namedCount = 0, count = 0;
    for (const auto& entry : zip.entries()) {
        if (entry.directory()) continue;
        ++count;
        any = &entry;
        if (Lowered(entry.name).ends_with(".amf")) { ++namedCount; named = &entry; }
    }
    if (namedCount > 1) throw Fail("invalid_package", "The ZIP archive has more than one AMF file.");
    if (namedCount == 1) return *named;
    if (count == 1) return *any;
    throw Fail("missing_part", "The ZIP archive has no AMF file.");
}

class Reader {
public:
    explicit Reader(const Limits& limits) : limits_(limits), budget_(limits) {}
    ReadResult read(std::string_view document) {
        Xml xml(document);
        xml.root();
        if (Lowered(xml.name()) != "amf") throw Fail("wrong_magic", "The source is not an AMF model.");
        const auto unit = Lowered(Trim(xml.attribute("unit")));
        scene_.millimetres = UnitOf(unit);
        while (xml.child()) {
            if (xml.name() == "object") object(xml);
            else if (xml.name() == "constellation") constellation(xml);
            else if (xml.name() == "metadata") {
                ++metadata_;
                const bool name = xml.attribute("type") == "name";
                const auto text = xml.text();
                if (name && scene_.title.empty()) scene_.title = CleanName(text);
            } else if (xml.name() == "material") { ++materials_; xml.skip(); }
            else if (xml.name() == "texture") { ++textures_; xml.skip(); }
            else { ++other_; xml.skip(); }
        }
        xml.finish();

        for (const auto& pending : pending_) {
            const auto it = ids_.find(pending.id);
            if (it == ids_.end()) throw Fail("missing_object", "The model refers to an object that it does not have.");
            scene_.objects[it->second].referenced = true;
            scene_.objects[pending.owner].parts.push_back({it->second, pending.transform});
        }
        pending_ = {};
        // Whatever nothing else places stands on its own; an object outside every constellation has no
        // stated place and is kept where it was stored.
        std::uint64_t outside = 0;
        for (std::size_t i = 0; i < scene_.objects.size(); ++i) {
            if (scene_.objects[i].referenced) continue;
            scene_.roots.push_back({i, {}});
            outside += constellations_ && !scene_.objects[i].positions.empty();
        }
        const auto cycle = [] { return Fail("component_cycle", "An object of the model contains itself."); };
        if (scene_.roots.empty() && !scene_.objects.empty()) throw cycle();
        ReadResult result;
        result.mesh = Merge(scene_, limits_);
        // Only members of a cycle are out of reach of the roots.
        for (const auto& object : scene_.objects)
            if (!object.placed) throw cycle();
        auto& report = result.report;
        report = {{"vertices", std::to_string(result.mesh.vertexCount())}, {"triangles", std::to_string(result.mesh.triangleCount())},
            {"unit", unit.empty() ? "millimeter" : unit}, {"objects", std::to_string(scene_.objects.size() - constellations_)},
            {"instances", std::to_string(scene_.instances)}};
        if (scene_.millimetres != 1) report.emplace_back("converted_to_millimetres", "true");
        AddCount(report, "constellations", constellations_);
        AddCount(report, "objects_outside_constellations", outside);
        AddCount(report, "mirrored_instances", scene_.mirrored);
        if (volumes_ > 1) AddCount(report, "volumes_merged", volumes_);
        AddCount(report, "non_part_volumes_included", modifiers_);
        AddCount(report, "metadata_ignored", metadata_);
        AddCount(report, "materials_ignored", materials_);
        AddCount(report, "volumes_with_material", assigned_);
        AddCount(report, "colors_ignored", colors_);
        AddCount(report, "textures_ignored", textures_);
        AddCount(report, "texture_mapped_triangles", mapped_);
        AddCount(report, "curved_vertex_normals_ignored", normals_);
        AddCount(report, "curved_edges_ignored", edges_);
        AddCount(report, "extension_elements_ignored", other_);
        if (assigned_ || colors_ || mapped_ || normals_ || edges_) report.emplace_back("lossy_output", "true");
        return result;
    }

private:
    struct Pending { std::size_t owner; std::uint32_t id; Transform transform; };

    std::size_t declare(Xml& xml) {
        budget_.item();
        const auto self = scene_.objects.size();
        std::string_view text;
        if (!xml.raw("id", text)) throw Fail("invalid_syntax", "An object or constellation has no number.");
        if (!ids_.try_emplace(Index(text), self).second) throw Fail("duplicate_object", "Two objects of the model have the same number.");
        scene_.objects.emplace_back();
        return self;
    }
    void object(Xml& xml) {
        const auto self = declare(xml);
        while (xml.child()) {
            if (xml.name() == "mesh") mesh(xml, scene_.objects[self]);
            else if (xml.name() == "metadata") {
                ++metadata_;
                const bool name = xml.attribute("type") == "name";
                const auto text = xml.text();
                if (name) scene_.objects[self].name = CleanName(text);
            } else if (xml.name() == "color") { ++colors_; xml.skip(); }
            else { ++other_; xml.skip(); }
        }
    }
    void mesh(Xml& xml, Object& object) {
        const auto base = object.positions.size() / 3, first = object.triangles.size();
        while (xml.child()) {
            if (xml.name() == "vertices") {
                while (xml.child()) {
                    if (xml.name() == "vertex") vertex(xml, object);
                    else if (xml.name() == "edge") { ++edges_; xml.skip(); }
                    else { ++other_; xml.skip(); }
                }
            } else if (xml.name() == "volume") {
                ++volumes_;
                volume(xml, object);
            } else {
                ++other_;
                xml.skip();
            }
        }
        const auto count = object.positions.size() / 3 - base;
        for (auto i = first; i < object.triangles.size(); ++i) {
            if (object.triangles[i] >= count) throw Fail("index_range", "A triangle refers to a vertex that does not exist.");
            object.triangles[i] += static_cast<std::uint32_t>(base);
        }
    }
    // Reads the numeric children that `names` lists into `values`; false when one is missing.
    template <class Value, class Parse, std::size_t N, class Other>
    static bool fields(Xml& xml, const std::string_view (&names)[N], Value (&values)[N], Parse parse, Other other) {
        unsigned seen = 0;
        while (xml.child()) {
            std::size_t k = 0;
            while (k < N && xml.name() != names[k]) ++k;
            if (k == N) { other(); continue; }
            if (seen & (1u << k)) throw Fail("invalid_syntax", "A vertex, triangle or instance repeats a value.");
            seen |= 1u << k;
            values[k] = parse(xml.text());
        }
        return seen == (1u << N) - 1;
    }
    void vertex(Xml& xml, Object& object) {
        budget_.vertex();
        bool placed = false;
        while (xml.child()) {
            if (xml.name() == "coordinates") {
                static constexpr std::string_view names[] = {"x", "y", "z"};
                double p[3] = {};
                if (placed || !fields(xml, names, p, Number, [&] { ++other_; xml.skip(); }))
                    throw Fail("invalid_syntax", "A vertex does not have three coordinates.");
                object.positions.insert(object.positions.end(), p, p + 3);
                placed = true;
            } else if (xml.name() == "color") { ++colors_; xml.skip(); }
            else if (xml.name() == "normal") { ++normals_; xml.skip(); }
            else { ++other_; xml.skip(); }
        }
        if (!placed) throw Fail("invalid_syntax", "A vertex does not have three coordinates.");
    }
    void volume(Xml& xml, Object& object) {
        bool modifier = xml.attribute("type") == "support";
        std::string_view material;
        assigned_ += xml.raw("materialid", material);
        while (xml.child()) {
            if (xml.name() == "triangle") {
                budget_.triangle();
                static constexpr std::string_view names[] = {"v1", "v2", "v3"};
                std::uint32_t v[3] = {};
                const bool complete = fields(xml, names, v, Index, [&] {
                    if (xml.name() == "color") ++colors_;
                    else if (xml.name() == "texmap" || xml.name() == "map") ++mapped_;
                    else ++other_;
                    xml.skip();
                });
                if (!complete) throw Fail("invalid_syntax", "A triangle does not have three corners.");
                object.triangles.insert(object.triangles.end(), v, v + 3);
            } else if (xml.name() == "metadata") {
                ++metadata_;
                // Slic3r and PrusaSlicer mark volumes that change settings instead of being printed.
                const auto type = xml.attribute("type");
                const auto text = Trim(xml.text());
                modifier = modifier || (type == "slic3r.modifier" && text == "1") || (type == "slic3r.volume_type" && text != "ModelPart");
            } else if (xml.name() == "color") { ++colors_; xml.skip(); }
            else { ++other_; xml.skip(); }
        }
        modifiers_ += modifier;
    }
    void constellation(Xml& xml) {
        const auto self = declare(xml);
        ++constellations_;
        while (xml.child()) {
            if (xml.name() == "instance") instance(xml, self);
            else if (xml.name() == "metadata") { ++metadata_; xml.skip(); }
            else { ++other_; xml.skip(); }
        }
    }
    void instance(Xml& xml, std::size_t self) {
        budget_.item();
        std::string_view id;
        if (!xml.raw("objectid", id)) throw Fail("invalid_syntax", "An instance does not name its object.");
        Pending pending{self, Index(id), {}};
        // The last seven are Slic3r's and PrusaSlicer's additions.
        static constexpr std::string_view names[] = {"deltax", "deltay", "deltaz", "rx", "ry", "rz", "scale", "scalex", "scaley", "scalez", "mirrorx", "mirrory", "mirrorz"};
        double v[13] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1};
        (void)fields(xml, names, v, Number, [&] { ++other_; xml.skip(); });
        // Scale, then turn about x, y and z in this order, then move.
        Transform scale;
        for (std::size_t k = 0; k < 3; ++k) scale.m[k * 4] = v[6] * v[7 + k] * v[10 + k];
        auto& out = pending.transform;
        out = scale;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            double sine = 0, cosine = 0;
            Turn(v[3 + axis], sine, cosine);
            const auto a = (axis + 1) % 3, b = (axis + 2) % 3;
            Transform turn;
            turn.m[a * 3 + a] = turn.m[b * 3 + b] = cosine;
            turn.m[a * 3 + b] = sine;
            turn.m[b * 3 + a] = -sine;
            out = Then(out, turn);
        }
        for (std::size_t k = 0; k < 3; ++k) out.m[9 + k] = v[k];
        pending_.push_back(pending);
    }
    // Exact for multiples of 90 degrees.
    static void Turn(double degrees, double& sine, double& cosine) noexcept {
        degrees = std::fmod(degrees, 360.0);
        if (degrees < 0) degrees += 360;
        if (degrees == 0 || degrees == 360) { sine = 0; cosine = 1; }
        else if (degrees == 90) { sine = 1; cosine = 0; }
        else if (degrees == 180) { sine = 0; cosine = -1; }
        else if (degrees == 270) { sine = -1; cosine = 0; }
        else {
            sine = std::sin(degrees * std::numbers::pi / 180);
            cosine = std::cos(degrees * std::numbers::pi / 180);
        }
    }

    Limits limits_;
    Budget budget_;
    Scene scene_;
    std::map<std::uint32_t, std::size_t> ids_;
    std::vector<Pending> pending_;
    std::uint64_t constellations_ = 0, volumes_ = 0, modifiers_ = 0, metadata_ = 0, materials_ = 0, assigned_ = 0, colors_ = 0, textures_ = 0, mapped_ = 0, normals_ = 0, edges_ = 0, other_ = 0;
};
} // namespace
} // namespace detail

ReadResult ReadAmf(Bytes source, const Limits& limits) {
    return detail::Guard<ReadResult>([&] {
        if (source.size() > limits.mesh.maximumSourceBytes) throw detail::Fail("source_limit", "The source file is larger than this conversion admits.");
        const auto text = detail::TextOf(source);
        if (!detail::LooksZip(text)) return detail::Reader(limits).read(text);
        detail::Zip zip(text, limits.maximumExpandedBytes);
        const auto document = zip.read(detail::ModelOf(zip));
        auto result = detail::Reader(limits).read(document);
        result.report.emplace_back("compressed", "true");
        std::uint64_t files = 0;
        for (const auto& entry : zip.entries()) files += !entry.directory();
        detail::AddCount(result.report, "package_parts_ignored", files - 1);
        return result;
    });
}
WriteResult WriteAmf(const Mesh& mesh, const Limits& limits) {
    return detail::Guard<WriteResult>([&] {
        WriteResult result;
        detail::CheckWritable(mesh, result.report);
        detail::Text xml(limits.mesh.maximumOutputBytes);
        xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<amf unit=\"millimeter\" version=\"1.1\">\n<object id=\"1\">\n";
        if (!mesh.name.empty()) {
            if (detail::ValidUtf8(mesh.name)) xml << "<metadata type=\"name\">" << detail::Escape(mesh.name) << "</metadata>\n";
            else result.report.emplace_back("name_dropped", "true");
        }
        xml << "<mesh>\n<vertices>\n";
        for (std::size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
            xml << "<vertex><coordinates><x>" << mesh.positions[i] << "</x><y>" << mesh.positions[i + 1] << "</y><z>" << mesh.positions[i + 2]
                << "</z></coordinates></vertex>\n";
        xml << "</vertices>\n<volume>\n";
        (void)detail::EachTriangle(mesh, [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            xml << "<triangle><v1>" << a << "</v1><v2>" << b << "</v2><v3>" << c << "</v3></triangle>\n";
        });
        xml << "</volume>\n</mesh>\n</object>\n</amf>\n";
        const auto* bytes = reinterpret_cast<const std::byte*>(xml.text().data());
        result.bytes.assign(bytes, bytes + xml.text().size());
        return result;
    });
}
bool LooksAmf(Bytes source) {
    const auto text = detail::TextOf(source);
    try {
        if (detail::LooksZip(text)) return detail::Lowered(detail::ModelOf(detail::Zip(text, 0)).name).ends_with(".amf");
        if (text.size() < 4 || (detail::Trim(text).substr(0, 1) != "<" && !text.starts_with("\xef\xbb\xbf"))) return false;
        detail::Xml xml(text);
        xml.root();
        return detail::Lowered(xml.name()) == "amf";
    } catch (const detail::Fail&) {
        return false;
    }
}
} // namespace arken::fmt::threemf
