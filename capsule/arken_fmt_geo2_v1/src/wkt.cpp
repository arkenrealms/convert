#include "internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>

// Well-Known Text (ISO 19125 / OGC 06-103r4) with the EWKT SRID prefix of PostGIS.
namespace arken::fmt::geo2 {
namespace detail {
namespace {
constexpr std::uint32_t maximumNesting = 100; // GEOMETRYCOLLECTION in GEOMETRYCOLLECTION
[[noreturn]] void Bad(const char* message) { Fail("invalid_wkt", message); }

enum class GeometryClass { point, line, polygon, multiPoint, multiLine, multiPolygon, collection };
struct Known {
    std::string_view word, type;
    GeometryClass shape;
};
constexpr std::array<Known, 8> knownTypes{{{"POINT", "Point", GeometryClass::point}, {"LINESTRING", "LineString", GeometryClass::line}, {"LINEARRING", "LineString", GeometryClass::line},
    {"POLYGON", "Polygon", GeometryClass::polygon}, {"MULTIPOINT", "MultiPoint", GeometryClass::multiPoint}, {"MULTILINESTRING", "MultiLineString", GeometryClass::multiLine},
    {"MULTIPOLYGON", "MultiPolygon", GeometryClass::multiPolygon}, {"GEOMETRYCOLLECTION", "GeometryCollection", GeometryClass::collection}}};

class WktReader {
public:
    WktReader(std::string_view text, Budget& budget, Counts& counts) : text_(text), budget_(budget), counts_(counts) {}

    Value run() {
        auto features = Value::Array();
        while (skip(), at_ < text_.size()) {
            std::optional<std::int64_t> srid;
            if (peekWord() == "SRID") {
                word();
                expect('=');
                skip();
                const auto end = std::min(text_.find(';', at_), text_.size());
                srid = ParseInteger(text_.substr(at_, end - at_));
                if (!srid || *srid < 0 || end == text_.size()) Bad("An SRID prefix is not of the form SRID=number;.");
                at_ = end + 1;
                counts_.add("srid_prefixes");
                if (*srid == 0) srid.reset(); // PostGIS: unknown
            }
            if (first_) {
                srid_ = srid;
            } else if (srid_ != srid) {
                Fail("mixed_reference_systems", "The geometries of the file have different SRIDs; convert them separately.");
            }
            first_ = false;
            auto made = geometry(0);
            features.array.push_back(MakeFeature(budget_, std::nullopt, std::move(made), Value::Object()));
            // One geometry per line; a semicolon or comma may end it.
            while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t')) ++at_;
            if (at_ < text_.size() && (text_[at_] == ';' || text_[at_] == ',')) {
                ++at_;
            } else if (at_ < text_.size() && text_[at_] != '\n' && text_[at_] != '\r') {
                Bad("Something other than a new line follows a geometry.");
            }
        }
        if (features.array.empty()) Bad("The file holds no geometry.");
        counts_.add("m_values_dropped", measures_);
        auto collection = MakeCollection(budget_, std::move(features));
        if (srid_ && *srid_ != 4326) { // the writers of WGS 84 formats refuse data that names another system
            budget_.take(4, 64);
            auto name = Value::Object(), crs = Value::Object();
            Put(name, "name", Value::Text("EPSG:" + std::to_string(*srid_)));
            Put(crs, "type", Value::Text("name"));
            Put(crs, "properties", std::move(name));
            Put(collection, "crs", std::move(crs));
        }
        return collection;
    }
    [[nodiscard]] std::optional<std::int64_t> srid() const noexcept { return srid_; }

private:
    struct Dimensions {
        std::size_t count = 0; // numbers per position; 0: not known yet
        bool measured = false; // the last number is M
    };
    void skip() {
        while (at_ < text_.size() && IsSpace(text_[at_])) ++at_;
    }
    static bool letter(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
    std::string peekWord() {
        skip();
        std::string out;
        for (auto i = at_; i < text_.size() && letter(text_[i]) && out.size() < 40; ++i) out.push_back(static_cast<char>(text_[i] & ~0x20));
        return out;
    }
    std::string word() {
        auto out = peekWord();
        at_ += out.size();
        return out;
    }
    bool take(char c) {
        skip();
        if (at_ >= text_.size() || text_[at_] != c) return false;
        ++at_;
        return true;
    }
    void expect(char c) {
        if (take(c)) return;
        if (at_ >= text_.size()) Fail("truncated", "The text ends in the middle of a geometry.");
        Bad(c == '(' ? "An opening parenthesis is missing." : c == ')' ? "A closing parenthesis is missing or a comma is misplaced." : "An SRID prefix is not of the form SRID=number;.");
    }
    bool empty() {
        if (peekWord() != "EMPTY") return false;
        word();
        return true;
    }
    double number() {
        skip();
        const auto start = at_;
        while (at_ < text_.size() && (letter(text_[at_]) || (text_[at_] >= '0' && text_[at_] <= '9') || text_[at_] == '.' || text_[at_] == '-' || text_[at_] == '+')) ++at_;
        if (start == at_ && at_ >= text_.size()) Fail("truncated", "The text ends in the middle of a geometry.");
        const auto value = ParseReal(text_.substr(start, at_ - start));
        if (!value) Fail("invalid_number", "A coordinate is not a finite decimal number.");
        return *value;
    }
    bool numberFollows() {
        skip();
        return at_ < text_.size() && text_[at_] != ',' && text_[at_] != ')' && text_[at_] != '(';
    }
    Value position(Dimensions& d) {
        double values[4]{};
        std::size_t count = 0;
        do {
            if (count == 4) Fail("invalid_position", "A position has more than four numbers.");
            values[count++] = number();
        } while (numberFollows());
        if (count < 2) Fail("invalid_position", "A position has fewer than two numbers.");
        if (!d.count) {
            d.count = count; // no Z or M tag: a third number is Z, a fourth M
            d.measured = count == 4;
        }
        if (count != d.count) Fail("invalid_position", "The number of coordinates in a position does not match its geometry.");
        measures_ += d.measured;
        const bool elevated = d.count - d.measured > 2;
        return Position(budget_, values[0], values[1], elevated ? std::optional(values[2]) : std::nullopt);
    }
    // "(" item {"," item} ")"
    Value list(const auto& item) {
        budget_.take(1);
        auto out = Value::Array();
        expect('(');
        do {
            auto value = item();
            if (value.kind != ValueKind::null) out.array.push_back(std::move(value));
        } while (take(','));
        expect(')');
        return out;
    }
    Value emptyPart() {
        counts_.add("empty_parts_dropped");
        return Value::Null();
    }
    Value line(Dimensions& d) {
        if (empty()) return emptyPart();
        return list([&] { return position(d); });
    }
    Value polygon(Dimensions& d) {
        if (empty()) return emptyPart();
        return list([&] { return line(d); });
    }
    // `parent` is the tag of the enclosing collection; M also holds for members that have none.
    Value geometry(std::uint32_t depth, std::string_view parent = {}) {
        if (depth > maximumNesting) Fail("limit_exceeded", "Geometry collections are nested more deeply than this conversion admits.");
        auto name = word();
        if (name.empty()) {
            if (at_ >= text_.size()) Fail("truncated", "The text ends in the middle of a geometry.");
            Bad("A geometry does not begin with a type name.");
        }
        const auto find = [](std::string_view wanted) {
            return std::find_if(knownTypes.begin(), knownTypes.end(), [&](const Known& k) { return k.word == wanted; });
        };
        auto known = find(name);
        std::string tag;
        if (known == knownTypes.end()) // "POINTZ"
            for (const auto* suffix : {"ZM", "Z", "M"})
                if (name.ends_with(suffix) && find(std::string_view(name).substr(0, name.size() - std::string_view(suffix).size())) != knownTypes.end()) {
                    tag = suffix;
                    known = find(std::string_view(name).substr(0, name.size() - tag.size()));
                    break;
                }
        if (known == knownTypes.end()) reject(name);
        if (tag.empty())
            if (const auto next = peekWord(); next == "Z" || next == "M" || next == "ZM") tag = word();
        if (tag.empty() && parent == "M") tag = parent; // a third number is Z otherwise
        Dimensions d;
        if (tag == "Z") d = {3, false};
        if (tag == "M") d = {3, true};
        if (tag == "ZM") d = {4, true};
        if (known->word == "LINEARRING") counts_.add("linear_rings_as_lines");
        budget_.take(1);
        if (empty()) return Geometry(budget_, known->type, Value::Array());
        Value coordinates;
        switch (known->shape) {
        case GeometryClass::point:
            expect('(');
            coordinates = position(d);
            expect(')');
            break;
        case GeometryClass::line: coordinates = list([&] { return position(d); }); break;
        case GeometryClass::polygon: coordinates = list([&] { return line(d); }); break;
        case GeometryClass::multiPoint:
            coordinates = list([&] { // both (1 2, 3 4) and ((1 2), (3 4)) are in use
                if (empty()) return emptyPart();
                if (!take('(')) return position(d);
                auto p = position(d);
                expect(')');
                return p;
            });
            break;
        case GeometryClass::multiLine: coordinates = list([&] { return line(d); }); break;
        case GeometryClass::multiPolygon: coordinates = list([&] { return polygon(d); }); break;
        case GeometryClass::collection: coordinates = list([&] { return geometry(depth + 1, tag); }); break;
        }
        return Geometry(budget_, known->type, std::move(coordinates));
    }
    [[noreturn]] static void reject(std::string_view name) {
        for (const auto* other : {"CIRCULARSTRING", "COMPOUNDCURVE", "CURVEPOLYGON", "MULTICURVE", "MULTISURFACE", "CURVE", "SURFACE", "POLYHEDRALSURFACE", "TIN",
                 "TRIANGLE", "CIRCLE", "GEODESICSTRING", "ELLIPTICALCURVE", "NURBSCURVE", "CLOTHOID", "SPIRALCURVE", "COMPOUNDSURFACE", "BREPSOLID"})
            if (name.starts_with(other)) Fail("unsupported_geometry", "The file holds a " + std::string(other) + ", which GeoJSON cannot represent.");
        for (const auto* other : {"GEOGCS", "PROJCS", "GEOCCS", "COMPD", "VERT", "LOCAL", "GEOGCRS", "GEODCRS", "PROJCRS", "BOUNDCRS", "GEODETICCRS", "PROJECTEDCRS"})
            if (name.starts_with(other)) Fail("unsupported_variant", "The text describes a coordinate reference system, not a geometry.");
        Bad("A geometry has a type name that Well-Known Text does not define.");
    }

    std::string_view text_;
    Budget& budget_;
    Counts& counts_;
    std::size_t at_ = 0;
    std::uint64_t measures_ = 0;
    bool first_ = true;
    std::optional<std::int64_t> srid_;
};

class WktWriter {
public:
    WktWriter(Counts& counts, Output& out) : counts_(counts), out_(out) {}

    void run(const Value& collection) {
        std::string prefix;
        if (const auto* crs = Find(collection, "crs"); crs && crs->kind == ValueKind::object) {
            const auto* properties = Find(*crs, "properties");
            const auto* name = properties ? Find(*properties, "name") : nullptr;
            const auto text = name ? std::string_view(name->text) : std::string_view{};
            const auto colon = text.rfind(':');
            const std::int64_t code = colon == std::string_view::npos ? 0 : ParseInteger(text.substr(colon + 1)).value_or(0);
            if (LowerAscii(text).find("epsg") != std::string::npos && code > 0) {
                prefix = "SRID=" + std::to_string(code) + ";";
            } else if (!LowerAscii(text).ends_with("crs84")) {
                counts_.add("reference_systems_dropped");
            }
        }
        std::uint64_t written = 0;
        for (const auto& feature : Find(collection, "features")->array) {
            const auto& properties = *Find(feature, "properties");
            counts_.add("properties_dropped", properties.object.size());
            if (Find(feature, "id")) counts_.add("feature_ids_dropped");
            const auto& geometry = *Find(feature, "geometry");
            if (geometry.kind == ValueKind::null) {
                counts_.add("features_without_geometry_dropped");
                continue;
            }
            out_.put(prefix);
            write(geometry, elevated(geometry));
            out_.put('\n');
            ++written;
        }
        if (!written) Fail("no_geometry", "The data holds no geometry to write.");
        for (const auto& member : collection.object)
            if (member.name != "type" && member.name != "features" && member.name != "crs") counts_.add("collection_members_dropped");
    }

private:
    static bool any(const Value& coordinates) noexcept { // nesting is at most four arrays after validation
        if (coordinates.array.empty()) return false;
        if (coordinates.array[0].kind != ValueKind::array) return coordinates.array.size() > 2;
        return std::any_of(coordinates.array.begin(), coordinates.array.end(), any);
    }
    static bool elevated(const Value& geometry) noexcept { // nesting was bounded by the validator
        if (const auto* parts = Find(geometry, "geometries")) return std::any_of(parts->array.begin(), parts->array.end(), elevated);
        return any(*Find(geometry, "coordinates"));
    }
    void position(const Value& p, bool z) {
        out_.put(FixedNumber(NumberOf(p.array[0])));
        out_.put(' ');
        out_.put(FixedNumber(NumberOf(p.array[1])));
        if (z) {
            out_.put(' ');
            if (p.array.size() > 2) {
                out_.put(FixedNumber(NumberOf(p.array[2])));
            } else { // every position of a Z geometry has three numbers
                out_.put('0');
                counts_.add("missing_elevations_written_as_zero");
            }
        }
        if (p.array.size() > 3) counts_.add("extra_position_elements_dropped");
    }
    void coordinates(const Value& v, int depth, bool z) { // depth 0: one position
        if (!depth) return position(v, z);
        out_.put('(');
        for (std::size_t i = 0; i < v.array.size(); ++i) {
            if (i) out_.put(", ");
            coordinates(v.array[i], depth - 1, z);
        }
        out_.put(')');
    }
    void write(const Value& geometry, bool z) {
        const auto& type = Find(geometry, "type")->text;
        for (const char c : type) out_.put(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
        out_.put(z ? " Z " : " ");
        const auto* parts = Find(geometry, "geometries");
        const auto& list = parts ? *parts : *Find(geometry, "coordinates");
        if (list.array.empty()) return out_.put("EMPTY");
        if (parts) {
            out_.put('(');
            for (std::size_t i = 0; i < list.array.size(); ++i) {
                if (i) out_.put(", ");
                write(list.array[i], z);
            }
            return out_.put(')');
        }
        if (type == "MultiPoint") {
            out_.put('(');
            for (std::size_t i = 0; i < list.array.size(); ++i) {
                out_.put(i ? ", (" : "(");
                position(list.array[i], z);
                out_.put(')');
            }
            return out_.put(')');
        }
        if (type == "Point") {
            out_.put('(');
            position(list, z);
            return out_.put(')');
        }
        coordinates(list, type == "LineString" ? 1 : type == "MultiPolygon" ? 3 : 2, z);
    }

    Counts& counts_;
    Output& out_;
};
} // namespace
} // namespace detail

DecodeResult DecodeWkt(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        if (!ValidUtf8(text)) Fail("invalid_text", "The file is not UTF-8 text.");
        Budget budget(limits);
        Counts counts;
        WktReader reader(text, budget, counts);
        auto collection = reader.run();
        Shape shape;
        ValidateCollection(collection, counts, shape);
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)}};
        if (reader.srid()) result.report.emplace_back("srid", std::to_string(*reader.srid()));
        Finish(result, std::move(collection), budget, counts, options);
    });
}
EncodeResult EncodeWkt(const models::Value& value, const registry::Limits& limits) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        using namespace detail;
        Counts counts, ignored;
        Shape shape;
        Value storage;
        const auto& collection = EncoderInput(value, storage, limits, ignored, shape);
        Output out(limits.maximumOutputBytes);
        WktWriter(counts, out).run(collection);
        Finish(result, out, counts);
    });
}
} // namespace arken::fmt::geo2
