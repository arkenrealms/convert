#include "internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>

// Garmin Training Center Database v2 reader and writer.
namespace arken::fmt::geo2 {
namespace detail {
namespace {
using Node = std::uint32_t;

struct Name {
    std::string_view element, property;
};
// Leaves of Lap and of its LX extension; the names are those of the FIT profile (see fit_profile.hpp).
constexpr std::array<Name, 20> lapNames{{{"TotalTimeSeconds", "total_timer_time"}, {"DistanceMeters", "total_distance"},
    {"MaximumSpeed", "max_speed"}, {"Calories", "total_calories"}, {"AverageHeartRateBpm", "avg_heart_rate"},
    {"MaximumHeartRateBpm", "max_heart_rate"}, {"Intensity", "intensity"}, {"Cadence", "avg_cadence"}, {"TriggerMethod", "lap_trigger"},
    {"Notes", "notes"}, {"AvgSpeed", "avg_speed"}, {"AvgWatts", "avg_power"}, {"MaxWatts", "max_power"}, {"MaxBikeCadence", "max_cadence"},
    {"MaxRunCadence", "max_cadence"}, {"AvgRunCadence", "avg_cadence"}, {"Steps", "steps"}, {"RunCadence", "run_cadence"},
    {"Speed", "speed"}, {"Watts", "power"}}};
// "MaxBikeCadence" -> "max_bike_cadence"
std::string SnakeCase(std::string_view name) {
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const bool upper = name[i] >= 'A' && name[i] <= 'Z';
        if (upper && i && !(name[i - 1] >= 'A' && name[i - 1] <= 'Z')) out.push_back('_');
        out.push_back(upper ? static_cast<char>(name[i] - 'A' + 'a') : name[i]);
    }
    return out;
}
std::string PropertyName(std::string_view element) {
    for (const auto& known : lapNames)
        if (known.element == element) return std::string(known.property);
    return SnakeCase(element);
}

class TcxReader {
public:
    TcxReader(const XmlDocument& document, Budget& budget, Counts& counts, Shape& shape, bool flatten)
        : doc_(document), budget_(budget), counts_(counts), shape_(shape), flatten_(flatten) {}

    Value run() {
        if (doc_.nodes[0].name != "TrainingCenterDatabase") Fail("not_tcx", "The XML root element is not TrainingCenterDatabase.");
        if (doc_.space(0).ends_with("/v1")) Fail("unsupported_variant", "The file uses Training Center Database version 1; only version 2 is read.");
        Properties metadata(budget_, counts_);
        doc_.eachChild(0, [&](Node child) {
            const auto name = doc_.nodes[child].name;
            if (name == "Activities") {
                doc_.eachChild(child, [&](Node item) { activities(item); });
            } else if (name == "Courses") {
                doc_.eachChild(child, [&](Node item) {
                    if (doc_.nodes[item].name == "Course") {
                        course(item);
                    } else {
                        counts_.add("elements_dropped");
                    }
                });
            } else if (name == "Author") {
                author(child, metadata);
            } else if (name == "Workouts") {
                doc_.eachChild(child, [&](Node) { counts_.add("workouts_dropped"); });
            } else if (name == "Folders") {
                counts_.add("folders_dropped", doc_.hasElements(child));
            } else {
                counts_.add("elements_dropped");
            }
        });
        if (features_.array.empty()) Fail("no_track_data", "The file holds no activity and no course.");
        return MakeCollection(budget_, std::move(features_), metadata.take());
    }

private:
    std::optional<Node> child(Node n, std::string_view name) const {
        std::optional<Node> found;
        doc_.eachChild(n, [&](Node c) {
            if (!found && doc_.nodes[c].name == name) found = c;
        });
        return found;
    }
    // Text of a leaf, or of the Value child that TCX wraps heart rates in.
    std::string leafText(Node n) const {
        if (const auto value = child(n, "Value")) n = *value;
        return std::string(Trim(doc_.text(n)));
    }
    std::optional<Value> number(Node n) {
        const auto text = leafText(n);
        if (text.empty()) {
            counts_.add("empty_values_dropped");
            return std::nullopt;
        }
        budget_.take(1);
        if (const auto whole = ParseInteger(text)) return Value::Integer(*whole);
        if (const auto real = ParseReal(text)) return Value::Real(*real);
        counts_.add("typed_values_kept_as_text");
        budget_.take(0, text.size());
        return Value::Text(text);
    }
    std::optional<Value> time(std::string_view raw) {
        const auto text = Trim(raw);
        if (text.empty()) {
            counts_.add("empty_values_dropped");
            return std::nullopt;
        }
        budget_.take(1, text.size());
        if (IsDateTime(text, true)) return Value::Timestamp(std::string(text));
        counts_.add("typed_values_kept_as_text");
        return Value::Text(std::string(text));
    }
    // Calls use(name, node) for every leaf element below an Extensions element.
    void extensions(Node n, const auto& use) {
        for (Node i = n + 1; i < doc_.nodes[n].end; ++i) {
            const auto& node = doc_.nodes[i];
            if (node.isText()) continue;
            for (auto a = node.firstAttribute; a < node.firstAttribute + node.attributes; ++a)
                if (doc_.attributes[a].name != "xmlns" && doc_.attributes[a].prefix != "xmlns" && doc_.attributes[a].prefix != "xsi")
                    counts_.add("extension_attributes_dropped");
            bool leaf = true;
            for (Node c = i + 1; c < node.end; ++c) leaf = leaf && doc_.nodes[c].isText();
            if (leaf && node.end > i + 1) use(node.name, i);
            if (!leaf) {
                // A wrapped value is one leaf.
                if (const auto value = child(i, "Value"); value && doc_.nodes[*value].end == node.end) {
                    use(node.name, i);
                    i = node.end - 1;
                }
            }
        }
    }
    void author(Node n, Properties& metadata) {
        doc_.eachChild(n, [&](Node c) {
            if (doc_.nodes[c].name == "Name" && !metadata.has("author")) {
                metadata.add("author", MakeText(budget_, Trim(doc_.text(c))));
            } else {
                counts_.add("author_details_dropped");
            }
        });
    }
    std::optional<Location> location(Node n) {
        const auto lat = child(n, "LatitudeDegrees"), lon = child(n, "LongitudeDegrees");
        const auto latitude = lat ? leafText(*lat) : std::string(), longitude = lon ? leafText(*lon) : std::string();
        if (latitude.empty() && longitude.empty()) return std::nullopt;
        const auto y = ParseReal(latitude), x = ParseReal(longitude);
        if (!x || !y) Fail("invalid_coordinates", "A TCX position has no numeric latitude and longitude.");
        if (std::fabs(*x) > 180 || std::fabs(*y) > 90) counts_.add("positions_out_of_range");
        return Location{*x, *y};
    }
    std::optional<double> altitude(Node n) {
        const auto found = child(n, "AltitudeMeters");
        if (!found) return std::nullopt;
        const auto value = ParseReal(leafText(*found));
        if (!value) counts_.add("invalid_elevations_dropped");
        return value;
    }
    bool hasLocation(Node n) { // any Trackpoint below n with a non-empty Position
        for (Node i = n + 1; i < doc_.nodes[n].end; ++i)
            if (doc_.nodes[i].name == "LatitudeDegrees" && !Trim(doc_.text(i)).empty()) return true;
        return false;
    }

    void trackpoint(Node n, TrackBuilder& track, bool located, std::uint64_t lap) {
        std::optional<Location> at;
        if (const auto position = child(n, "Position")) at = location(*position);
        if (located && !at) {
            counts_.add("points_without_position_dropped");
            return;
        }
        track.row(at, altitude(n));
        if (flatten_) {
            budget_.take(1);
            track.set("lap", Value::Integer(static_cast<std::int64_t>(lap)));
        }
        bool cadence = false;
        const auto put = [&](std::string_view name, std::optional<Value> value) {
            if (value) track.set(name, std::move(*value));
        };
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Time") {
                put("times", time(doc_.text(c)));
            } else if (name == "DistanceMeters") {
                put("distance", number(c));
            } else if (name == "HeartRateBpm") {
                put("hr", number(c));
            } else if (name == "Cadence") {
                put("cad", number(c));
                cadence = true;
            } else if (name == "SensorState") {
                put("sensor_state", MakeText(budget_, Trim(doc_.text(c))));
            } else if (name != "Position" && name != "AltitudeMeters" && name != "Extensions") {
                counts_.add("elements_dropped");
            }
        });
        if (const auto more = child(n, "Extensions"))
            extensions(*more, [&](std::string_view name, Node leaf) {
                auto property = name == "RunCadence" && !cadence ? std::string("cad") : PropertyName(name);
                if (property == "times" || property == "ele" || property == "lap") property.insert(0, "extension_");
                put(property, number(leaf));
            });
    }
    // Reads one Track; returns the number of points kept.
    std::uint64_t track(Node n, TrackBuilder& builder, bool located, std::uint64_t lap) {
        const auto before = builder.rows();
        doc_.eachChild(n, [&](Node c) {
            if (doc_.nodes[c].name == "Trackpoint") {
                trackpoint(c, builder, located, lap);
            } else {
                counts_.add("elements_dropped");
            }
        });
        return builder.rows() - before;
    }
    Value lap(Node n, TrackBuilder* builder, bool located, std::uint64_t index) {
        Properties properties(budget_, counts_);
        if (const auto start = doc_.attribute(n, "StartTime"))
            if (auto value = time(*start)) properties.add("start_time", std::move(*value));
        std::vector<std::uint64_t> tracks;
        const auto put = [&](const std::string& name, std::optional<Value> value) {
            if (!value) return;
            if (properties.has(name)) {
                counts_.add("repeated_elements_dropped");
            } else {
                properties.add(name, std::move(*value));
            }
        };
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Track" && builder) {
                tracks.push_back(track(c, *builder, located, index));
            } else if (name == "Extensions") {
                return;
            } else if (name == "Intensity" || name == "TriggerMethod" || name == "Notes") {
                put(PropertyName(name), MakeText(budget_, Trim(doc_.text(c))));
            } else if (std::any_of(lapNames.begin(), lapNames.begin() + 10, [&](const Name& known) { return known.element == name; })) {
                put(PropertyName(name), number(c));
            } else {
                counts_.add("lap_elements_dropped"); // course laps repeat their first and last positions
            }
        });
        if (const auto more = child(n, "Extensions"))
            extensions(*more, [&](std::string_view name, Node leaf) { put(PropertyName(name), number(leaf)); });
        if (builder) {
            std::uint64_t points = 0;
            for (const auto count : tracks) points += count;
            budget_.take(1);
            properties.add("points", Value::Integer(static_cast<std::int64_t>(points)));
            if (tracks.size() > 1) {
                budget_.take(1 + tracks.size());
                auto list = Value::Array();
                for (const auto count : tracks) list.array.push_back(Value::Integer(static_cast<std::int64_t>(count)));
                properties.add("tracks", std::move(list));
            }
        }
        return properties.take();
    }
    void creator(Node n, Properties& properties) {
        const auto put = [&](std::string_view name, std::string_view text) {
            if (!text.empty()) properties.add(name, MakeText(budget_, text));
        };
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Name") {
                put("creator", Trim(doc_.text(c)));
            } else if (name == "UnitId") {
                put("creator_unit_id", Trim(doc_.text(c)));
            } else if (name == "ProductID") {
                put("creator_product_id", Trim(doc_.text(c)));
            } else if (name == "Version") {
                std::string version;
                for (const auto* part : {"VersionMajor", "VersionMinor", "BuildMajor", "BuildMinor"})
                    if (const auto value = child(c, part)) version += (version.empty() ? "" : ".") + leafText(*value);
                put("creator_version", version);
            } else {
                counts_.add("elements_dropped");
            }
        });
    }
    void activities(Node n) {
        const auto name = doc_.nodes[n].name;
        if (name == "Activity") {
            activity(n);
        } else if (name == "MultiSportSession") {
            counts_.add("multi_sport_sessions");
            doc_.eachChild(n, [&](Node part) {
                doc_.eachChild(part, [&](Node item) {
                    if (doc_.nodes[item].name == "Activity") {
                        activity(item);
                    } else if (doc_.nodes[item].name == "Transition") {
                        counts_.add("transitions_dropped");
                    } else {
                        counts_.add("elements_dropped");
                    }
                });
            });
        } else {
            counts_.add("elements_dropped");
        }
    }
    void text(Properties& properties, std::string_view name, std::string_view value) { properties.add(name, MakeText(budget_, value)); }
    void feature(Value geometry, Value properties) {
        features_.array.push_back(MakeFeature(budget_, std::nullopt, std::move(geometry), std::move(properties)));
        ++shape_.features;
    }
    void laps(Value laps, Properties& properties) {
        if (laps.array.empty()) return;
        if (flatten_) {
            counts_.add("laps_dropped", laps.array.size()); // the rows carry the lap number
            return;
        }
        properties.add("laps", std::move(laps));
    }
    void activity(Node n) {
        Properties properties(budget_, counts_);
        text(properties, "kind", "activity");
        if (const auto sport = doc_.attribute(n, "Sport")) text(properties, "sport", Trim(*sport));
        const bool located = hasLocation(n);
        TrackBuilder track(budget_, counts_, shape_, located);
        budget_.take(1);
        auto list = Value::Array();
        std::optional<Node> made;
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Id" && !properties.has("start_time")) {
                if (auto value = time(doc_.text(c))) properties.add("start_time", std::move(*value));
            } else if (name == "Lap") {
                list.array.push_back(lap(c, &track, located, list.array.size()));
                budget_.take(1);
            } else if (name == "Notes") {
                text(properties, "notes", Trim(doc_.text(c)));
            } else if (name == "Creator" && !made) {
                made = c;
            } else {
                counts_.add("elements_dropped");
            }
        });
        if (made) creator(*made, properties);
        laps(std::move(list), properties);
        auto geometry = track.finish(properties);
        feature(std::move(geometry), properties.take());
    }
    void course(Node n) {
        Properties properties(budget_, counts_);
        text(properties, "kind", "course");
        bool located = false, described = false;
        std::vector<Node> points;
        doc_.eachChild(n, [&](Node c) { located = located || (doc_.nodes[c].name == "Track" && hasLocation(c)); });
        TrackBuilder builder(budget_, counts_, shape_, located);
        budget_.take(1);
        auto list = Value::Array();
        std::optional<Node> made;
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Name") {
                text(properties, "name", Trim(doc_.text(c)));
            } else if (name == "Lap") {
                list.array.push_back(lap(c, nullptr, located, 0));
                budget_.take(1);
                described = true;
            } else if (name == "Track") {
                track(c, builder, located, 0);
                described = true;
            } else if (name == "Notes") {
                text(properties, "notes", Trim(doc_.text(c)));
            } else if (name == "CoursePoint") {
                points.push_back(c);
            } else if (name == "Creator" && !made) {
                made = c;
            } else {
                counts_.add("elements_dropped");
            }
        });
        if (made) creator(*made, properties);
        // A course that only holds course points is represented by them.
        if (described || points.empty()) {
            laps(std::move(list), properties);
            auto geometry = builder.finish(properties);
            feature(std::move(geometry), properties.take());
        } else {
            counts_.add("courses_without_track");
        }
        for (const auto point : points) coursePoint(point);
    }
    void coursePoint(Node n) {
        Properties properties(budget_, counts_);
        text(properties, "kind", "course_point");
        std::optional<Location> at;
        doc_.eachChild(n, [&](Node c) {
            const auto name = doc_.nodes[c].name;
            if (name == "Name") {
                text(properties, "name", Trim(doc_.text(c)));
            } else if (name == "Time") {
                if (auto value = time(doc_.text(c))) properties.add("time", std::move(*value));
            } else if (name == "PointType") {
                text(properties, "point_type", Trim(doc_.text(c)));
            } else if (name == "Notes") {
                text(properties, "notes", Trim(doc_.text(c)));
            } else if (name == "Position") {
                at = location(c);
            } else if (name != "AltitudeMeters") {
                counts_.add("elements_dropped");
            }
        });
        if (!at) {
            counts_.add("points_without_position");
            feature(Value::Null(), properties.take());
            return;
        }
        ++shape_.positions;
        feature(Geometry(budget_, "Point", Position(budget_, at->lon, at->lat, altitude(n))), properties.take());
    }

    const XmlDocument& doc_;
    Budget& budget_;
    Counts& counts_;
    Shape& shape_;
    bool flatten_;
    Value features_ = Value::Array();
};

double Distance(const Value& a, const Value& b) noexcept { // metres on a sphere
    constexpr double radians = 3.14159265358979323846 / 180;
    const double lat1 = NumberOf(a.array[1]) * radians, lat2 = NumberOf(b.array[1]) * radians;
    const double u = std::sin((lat2 - lat1) / 2), v = std::sin((NumberOf(b.array[0]) - NumberOf(a.array[0])) * radians / 2);
    return 2 * 6371008.8 * std::asin(std::min(1.0, std::sqrt(u * u + std::cos(lat1) * std::cos(lat2) * v * v)));
}

class TcxWriter {
public:
    explicit TcxWriter(Counts& counts, Output& out) : counts_(counts), out_(out) {}

    void run(const Value& collection) {
        const auto& features = Find(collection, "features")->array;
        enum class Role { activity, course, point, none };
        std::vector<Role> roles;
        std::vector<Track> tracks(features.size());
        for (std::size_t i = 0; i < features.size(); ++i) {
            auto& track = tracks[i];
            load(features[i], track);
            const auto kind = textOf(features[i], "kind");
            if (track.rows) {
                roles.push_back(!track.times.empty() && kind != "course" ? Role::activity : Role::course);
                if (!track.points.empty()) counts_.add("points_beside_lines_dropped", track.points.size());
            } else if (!track.points.empty()) {
                roles.push_back(Role::point);
            } else if ((kind == "activity" || kind == "course") && Find(*Find(features[i], "properties"), "laps")) {
                roles.push_back(kind == "activity" ? Role::activity : Role::course); // summaries without points
            } else {
                roles.push_back(Role::none);
                counts_.add("features_without_track_dropped");
            }
            if (roles.back() != Role::none && Find(features[i], "id")) counts_.add("feature_ids_dropped");
            if (Find(features[i], "bbox")) counts_.add("bounding_boxes_dropped");
        }
        const auto any = [&](Role role) { return std::find(roles.begin(), roles.end(), role) != roles.end(); };
        if (!any(Role::activity) && !any(Role::course) && !any(Role::point))
            Fail("no_track_data", "The data holds no line and no point that a TCX file can carry.");
        for (const auto& member : collection.object)
            if (member.name != "type" && member.name != "features" && member.name != "metadata" && member.name != "crs") counts_.add("collection_members_dropped");
        out_.put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<TrainingCenterDatabase xmlns=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2\""
                 " xmlns:ns3=\"http://www.garmin.com/xmlschemas/ActivityExtension/v2\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n");
        if (any(Role::activity)) {
            out_.put("<Activities>\n");
            for (std::size_t i = 0; i < features.size(); ++i)
                if (roles[i] == Role::activity) activity(features[i], tracks[i]);
            out_.put("</Activities>\n");
        }
        if (any(Role::course) || any(Role::point)) {
            out_.put("<Courses>\n");
            std::vector<std::size_t> loose;
            bool open = false, follows = false;
            const auto close = [&] {
                if (open) out_.put("</Course>\n");
                open = false;
            };
            for (std::size_t i = 0; i < features.size(); ++i) {
                if (roles[i] == Role::course) {
                    close();
                    course(features[i], tracks[i]);
                    open = follows = true;
                } else if (roles[i] == Role::point && follows && textOf(features[i], "kind") == "course_point") {
                    coursePoints(features[i], tracks[i]);
                } else {
                    follows = false;
                    if (roles[i] == Role::point) loose.push_back(i);
                }
            }
            close();
            if (!loose.empty()) {
                out_.put("<Course><Name>Points</Name>\n");
                for (const auto i : loose) coursePoints(features[i], tracks[i]);
                out_.put("</Course>\n");
            }
            out_.put("</Courses>\n");
        }
        metadata(Find(collection, "metadata"));
        out_.put("</TrainingCenterDatabase>\n");
    }

private:
    struct Track {
        std::vector<const Value*> lines; // arrays of positions
        std::vector<const Value*> points;
        const Value* samples = nullptr; // parallel arrays without positions
        std::size_t rows = 0;
        Columns columns;
        std::vector<std::pair<std::string_view, const Value*>> flat; // columns of `samples`
        std::vector<std::string> times;                              // one per row, or none
    };

    static std::string_view textOf(const Value& feature, std::string_view name) {
        const auto* v = Find(*Find(feature, "properties"), name);
        return v && (v->kind == ValueKind::text || v->kind == ValueKind::timestamp) ? std::string_view(v->text) : std::string_view{};
    }
    static void collect(const Value& geometry, Track& track) { // nesting was bounded by the validator
        if (const auto* parts = Find(geometry, "geometries")) {
            for (const auto& part : parts->array) collect(part, track);
            return;
        }
        const auto& type = Find(geometry, "type")->text;
        const auto& coordinates = *Find(geometry, "coordinates");
        if (coordinates.array.empty()) return;
        const auto add = [&](const Value& line) {
            track.lines.push_back(&line);
            track.rows += line.array.size();
        };
        if (type == "Point") {
            track.points.push_back(&coordinates);
        } else if (type == "MultiPoint") {
            for (const auto& point : coordinates.array) track.points.push_back(&point);
        } else if (type == "LineString") {
            add(coordinates);
        } else if (type == "MultiPolygon") {
            for (const auto& polygon : coordinates.array)
                for (const auto& ring : polygon.array) add(ring);
        } else {
            for (const auto& line : coordinates.array) add(line);
        }
    }
    void load(const Value& feature, Track& track) {
        const auto& geometry = *Find(feature, "geometry");
        const auto& properties = *Find(feature, "properties");
        if (geometry.kind == ValueKind::object) {
            collect(geometry, track);
            track.columns = VertexColumns(feature);
            counts_.add("coordinate_properties_dropped", track.columns.mismatched);
            const auto& type = Find(geometry, "type")->text;
            if (type == "Polygon" || type == "MultiPolygon") counts_.add("polygon_rings_as_tracks", track.lines.size());
            if (track.lines.empty()) {
                counts_.add("coordinate_properties_dropped", track.columns.list.size());
                track.columns.list.clear();
            }
        } else if (const auto* samples = Find(properties, "samples"); samples && samples->kind == ValueKind::object) {
            for (const auto& member : samples->object) {
                if (member.value.kind != ValueKind::array || (track.rows && member.value.array.size() != track.rows)) {
                    counts_.add("coordinate_properties_dropped");
                    continue;
                }
                track.rows = member.value.array.size();
                track.flat.emplace_back(member.name, &member.value);
            }
            track.samples = samples;
        }
        const auto times = column(track, {"times", "time"});
        if (!times) return;
        std::vector<std::string> values(track.rows);
        std::string last;
        std::uint64_t filled = 0;
        std::size_t leading = 0;
        eachRow(track, [&](std::size_t row, std::size_t part, std::size_t index) {
            const auto& cell = value(track, *times, part, index);
            if ((cell.kind == ValueKind::timestamp || cell.kind == ValueKind::text) && IsDateTime(Trim(cell.text), true)) {
                last = std::string(Trim(cell.text));
            } else if (last.empty()) {
                ++leading;
                return;
            } else {
                ++filled;
            }
            values[row] = last;
        });
        if (last.empty()) return;
        for (std::size_t i = 0; i < leading; ++i) values[i] = values[leading];
        counts_.add("missing_times_filled", filled + leading);
        track.times = std::move(values);
    }
    using ColumnIndex = std::size_t;
    static std::size_t columnCount(const Track& t) { return t.samples ? t.flat.size() : t.columns.list.size(); }
    static std::string_view columnName(const Track& t, ColumnIndex i) { return t.samples ? t.flat[i].first : t.columns.list[i].name; }
    static const Value& value(const Track& t, ColumnIndex i, std::size_t part, std::size_t index) {
        return t.samples ? t.flat[i].second->array[index] : t.columns.at(t.columns.list[i], part, index);
    }
    static std::optional<ColumnIndex> column(const Track& t, std::initializer_list<std::string_view> names) {
        for (const auto name : names)
            for (ColumnIndex i = 0; i < columnCount(t); ++i)
                if (columnName(t, i) == name) return i;
        return std::nullopt;
    }
    template <class F> static void eachRow(const Track& t, F&& visit) {
        std::size_t row = 0;
        if (t.samples)
            for (; row < t.rows; ++row) visit(row, 0, row);
        for (std::size_t part = 0; part < t.lines.size(); ++part)
            for (std::size_t i = 0; i < t.lines[part]->array.size(); ++i) visit(row++, part, i);
    }

    void element(std::string_view name, std::string_view text) { PutElement(out_, name, text, counts_); }
    void number(std::string_view name, double v) { element(name, FixedNumber(v)); }
    // Rounds into the range the schema gives a whole number, or reports the value as dropped.
    std::optional<double> whole(const Value* v, double low, double high) {
        if (!v || v->kind == ValueKind::null) return std::nullopt;
        const auto n = Numeric(*v);
        if (!n || std::round(*n) < low || std::round(*n) > high) {
            counts_.add("values_out_of_range_dropped");
            return std::nullopt;
        }
        if (std::round(*n) != *n) counts_.add("values_rounded");
        return std::round(*n);
    }
    std::optional<double> real(const Value* v) {
        if (!v || v->kind == ValueKind::null) return std::nullopt;
        const auto n = Numeric(*v);
        if (!n) counts_.add("values_out_of_range_dropped");
        return n;
    }
    void heartRate(std::string_view name, const Value* v) {
        if (const auto n = whole(v, 1, 255)) {
            out_.put('<');
            out_.put(name);
            out_.put("><Value>");
            out_.put(FixedNumber(*n));
            out_.put("</Value></");
            out_.put(name);
            out_.put('>');
        }
    }
    void position(const Value& p) {
        out_.put("<Position>");
        number("LatitudeDegrees", NumberOf(p.array[1]));
        number("LongitudeDegrees", NumberOf(p.array[0]));
        out_.put("</Position>");
    }

    struct Used {
        std::optional<ColumnIndex> distance, hr, cad, speed, power, sensor, ele;
    };
    Used usedColumns(const Track& t) {
        Used used;
        used.distance = column(t, {"distance", "distances"});
        used.hr = column(t, {"hr", "heart_rate", "heartRate", "heart", "heartRates", "heartrate"});
        used.cad = column(t, {"cad", "cadence", "cadences", "run_cadence"});
        used.speed = column(t, {"speed", "speeds", "enhanced_speed"});
        used.power = column(t, {"power", "watts", "Watts", "PowerInWatts"});
        used.sensor = column(t, {"sensor_state"});
        if (t.samples) used.ele = column(t, {"ele"});
        const auto times = column(t, {"times", "time"});
        for (ColumnIndex i = 0; i < columnCount(t); ++i)
            if (i != used.distance && i != used.hr && i != used.cad && i != used.speed && i != used.power && i != used.sensor && i != used.ele && i != times)
                counts_.add("coordinate_properties_dropped");
        return used;
    }
    void trackpoint(const Track& t, const Used& used, std::size_t row, std::size_t part, std::size_t index) {
        const auto cell = [&](const std::optional<ColumnIndex>& c) { return c ? &value(t, *c, part, index) : nullptr; };
        out_.put("<Trackpoint>");
        element("Time", t.times.empty() ? FormatTime(static_cast<std::int64_t>(row)) : t.times[row]);
        if (t.samples) {
            if (const auto n = real(cell(used.ele))) number("AltitudeMeters", *n);
        } else {
            const auto& p = t.lines[part]->array[index];
            position(p);
            if (p.array.size() > 2) number("AltitudeMeters", NumberOf(p.array[2]));
            if (p.array.size() > 3) counts_.add("extra_position_elements_dropped");
        }
        if (const auto n = real(cell(used.distance))) number("DistanceMeters", *n);
        heartRate("HeartRateBpm", cell(used.hr));
        if (const auto n = whole(cell(used.cad), 0, 254)) number("Cadence", *n);
        if (const auto* v = cell(used.sensor); v && v->kind == ValueKind::text) {
            if (v->text == "Present" || v->text == "Absent") {
                element("SensorState", v->text);
            } else {
                counts_.add("values_out_of_range_dropped");
            }
        }
        const auto speed = real(cell(used.speed)), power = whole(cell(used.power), 0, 65535);
        if (speed || power) {
            out_.put("<Extensions><ns3:TPX>");
            if (speed) number("ns3:Speed", *speed);
            if (power) number("ns3:Watts", *power);
            out_.put("</ns3:TPX></Extensions>");
        }
        out_.put("</Trackpoint>\n");
    }
    struct Cut {
        const Value* source = nullptr;      // lap object, if any
        std::vector<std::size_t> tracks;    // points per track
        std::size_t first = 0, count = 0;   // rows
    };
    // The laps of the feature when their point counts add up to its rows, otherwise one lap.
    std::vector<Cut> cuts(const Value* laps, const Track& t) {
        std::vector<Cut> out;
        std::size_t row = 0;
        const auto size = [](const Value* v) -> std::optional<std::size_t> {
            if (!v || v->kind != ValueKind::integer || v->integer < 0) return std::nullopt;
            return static_cast<std::size_t>(v->integer);
        };
        bool usable = laps && laps->kind == ValueKind::array && !laps->array.empty() && t.lines.size() < 2;
        if (usable)
            for (const auto& lap : laps->array) {
                const auto points = size(Find(lap, "points"));
                if (!points || *points > t.rows - row) {
                    usable = false;
                    break;
                }
                Cut cut{&lap, {}, row, *points};
                std::size_t sum = 0;
                if (const auto* tracks = Find(lap, "tracks"); tracks && tracks->kind == ValueKind::array)
                    for (const auto& part : tracks->array) {
                        const auto n = size(&part);
                        if (!n || *n > *points - sum) {
                            sum = SIZE_MAX;
                            break;
                        }
                        sum += *n;
                        cut.tracks.push_back(*n);
                    }
                if (sum != *points) cut.tracks = {*points};
                out.push_back(std::move(cut));
                row += *points;
            }
        if (usable && row == t.rows) return out;
        if (laps) counts_.add("laps_dropped", std::max<std::size_t>(1, laps->array.size()));
        out.clear();
        Cut whole{nullptr, {}, 0, t.rows};
        if (t.samples) whole.tracks.push_back(t.rows);
        for (const auto* line : t.lines) whole.tracks.push_back(line->array.size());
        out.push_back(std::move(whole));
        return out;
    }
    struct RowPlace {
        std::size_t part, index;
    };
    static std::vector<RowPlace> places(const Track& t) {
        std::vector<RowPlace> out;
        out.reserve(t.rows);
        eachRow(t, [&](std::size_t, std::size_t part, std::size_t index) { out.push_back({part, index}); });
        return out;
    }
    void totals(const Value* lap, const Track& t, const Used& used, const std::vector<RowPlace>& at, std::size_t first, std::size_t count, bool course) {
        const auto field = [&](std::string_view name) { return lap ? Find(*lap, name) : nullptr; };
        auto seconds = real(field("total_timer_time"));
        if (!seconds) seconds = real(field("total_elapsed_time"));
        auto metres = real(field("total_distance"));
        if (!seconds || !metres) counts_.add("lap_totals_computed");
        if (!seconds) {
            seconds = count && t.times.empty() ? static_cast<double>(count - 1) : 0;
            if (count && !t.times.empty()) {
                const auto a = ParseTime(t.times[first]), b = ParseTime(t.times[first + count - 1]);
                if (a && b) seconds = std::max(0.0, *b - *a);
            }
        }
        if (!metres) {
            std::optional<double> start, end;
            double sum = 0;
            for (std::size_t i = first; i < first + count; ++i) {
                if (used.distance)
                    if (const auto n = Numeric(value(t, *used.distance, at[i].part, at[i].index))) {
                        if (!start) start = n;
                        end = n;
                    }
                if (!t.samples && i > first && at[i].part == at[i - 1].part)
                    sum += Distance(t.lines[at[i].part]->array[at[i - 1].index], t.lines[at[i].part]->array[at[i].index]);
            }
            metres = start && *end >= *start ? *end - *start : std::round(sum * 100) / 100;
        }
        number("TotalTimeSeconds", *seconds);
        number("DistanceMeters", *metres);
        if (!course) {
            if (const auto n = real(field("max_speed"))) number("MaximumSpeed", *n);
            number("Calories", whole(field("total_calories"), 0, 65535).value_or(0));
        }
        heartRate("AverageHeartRateBpm", field("avg_heart_rate"));
        heartRate("MaximumHeartRateBpm", field("max_heart_rate"));
        const auto* intensity = field("intensity");
        const auto word = intensity && intensity->kind == ValueKind::text ? LowerAscii(intensity->text) : std::string("active");
        if (word != "active" && word != "rest" && word != "resting") counts_.add("lap_values_generalised");
        element("Intensity", word.starts_with("rest") ? "Resting" : "Active");
        if (const auto n = whole(field("avg_cadence"), 0, 254)) number("Cadence", *n);
        if (course) return;
        const auto* trigger = field("lap_trigger");
        const auto cause = trigger && trigger->kind == ValueKind::text ? LowerAscii(trigger->text) : std::string("manual");
        std::string_view method = cause == "distance" ? "Distance" : cause == "time" ? "Time" : cause == "heartrate" ? "HeartRate"
            : cause == "location" || cause.starts_with("position") ? "Location" : "Manual";
        if (LowerAscii(method) != cause) counts_.add("lap_values_generalised");
        element("TriggerMethod", method);
    }
    void lapExtensions(const Value* lap, bool course) {
        if (!lap) return;
        // Totals carry the elapsed time only when there is no timer time (see totals).
        const auto* timer = Find(*lap, "total_timer_time");
        const bool timed = timer && Numeric(*timer);
        static constexpr std::array<std::string_view, 9> both{"total_timer_time", "total_distance", "avg_heart_rate", "max_heart_rate", "intensity",
            "avg_cadence", "avg_power", "tracks", "total_elapsed_time"};
        static constexpr std::array<std::string_view, 10> activities{"start_time", "max_speed", "total_calories", "lap_trigger", "notes", "avg_speed",
            "max_cadence", "max_power", "steps", "points"};
        const auto listed = [](const auto& names, std::string_view name) { return std::find(names.begin(), names.end(), name) != names.end(); };
        for (const auto& member : lap->object) {
            if (member.value.kind == ValueKind::null) continue;
            const bool used = member.name == "total_elapsed_time" ? !timed : listed(both, member.name) || (!course && listed(activities, member.name));
            if (!used) counts_.add("lap_values_dropped");
        }
        const auto average = whole(Find(*lap, "avg_power"), 0, 65535);
        if (course) { // a course lap has no notes, and its extension only an average power
            if (average) {
                out_.put("<Extensions><ns3:CX>");
                number("ns3:AvgWatts", *average);
                out_.put("</ns3:CX></Extensions>");
            }
            return;
        }
        if (const auto* notes = Find(*lap, "notes"); notes && notes->kind == ValueKind::text) element("Notes", notes->text);
        const auto speed = real(Find(*lap, "avg_speed")), cadence = whole(Find(*lap, "max_cadence"), 0, 254), maximum = whole(Find(*lap, "max_power"), 0, 65535),
            steps = whole(Find(*lap, "steps"), 0, 65535);
        if (!speed && !cadence && !average && !maximum && !steps) return;
        out_.put("<Extensions><ns3:LX>");
        if (speed) number("ns3:AvgSpeed", *speed);
        if (cadence) number("ns3:MaxBikeCadence", *cadence);
        if (steps) number("ns3:Steps", *steps);
        if (average) number("ns3:AvgWatts", *average);
        if (maximum) number("ns3:MaxWatts", *maximum);
        out_.put("</ns3:LX></Extensions>");
    }
    void creator(const Value& feature) {
        const auto name = textOf(feature, "creator");
        if (name.empty()) return;
        out_.put("<Creator xsi:type=\"Device_t\">");
        element("Name", name);
        const auto digits = [&](std::string_view property) {
            const auto text = textOf(feature, property);
            return ParseInteger(text).value_or(-1) >= 0 ? text : std::string_view("0");
        };
        element("UnitId", digits("creator_unit_id"));
        element("ProductID", digits("creator_product_id"));
        std::array<std::int64_t, 4> version{};
        auto rest = textOf(feature, "creator_version");
        for (auto& part : version) {
            const auto dot = rest.find('.');
            part = std::clamp<std::int64_t>(ParseInteger(rest.substr(0, dot)).value_or(0), 0, 65535);
            rest = dot == std::string_view::npos ? std::string_view{} : rest.substr(dot + 1);
        }
        out_.put("<Version>");
        constexpr std::array<std::string_view, 4> parts{"VersionMajor", "VersionMinor", "BuildMajor", "BuildMinor"};
        for (std::size_t i = 0; i < 4; ++i) element(parts[i], std::to_string(version[i]));
        out_.put("</Version></Creator>\n");
    }
    void dropped(const Value& feature, const std::vector<std::string_view>& used) {
        const auto& properties = *Find(feature, "properties");
        for (const auto& member : properties.object)
            if (member.value.kind != ValueKind::null && std::find(used.begin(), used.end(), member.name) == used.end()) counts_.add("properties_dropped");
    }
    // The properties that a line is written from; per-position values were read or counted by load().
    static std::vector<std::string_view> lineProperties(const Track& t) {
        std::vector<std::string_view> used{"kind", "notes", "name", "laps"};
        if (t.samples) used.push_back("samples");
        used.insert(used.end(), t.columns.consumed.begin(), t.columns.consumed.end());
        return used;
    }
    static bool hasText(const Value& feature, std::string_view name) { return !textOf(feature, name).empty(); }

    void activity(const Value& feature, const Track& t) {
        const auto sport = LowerAscii(hasText(feature, "sport") ? textOf(feature, "sport") : textOf(feature, "type"));
        const auto has = [&](std::string_view part) { return sport.find(part) != std::string::npos; };
        const std::string_view name = has("run") ? "Running" : has("bik") || has("cycl") || has("ride") ? "Biking" : "Other";
        if (LowerAscii(name) != sport) counts_.add("sports_generalised");
        const auto start = textOf(feature, "start_time");
        const auto* laps = Find(*Find(feature, "properties"), "laps");
        std::string id;
        if (IsDateTime(start, true)) {
            id = std::string(start);
        } else if (!t.times.empty()) {
            id = t.times[0];
        } else if (laps && laps->kind == ValueKind::array && !laps->array.empty())
            if (const auto* first = Find(laps->array[0], "start_time"); first && IsDateTime(first->text, true)) id = first->text;
        if (id.empty()) {
            counts_.add("times_synthesised");
            id = FormatTime(0);
        }
        out_.put("<Activity Sport=\"");
        out_.put(name);
        out_.put("\">\n");
        element("Id", id);
        out_.put('\n');
        const auto used = usedColumns(t);
        const auto at = places(t);
        for (const auto& cut : cuts(laps, t)) {
            const auto* begun = cut.source ? Find(*cut.source, "start_time") : nullptr;
            out_.put("<Lap StartTime=\"");
            PutEscaped(out_, begun && IsDateTime(begun->text, true) ? begun->text : cut.count && !t.times.empty() ? t.times[cut.first] : id, counts_, true);
            out_.put("\">");
            totals(cut.source, t, used, at, cut.first, cut.count, false);
            out_.put('\n');
            tracks(cut, t, used, at);
            lapExtensions(cut.source, false);
            out_.put("</Lap>\n");
        }
        notes(feature);
        creator(feature);
        auto properties = lineProperties(t);
        properties.insert(properties.end(), {"start_time", hasText(feature, "sport") ? "sport" : "type"});
        if (hasText(feature, "creator")) properties.insert(properties.end(), {"creator", "creator_unit_id", "creator_product_id", "creator_version"});
        dropped(feature, properties);
        out_.put("</Activity>\n");
    }
    void notes(const Value& feature) {
        if (hasText(feature, "notes")) {
            element("Notes", textOf(feature, "notes"));
            if (hasText(feature, "name")) counts_.add("properties_dropped");
        } else if (hasText(feature, "name")) { // an activity has no name element
            element("Notes", textOf(feature, "name"));
            counts_.add("names_written_as_notes");
        }
    }
    void tracks(const Cut& cut, const Track& t, const Used& used, const std::vector<RowPlace>& at) {
        auto row = cut.first;
        for (const auto count : cut.tracks) {
            if (!count) continue;
            out_.put("<Track>\n");
            for (std::size_t i = 0; i < count; ++i, ++row) trackpoint(t, used, row, at[row].part, at[row].index);
            out_.put("</Track>\n");
        }
    }
    void name(std::string_view text, std::size_t schemaLimit) {
        if (text.empty()) {
            counts_.add("names_added");
            text = "Unnamed";
        }
        if (text.size() > schemaLimit) counts_.add("names_beyond_schema_length");
        element("Name", text);
    }
    void course(const Value& feature, const Track& t) { // the caller closes the element
        out_.put("<Course>\n");
        name(textOf(feature, "name"), 15);
        if (t.times.empty() && t.rows) counts_.add("times_synthesised", t.rows);
        const auto used = usedColumns(t);
        const auto at = places(t);
        const auto* laps = Find(*Find(feature, "properties"), "laps");
        if (laps && laps->kind == ValueKind::array && !laps->array.empty()) {
            for (const auto& lap : laps->array) {
                out_.put("<Lap>");
                totals(&lap, t, used, at, 0, t.rows, true);
                lapExtensions(&lap, true);
                out_.put("</Lap>\n");
            }
        } else {
            out_.put("<Lap>");
            totals(nullptr, t, used, at, 0, t.rows, true);
            out_.put("</Lap>\n");
        }
        Cut all{nullptr, {}, 0, t.rows};
        if (t.samples) all.tracks.push_back(t.rows);
        for (const auto* line : t.lines) all.tracks.push_back(line->array.size());
        tracks(all, t, used, at);
        if (hasText(feature, "notes")) element("Notes", textOf(feature, "notes"));
        // The schema puts Creator after the course points, and gives a course neither sport nor start: all are counted.
        dropped(feature, lineProperties(t));
    }
    void coursePoints(const Value& feature, const Track& t) {
        if (textOf(feature, "kind") != "course_point") counts_.add("points_as_course_points", t.points.size());
        const auto time = Trim(textOf(feature, "time"));
        const bool timed = IsDateTime(time, true);
        if (!timed) counts_.add("times_synthesised", t.points.size());
        const auto wanted = textOf(feature, "point_type");
        constexpr std::array<std::string_view, 16> types{"Generic", "Summit", "Valley", "Water", "Food", "Danger", "Left", "Right", "Straight", "First Aid",
            "4th Category", "3rd Category", "2nd Category", "1st Category", "Hors Category", "Sprint"};
        constexpr std::array<std::string_view, 16> fit{"generic", "summit", "valley", "water", "food", "danger", "left", "right", "straight", "first_aid",
            "fourth_category", "third_category", "second_category", "first_category", "hors_category", "sprint"};
        std::string_view type = types[0];
        bool known = wanted.empty();
        for (std::size_t i = 0; i < types.size(); ++i)
            if (types[i] == wanted || fit[i] == wanted) {
                type = types[i];
                known = true;
            }
        if (!known) counts_.add("point_types_generalised");
        for (const auto* point : t.points) {
            out_.put("<CoursePoint>");
            name(textOf(feature, "name"), 10);
            element("Time", timed ? time : std::string_view("1970-01-01T00:00:00Z"));
            position(*point);
            if (point->array.size() > 2) number("AltitudeMeters", NumberOf(point->array[2]));
            element("PointType", type);
            if (hasText(feature, "notes")) element("Notes", textOf(feature, "notes"));
            out_.put("</CoursePoint>\n");
        }
        dropped(feature, {"kind", "name", "time", "point_type", "notes"});
    }
    void metadata(const Value* data) {
        if (!data || data->kind != ValueKind::object) return;
        for (const auto& member : data->object) {
            if (member.name == "author" && member.value.kind == ValueKind::text && !member.value.text.empty()) {
                out_.put("<Author xsi:type=\"Application_t\">");
                element("Name", member.value.text);
                out_.put("<Build><Version><VersionMajor>0</VersionMajor><VersionMinor>0</VersionMinor></Version></Build>"
                         "<LangID>en</LangID><PartNumber>000-00000-00</PartNumber></Author>\n");
            } else {
                counts_.add("metadata_dropped");
            }
        }
    }

    Counts& counts_;
    Output& out_;
};
} // namespace
} // namespace detail

DecodeResult DecodeTcx(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        Counts counts;
        Budget budget(limits);
        const auto document = ParseXml(source, limits, counts);
        Shape shape;
        auto collection = TcxReader(*document, budget, counts, shape, options.flattenPoints).run();
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)}};
        Finish(result, std::move(collection), budget, counts, options);
    });
}
EncodeResult EncodeTcx(const models::Value& value, const registry::Limits& limits) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        using namespace detail;
        Counts counts, ignored;
        Shape shape;
        Value storage;
        const auto& collection = EncoderInput(value, storage, limits, ignored, shape);
        RequireWgs84(collection);
        Output out(limits.maximumOutputBytes);
        TcxWriter(counts, out).run(collection);
        Finish(result, out, counts);
    });
}
} // namespace arken::fmt::geo2
