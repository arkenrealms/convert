#include "arken_fmt_geo_v1/geo_support.hpp"

// FeatureCollection -> array of flat rows, one per position.
namespace arken::fmt::geo::detail {
namespace {
bool HasElevation(const Value& coordinates) noexcept { // nesting is at most four arrays after validation
    if (coordinates.kind != ValueKind::array || coordinates.array.empty()) return false;
    if (coordinates.array[0].kind != ValueKind::array) return coordinates.array.size() > 2;
    for (const auto& part : coordinates.array)
        if (HasElevation(part)) return true;
    return false;
}
struct Part {
    const Value* positions; // an array of positions, or the single position of a Point
    bool single;
};
void Parts(const Value& geometry, std::vector<Part>& out, Counts& counts) { // recursion bounded by the validator
    for (const auto& member : geometry.object)
        if (member.name != "type" && member.name != "coordinates" && member.name != "geometries")
            counts.add(member.name == "bbox" ? "bboxes_dropped" : "geometry_members_dropped");
    if (const auto* parts = Find(geometry, "geometries")) {
        for (const auto& part : parts->array) Parts(part, out, counts);
        return;
    }
    const auto& type = Find(geometry, "type")->text;
    const auto& coordinates = *Find(geometry, "coordinates");
    if (coordinates.array.empty()) return;
    if (type == "Point") {
        out.push_back({&coordinates, true});
    } else if (type == "MultiPoint" || type == "LineString") {
        out.push_back({&coordinates, false});
    } else if (type == "MultiPolygon") {
        for (const auto& polygon : coordinates.array)
            for (const auto& ring : polygon.array) out.push_back({&ring, false});
    } else {
        for (const auto& line : coordinates.array) out.push_back({&line, false});
    }
}
} // namespace

Value Flatten(const Value& collection, Budget& budget, Counts& counts) {
    const auto& features = Find(collection, "features")->array;
    bool elevation = false, shaped = false;
    for (const auto& member : collection.object)
        if (member.name != "type" && member.name != "features") counts.add(member.name == "bbox" ? "bboxes_dropped" : "collection_members_dropped");
    std::vector<std::vector<Part>> parts(features.size());
    for (std::size_t f = 0; f < features.size(); ++f) {
        const auto& geometry = *Find(features[f], "geometry");
        if (geometry.kind == ValueKind::object) Parts(geometry, parts[f], counts);
        for (const auto& part : parts[f]) {
            elevation = elevation || HasElevation(*part.positions);
            shaped = shaped || !part.single;
        }
        if (parts[f].empty()) counts.add("features_without_geometry_dropped");
        for (const auto& member : features[f].object) {
            if (member.name == "id") counts.add("feature_ids_dropped");
            else if (member.name == "bbox") counts.add("bboxes_dropped");
            else if (member.name != "type" && member.name != "geometry" && member.name != "properties") counts.add("feature_members_dropped");
        }
    }
    auto rows = Value::Array();
    for (std::size_t f = 0; f < features.size(); ++f) {
        if (parts[f].empty()) continue;
        const auto& properties = *Find(features[f], "properties");
        const auto columns = VertexColumns(features[f]);
        counts.add("coordinate_properties_dropped", columns.mismatched);
        Value shared = Value::Object(); // the feature's own flat properties, copied into each of its rows
        Counts ignored;
        std::uint64_t sharedBytes = 0;
        for (const auto& member : properties.object) {
            if (columns.consumes(member.name)) continue;
            const bool nested = member.value.kind == ValueKind::array || member.value.kind == ValueKind::object;
            budget.take(1, member.name.size() + member.value.text.size());
            Put(shared, member.name, nested ? Value::Text(ScalarText(member.value, UINT64_MAX, ignored)) : member.value);
            if (nested) {
                budget.take(0, shared.object.back().value.text.size());
                counts.add("nested_values_as_json");
            }
            const auto& stored = shared.object.back();
            sharedBytes += stored.name.size() + stored.value.text.size() + stored.value.bytes.size();
        }
        for (std::size_t p = 0; p < parts[f].size(); ++p) {
            const auto count = parts[f][p].single ? 1 : parts[f][p].positions->array.size();
            for (std::size_t i = 0; i < count; ++i) {
                const auto& position = (parts[f][p].single ? *parts[f][p].positions : parts[f][p].positions->array[i]).array;
                budget.take(1 + 6 + shared.object.size() + columns.list.size(), sharedBytes);
                if (position.size() > 3) counts.add("position_elements_dropped", position.size() - 3);
                auto row = Value::Object();
                std::unordered_set<std::string> used;
                const auto put = [&](std::string name, Value value) {
                    if (!used.insert(name).second) {
                        std::string base = "property_" + name;
                        while (!used.insert(base).second) base.insert(0, "property_");
                        name = std::move(base);
                        counts.add("renamed_properties");
                    }
                    Put(row, std::move(name), std::move(value));
                };
                put("lat", position[1]);
                put("lon", position[0]);
                if (elevation) put("ele", position.size() > 2 ? position[2] : Value::Null());
                if (shaped) {
                    put("feature", Value::Integer(static_cast<std::int64_t>(f)));
                    put("part", Value::Integer(static_cast<std::int64_t>(p)));
                }
                for (const auto& member : shared.object) {
                    // GPX and similar sources repeat the elevation as a property.
                    if (member.name == "ele" && position.size() > 2 && IsNumber(member.value) && NumberOf(member.value) == NumberOf(position[2])) continue;
                    put(member.name, member.value);
                }
                for (const auto& column : columns.list) {
                    const auto& cell = columns.at(column, p, i);
                    const std::string name = column.name == "times" ? "time" : std::string(column.name);
                    const bool nested = cell.kind == ValueKind::array || cell.kind == ValueKind::object;
                    auto value = nested ? Value::Text(ScalarText(cell, UINT64_MAX, ignored)) : cell;
                    budget.take(0, name.size() + value.text.size());
                    if (nested) counts.add("nested_values_as_json");
                    if (used.contains(name)) {
                        put("point_" + name, std::move(value));
                    } else {
                        put(name, std::move(value));
                    }
                }
                rows.array.push_back(std::move(row));
            }
        }
    }
    if (rows.array.empty()) Fail("no_points", "The file holds no position to list as a point.");
    counts.add("rows", rows.array.size());
    return rows;
}
} // namespace arken::fmt::geo::detail
