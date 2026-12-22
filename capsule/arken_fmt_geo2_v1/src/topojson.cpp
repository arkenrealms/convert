#include "internal.hpp"
#include <cmath>

// TopoJSON 1.0 reader: arcs are joined into GeoJSON geometries.
namespace arken::fmt::geo2 {
namespace detail {
namespace {
[[noreturn]] void Bad(const char* message) { Fail("invalid_topology", message); }
const std::vector<Value>& List(const Value* v, const char* message) {
    if (!v || v->kind != ValueKind::array) Bad(message);
    return v->array;
}

class TopoReader {
public:
    TopoReader(const Value& topology, Budget& budget, Counts& counts) : topology_(topology), budget_(budget), counts_(counts) {}

    Value run() {
        const auto* type = Find(topology_, "type");
        if (topology_.kind != ValueKind::object || !type || type->text != "Topology") Fail("not_topojson", "The JSON is not a TopoJSON Topology.");
        transform();
        arcs();
        const auto* objects = Find(topology_, "objects");
        if (!objects || objects->kind != ValueKind::object) Bad("The topology has no 'objects' member that is an object.");
        for (const auto& object : objects->object) {
            const std::string_view layer = objects->object.size() > 1 ? std::string_view(object.name) : std::string_view{};
            const auto* kind = Find(object.value, "type");
            if (kind && kind->text == "GeometryCollection") {
                for (const auto& member : object.value.object)
                    if (member.name != "type" && member.name != "geometries") counts_.add("collection_members_dropped");
                for (const auto& part : List(Find(object.value, "geometries"), "A GeometryCollection has no 'geometries' array.")) feature(part, layer);
            } else {
                feature(object.value, layer);
            }
        }
        std::uint64_t unused = 0;
        for (const bool used : used_) unused += !used;
        counts_.add("unused_arcs_dropped", unused);
        auto collection = MakeCollection(budget_, std::move(features_));
        for (const auto& member : topology_.object) {
            if (member.name == "bbox") {
                budget_.take(1 + member.value.array.size());
                Put(collection, "bbox", member.value);
            } else if (member.name != "type" && member.name != "objects" && member.name != "arcs" && member.name != "transform") {
                counts_.add("topology_members_dropped");
            }
        }
        return collection;
    }
    [[nodiscard]] std::size_t arcCount() const noexcept { return arcs_.size(); }
    [[nodiscard]] bool quantised() const noexcept { return quantised_; }

private:
    static double number(const Value& v) {
        if (!IsNumber(v) || !std::isfinite(NumberOf(v))) Bad("A position or transform holds something other than numbers.");
        return NumberOf(v);
    }
    void transform() {
        const auto* t = Find(topology_, "transform");
        if (!t || t->kind == ValueKind::null) return;
        const auto& scale = List(Find(*t, "scale"), "The transform has no 'scale' array.");
        const auto& translate = List(Find(*t, "translate"), "The transform has no 'translate' array.");
        if (scale.size() < 2 || translate.size() < 2) Bad("The transform does not have two scale and two translate numbers.");
        for (std::size_t i = 0; i < 2; ++i) {
            scale_[i] = number(scale[i]);
            translate_[i] = number(translate[i]);
        }
        quantised_ = true;
    }
    // A position with the transform applied to longitude and latitude; `sum` accumulates the deltas of an arc.
    Value position(const Value& v, double* sum) {
        if (v.kind != ValueKind::array || v.array.size() < 2) Bad("A position is not an array of at least two numbers.");
        budget_.take(1 + v.array.size());
        for (const auto& n : v.array) number(n);
        Value out = v;
        if (quantised_)
            for (std::size_t i = 0; i < 2; ++i) {
                double n = NumberOf(v.array[i]);
                if (sum) n = sum[i] += n;
                const double degrees = n * scale_[i] + translate_[i];
                if (!std::isfinite(degrees)) Bad("A quantised position is outside the range of numbers.");
                out.array[i] = Value::Real(degrees);
            }
        return out;
    }
    void arcs() {
        const auto* list = Find(topology_, "arcs");
        for (const auto& arc : List(list, "The topology has no 'arcs' array.")) {
            double sum[2] = {0, 0};
            std::vector<Value> points;
            const auto& source = List(&arc, "An arc is not an array of positions.");
            points.reserve(source.size());
            for (const auto& p : source) points.push_back(position(p, sum));
            arcs_.push_back(std::move(points));
        }
        used_.assign(arcs_.size(), false);
    }
    static bool same(const Value& a, const Value& b) {
        return NumberOf(a.array[0]) == NumberOf(b.array[0]) && NumberOf(a.array[1]) == NumberOf(b.array[1]);
    }
    // Joins arcs: each one starts at the last position of the one before. ~i is arc i reversed.
    Value line(const Value& indices, bool ring) {
        budget_.take(1);
        auto out = Value::Array();
        for (const auto& index : List(&indices, "The 'arcs' of a geometry do not have the nesting its type requires.")) {
            if (index.kind != ValueKind::integer) Bad("An arc index is not a whole number.");
            const bool reversed = index.integer < 0;
            const auto at = static_cast<std::uint64_t>(reversed ? ~index.integer : index.integer);
            if (at >= arcs_.size()) Bad("A geometry refers to an arc that does not exist.");
            const auto& arc = arcs_[at];
            used_[at] = true;
            if (arc.empty()) continue;
            std::uint64_t cost = 0; // shared arcs multiply: charge every copy before making it
            for (const auto& p : arc) cost += 1 + p.array.size();
            budget_.take(cost);
            if (!out.array.empty()) {
                if (!same(out.array.back(), reversed ? arc.back() : arc.front())) counts_.add("arc_joins_mismatched");
                out.array.pop_back();
            }
            if (reversed) {
                out.array.insert(out.array.end(), arc.rbegin(), arc.rend());
            } else {
                out.array.insert(out.array.end(), arc.begin(), arc.end());
            }
        }
        // Quantisation can collapse a small feature; the reference decoder repeats its first position.
        const std::size_t least = ring ? 4 : 2;
        if (!out.array.empty() && out.array.size() < least) {
            counts_.add("collapsed_lines_padded");
            budget_.take((least - out.array.size()) * (1 + out.array[0].array.size()));
            while (out.array.size() < least) out.array.push_back(Value(out.array[0]));
        }
        // Quantising twice moves the ends of a ring apart by a step or two of the grid (us-atlas 3 has such rings).
        // A wider gap is damage, which the validator rejects.
        if (ring && quantised_ && !out.array.empty() && !same(out.array.front(), out.array.back())) {
            bool near = true;
            for (std::size_t i = 0; i < 2; ++i)
                near = near && std::fabs(NumberOf(out.array.front().array[i]) - NumberOf(out.array.back().array[i])) <= 2.5 * std::fabs(scale_[i]);
            if (near) {
                counts_.add("rings_closed");
                budget_.take(1 + out.array[0].array.size());
                out.array.push_back(Value(out.array[0]));
            }
        }
        return out;
    }
    Value nested(const Value* arcs, int depth, bool ring) { // depth 0: one line
        if (!arcs) Bad("A geometry has no 'arcs' member.");
        if (!depth) return line(*arcs, ring);
        budget_.take(1);
        auto out = Value::Array();
        for (const auto& part : List(arcs, "The 'arcs' of a geometry do not have the nesting its type requires.")) out.array.push_back(nested(&part, depth - 1, ring));
        return out;
    }
    Value geometry(const Value& v, std::uint32_t depth) {
        if (depth >= models::maximumValueDepth / 2) Fail("limit_exceeded", "Geometry collections are nested more deeply than this conversion admits.");
        const auto* type = Find(v, "type");
        if (v.kind == ValueKind::null || (v.kind == ValueKind::object && (!type || type->kind == ValueKind::null))) {
            budget_.take(1);
            return Value::Null();
        }
        if (v.kind != ValueKind::object || type->kind != ValueKind::text) Bad("A geometry is not an object with a 'type'.");
        const auto& name = type->text;
        if (name == "GeometryCollection") {
            budget_.take(1);
            auto parts = Value::Array();
            for (const auto& part : List(Find(v, "geometries"), "A GeometryCollection has no 'geometries' array.")) {
                auto made = geometry(part, depth + 1);
                if (made.kind == ValueKind::null) {
                    counts_.add("null_geometries_dropped");
                } else {
                    parts.array.push_back(std::move(made));
                }
                for (const auto& member : part.object)
                    if (member.name == "properties" || member.name == "id") counts_.add("nested_properties_dropped");
            }
            return Geometry(budget_, name, std::move(parts));
        }
        if (name == "Point") {
            const auto* c = Find(v, "coordinates");
            if (!c) Bad("A Point has no 'coordinates'.");
            return Geometry(budget_, name, position(*c, nullptr));
        }
        if (name == "MultiPoint") {
            budget_.take(1);
            auto points = Value::Array();
            for (const auto& p : List(Find(v, "coordinates"), "A MultiPoint has no 'coordinates' array.")) points.array.push_back(position(p, nullptr));
            return Geometry(budget_, name, std::move(points));
        }
        const auto* arcs = Find(v, "arcs");
        if (name == "LineString") return Geometry(budget_, name, nested(arcs, 0, false));
        if (name == "MultiLineString") return Geometry(budget_, name, nested(arcs, 1, false));
        if (name == "Polygon") return Geometry(budget_, name, nested(arcs, 1, true));
        if (name == "MultiPolygon") return Geometry(budget_, name, nested(arcs, 2, true));
        Bad("A geometry has a type that TopoJSON does not define (type names are case-sensitive).");
    }
    void feature(const Value& v, std::string_view layer) {
        auto made = geometry(v, 0);
        std::optional<Value> id;
        Properties properties(budget_, counts_);
        for (const auto& member : v.object) {
            if (member.name == "id") {
                if (member.value.kind == ValueKind::null) continue;
                if (member.value.kind != ValueKind::text && !IsNumber(member.value)) Bad("A geometry id is neither a string nor a number.");
                budget_.take(1, member.value.text.size());
                id = member.value;
            } else if (member.name == "properties") {
                if (member.value.kind == ValueKind::null) continue;
                if (member.value.kind != ValueKind::object) Bad("The 'properties' of a geometry are not an object.");
                for (const auto& property : member.value.object) {
                    charge(property.value);
                    properties.add(property.name, property.value);
                }
            } else if (member.name == "bbox") {
                counts_.add("bounding_boxes_dropped");
            } else if (member.name != "type" && member.name != "arcs" && member.name != "coordinates" && member.name != "geometries") {
                counts_.add("geometry_members_dropped");
            }
        }
        if (!layer.empty()) properties.add("folder", MakeText(budget_, layer)); // the grouping property of the KML reader
        features_.array.push_back(MakeFeature(budget_, std::move(id), std::move(made), properties.take()));
    }
    void charge(const Value& v) { // depth was bounded by the JSON reader
        budget_.take(1, v.text.size());
        for (const auto& item : v.array) charge(item);
        for (const auto& member : v.object) {
            budget_.take(0, member.name.size());
            charge(member.value);
        }
    }

    const Value& topology_;
    Budget& budget_;
    Counts& counts_;
    bool quantised_ = false;
    double scale_[2] = {1, 1}, translate_[2] = {0, 0};
    std::vector<std::vector<Value>> arcs_;
    std::vector<bool> used_;
    Value features_ = Value::Array();
};
} // namespace
} // namespace detail

DecodeResult DecodeTopoJson(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        if (!ValidUtf8(text)) Fail("invalid_text", "The file is not UTF-8 text.");
        Counts counts;
        // The parsed topology and the features built from it each fit the budget; both are in memory at once.
        Budget parsing(limits), budget(limits);
        const auto topology = ParseJson(text, parsing, counts);
        TopoReader reader(topology, budget, counts);
        auto collection = reader.run();
        Shape shape;
        ValidateCollection(collection, counts, shape);
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)},
            {"arcs", std::to_string(reader.arcCount())}, {"quantised", reader.quantised() ? "true" : "false"}};
        Finish(result, std::move(collection), budget, counts, options);
    });
}
} // namespace arken::fmt::geo2
