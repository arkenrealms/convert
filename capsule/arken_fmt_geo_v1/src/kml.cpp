#include "arken_fmt_geo_v1/geo_support.hpp"
#include <algorithm>
#include <cmath>

// KML 2.x (Google Earth namespaces 2.0-2.2 and OGC 2.2/2.3) with the gx track extension.
namespace arken::fmt::geo {
namespace detail {
namespace {
using Node = std::uint32_t;
constexpr std::string_view gxNamespace = "http://www.google.com/kml/ext/2.2";

constexpr std::size_t maximumColumns = 128;
// The per-position values of one track: "times" and every gx:SimpleArrayData.
struct Track {
    std::size_t size = 0;
    std::vector<std::pair<std::string, std::vector<Value>>> columns;
};

class KmlReader {
public:
    KmlReader(const XmlDocument& document, Budget& budget, Counts& counts, Shape& shape)
        : doc_(document), budget_(budget), counts_(counts), shape_(shape) {}

    Value run() {
        const auto& root = doc_.nodes[0];
        rootSpace_ = doc_.space(0);
        const bool bare = root.name == "Document" || root.name == "Folder" || root.name == "Placemark";
        if (root.name != "kml" && !bare) Fail("not_kml", "The XML root element is not kml.");
        for (Node n = 0; n < doc_.nodes.size(); ++n)
            if (doc_.nodes[n].name == "Schema" && core(n)) schema(n);
        budget_.take(3, 64);
        auto collection = Value::Object();
        Put(collection, "type", Value::Text("FeatureCollection"));
        features_ = Value::Array();
        walk(bare ? 0u : 1u, collection);
        if (features_.array.empty() && skippedContent_)
            Fail("no_vector_content", "The KML holds no Placemark to read, only overlays, network links, tours, updates or other content that is not vector data.");
        Put(collection, "features", std::move(features_));
        counts_.add("positions_out_of_range", outOfRange_);
        return collection;
    }

private:
    [[nodiscard]] bool gx(Node n) const {
        return doc_.space(n) == gxNamespace || (doc_.nodes[n].undeclared && doc_.nodes[n].prefix == "gx");
    }
    [[nodiscard]] bool core(Node n) const {
        const auto space = doc_.space(n);
        return !gx(n)
            && (space.empty() ? !doc_.nodes[n].undeclared || doc_.nodes[n].prefix == "kml"
                              : space == rootSpace_ || space.starts_with("http://earth.google.com/kml/") || space.starts_with("http://www.opengis.net/kml/")
                        || space.starts_with("https://www.opengis.net/kml/"));
    }
    [[nodiscard]] bool is(Node n, std::string_view name) const { return doc_.nodes[n].name == name && core(n); }
    [[nodiscard]] std::string content(Node n) {
        if (doc_.hasElements(n)) counts_.add("inline_markup_removed");
        return doc_.text(n);
    }
    Value textValue(Node n) { return MakeText(budget_, content(n)); }

    void schema(Node n) {
        const auto id = doc_.attribute(n, "id");
        const auto name = doc_.attribute(n, "name");
        const auto key = id ? id : name;
        if (!key) return;
        auto& fields = schemas_[std::string(*key)];
        doc_.eachChild(n, [&](Node field) {
            if (doc_.nodes[field].name != "SimpleField" && doc_.nodes[field].name != "SimpleArrayField") return;
            const auto fieldName = doc_.attribute(field, "name"), type = doc_.attribute(field, "type");
            if (!fieldName || !type) return;
            std::string_view mapped = "text";
            if (*type == "int" || *type == "uint" || *type == "short" || *type == "ushort") mapped = "integer";
            if (*type == "float" || *type == "double") mapped = "real";
            if (*type == "bool") mapped = "boolean";
            fields.insert_or_assign(std::string(*fieldName), mapped);
        });
    }

    // Styles, views and similar presentation elements. True when `n` was accounted for.
    bool presentation(Node n) {
        const auto name = doc_.nodes[n].name;
        if (gx(n)) {
            if (name == "Tour") {
                skippedContent_ = true;
                counts_.add("tours_dropped");
                return true;
            }
            return false;
        }
        if (!core(n)) return false;
        const auto overlay = name == "GroundOverlay" || name == "ScreenOverlay" || name == "PhotoOverlay";
        if (name == "Style" || name == "StyleMap" || name == "StyleSelector") {
            counts_.add("styles_dropped");
        } else if (name == "styleUrl") {
            counts_.add("style_references_dropped");
        } else if (name == "LookAt" || name == "Camera" || name == "AbstractView") {
            counts_.add("views_dropped");
        } else if (name == "Region") {
            counts_.add("regions_dropped");
        } else if (overlay || name == "NetworkLink") {
            skippedContent_ = true;
            counts_.add(overlay ? "overlays_dropped" : "network_links_dropped"); // a link is never followed
        } else {
            return false;
        }
        return true;
    }

    // Pre-order walk of the containers. Containers are flattened; Folder names (and the names of
    // nested Documents) become the 'folder' property of the features below them.
    void walk(Node first, Value& collection) {
        struct Level {
            Node end;
            std::shared_ptr<const std::string> folder; // shared: a long name must not be copied per container
            bool top;
        };
        std::vector<Level> levels{{static_cast<Node>(doc_.nodes.size()), std::make_shared<const std::string>(), true}};
        bool named = false;
        for (Node n = first; n < doc_.nodes.size();) {
            while (n >= levels.back().end) levels.pop_back();
            const auto& node = doc_.nodes[n];
            const auto next = node.end;
            if (node.isText()) {
                counts_.add("stray_text_dropped");
            } else if (is(n, "Placemark")) {
                placemark(n, *levels.back().folder);
            } else if (is(n, "Document") || is(n, "Folder")) {
                const bool document = node.name == "Document" && levels.size() == 1;
                Level level{next, levels.back().folder, document && !named};
                if (doc_.attribute(n, "id")) counts_.add("container_ids_dropped");
                if (!document) {
                    doc_.eachChild(n, [&](Node child) {
                        if (!is(child, "name")) return;
                        const auto name = std::string(Trim(doc_.text(child)));
                        if (name.empty()) return;
                        budget_.take(0, level.folder->size() + name.size() + 1);
                        level.folder = std::make_shared<const std::string>(*level.folder + (level.folder->empty() ? "" : "/") + name);
                    });
                }
                if (next > n + 1) levels.push_back(std::move(level));
                ++n;
                continue;
            } else if (is(n, "name") || is(n, "description")) {
                // The outermost Document names the collection; a Folder's name was read on entry.
                if (levels.size() == 2 && levels.back().top && !Find(collection, node.name)) {
                    named = true;
                    auto value = textValue(n);
                    Put(collection, std::string(node.name), std::move(value));
                } else if (node.name == "description" || levels.back().folder->empty()) {
                    if (!Trim(doc_.text(n)).empty()) counts_.add("container_metadata_dropped");
                }
            } else if (is(n, "Schema")) {
                counts_.add("schemas_applied");
            } else if (is(n, "visibility") || is(n, "open") || is(n, "Snippet") || is(n, "snippet") || is(n, "ExtendedData") || is(n, "Metadata")) {
                counts_.add("container_metadata_dropped");
            } else if (!presentation(n)) {
                skippedContent_ = true;
                counts_.add("elements_dropped");
            }
            n = next;
        }
    }

    void position(Value& out, double lon, double lat, std::optional<double> ele) {
        if (std::fabs(lon) > 180 || std::fabs(lat) > 90) ++outOfRange_;
        ++shape_.positions;
        out.array.push_back(Position(budget_, lon, lat, ele));
    }
    [[noreturn]] static void BadCoordinates() {
        Fail("invalid_coordinates", "A coordinates element does not hold 'longitude,latitude[,altitude]' tuples separated by white space.");
    }
    // Tuples are separated by white space. White space around a comma is tolerated.
    Value tuples(std::string_view text, char separator) {
        auto out = Value::Array();
        budget_.take(1);
        std::size_t i = 0;
        const auto space = [&] {
            while (i < text.size() && IsSpace(text[i])) ++i;
        };
        for (space(); i < text.size(); space()) {
            double parts[3] = {0, 0, 0};
            std::size_t count = 0;
            bool spaced = false;
            for (;;) {
                const auto start = i;
                while (i < text.size() && !IsSpace(text[i]) && text[i] != ',') ++i;
                const auto token = text.substr(start, i - start);
                const auto after = i;
                space();
                const bool more = separator == ',' ? i < text.size() && text[i] == ',' : i < text.size();
                if (token.empty() && count >= 2 && !more) { // "1,2," has no altitude
                    i = after;
                    break;
                }
                const auto value = ParseReal(token);
                if (!value) BadCoordinates();
                if (count < 3) {
                    parts[count++] = *value;
                } else {
                    // In "1,2, 3,4" a fourth number may start another tuple, so white space makes it ambiguous.
                    if (spaced) BadCoordinates();
                    counts_.add("position_elements_dropped");
                }
                if (!more) break;
                spaced = spaced || (separator == ',' && i != after);
                if (separator == ',') {
                    const auto comma = ++i;
                    space();
                    spaced = spaced || i != comma;
                }
            }
            if (count < 2) BadCoordinates();
            position(out, parts[0], parts[1], count == 3 ? std::optional(parts[2]) : std::nullopt);
        }
        return out;
    }
    Value coordinatesOf(Node geometry) {
        auto out = Value::Array();
        bool found = false;
        doc_.eachChild(geometry, [&](Node child) {
            if (is(child, "coordinates")) {
                if (found) Fail("invalid_geometry", "A KML geometry has more than one coordinates element.");
                found = true;
                out = tuples(doc_.text(child), ',');
            } else {
                setting(child);
            }
        });
        return out;
    }
    void setting(Node child) {
        const auto name = doc_.nodes[child].name;
        if (name == "extrude" || name == "tessellate" || name == "altitudeMode" || name == "altitudeOffset" || name == "drawOrder") {
            counts_.add("geometry_settings_dropped");
        } else {
            counts_.add("elements_dropped");
        }
    }
    void addPart(std::string_view type, Value coordinates) { parts_.push_back({type, std::move(coordinates)}); }
    // A line needs two positions in GeoJSON; a single one is kept as a Point.
    void addLine(Value line) {
        if (line.array.empty()) {
            counts_.add("empty_geometries");
        } else if (line.array.size() == 1) {
            counts_.add("degenerate_geometries");
            addPart("Point", std::move(line.array.front()));
        } else {
            addPart("LineString", std::move(line));
        }
    }
    static bool Same(const Value& a, const Value& b) {
        return std::equal(a.array.begin(), a.array.end(), b.array.begin(), b.array.end(), [](const Value& x, const Value& y) { return x.real == y.real; });
    }
    void polygon(Node n) {
        Value exterior = Value::Array();
        std::vector<Value> holes;
        bool found = false;
        doc_.eachChild(n, [&](Node boundary) {
            const bool outer = is(boundary, "outerBoundaryIs");
            if (!outer && !is(boundary, "innerBoundaryIs")) {
                setting(boundary);
                return;
            }
            doc_.eachChild(boundary, [&](Node ring) {
                if (!is(ring, "LinearRing")) {
                    counts_.add("elements_dropped");
                    return;
                }
                auto line = coordinatesOf(ring);
                if (outer) {
                    if (found) Fail("invalid_geometry", "A KML Polygon has more than one outer boundary.");
                    found = true;
                }
                if (line.array.empty()) {
                    if (!outer) counts_.add("empty_geometries");
                    return;
                }
                if (line.array.size() > 2 && !Same(line.array.front(), line.array.back())) {
                    counts_.add("rings_closed");
                    budget_.take(1 + line.array.front().array.size());
                    ++shape_.positions;
                    line.array.push_back(Value(line.array.front()));
                }
                if (line.array.size() >= 4)
                    if (const double area = RingArea(line); area != 0 && (area > 0) != outer) {
                        counts_.add("rings_rewound");
                        std::reverse(line.array.begin(), line.array.end());
                    }
                if (outer) {
                    exterior = std::move(line);
                } else {
                    holes.push_back(std::move(line));
                }
            });
        });
        if (exterior.array.empty()) {
            if (!holes.empty()) Fail("invalid_geometry", "A KML Polygon has holes but no outer boundary.");
            counts_.add("empty_geometries");
            return;
        }
        if (exterior.array.size() < 4) { // too few positions for a ring: keep them as a line or point
            counts_.add("degenerate_holes_dropped", holes.size());
            if (exterior.array.size() > 1) counts_.add("degenerate_geometries");
            addLine(std::move(exterior));
            return;
        }
        budget_.take(1);
        auto rings = Value::Array();
        rings.array.push_back(std::move(exterior));
        for (auto& hole : holes) {
            if (hole.array.size() < 4) {
                counts_.add("degenerate_holes_dropped");
            } else {
                rings.array.push_back(std::move(hole));
            }
        }
        addPart("Polygon", std::move(rings));
    }
    [[nodiscard]] bool trackElement(Node n, std::string_view name) const { return doc_.nodes[n].name == name && (gx(n) || core(n)); }
    void track(Node n) {
        std::vector<Node> when, where;
        std::vector<std::pair<std::string, std::vector<Value>>> arrays;
        doc_.eachChild(n, [&](Node child) {
            if (trackElement(child, "when")) {
                when.push_back(child);
            } else if (trackElement(child, "coord")) {
                where.push_back(child);
            } else if (trackElement(child, "angles")) {
                counts_.add("track_angles_dropped");
            } else if (trackElement(child, "Model")) {
                counts_.add("models_dropped");
            } else if (trackElement(child, "ExtendedData")) {
                trackArrays(child, arrays);
            } else {
                setting(child);
            }
        });
        if (!when.empty()) {
            std::vector<Value> times;
            for (const auto node : when) times.push_back(moment(doc_.text(node)));
            arrays.insert(arrays.begin(), {"times", std::move(times)});
        }
        const auto mismatched = std::erase_if(arrays, [&](const auto& column) { return column.second.size() != where.size(); });
        counts_.add("track_arrays_dropped", mismatched);
        Track out;
        for (const auto& column : arrays) out.columns.push_back({column.first, {}});
        budget_.take(1);
        auto line = Value::Array();
        for (std::size_t i = 0; i < where.size(); ++i) {
            auto one = tuples(doc_.text(where[i]), ' ');
            if (one.array.size() > 1) BadCoordinates();
            if (one.array.empty()) { // the specification allows a sample without a position
                counts_.add("missing_track_positions");
                continue;
            }
            line.array.push_back(std::move(one.array.front()));
            for (std::size_t c = 0; c < arrays.size(); ++c) out.columns[c].second.push_back(std::move(arrays[c].second[i]));
        }
        out.size = line.array.size();
        if (out.size > 1) {
            tracks_.push_back(std::move(out));
        } else if (out.size == 1) {
            counts_.add("track_arrays_dropped", out.columns.size());
        }
        addLine(std::move(line));
    }
    void trackArrays(Node extended, std::vector<std::pair<std::string, std::vector<Value>>>& arrays) {
        doc_.eachChild(extended, [&](Node data) {
            if (!trackElement(data, "SchemaData")) {
                counts_.add("elements_dropped");
                return;
            }
            const auto* fields = schemaOf(data);
            doc_.eachChild(data, [&](Node array) {
                const auto name = doc_.attribute(array, "name");
                const bool usable = trackElement(array, "SimpleArrayData") && name && *name != "times"
                    && std::none_of(arrays.begin(), arrays.end(), [&](const auto& column) { return column.first == *name; });
                if (!usable) {
                    counts_.add("track_arrays_dropped");
                    return;
                }
                if (arrays.size() >= maximumColumns)
                    Fail("limit_exceeded", "The positions of a KML track carry more distinct values than this conversion admits.");
                std::string_view type = "text";
                if (fields)
                    if (const auto known = fields->find(std::string(*name)); known != fields->end()) type = known->second;
                std::vector<Value> values;
                doc_.eachChild(array, [&](Node value) {
                    if (!trackElement(value, "value")) {
                        counts_.add("elements_dropped");
                        return;
                    }
                    const auto text = doc_.text(value);
                    if (Trim(text).empty()) {
                        budget_.take(1);
                        values.push_back(Value::Null());
                    } else {
                        values.push_back(TypedText(budget_, type, text, counts_));
                    }
                });
                arrays.emplace_back(std::string(*name), std::move(values));
            });
        });
    }
    const std::unordered_map<std::string, std::string_view>* schemaOf(Node schemaData) const {
        const auto url = doc_.attribute(schemaData, "schemaUrl").value_or(std::string_view{});
        const auto hash = url.find('#');
        const auto found = schemas_.find(std::string(hash == std::string_view::npos ? url : url.substr(hash + 1)));
        return found == schemas_.end() ? nullptr : &found->second;
    }
    // One array per name (per line, for several tracks); a track without that name holds nulls.
    Value trackColumns(bool nested) {
        std::vector<std::string> names;
        for (const auto& track : tracks_)
            for (const auto& column : track.columns)
                if (std::find(names.begin(), names.end(), column.first) == names.end()) {
                    names.push_back(column.first);
                    if (names.size() > maximumColumns)
                        Fail("limit_exceeded", "The positions of a KML track carry more distinct values than this conversion admits.");
                }
        auto columns = Value::Object();
        for (const auto& name : names) {
            budget_.take(1 + tracks_.size(), name.size());
            auto lines = Value::Array();
            for (auto& track : tracks_) {
                auto cells = Value::Array();
                const auto own = std::find_if(track.columns.begin(), track.columns.end(), [&](const auto& column) { return column.first == name; });
                if (own != track.columns.end()) {
                    cells.array = std::move(own->second);
                } else {
                    budget_.take(track.size);
                    cells.array.resize(track.size);
                }
                lines.array.push_back(std::move(cells));
            }
            Put(columns, name, nested ? std::move(lines) : Value(std::move(lines.array.front())));
        }
        return columns;
    }
    Value moment(std::string_view text) {
        const auto trimmed = Trim(text);
        budget_.take(1, trimmed.size());
        if (trimmed.empty()) return Value::Null();
        return IsDateTime(trimmed, false) ? Value::Timestamp(std::string(trimmed)) : Value::Text(std::string(trimmed));
    }
    void model(Node n) {
        std::optional<double> lon, lat, ele;
        bool located = false;
        doc_.eachChild(n, [&](Node child) {
            if (!is(child, "Location")) {
                counts_.add("model_elements_dropped");
                return;
            }
            located = true;
            doc_.eachChild(child, [&](Node axis) {
                auto* target = is(axis, "longitude") ? &lon : is(axis, "latitude") ? &lat : is(axis, "altitude") ? &ele : nullptr;
                if (target) *target = ParseReal(doc_.text(axis));
            });
        });
        if (!located) { // Location is optional: such a model has no position
            counts_.add("empty_geometries");
            return;
        }
        if (!lon || !lat) Fail("invalid_coordinates", "A KML Model has no usable Location.");
        counts_.add("models_as_points");
        auto holder = Value::Array();
        position(holder, *lon, *lat, ele);
        addPart("Point", std::move(holder.array.front()));
    }
    // True when `n` is a geometry; its parts are appended to parts_.
    bool geometry(Node n) {
        const auto name = doc_.nodes[n].name;
        const bool track = trackElement(n, "Track"), tracks = trackElement(n, "MultiTrack");
        if (track) {
            this->track(n);
            return true;
        }
        if (!tracks && !core(n)) return false;
        if (name == "Point") {
            auto line = coordinatesOf(n);
            if (line.array.size() > 1) Fail("invalid_geometry", "A KML Point has more than one position.");
            if (line.array.empty()) {
                counts_.add("empty_geometries");
            } else {
                addPart("Point", std::move(line.array.front()));
            }
        } else if (name == "LineString" || name == "LinearRing") {
            addLine(coordinatesOf(n));
        } else if (name == "Polygon") {
            polygon(n);
        } else if (name == "Model") {
            model(n);
        } else if (tracks || name == "MultiGeometry" || name == "GeometryCollection") {
            multiple_ = true;
            // Nested collections are flattened: every geometry below, in document order.
            for (Node i = n + 1; i < doc_.nodes[n].end;) {
                if (!doc_.nodes[i].isText()) {
                    if (is(i, "MultiGeometry") || trackElement(i, "MultiTrack")) {
                        counts_.add("nested_collections_flattened");
                        ++i;
                        continue;
                    }
                    if (tracks && trackElement(i, "interpolate")) {
                        counts_.add("geometry_settings_dropped");
                    } else if (!geometry(i)) { // one level only: collections were handled above
                        counts_.add("elements_dropped");
                    }
                }
                i = doc_.nodes[i].end;
            }
        } else {
            return false;
        }
        return true;
    }
    Value takeGeometry(Properties& properties) {
        if (parts_.empty()) return Value::Null();
        const bool allTracks = tracks_.size() == parts_.size() && parts_.front().first == "LineString";
        const auto type = parts_.front().first;
        const bool same = std::all_of(parts_.begin(), parts_.end(), [&](const auto& part) { return part.first == type; });
        if (allTracks) {
            auto columns = trackColumns(multiple_ || parts_.size() > 1);
            budget_.take(1, 20);
            if (!columns.object.empty()) properties.add("coordinateProperties", std::move(columns));
        } else {
            for (const auto& track : tracks_) counts_.add("track_arrays_dropped", track.columns.size());
        }
        if (parts_.size() == 1 && !multiple_) return Geometry(budget_, type, std::move(parts_.front().second));
        budget_.take(1);
        auto list = Value::Array();
        list.array.reserve(parts_.size());
        for (auto& [partType, coordinates] : parts_)
            list.array.push_back(same ? std::move(coordinates) : Geometry(budget_, partType, std::move(coordinates)));
        return Geometry(budget_, same ? "Multi" + std::string(type) : "GeometryCollection", std::move(list));
    }

    void extendedData(Node n, Properties& properties) {
        doc_.eachChild(n, [&](Node child) {
            if (is(child, "Data")) {
                const auto name = doc_.attribute(child, "name");
                Value value = Value::Null();
                bool found = false;
                doc_.eachChild(child, [&](Node part) {
                    if (is(part, "value") && !found) {
                        found = true;
                        value = textValue(part);
                    } else {
                        counts_.add(is(part, "displayName") ? "display_names_dropped" : "elements_dropped");
                    }
                });
                if (!found) budget_.take(1);
                properties.add(name ? *name : std::string_view("data"), std::move(value));
            } else if (is(child, "SchemaData")) {
                const auto* fields = schemaOf(child);
                doc_.eachChild(child, [&](Node field) {
                    const auto name = doc_.attribute(field, "name");
                    if (!is(field, "SimpleData") || !name) {
                        counts_.add(doc_.nodes[field].name == "SimpleArrayData" ? "track_arrays_dropped" : "elements_dropped");
                        return;
                    }
                    std::string_view type = "text";
                    if (fields)
                        if (const auto known = fields->find(std::string(*name)); known != fields->end()) type = known->second;
                    const auto text = content(field);
                    // An empty typed cell is a missing value.
                    if (type != "text" && Trim(text).empty()) {
                        budget_.take(1);
                        properties.add(*name, Value::Null());
                    } else {
                        properties.add(*name, TypedText(budget_, type, text, counts_));
                    }
                });
            } else {
                foreign(child, properties);
            }
        });
    }
    // Untyped custom XML: every leaf element becomes a property under its local name.
    void foreign(Node n, Properties& properties) {
        for (Node i = n; i < doc_.nodes[n].end; ++i) {
            if (doc_.nodes[i].isText()) continue;
            std::uint32_t attributes = 0;
            for (auto a = doc_.nodes[i].firstAttribute; a < doc_.nodes[i].firstAttribute + doc_.nodes[i].attributes; ++a)
                attributes += doc_.attributes[a].prefix != "xmlns" && doc_.attributes[a].name != "xmlns";
            counts_.add("extension_attributes_dropped", attributes);
            if (!doc_.hasElements(i)) properties.add(doc_.nodes[i].name, MakeText(budget_, doc_.text(i)));
        }
    }

    void placemark(Node n, const std::string& folder) {
        parts_.clear();
        tracks_.clear();
        multiple_ = false;
        Properties properties(budget_, counts_);
        std::size_t geometries = 0;
        std::vector<Node> extended;
        doc_.eachChild(n, [&](Node child) {
            const auto name = doc_.nodes[child].name;
            if (geometry(child)) {
                ++geometries;
            } else if (is(child, "ExtendedData")) {
                extended.push_back(child); // after the standard elements, which keep their names
            } else if (is(child, "name") || is(child, "description") || is(child, "address") || is(child, "phoneNumber")) {
                properties.add(name, textValue(child));
            } else if (is(child, "Snippet") || is(child, "snippet")) {
                properties.add("snippet", textValue(child));
            } else if (is(child, "visibility") || is(child, "open")) {
                properties.add(name, TypedText(budget_, "boolean", doc_.text(child), counts_));
            } else if (is(child, "TimeStamp") || is(child, "TimeSpan")) {
                doc_.eachChild(child, [&](Node time) {
                    const auto part = doc_.nodes[time].name;
                    if (part == "when" || part == "begin" || part == "end") {
                        properties.add(part == "when" ? "timestamp" : part, moment(doc_.text(time)));
                    } else {
                        counts_.add("elements_dropped");
                    }
                });
            } else if (!presentation(child)) {
                counts_.add("elements_dropped");
            }
        });
        for (const auto child : extended) extendedData(child, properties);
        if (!folder.empty()) properties.add("folder", MakeText(budget_, folder));
        if (geometries > 1) multiple_ = true;
        auto geometry = takeGeometry(properties);
        std::optional<Value> id;
        if (const auto text = doc_.attribute(n, "id")) id = MakeText(budget_, *text);
        features_.array.push_back(MakeFeature(budget_, std::move(id), std::move(geometry), properties.take()));
        ++shape_.features;
    }

    const XmlDocument& doc_;
    Budget& budget_;
    Counts& counts_;
    Shape& shape_;
    std::string_view rootSpace_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string_view>> schemas_;
    Value features_;
    std::vector<std::pair<std::string_view, Value>> parts_;
    std::vector<Track> tracks_;
    bool multiple_ = false, skippedContent_ = false;
    std::uint64_t outOfRange_ = 0;
};

// xsd:dateTime, date, gYearMonth or gYear.
bool KmlDate(std::string_view t) {
    return IsDateTime(t, false) || (t.size() == 7 && IsDateTime(std::string(t) + "-01", false)) || (t.size() == 4 && IsDateTime(std::string(t) + "-01-01", false));
}
bool Scalar(const Value& v) noexcept { return v.kind != ValueKind::array && v.kind != ValueKind::object && v.kind != ValueKind::null; }
bool NcName(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        if (!letter && !(i && ((c >= '0' && c <= '9') || c == '-' || c == '.'))) return false;
    }
    return true;
}

class KmlWriter {
public:
    KmlWriter(Output& out, Counts& counts, std::uint64_t maximum) : out_(out), counts_(counts), maximum_(maximum) {}

    void run(const Value& collection) {
        out_.put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\" xmlns:gx=\"");
        out_.put(gxNamespace);
        out_.put("\">\n<Document>\n");
        const auto* metadata = Find(collection, "metadata");
        const auto title = [&](std::string_view element, std::string_view alternative) {
            const auto* v = Find(collection, element);
            if ((!v || !Scalar(*v)) && metadata) v = Find(*metadata, alternative);
            if (!v || !Scalar(*v)) return;
            element_(element, *v);
        };
        title("name", "name");
        title("description", "desc");
        for (const auto& member : collection.object)
            if (member.name != "type" && member.name != "features" && !((member.name == "name" || member.name == "description") && Scalar(member.value)))
                counts_.add(member.name == "bbox" ? "bboxes_dropped" : "collection_members_dropped");
        std::string folder;
        for (const auto& feature : Find(collection, "features")->array) {
            const auto* path = Find(*Find(feature, "properties"), "folder");
            const std::string next = path && path->kind == ValueKind::text ? path->text : std::string();
            if (next != folder) {
                if (!folder.empty()) out_.put("</Folder>\n");
                if (!next.empty()) {
                    out_.put("<Folder>\n");
                    PutElement(out_, "name", next, counts_);
                    out_.put('\n');
                }
                folder = next;
            }
            placemark(feature);
        }
        if (!folder.empty()) out_.put("</Folder>\n");
        out_.put("</Document>\n</kml>\n");
    }

private:
    void element_(std::string_view name, const Value& v) {
        PutElement(out_, name, ScalarText(v, maximum_, counts_), counts_);
        out_.put('\n');
    }
    void placemark(const Value& feature) {
        out_.put("<Placemark");
        for (const auto& member : feature.object) {
            if (member.name == "id") {
                if (member.value.kind == ValueKind::text && NcName(member.value.text) && ids_.insert(member.value.text).second) {
                    out_.put(" id=\"");
                    out_.put(member.value.text);
                    out_.put('"');
                } else {
                    counts_.add("feature_ids_dropped");
                }
            } else if (member.name == "bbox") {
                counts_.add("bboxes_dropped");
            } else if (member.name != "type" && member.name != "geometry" && member.name != "properties") {
                counts_.add("feature_members_dropped");
            }
        }
        out_.put(">\n");
        const auto& properties = *Find(feature, "properties");
        const auto columns = VertexColumns(feature);
        std::unordered_set<std::string_view> written{"folder"};
        if (const auto* folder = Find(properties, "folder"); folder && (folder->kind != ValueKind::text || folder->text.empty())) written.clear();
        const auto known = [&](std::string_view element, std::initializer_list<std::string_view> names) {
            for (const auto name : names) {
                const auto* v = Find(properties, name);
                if (!v || (v->kind != ValueKind::text && v->kind != ValueKind::timestamp && !IsNumber(*v))) continue;
                if (IsNumber(*v)) counts_.add("typed_values_as_text");
                element_(element, *v);
                written.insert(name);
                return;
            }
        };
        const auto flag = [&](std::string_view name) {
            const auto* v = Find(properties, name);
            if (!v || v->kind != ValueKind::boolean) return;
            PutElement(out_, name, v->boolean ? "1" : "0", counts_);
            out_.put('\n');
            written.insert(name);
        };
        const auto time = [&](std::string_view name) -> const Value* {
            const auto* v = Find(properties, name);
            return v && (v->kind == ValueKind::text || v->kind == ValueKind::timestamp) && KmlDate(v->text) ? v : nullptr;
        };
        // Schema order: name, visibility, open, address, phoneNumber, Snippet, description, time, ExtendedData, geometry.
        known("name", {"name"});
        flag("visibility");
        flag("open");
        known("address", {"address"});
        known("phoneNumber", {"phoneNumber"});
        known("Snippet", {"snippet"});
        known("description", {"description", "desc"});
        const auto *begin = time("begin"), *end = time("end");
        if (begin || end) {
            out_.put("<TimeSpan>");
            if (begin) PutElement(out_, "begin", begin->text, counts_);
            if (end) PutElement(out_, "end", end->text, counts_);
            out_.put("</TimeSpan>\n");
            if (begin) written.insert("begin");
            if (end) written.insert("end");
        } else {
            for (const std::string_view name : {"timestamp", "time"})
                if (const auto* when = time(name)) {
                    out_.put("<TimeStamp>");
                    PutElement(out_, "when", when->text, counts_);
                    out_.put("</TimeStamp>\n");
                    written.insert(name);
                    break;
                }
        }
        bool extended = false;
        for (const auto& member : properties.object) {
            if (written.contains(member.name) || columns.consumes(member.name)) continue;
            if (!extended) out_.put("<ExtendedData>\n");
            extended = true;
            out_.put("<Data name=\"");
            PutEscaped(out_, member.name, counts_, true);
            out_.put("\">");
            const auto kind = member.value.kind;
            if (kind != ValueKind::null) PutElement(out_, "value", ScalarText(member.value, maximum_, counts_), counts_);
            if (kind != ValueKind::text && kind != ValueKind::timestamp && kind != ValueKind::null)
                counts_.add(Scalar(member.value) ? "typed_values_as_text" : "nested_values_as_json");
            out_.put("</Data>\n");
        }
        if (extended) out_.put("</ExtendedData>\n");
        counts_.add("coordinate_properties_dropped", columns.mismatched);
        const Columns::Column* times = nullptr; // without times the line is a LineString, which holds no such values
        const auto& shape = *Find(feature, "geometry");
        const bool line = shape.kind == ValueKind::object && Find(shape, "type")->text != "MultiPoint";
        for (const auto& column : columns.list)
            if (column.name == "times" && line && datable(columns, column)) times = &column;
        if (!times) counts_.add("coordinate_properties_dropped", columns.list.size());
        if (shape.kind == ValueKind::object) {
            if (times) {
                tracks(shape, columns, *times);
            } else {
                geometry(shape);
            }
            out_.put('\n');
        }
        out_.put("</Placemark>\n");
    }
    static bool datable(const Columns& columns, const Columns::Column& column) {
        const auto good = [](const Value& list) {
            return std::all_of(list.array.begin(), list.array.end(), [](const Value& v) {
                return v.kind == ValueKind::null || ((v.kind == ValueKind::text || v.kind == ValueKind::timestamp) && KmlDate(v.text));
            });
        };
        return columns.nested ? std::all_of(column.values->array.begin(), column.values->array.end(), good) : good(*column.values);
    }
    void number(const Value& v) { out_.put(FixedNumber(NumberOf(v))); }
    void tuple(const Value& position, char separator) {
        number(position.array[0]);
        out_.put(separator);
        number(position.array[1]);
        if (position.array.size() > 2) {
            out_.put(separator);
            number(position.array[2]);
        }
        if (position.array.size() > 3) counts_.add("position_elements_dropped", position.array.size() - 3);
    }
    void tracks(const Value& geometry, const Columns& columns, const Columns::Column& times) {
        const auto& coordinates = *Find(geometry, "coordinates");
        extra(geometry);
        const auto one = [&](const Value& line, std::size_t part) {
            out_.put("<gx:Track>");
            for (std::size_t i = 0; i < line.array.size(); ++i) {
                const auto& when = columns.at(times, part, i);
                PutElement(out_, "when", when.kind == ValueKind::null ? std::string_view{} : std::string_view(when.text), counts_);
            }
            for (const auto& position : line.array) {
                out_.put("<gx:coord>");
                tuple(position, ' ');
                out_.put("</gx:coord>");
            }
            if (columns.list.size() > 1) arrays(columns, times, part, line.array.size());
            out_.put("</gx:Track>");
        };
        if (!columns.nested) {
            one(coordinates, 0);
            return;
        }
        out_.put("<gx:MultiTrack>");
        for (std::size_t i = 0; i < coordinates.array.size(); ++i) one(coordinates.array[i], i);
        out_.put("</gx:MultiTrack>");
    }
    void arrays(const Columns& columns, const Columns::Column& times, std::size_t part, std::size_t size) {
        out_.put("<ExtendedData><SchemaData>");
        for (const auto& column : columns.list) {
            if (&column == &times) continue;
            out_.put("<gx:SimpleArrayData name=\"");
            PutEscaped(out_, column.name, counts_, true);
            out_.put("\">");
            for (std::size_t i = 0; i < size; ++i) {
                const auto& cell = columns.at(column, part, i);
                const bool empty = cell.kind == ValueKind::null;
                PutElement(out_, "gx:value", empty ? std::string() : ScalarText(cell, maximum_, counts_), counts_);
                if (!empty && cell.kind != ValueKind::text && cell.kind != ValueKind::timestamp)
                    counts_.add(Scalar(cell) ? "typed_values_as_text" : "nested_values_as_json");
            }
            out_.put("</gx:SimpleArrayData>");
        }
        out_.put("</SchemaData></ExtendedData>");
    }
    void extra(const Value& geometry) {
        for (const auto& member : geometry.object)
            if (member.name != "type" && member.name != "coordinates" && member.name != "geometries")
                counts_.add(member.name == "bbox" ? "bboxes_dropped" : "geometry_members_dropped");
    }
    void positions(const Value& list) {
        out_.put("<coordinates>");
        for (std::size_t i = 0; i < list.array.size(); ++i) {
            if (i) out_.put(' ');
            tuple(list.array[i], ',');
        }
        out_.put("</coordinates>");
    }
    void polygon(const Value& rings) {
        out_.put("<Polygon>");
        for (std::size_t i = 0; i < rings.array.size(); ++i) {
            out_.put(i ? "<innerBoundaryIs><LinearRing>" : "<outerBoundaryIs><LinearRing>");
            positions(rings.array[i]);
            out_.put(i ? "</LinearRing></innerBoundaryIs>" : "</LinearRing></outerBoundaryIs>");
        }
        out_.put("</Polygon>");
    }
    void point(const Value& position) {
        out_.put("<Point><coordinates>");
        tuple(position, ',');
        out_.put("</coordinates></Point>");
    }
    void lineString(const Value& line) {
        out_.put("<LineString>");
        positions(line);
        out_.put("</LineString>");
    }
    void geometry(const Value& g) { // recursion bounded by the validator
        extra(g);
        const auto& type = Find(g, "type")->text;
        if (type == "GeometryCollection") {
            out_.put("<MultiGeometry>");
            for (const auto& part : Find(g, "geometries")->array) geometry(part);
            out_.put("</MultiGeometry>");
            return;
        }
        const auto& coordinates = *Find(g, "coordinates");
        if (coordinates.array.empty()) {
            counts_.add("empty_geometries_dropped");
        } else if (type == "Point") {
            point(coordinates);
        } else if (type == "LineString") {
            lineString(coordinates);
        } else if (type == "Polygon") {
            polygon(coordinates);
        } else {
            out_.put("<MultiGeometry>");
            for (const auto& part : coordinates.array) {
                if (type == "MultiPoint") {
                    point(part);
                } else if (type == "MultiLineString") {
                    lineString(part);
                } else {
                    polygon(part);
                }
            }
            out_.put("</MultiGeometry>");
        }
    }

    Output& out_;
    Counts& counts_;
    std::uint64_t maximum_;
    std::unordered_set<std::string_view> ids_;
};
} // namespace
} // namespace detail

DecodeResult DecodeKml(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        Counts counts;
        Budget budget(limits);
        const auto document = ParseXml(source, limits, counts);
        Shape shape;
        auto collection = KmlReader(*document, budget, counts, shape).run();
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)}};
        Finish(result, std::move(collection), budget, counts, options);
    });
}
EncodeResult EncodeKml(const models::Value& value, const registry::Limits& limits, const EncodeOptions&) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        using namespace detail;
        Counts counts;
        Value storage;
        const auto& collection = EncoderInput(value, storage, limits, counts);
        RequireWgs84(collection);
        Output out(limits.maximumOutputBytes);
        KmlWriter(out, counts, limits.maximumOutputBytes).run(collection);
        Finish(result, out, counts);
    });
}
} // namespace arken::fmt::geo
