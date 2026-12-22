#include "arken_fmt_geo_v1/geo_support.hpp"
#include <algorithm>
#include <cmath>

// RFC 7946 validation, the shared model builders and the GeoJSON entry points.
namespace arken::fmt::geo {
namespace detail {
namespace {
bool Finite(const Value& v) noexcept { return IsNumber(v) && std::isfinite(NumberOf(v)); }
bool SamePosition(const Value& a, const Value& b) noexcept {
    return std::equal(a.array.begin(), a.array.end(), b.array.begin(), b.array.end(),
        [](const Value& x, const Value& y) { return NumberOf(x) == NumberOf(y); });
}

class Validator {
public:
    Validator(Counts& counts, Shape& shape) : counts_(counts), shape_(shape) {}

    void collection(const Value& v) {
        forbid(v, {"coordinates", "geometries", "geometry", "properties"}, "A FeatureCollection");
        bbox(v);
        const auto* features = Find(v, "features");
        if (!features || features->kind != ValueKind::array) Fail("invalid_feature", "A FeatureCollection has no 'features' array.");
        for (const auto& feature : features->array) this->feature(feature);
        counts_.add("positions_with_extra_elements", extra_);
        counts_.add("positions_out_of_range", range_);
    }
    void feature(const Value& v) {
        const auto* type = Find(v, "type");
        if (!type || type->kind != ValueKind::text || type->text != "Feature")
            Fail("invalid_feature", "An element of 'features' is not an object of type Feature.");
        forbid(v, {"coordinates", "geometries", "features"}, "A Feature");
        bbox(v);
        if (const auto* id = Find(v, "id"); id && id->kind != ValueKind::text && !Finite(*id))
            Fail("invalid_feature", "A Feature id is neither a string nor a number.");
        const auto* geometry = Find(v, "geometry");
        if (!geometry) Fail("invalid_feature", "A Feature has no 'geometry' member.");
        if (geometry->kind != ValueKind::null) this->geometry(*geometry, 0);
        const auto* properties = Find(v, "properties");
        if (!properties || (properties->kind != ValueKind::null && properties->kind != ValueKind::object))
            Fail("invalid_feature", "A Feature has no 'properties' member that is an object or null.");
        ++shape_.features;
    }

private:
    static void forbid(const Value& v, std::initializer_list<std::string_view> names, const char* what) {
        for (const auto name : names)
            if (Find(v, name)) Fail("forbidden_member", std::string(what) + " must not have a '" + std::string(name) + "' member.");
    }
    static void bbox(const Value& v) {
        const auto* box = Find(v, "bbox");
        if (!box) return;
        const auto size = box->array.size();
        if (box->kind != ValueKind::array || size < 4 || size % 2 || !std::all_of(box->array.begin(), box->array.end(), Finite))
            Fail("invalid_bbox", "A 'bbox' is not an array of 4 or 6 numbers.");
        // West may exceed east: the box then crosses the antimeridian.
        if (NumberOf(box->array[1]) > NumberOf(box->array[size / 2 + 1])) Fail("invalid_bbox", "The south edge of a 'bbox' is north of its north edge.");
    }
    void position(const Value& v) {
        if (v.kind != ValueKind::array || v.array.size() < 2) Fail("invalid_position", "A position is not an array of at least two numbers.");
        if (!std::all_of(v.array.begin(), v.array.end(), Finite)) Fail("invalid_position", "A position holds something other than numbers.");
        if (v.array.size() > 3) ++extra_;
        if (std::fabs(NumberOf(v.array[0])) > 180 || std::fabs(NumberOf(v.array[1])) > 90) ++range_;
        ++shape_.positions;
    }
    static const std::vector<Value>& list(const Value& v) {
        if (v.kind != ValueKind::array) Fail("invalid_geometry", "The 'coordinates' of a geometry do not have the nesting its type requires.");
        return v.array;
    }
    void positions(const Value& v) {
        for (const auto& p : list(v)) position(p);
    }
    void line(const Value& v, bool optional) {
        if (list(v).empty() && optional) return;
        if (v.array.size() < 2) Fail("invalid_geometry", "A line has fewer than two positions.");
        positions(v);
    }
    void polygon(const Value& v, bool optional) {
        if (list(v).empty() && !optional) Fail("invalid_geometry", "A polygon has no exterior ring.");
        bool exterior = true;
        for (const auto& ring : v.array) {
            if (list(ring).size() < 4) Fail("invalid_ring", "A polygon ring has fewer than four positions.");
            positions(ring);
            if (!SamePosition(ring.array.front(), ring.array.back())) Fail("invalid_ring", "A polygon ring is not closed: its first and last positions differ.");
            if (const double area = RingArea(ring); area != 0 && (area > 0) != exterior) counts_.add("rings_against_right_hand_rule");
            exterior = false;
        }
    }
    void geometry(const Value& v, std::uint32_t depth) {
        if (depth >= models::maximumValueDepth / 2) Fail("limit_exceeded", "Geometry collections are nested more deeply than this conversion admits.");
        const auto* type = Find(v, "type");
        if (!type || type->kind != ValueKind::text) Fail("invalid_geometry", "A geometry is not an object with a 'type'.");
        forbid(v, {"geometry", "properties", "features"}, "A geometry");
        bbox(v);
        const auto& name = type->text;
        if (name == "GeometryCollection") {
            const auto* parts = Find(v, "geometries");
            if (!parts || parts->kind != ValueKind::array) Fail("invalid_geometry", "A GeometryCollection has no 'geometries' array.");
            for (const auto& part : parts->array) geometry(part, depth + 1);
            return;
        }
        const bool known = name == "Point" || name == "MultiPoint" || name == "LineString" || name == "MultiLineString" || name == "Polygon"
            || name == "MultiPolygon";
        if (!known) Fail("invalid_geometry", "A geometry has a type that GeoJSON does not define (type names are case-sensitive).");
        const auto* coordinates = Find(v, "coordinates");
        if (!coordinates) Fail("invalid_geometry", "A geometry has no 'coordinates' member.");
        if (list(*coordinates).empty()) {
            counts_.add("empty_geometries"); // RFC 7946 section 3.1: may be read as a null object
        } else if (name == "Point") {
            position(*coordinates);
        } else if (name == "MultiPoint") {
            positions(*coordinates);
        } else if (name == "LineString") {
            line(*coordinates, true);
        } else if (name == "Polygon") {
            polygon(*coordinates, true);
        } else {
            for (const auto& part : coordinates->array)
                name == "MultiLineString" ? line(part, false) : polygon(part, false);
        }
    }

    Counts& counts_;
    Shape& shape_;
    std::uint64_t extra_ = 0, range_ = 0;
};

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
std::optional<double> Cell(const Value& v) {
    if (IsNumber(v)) return std::isfinite(NumberOf(v)) ? std::optional(NumberOf(v)) : std::nullopt;
    return v.kind == ValueKind::text ? ParseReal(v.text) : std::nullopt;
}
bool Blank(const Value& v) { return v.kind == ValueKind::null || (v.kind == ValueKind::text && Trim(v.text).empty()); }

// Flat rows (latitude and longitude columns) to Point features.
Value RowsToCollection(const Value& rows, Budget& budget, Counts& counts) {
    auto features = Value::Array();
    budget.take(3);
    features.array.reserve(rows.array.size());
    for (const auto& row : rows.array) {
        const Value* lat = nullptr;
        const Value* lon = nullptr;
        const Value* ele = nullptr;
        for (const auto& member : row.object) {
            const auto name = LowerAscii(member.name);
            if (!lat && (name == "lat" || name == "latitude")) lat = &member.value;
            if (!lon && (name == "lon" || name == "lng" || name == "long" || name == "longitude")) lon = &member.value;
            if (!ele && (name == "ele" || name == "elevation" || name == "alt" || name == "altitude")) ele = &member.value;
        }
        const auto y = lat ? Cell(*lat) : std::nullopt, x = lon ? Cell(*lon) : std::nullopt;
        if (row.kind != ValueKind::object || !x || !y)
            Fail("not_geographic", "The data is an array whose elements are not all objects with numeric latitude and longitude (lat, lon) members.");
        const auto z = ele ? Cell(*ele) : std::nullopt;
        auto properties = Value::Object();
        for (const auto& member : row.object) {
            if (&member.value == lat || &member.value == lon) continue;
            if (&member.value == ele && (z || Blank(*ele))) continue;
            std::uint64_t bytes = member.name.size() + member.value.text.size(), nodes = 1;
            if (member.value.kind == ValueKind::array || member.value.kind == ValueKind::object) {
                // Rows are flat; a nested cell is carried as its JSON text.
                Put(properties, member.name, Value::Text(ScalarText(member.value, UINT64_MAX, counts)));
                bytes += properties.object.back().value.text.size();
                counts.add("nested_values_as_json");
            } else {
                Put(properties, member.name, member.value);
            }
            budget.take(nodes, bytes);
        }
        features.array.push_back(MakeFeature(budget, std::nullopt, Geometry(budget, "Point", Position(budget, *x, *y, z)), std::move(properties)));
    }
    auto collection = Value::Object();
    Put(collection, "type", Value::Text("FeatureCollection"));
    Put(collection, "features", std::move(features));
    counts.add("rows_as_points", rows.array.size());
    return collection;
}
bool IsGeometryType(std::string_view name) noexcept {
    return name == "Point" || name == "MultiPoint" || name == "LineString" || name == "MultiLineString" || name == "Polygon" || name == "MultiPolygon"
        || name == "GeometryCollection";
}
} // namespace

double RingArea(const Value& ring) noexcept {
    double area = 0;
    if (ring.array.empty()) return 0;
    // Relative to the first position, which keeps small rings far from the origin accurate.
    const double x0 = NumberOf(ring.array[0].array[0]), y0 = NumberOf(ring.array[0].array[1]);
    for (std::size_t i = 1; i < ring.array.size(); ++i) {
        const auto &a = ring.array[i - 1].array, &b = ring.array[i].array;
        area += (NumberOf(a[0]) - x0) * (NumberOf(b[1]) - y0) - (NumberOf(b[0]) - x0) * (NumberOf(a[1]) - y0);
    }
    return area / 2;
}

Value MakeText(Budget& budget, std::string_view text) {
    budget.take(1, text.size());
    return Value::Text(std::string(text));
}
Value Position(Budget& budget, double lon, double lat, std::optional<double> ele) {
    budget.take(ele ? 4 : 3);
    auto position = Value::Array();
    position.array.reserve(ele ? 3 : 2);
    position.array.push_back(Value::Real(lon));
    position.array.push_back(Value::Real(lat));
    if (ele) position.array.push_back(Value::Real(*ele));
    return position;
}
Value Geometry(Budget& budget, std::string_view type, Value coordinates) {
    budget.take(2, 32);
    auto geometry = Value::Object();
    geometry.object.reserve(2);
    Put(geometry, "type", Value::Text(std::string(type)));
    Put(geometry, type == "GeometryCollection" ? "geometries" : "coordinates", std::move(coordinates));
    return geometry;
}
Value MakeFeature(Budget& budget, std::optional<Value> id, Value geometry, Value properties) {
    budget.take(5, 64);
    auto feature = Value::Object();
    feature.object.reserve(4);
    Put(feature, "type", Value::Text("Feature"));
    if (id) Put(feature, "id", std::move(*id));
    Put(feature, "geometry", std::move(geometry));
    Put(feature, "properties", std::move(properties));
    return feature;
}
Value TypedText(Budget& budget, std::string_view type, std::string_view text, Counts& counts) {
    if (type == "integer") {
        if (const auto v = ParseInteger(text)) {
            budget.take(1);
            return Value::Integer(*v);
        }
    } else if (type == "real") {
        if (const auto v = ParseReal(text)) {
            budget.take(1);
            return Value::Real(*v);
        }
    } else if (type == "boolean") {
        const auto word = Trim(text);
        if (word == "true" || word == "1" || word == "false" || word == "0") {
            budget.take(1);
            return Value::Boolean(word == "true" || word == "1");
        }
    } else {
        return MakeText(budget, text);
    }
    counts.add("typed_values_kept_as_text");
    return MakeText(budget, text);
}

void Properties::add(std::string_view name, Value value) {
    std::string unique(name);
    if (index_.contains(unique)) {
        auto& suffix = next_[unique];
        std::string candidate;
        do {
            suffix = suffix ? suffix + 1 : 2;
            candidate = std::string(name) + "_" + std::to_string(suffix);
        } while (index_.contains(candidate));
        unique = std::move(candidate);
        counts_.add("renamed_properties");
    }
    budget_.take(1, 3 * unique.size());
    index_.emplace(unique, object_.object.size());
    Put(object_, std::move(unique), std::move(value));
}
Value* Properties::find(std::string_view name) {
    const auto it = index_.find(std::string(name));
    return it == index_.end() ? nullptr : &object_.object[it->second].value;
}

void ValidateCollection(const Value& collection, Counts& counts, Shape& shape) { Validator(counts, shape).collection(collection); }

Value Collection(Value value, Budget& budget, Counts& counts) {
    const auto* type = Find(value, "type");
    if (value.kind != ValueKind::object || !type || type->kind != ValueKind::text)
        Fail("not_geojson", "The JSON is not a GeoJSON object: it has no 'type' member.");
    const auto name = type->text;
    if (name == "FeatureCollection") return value;
    if (name == "Topology") Fail("unsupported_variant", "The file is TopoJSON, which is not supported.");
    if (IsGeometryType(name)) {
        counts.add("wrapped_geometry");
        value = MakeFeature(budget, std::nullopt, std::move(value), Value::Null());
    } else if (name == "Feature") {
        counts.add("wrapped_feature");
    } else {
        Fail("not_geojson", "The 'type' of the JSON object is not a GeoJSON type.");
    }
    budget.take(3);
    auto collection = Value::Object();
    Put(collection, "type", Value::Text("FeatureCollection"));
    auto features = Value::Array();
    features.array.push_back(std::move(value));
    Put(collection, "features", std::move(features));
    return collection;
}

const Value& EncoderInput(const Value& value, Value& storage, const registry::Limits& limits, Counts& counts) {
    Budget budget(limits);
    const Value* input = &value;
    if (value.kind == ValueKind::array) {
        storage = RowsToCollection(value, budget, counts);
        input = &storage;
    } else if (const auto* type = Find(value, "type"); !type || type->kind != ValueKind::text || type->text != "FeatureCollection") {
        storage = Collection(value, budget, counts);
        input = &storage;
    }
    Counts ignored;
    Shape shape;
    ValidateCollection(*input, input == &storage ? counts : ignored, shape);
    return *input;
}

namespace {
void InRange(const Value& coordinates, std::uint32_t depth) {
    if (coordinates.array.empty() || depth > 4) return;
    if (coordinates.array[0].kind == ValueKind::array) {
        for (const auto& part : coordinates.array) InRange(part, depth + 1);
    } else if (std::fabs(NumberOf(coordinates.array[0])) > 180 || std::fabs(NumberOf(coordinates.array[1])) > 90) {
        Fail("coordinate_range", "A position lies outside longitude -180..180 or latitude -90..90; this format only holds WGS 84 degrees.");
    }
}
void GeometryInRange(const Value& geometry) { // nesting was bounded by the validator
    if (const auto* parts = Find(geometry, "geometries"))
        for (const auto& part : parts->array) GeometryInRange(part);
    if (const auto* coordinates = Find(geometry, "coordinates")) InRange(*coordinates, 0);
}
} // namespace

void RequireWgs84(const Value& collection) {
    if (const auto* crs = Find(collection, "crs"); crs && crs->kind != ValueKind::null) {
        const auto* properties = Find(*crs, "properties");
        const auto* name = properties ? Find(*properties, "name") : nullptr;
        const auto text = name && name->kind == ValueKind::text ? LowerAscii(name->text) : std::string();
        const bool wgs84 = text.ends_with("crs84") || text.ends_with(":4326") || text.ends_with("/4326") || text.ends_with(":4979");
        if (!wgs84) Fail("unsupported_crs", "The data names a coordinate reference system other than WGS 84; reproject it first.");
    }
    for (const auto& feature : Find(collection, "features")->array) GeometryInRange(*Find(feature, "geometry"));
}

Columns VertexColumns(const Value& feature) {
    Columns out;
    const auto& properties = *Find(feature, "properties");
    const auto& geometry = *Find(feature, "geometry");
    if (properties.kind != ValueKind::object || geometry.kind != ValueKind::object) return out;
    const auto& type = Find(geometry, "type")->text;
    if (type != "LineString" && type != "MultiPoint" && type != "MultiLineString") return out;
    out.nested = type == "MultiLineString";
    const auto& coordinates = *Find(geometry, "coordinates");
    const auto parallel = [&](const Value& column) {
        if (column.kind != ValueKind::array || column.array.size() != coordinates.array.size()) return false;
        if (!out.nested) return true;
        for (std::size_t i = 0; i < column.array.size(); ++i)
            if (column.array[i].kind != ValueKind::array || column.array[i].array.size() != coordinates.array[i].array.size()) return false;
        return true;
    };
    if (const auto* columns = Find(properties, "coordinateProperties"); columns && columns->kind == ValueKind::object) {
        for (const auto& member : columns->object) {
            if (parallel(member.value)) {
                out.list.push_back({member.name, &member.value});
            } else {
                ++out.mismatched;
            }
        }
        out.consumed.push_back("coordinateProperties");
    } else if (const auto* times = Find(properties, "coordTimes"); times && parallel(*times)) {
        out.list.push_back({"times", times});
        out.consumed.push_back("coordTimes");
    }
    return out;
}

void CheckSource(registry::Bytes source, const registry::Limits& limits) {
    if (source.empty()) Fail("empty_source", "The source file is empty.");
    if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The source file is larger than this conversion admits.");
}
void Finish(DecodeResult& result, Value collection, Budget& budget, Counts& counts, const DecodeOptions& options) {
    if (options.flattenPoints) collection = Flatten(collection, budget, counts);
    result.value = std::move(collection);
    const auto more = counts.report();
    result.report.insert(result.report.end(), more.begin(), more.end());
}
void Finish(EncodeResult& result, const Output& out, const Counts& counts) {
    const auto* first = reinterpret_cast<const std::byte*>(out.text().data());
    result.bytes.assign(first, first + out.text().size());
    result.report = counts.report();
}
} // namespace detail

DecodeResult DecodeGeoJson(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        if (!text.empty() && text.front() == '\x1E') Fail("unsupported_variant", "The file is a GeoJSON text sequence (RFC 8142), which is not supported.");
        if (!ValidUtf8(text)) Fail("invalid_text", "The file is not UTF-8 text.");
        Budget budget(limits);
        Counts counts;
        auto collection = Collection(ParseJson(text, budget, counts), budget, counts);
        Shape shape;
        ValidateCollection(collection, counts, shape);
        if (const auto* crs = Find(collection, "crs"); crs && crs->kind != ValueKind::null) counts.add("obsolete_crs_members");
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)}};
        Finish(result, std::move(collection), budget, counts, options);
    });
}
EncodeResult EncodeGeoJson(const models::Value& value, const registry::Limits& limits, const EncodeOptions& options) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        using namespace detail;
        Counts counts;
        Value storage;
        const auto& collection = EncoderInput(value, storage, limits, counts);
        Output out(limits.maximumOutputBytes);
        WriteJson(collection, out, counts, options.pretty);
        out.put('\n');
        Finish(result, out, counts);
    });
}
} // namespace arken::fmt::geo
