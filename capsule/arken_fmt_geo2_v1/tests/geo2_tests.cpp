#include "arken_fmt_geo2_v1/geo2.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace geo2 = arken::fmt::geo2;
namespace registry = arken::file_conversion::v1::registry;
using Options = std::initializer_list<std::pair<const char*, const char*>>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
registry::Bytes Bytes(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
const registry::Registry& Formats() {
    static const registry::Registry formats = [] {
        registry::Registry r;
        arken_fmt_geo_register(r);
        arken_fmt_geo2_register(r);
        return r;
    }();
    return formats;
}
registry::Registry::Conversion Run(std::string_view from, std::string_view to, std::string_view source, Options options = {}, const registry::Limits& limits = {}) {
    registry::Options selected;
    for (const auto& [name, value] : options) selected.set(name, value);
    return Formats().convert(from, to, Bytes(source), selected, limits);
}
std::string Convert(std::string_view from, std::string_view to, std::string_view source, Options options = {}) {
    const auto result = Run(from, to, source, options);
    if (!result) throw std::runtime_error("conversion failed: " + result.failure->code + ": " + result.failure->message + " for " + std::string(source.substr(0, 300)));
    return Text(result.bytes);
}
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n  actual:   " + actual + "\n  expected: " + expected);
}
void Rejected(std::string_view from, std::string_view source, std::string_view code, std::string_view to = "geojson", const registry::Limits& limits = {}) {
    const auto result = Run(from, to, source, {}, limits);
    Check(!result && result.failure->code == code && result.bytes.empty() && !result.failure->message.empty(),
        "expected " + std::string(code) + ", got " + (result ? "success" : result.failure->code) + " for " + std::string(source.substr(0, 200)));
}
std::string Reported(const registry::Registry::Conversion& result, std::string_view name) {
    for (const auto& [key, value] : result.report)
        if (key == name) return value;
    return {};
}
void Reports(std::string_view from, std::string_view to, std::string_view source, std::string_view name, std::string_view value) {
    const auto result = Run(from, to, source);
    Check(bool(result), "expected success for " + std::string(source.substr(0, 200)));
    Check(Reported(result, name) == value, "report " + std::string(name) + " is '" + Reported(result, name) + "', not '" + std::string(value) + "' for " + std::string(source.substr(0, 200)));
}
std::string Collection(const std::string& features) { return R"({"type":"FeatureCollection","features":[)" + features + "]}\n"; }
std::string Feature(const std::string& geometry, const std::string& properties = "{}", const std::string& id = "") {
    return R"({"type":"Feature",)" + (id.empty() ? "" : "\"id\":" + id + ",") + R"("geometry":)" + geometry + R"(,"properties":)" + properties + "}";
}
std::string Geometry(const std::string& type, const std::string& coordinates) { return R"({"type":")" + type + R"(","coordinates":)" + coordinates + "}"; }
const registry::Sample& SampleOf(std::string_view format) {
    for (const auto& sample : Formats().samples())
        if (sample.format == format) return sample;
    throw std::runtime_error("no sample");
}

// ---- TCX ----
std::string Tcx(const std::string& body) {
    return R"(<?xml version="1.0"?><TrainingCenterDatabase xmlns="http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2" xmlns:n="http://www.garmin.com/xmlschemas/ActivityExtension/v2" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">)"
        + body + "</TrainingCenterDatabase>";
}
std::string Activity(const std::string& laps, const std::string& rest = "") {
    return Tcx("<Activities><Activity Sport=\"Running\"><Id>2026-01-01T00:00:00Z</Id>" + laps + rest + "</Activity></Activities>");
}
std::string Point(const std::string& second, const std::string& lat, const std::string& lon, const std::string& more = "") {
    return "<Trackpoint><Time>2026-01-01T00:00:" + second + "Z</Time><Position><LatitudeDegrees>" + lat + "</LatitudeDegrees><LongitudeDegrees>" + lon
        + "</LongitudeDegrees></Position>" + more + "</Trackpoint>";
}
void TcxExact() {
    const std::string source = Activity("<Lap StartTime=\"2026-01-01T00:00:00Z\"><TotalTimeSeconds>1.5</TotalTimeSeconds><DistanceMeters>9</DistanceMeters><MaximumSpeed>3.5</MaximumSpeed>"
        "<Calories>7</Calories><AverageHeartRateBpm><Value>100</Value></AverageHeartRateBpm><MaximumHeartRateBpm><Value>120</Value></MaximumHeartRateBpm>"
        "<Intensity>Resting</Intensity><Cadence>80</Cadence><TriggerMethod>Distance</TriggerMethod><Track>"
            + Point("00", "1", "2", "<AltitudeMeters>3</AltitudeMeters><DistanceMeters>0</DistanceMeters><HeartRateBpm><Value>90</Value></HeartRateBpm><Cadence>81</Cadence>"
                "<SensorState>Present</SensorState><Extensions><n:TPX CadenceSensor=\"Footpod\"><n:Speed>2.5</n:Speed><n:RunCadence>70</n:RunCadence><n:Watts>200</n:Watts></n:TPX></Extensions>")
            + "</Track><Track>" + Point("01", "1.5", "2.5", "<Extensions><n:TPX><n:RunCadence>71</n:RunCadence></n:TPX></Extensions>") + "</Track>"
        "<Extensions><n:LX><n:AvgSpeed>2.25</n:AvgSpeed><n:MaxWatts>300</n:MaxWatts></n:LX></Extensions></Lap>"
        "<Lap StartTime=\"2026-01-01T00:00:02Z\"><TotalTimeSeconds>1</TotalTimeSeconds><DistanceMeters>4</DistanceMeters><Calories>0</Calories><Intensity>Active</Intensity>"
        "<TriggerMethod>Manual</TriggerMethod><Track>" + Point("02", "1.75", "2.75") + "<Trackpoint><Time>2026-01-01T00:00:03Z</Time></Trackpoint></Track></Lap>",
        "<Notes>N &amp; M</Notes><Creator xsi:type=\"Device_t\"><Name>Watch</Name><UnitId>7</UnitId><ProductID>8</ProductID><Version><VersionMajor>1</VersionMajor>"
        "<VersionMinor>2</VersionMinor><BuildMajor>3</BuildMajor><BuildMinor>4</BuildMinor></Version></Creator>");
    const std::string expected = Collection(Feature(Geometry("LineString", "[[2.0,1.0,3.0],[2.5,1.5],[2.75,1.75]]"),
        R"({"kind":"activity","sport":"Running","start_time":"2026-01-01T00:00:00Z","notes":"N & M","creator":"Watch","creator_unit_id":"7","creator_product_id":"8","creator_version":"1.2.3.4",)"
        R"("laps":[{"start_time":"2026-01-01T00:00:00Z","total_timer_time":1.5,"total_distance":9,"max_speed":3.5,"total_calories":7,"avg_heart_rate":100,"max_heart_rate":120,)"
        R"("intensity":"Resting","avg_cadence":80,"lap_trigger":"Distance","avg_speed":2.25,"max_power":300,"points":2,"tracks":[1,1]},)"
        R"({"start_time":"2026-01-01T00:00:02Z","total_timer_time":1,"total_distance":4,"total_calories":0,"intensity":"Active","lap_trigger":"Manual","points":1}],)"
        R"("coordinateProperties":{"times":["2026-01-01T00:00:00Z","2026-01-01T00:00:01Z","2026-01-01T00:00:02Z"],"distance":[0,null,null],"hr":[90,null,null],"cad":[81,71,null],)"
        R"("sensor_state":["Present",null,null],"speed":[2.5,null,null],"run_cadence":[70,null,null],"power":[200,null,null]}})"));
    Equal(Convert("tcx", "geojson", source), expected, "TCX activity");
    Reports("tcx", "geojson", source, "points_without_position_dropped", "1");
    Reports("tcx", "geojson", source, "extension_attributes_dropped", "1");
    // The writer keeps everything but the second cadence column.
    const auto written = Run("geojson", "tcx", expected);
    Check(written && Reported(written, "coordinate_properties_dropped") == "1", "TCX write");
    auto without = expected;
    without.erase(without.find("\"run_cadence\""), std::string_view("\"run_cadence\":[70,null,null],").size());
    Equal(Convert("tcx", "geojson", Text(written.bytes)), without, "TCX round trip");
    Equal(Convert("tcx", "tcx", Text(written.bytes)), Text(written.bytes), "TCX rewritten unchanged");
    // Flat rows carry the lap number instead of the laps.
    const auto rows = Run("tcx", "geojson", source, {{"flatten_points", "true"}});
    Check(rows && Reported(rows, "laps_dropped") == "2" && Text(rows.bytes).find(R"("lap":1)") != std::string::npos && Text(rows.bytes).find("\"laps\"") == std::string::npos, "TCX rows");

    // Without any position the values are kept as samples.
    const std::string indoor = Activity("<Lap><Track><Trackpoint><Time>2026-01-01T00:00:00Z</Time><AltitudeMeters>5</AltitudeMeters><HeartRateBpm><Value>90</Value></HeartRateBpm></Trackpoint>"
        "<Trackpoint><Time>2026-01-01T00:00:09Z</Time><Position/></Trackpoint></Track></Lap>");
    const auto samples = Convert("tcx", "geojson", indoor);
    Equal(samples, Collection(Feature("null", R"({"kind":"activity","sport":"Running","start_time":"2026-01-01T00:00:00Z","laps":[{"points":2}],"samples":{"ele":[5.0,null],)"
        R"("times":["2026-01-01T00:00:00Z","2026-01-01T00:00:09Z"],"hr":[90,null]}})")), "TCX without positions");
    Check(Convert("geojson", "tcx", samples).find("<TotalTimeSeconds>9</TotalTimeSeconds><DistanceMeters>0</DistanceMeters>") != std::string::npos, "lap time computed");
    Check(Convert("tcx", "geojson", Convert("geojson", "tcx", samples)).find(R"("samples":{"ele":[5.0,null],"times":["2026-01-01T00:00:00Z","2026-01-01T00:00:09Z"],"hr":[90,null]})") != std::string::npos, "samples round trip");
    // One position is a Point; an activity without laps has no geometry.
    Equal(Convert("tcx", "geojson", Activity("<Lap><Track>" + Point("00", "1", "2") + "</Track></Lap>")), Collection(Feature(Geometry("Point", "[2.0,1.0]"),
        R"({"kind":"activity","sport":"Running","start_time":"2026-01-01T00:00:00Z","laps":[{"points":1}],"time":"2026-01-01T00:00:00Z"})")), "one point");
    Equal(Convert("tcx", "geojson", Activity("")), Collection(Feature("null", R"({"kind":"activity","sport":"Running","start_time":"2026-01-01T00:00:00Z"})")), "no laps");

    // Courses, course points, multi-sport sessions.
    const std::string course = Tcx("<Folders/><Courses><Course><Name>Loop</Name><Lap><TotalTimeSeconds>10</TotalTimeSeconds><DistanceMeters>50</DistanceMeters><BeginPosition><LatitudeDegrees>1"
        "</LatitudeDegrees><LongitudeDegrees>2</LongitudeDegrees></BeginPosition><Intensity>Active</Intensity></Lap><Track>" + Point("00", "1", "2") + Point("10", "1.5", "2.5")
        + "</Track><CoursePoint><Name>Tap</Name><Time>2026-01-01T00:00:05Z</Time><Position><LatitudeDegrees>1.25</LatitudeDegrees><LongitudeDegrees>2.25</LongitudeDegrees></Position>"
        "<AltitudeMeters>7</AltitudeMeters><PointType>Water</PointType></CoursePoint></Course></Courses><Author><Name>Me</Name></Author>");
    const std::string courseJson = R"({"type":"FeatureCollection","metadata":{"author":"Me"},"features":[)" + Feature(Geometry("LineString", "[[2.0,1.0],[2.5,1.5]]"),
        R"({"kind":"course","name":"Loop","laps":[{"total_timer_time":10,"total_distance":50,"intensity":"Active"}],"coordinateProperties":{"times":["2026-01-01T00:00:00Z","2026-01-01T00:00:10Z"]}})")
        + "," + Feature(Geometry("Point", "[2.25,1.25,7.0]"), R"({"kind":"course_point","name":"Tap","time":"2026-01-01T00:00:05Z","point_type":"Water"})") + "]}\n";
    Equal(Convert("tcx", "geojson", course), courseJson, "TCX course");
    Reports("tcx", "geojson", course, "lap_elements_dropped", "1");
    Equal(Convert("tcx", "geojson", Convert("geojson", "tcx", courseJson)), courseJson, "TCX course round trip");
    const std::string session = Tcx("<Activities><MultiSportSession><Id>2026-01-01T00:00:00Z</Id><FirstSport><Activity Sport=\"Other\"/></FirstSport><NextSport><Transition/><Activity Sport=\"Biking\"/></NextSport>"
        "</MultiSportSession></Activities>");
    Reports("tcx", "geojson", session, "features", "2");
    Reports("tcx", "geojson", session, "transitions_dropped", "1");
}
void TcxWriting() {
    // Lines without times are courses with placeholder times; points are course points.
    const auto plain = Collection(Feature(Geometry("LineString", "[[0,0],[0,1]]"), R"({"name":"A","x":1})") + "," + Feature(Geometry("MultiPoint", "[[1,2],[3,4,5]]"), R"({"name":"P"})")
        + "," + Feature("null") + "," + Feature(Geometry("Polygon", "[[[0,0],[1,0],[1,1],[0,0]]]"), "null", "7"));
    const auto result = Run("geojson", "tcx", plain);
    Check(bool(result) && result.lossy, "plain data to TCX");
    const auto text = Text(result.bytes);
    for (const auto& [name, value] : {std::pair{"times_synthesised", "8"}, {"properties_dropped", "1"}, {"points_as_course_points", "2"}, {"features_without_track_dropped", "1"}, {"polygon_rings_as_tracks", "1"},
             {"feature_ids_dropped", "1"}, {"names_added", "1"}, {"lap_totals_computed", "2"}})
        Check(Reported(result, name) == value, std::string("TCX writer report ") + name + "=" + Reported(result, name));
    Check(text.find("<Time>1970-01-01T00:00:01Z</Time><Position><LatitudeDegrees>1</LatitudeDegrees>") != std::string::npos, "placeholder times");
    Check(text.find("<DistanceMeters>111195.08</DistanceMeters>") != std::string::npos, "computed distance");
    Check(text.find("<PointType>Generic</PointType>") != std::string::npos, "course point type");
    // GPX: names of the sensor columns line up, a track of two segments becomes two Tracks.
    const std::string gpx = R"(<gpx version="1.1" xmlns="http://www.topografix.com/GPX/1/1" xmlns:t="u"><trk><name>R</name><type>cycling</type>)"
        R"(<trkseg><trkpt lat="1" lon="2"><ele>3</ele><time>2026-01-01T00:00:00Z</time><extensions><t:TrackPointExtension><t:hr>99</t:hr><t:cad>300</t:cad></t:TrackPointExtension></extensions></trkpt>)"
        R"(<trkpt lat="1.5" lon="2"><ele>4</ele></trkpt></trkseg><trkseg><trkpt lat="2" lon="2"><time>2026-01-01T00:01:00Z</time></trkpt><trkpt lat="3" lon="2"/></trkseg></trk></gpx>)";
    const auto activity = Run("gpx", "tcx", gpx);
    Check(activity && Reported(activity, "missing_times_filled") == "2" && Reported(activity, "values_out_of_range_dropped") == "1" && Reported(activity, "names_written_as_notes") == "1", "GPX to TCX report");
    const auto xml = Text(activity.bytes);
    Check(xml.find("<Activity Sport=\"Biking\">") != std::string::npos && xml.find("<HeartRateBpm><Value>99</Value></HeartRateBpm>") != std::string::npos
        && xml.find("</Track>\n<Track>") != std::string::npos && xml.find("<TotalTimeSeconds>60</TotalTimeSeconds>") != std::string::npos, "GPX to TCX");
    Check(Convert("tcx", "gpx", Text(SampleOf("tcx").bytes)).find("<time>2026-01-31T12:10:00Z</time>") != std::string::npos, "TCX to GPX keeps times");
    Check(Convert("tcx", "kml", Text(SampleOf("tcx").bytes)).find("<when>2026-01-31T12:10:00Z</when>") != std::string::npos, "TCX to KML keeps times");
    Rejected("geojson", Collection(Feature("null")), "no_track_data", "tcx");
    Rejected("geojson", Collection(Feature(Geometry("Point", "[200,1]"))), "coordinate_range", "tcx");
    Rejected("geojson", "[1]", "not_geojson", "tcx");
    // Damaged lap lists fall back to one lap.
    for (const auto* laps : {"[1]", "\"x\"", R"([{"points":1}])", R"([{"points":3}])", R"([{"points":-1}])", "[]", R"([{"points":9223372036854775807}])"}) {
        const auto odd = Run("geojson", "tcx", Collection(Feature(Geometry("LineString", "[[0,0],[0,1]]"), std::string(R"({"laps":)") + laps + R"(,"coordTimes":["2026-01-01T00:00:00Z",null]})")));
        Check(odd && Reported(odd, "laps_dropped") == "1", std::string("odd laps ") + laps);
    }
    Check(bool(Run("geojson", "tcx", Collection(Feature(Geometry("LineString", "[[0,0],[0,1]]"), R"({"laps":[{"points":2,"tracks":[1,5]}],"coordTimes":["2026-01-01T00:00:00Z",null]})")))), "odd tracks");
}
// What the writer leaves out is counted, also where only one of the two element kinds can hold it.
void TcxLosses() {
    const std::string line = Geometry("LineString", "[[1,2],[3,4]]");
    const auto course = Run("geojson", "tcx", Collection(Feature(line, R"({"kind":"course","name":"x","sport":"cycling","start_time":"2020-01-01T00:00:00Z","creator_unit_id":"5",)"
        R"("laps":[{"start_time":"2020-01-01T00:00:00Z","total_timer_time":3,"total_elapsed_time":4,"total_distance":4,"avg_speed":2.5,"max_speed":3,"total_calories":9,"notes":"n","points":2}]})")));
    Check(course && Reported(course, "properties_dropped") == "3", "course properties dropped: " + Reported(course, "properties_dropped"));
    Check(Reported(course, "lap_values_dropped") == "7", "course lap values dropped: " + Reported(course, "lap_values_dropped"));
    Check(Text(course.bytes).find("Extensions") == std::string::npos, "empty course lap extension");
    const auto powered = Run("geojson", "tcx", Collection(Feature(line, R"({"kind":"course","name":"x","laps":[{"total_timer_time":3,"total_distance":4,"avg_power":200}]})")));
    Check(Text(powered.bytes).find("<Extensions><ns3:CX><ns3:AvgWatts>200</ns3:AvgWatts></ns3:CX></Extensions>") != std::string::npos && Reported(powered, "lap_values_dropped").empty(), "course power");
    const auto activity = Run("geojson", "tcx", Collection(Feature(line, R"({"kind":"activity","sport":"running","type":"trail","creator_unit_id":"5","samples":{"a":[1]},)"
        R"("coordTimes":["2020-01-01T00:00:00Z","2020-01-01T00:00:09Z"],"laps":[{"total_timer_time":3,"total_elapsed_time":4,"end_time":"2020-01-01T00:00:09Z","points":2}]})")));
    Check(activity && Reported(activity, "properties_dropped") == "3", "activity properties dropped: " + Reported(activity, "properties_dropped"));
    Check(Reported(activity, "lap_values_dropped") == "2", "activity lap values dropped: " + Reported(activity, "lap_values_dropped"));
}
void TcxRejections() {
    Rejected("tcx", "<gpx/>", "not_tcx");
    Rejected("tcx", Tcx(""), "no_track_data");
    Rejected("tcx", "<!DOCTYPE x><TrainingCenterDatabase/>", "doctype_forbidden");
    Rejected("tcx", "<TrainingCenterDatabase xmlns=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v1\"/>", "unsupported_variant");
    Rejected("tcx", Activity("<Lap><Track>" + Point("00", "x", "2") + "</Track></Lap>"), "invalid_coordinates");
    Rejected("tcx", Activity("<Lap><Track>" + Point("00", "1", "") + "</Track></Lap>"), "invalid_coordinates");
    std::string many;
    for (int i = 0; i < 129; ++i) many += "<n:c" + std::to_string(i) + ">1</n:c" + std::to_string(i) + ">";
    Rejected("tcx", Activity("<Lap><Track>" + Point("00", "1", "2", "<Extensions><n:TPX>" + many + "</n:TPX></Extensions>") + "</Track></Lap>"), "limit_exceeded");
}

// ---- FIT ----
struct FitWriter {
    std::string data;
    bool big = false;
    static std::uint16_t crc(std::string_view bytes) { // bitwise form, independent of the reader's table
        std::uint16_t c = 0;
        for (const char b : bytes) {
            c = static_cast<std::uint16_t>(c ^ static_cast<unsigned char>(b));
            for (int i = 0; i < 8; ++i) c = static_cast<std::uint16_t>(c & 1 ? (c >> 1) ^ 0xA001 : c >> 1);
        }
        return c;
    }
    static std::string number(std::uint64_t v, int size, bool big) {
        std::string out;
        for (int i = 0; i < size; ++i) out.push_back(static_cast<char>(v >> 8 * (big ? size - 1 - i : i)));
        return out;
    }
    void define(int local, int global, std::initializer_list<std::array<int, 3>> fields, std::initializer_list<std::array<int, 3>> developer = {}) {
        data += static_cast<char>(0x40 | (developer.size() ? 0x20 : 0) | local);
        data += '\0';
        data += static_cast<char>(big);
        data += number(static_cast<std::uint64_t>(global), 2, big);
        data += static_cast<char>(fields.size());
        for (const auto& f : fields)
            for (const int b : f) data += static_cast<char>(b);
        if (!developer.size()) return;
        data += static_cast<char>(developer.size());
        for (const auto& f : developer)
            for (const int b : f) data += static_cast<char>(b);
    }
    void put(std::uint64_t v, int size) { data += number(v, size, big); }
    void header(int byte) { data += static_cast<char>(byte); }
    std::string file(int headerSize = 14, int version = 0x20) const {
        std::string h;
        h += static_cast<char>(headerSize);
        h += static_cast<char>(version);
        h += number(2132, 2, false) + number(data.size(), 4, false) + ".FIT";
        if (headerSize >= 14) h += number(crc(h), 2, false);
        h.resize(static_cast<std::size_t>(headerSize), '\0');
        const auto all = h + data;
        return all + number(crc(all), 2, false);
    }
};
constexpr std::uint32_t t0 = 1136073600; // 2025-12-31T00:00:00Z
std::uint64_t Semicircles(double degrees) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(degrees * 2147483648.0 / 180)); }
void FitExact() {
    const auto sample = Text(SampleOf("fit").bytes);
    const auto converted = Run("fit", "geojson", sample);
    Check(bool(converted), "FIT sample");
    Equal(Text(converted.bytes), Collection(Feature(Geometry("LineString", "[[8.4375,47.8125,410.0],[8.525390625,47.900390625,415.0],[8.61328125,47.98828125]]"),
        R"({"kind":"activity","end_time":"2026-02-18T12:00:12Z","start_time":"2026-02-18T12:00:00Z","sport":"cycling","total_timer_time":12.0,"avg_heart_rate":121,)"
        R"("laps":[{"end_time":"2026-02-18T12:00:12Z","start_time":"2026-02-18T12:00:00Z","total_elapsed_time":12.0,"total_distance":25.0,"points":3}],)"
        R"("coordinateProperties":{"times":["2026-02-18T12:00:00Z","2026-02-18T12:00:10Z","2026-02-18T12:00:12Z"],"hr":[120,null,null],"distance":[0.0,12.34,null]}})")), "FIT sample");
    for (const auto& [name, value] : {std::pair{"file_type", "activity"}, {"manufacturer", "garmin"}, {"time_created", "2026-02-18T12:00:00Z"}, {"sport", "cycling"}, {"records", "3"}})
        Check(Reported(converted, name) == value, std::string("FIT report ") + name + "=" + Reported(converted, name));

    // Every base type and byte order through one record; enhanced values win in either order.
    for (const bool big : {false, true}) {
        FitWriter fit;
        fit.big = big;
        fit.define(0, 20, {{253, 4, 134}, {0, 4, 133}, {1, 4, 133}, {78, 4, 134}, {2, 2, 132}, {73, 4, 134}, {6, 2, 132}, {4, 1, 2}, {13, 1, 1}, {9, 2, 131}, {7, 2, 132}, {200, 1, 2}, {39, 4, 136}},
            {{0, 3, 0}, {1, 1, 0}});
        const auto row = [&](std::uint32_t time, double lat, double lon, int temperature) {
            fit.header(0);
            fit.put(time, 4);
            fit.put(Semicircles(lat), 4);
            fit.put(Semicircles(lon), 4);
            fit.put((100 + 500) * 5 + 1, 4);
            fit.put(9999, 2);
            fit.put(70000, 4);
            fit.put(65534, 2);
            fit.put(0, 1);
            fit.put(static_cast<std::uint8_t>(temperature), 1);
            fit.put(static_cast<std::uint16_t>(-150), 2);
            fit.put(65535, 2);
            fit.put(1, 1);
            fit.put(0x3FC00000, 4); // float32 1.5
            fit.data += "devX";
        };
        row(t0, -33.75, -45, -5);
        row(t0 + 1, 90, 180, 127);
        for (const int size : {12, 14}) {
            const auto result = Run("fit", "geojson", fit.file(size));
            Check(bool(result), "FIT base types: " + (result ? std::string() : result.failure->message));
            Equal(Text(result.bytes), Collection(Feature(Geometry("LineString", "[[-45.0,-33.75,100.2],[-180.0,90.0,100.2]]"),
                R"({"kind":"activity","coordinateProperties":{"times":["2025-12-31T00:00:00Z","2025-12-31T00:00:01Z"],"speed":[70.0,70.0],"cad":[0,0],"atemp":[-5,null],"grade":[-1.5,-1.5],"vertical_oscillation":[1.5,1.5]}})")),
                "FIT base types");
            Check(Reported(result, "developer_values_skipped") == "4" && Reported(result, "record_fields_dropped") == "2", "FIT dropped counts");
        }
    }
    // Compressed timestamps roll over; compressed speed and distance accumulate.
    FitWriter fit;
    fit.define(1, 20, {{253, 4, 134}});
    fit.define(2, 20, {{8, 3, 13}});
    fit.header(1);
    fit.put(t0 + 30, 4);
    const auto compressed = [&](unsigned offset, unsigned speed, unsigned distance) {
        fit.header(static_cast<int>(0x80 | 2 << 5 | ((t0 + offset) & 31)));
        fit.put(speed | distance << 12, 3);
    };
    compressed(31, 100, 4000);
    compressed(35, 250, 4090);
    compressed(62, 0xFFF, 0xFFF);
    compressed(63, 300, 10);
    Equal(Convert("fit", "geojson", fit.file()), Collection(Feature("null", R"({"kind":"activity","samples":{"times":["2025-12-31T00:00:30Z","2025-12-31T00:00:31Z","2025-12-31T00:00:35Z",)"
        R"("2025-12-31T00:01:02Z","2025-12-31T00:01:03Z"],"speed":[null,1.0,2.5,null,3.0],"distance":[null,250.0,255.625,null,256.625]}})")), "compressed messages");

    // Two sessions share the records by time; a course with a course point; chained files.
    FitWriter multi;
    multi.define(0, 20, {{253, 4, 134}, {0, 4, 133}, {1, 4, 133}});
    for (std::uint32_t i = 0; i < 6; ++i) {
        multi.header(0);
        multi.put(t0 + i, 4);
        multi.put(Semicircles(i * 5.625), 4);
        multi.put(i == 5 ? 0x7FFFFFFF : Semicircles(11.25), 4);
    }
    multi.define(1, 18, {{2, 4, 134}, {5, 1, 0}});
    for (const auto& [start, sport] : {std::pair{t0 + 2, 1}, {t0, 5}}) {
        multi.header(1);
        multi.put(start, 4);
        multi.put(static_cast<std::uint64_t>(sport), 1);
    }
    const auto two = Run("fit", "geojson", multi.file());
    const auto text = Text(two.bytes);
    Check(two && Reported(two, "features") == "2" && Reported(two, "positions") == "5" && Reported(two, "points_without_position_dropped") == "1", "sessions split");
    Check(text.find(R"("coordinates":[[11.25,0.0],[11.25,5.625]]},"properties":{"kind":"activity","start_time":"2025-12-31T00:00:00Z","sport":"swimming")") != std::string::npos
        && text.find(R"("coordinates":[[11.25,11.25],[11.25,16.875],[11.25,22.5]]},"properties":{"kind":"activity","start_time":"2025-12-31T00:00:02Z","sport":"running")") != std::string::npos, "sessions: " + text);
    FitWriter course;
    course.define(0, 31, {{4, 1, 0}, {5, 5, 7}});
    course.header(0);
    course.put(2, 1);
    course.data += std::string("Tour\0", 5);
    course.define(1, 32, {{1, 4, 134}, {2, 4, 133}, {3, 4, 133}, {4, 4, 134}, {5, 1, 0}, {6, 4, 7}});
    course.header(1);
    course.put(t0, 4);
    course.put(Semicircles(5.625), 4);
    course.put(Semicircles(11.25), 4);
    course.put(1250, 4);
    course.put(3, 1);
    course.data += std::string("Tap\0", 4);
    const auto courseJson = Convert("fit", "geojson", course.file());
    Equal(courseJson, Collection(Feature("null", R"({"kind":"course","name":"Tour","sport":"cycling"})") + "," + Feature(Geometry("Point", "[11.25,5.625]"),
        R"({"kind":"course_point","distance":12.5,"point_type":"water","name":"Tap","time":"2025-12-31T00:00:00Z"})")), "FIT course");
    Check(Convert("fit", "tcx", course.file()).find("<PointType>Water</PointType>") != std::string::npos, "FIT course to TCX");
    const auto chained = Run("fit", "geojson", multi.file() + course.file() + std::string(3, '\0'));
    Check(chained && Reported(chained, "chained_files") == "2" && Reported(chained, "features") == "4" && Reported(chained, "trailing_bytes_ignored") == "3", "chained files");
    Check(Convert("fit", "tcx", sample).find("<TotalTimeSeconds>12</TotalTimeSeconds><DistanceMeters>25</DistanceMeters>") != std::string::npos, "FIT to TCX keeps lap totals");
}
void FitOddFields() {
    // Fields of no size would let every one-byte message cost a walk over 255 fields.
    FitWriter fit;
    fit.data += std::string("\x40\0\0\x14\0\xFF", 6);
    for (int i = 0; i < 255; ++i) fit.data += std::string("\x03\0\x02", 3);
    fit.data += std::string(1000, '\0');
    const auto empty = Run("fit", "geojson", fit.file());
    Check(empty && Reported(empty, "records") == "1000" && Reported(empty, "empty_field_definitions_ignored") == "255", "fields of no size");
    // An angle in a floating-point field is not a number of semicircles.
    FitWriter real;
    real.define(0, 18, {{3, 4, 136}, {5, 1, 0}});
    real.header(0);
    real.put(0x41480000, 4);
    real.put(1, 1);
    const auto angle = Run("fit", "geojson", real.file());
    Check(angle && Reported(angle, "unreadable_fields_dropped") == "1" && Text(angle.bytes).find("start_position_lat") == std::string::npos, "floating-point semicircles");
}
void FitRejections() {
    const auto sample = Text(SampleOf("fit").bytes);
    auto bad = sample;
    bad[60] = static_cast<char>(bad[60] ^ 1);
    Rejected("fit", bad, "crc_mismatch");
    bad = sample;
    bad[12] = static_cast<char>(bad[12] ^ 1);
    Rejected("fit", bad, "crc_mismatch");
    Rejected("fit", "hello, this is not a FIT file", "not_fit");
    FitWriter fit;
    fit.header(3);
    Rejected("fit", fit.file(), "invalid_data"); // undefined local type
    Rejected("fit", fit.file(14, 0x30), "unsupported_variant");
    Rejected("fit", sample + "x", "trailing_data");
    Rejected("fit", sample + sample.substr(0, 40), "truncated");
    Rejected("fit", FitWriter{}.file(), "invalid_header");
    fit = {};
    fit.define(0, 20, {{253, 4, 134}});
    Rejected("fit", fit.file(), "no_track_data");
    fit.header(0);
    fit.put(1, 3);
    Rejected("fit", fit.file(), "invalid_data"); // message past the end
    fit = {};
    fit.data = std::string("\x40\0\0\x14", 4);
    Rejected("fit", fit.file(), "invalid_data");
    fit.data = std::string("\x40\0\2\x14\0\0", 6);
    Rejected("fit", fit.file(), "invalid_data"); // byte order
    fit.data = std::string("\x60\0\0\x14\0\0\5", 7);
    Rejected("fit", fit.file(), "invalid_data"); // developer fields cut off
    // Messages without content are bounded by the item limit.
    fit = {};
    fit.define(0, 20, {});
    fit.data.append(2000, '\0');
    registry::Limits limits;
    limits.maximumItems = 1000;
    Rejected("fit", fit.file(), "limit_exceeded", "geojson", limits);
}

// ---- KMZ ----
struct ZipBuilder {
    std::string body, directory;
    int count = 0;
    static std::uint32_t crc(std::string_view text) {
        std::uint32_t c = 0xFFFFFFFF;
        for (const char b : text) {
            c ^= static_cast<unsigned char>(b);
            for (int i = 0; i < 8; ++i) c = c & 1 ? c >> 1 ^ 0xEDB88320 : c >> 1;
        }
        return ~c;
    }
    void add(const std::string& name, const std::string& content, unsigned method = 0, unsigned flags = 0, std::optional<std::uint32_t> declared = {}, std::optional<std::string> packed = {}) {
        const auto n = [](std::uint64_t v, int size) { return FitWriter::number(v, size, false); };
        const auto& stored = packed ? *packed : content;
        const auto common = n(flags, 2) + n(method, 2) + n(0, 4) + n(crc(content), 4) + n(stored.size(), 4) + n(declared.value_or(static_cast<std::uint32_t>(content.size())), 4) + n(name.size(), 2) + n(0, 2);
        directory += "PK\1\2" + n(20, 2) + n(20, 2) + common + n(0, 2) + n(0, 2) + n(0, 2) + n(0, 4) + n(body.size(), 4) + name;
        body += "PK\3\4" + n(20, 2) + common + name + stored;
        ++count;
    }
    std::string file(const std::string& comment = "") const {
        const auto n = [](std::uint64_t v, int size) { return FitWriter::number(v, size, false); };
        return body + directory + "PK\5\6" + n(0, 4) + n(static_cast<std::uint64_t>(count), 2) + n(static_cast<std::uint64_t>(count), 2) + n(directory.size(), 4) + n(body.size(), 4) + n(comment.size(), 2) + comment;
    }
};
std::string KmlPoint(const std::string& name) {
    return "<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Placemark><name>" + name + "</name><Point><coordinates>1,2</coordinates></Point></Placemark></kml>";
}
void KmzExact() {
    const auto sample = Text(SampleOf("kmz").bytes);
    Equal(Convert("kmz", "geojson", sample), "{\"type\":\"FeatureCollection\",\"name\":\"Trip\",\"features\":[" + Feature(Geometry("Point", "[-122.5,37.25,3.0]"), R"({"name":"Pier"})", "\"p1\"") + ","
        + Feature(Geometry("LineString", "[[8.5,47.25],[8.75,47.5]]"), R"({"name":"Path"})") + "]}\n", "KMZ sample");
    Reports("kmz", "geojson", sample, "other_members_ignored", "1");
    ZipBuilder zip;
    zip.add("__MACOSX/._a.kml", "junk");
    zip.add("sub/", "");
    zip.add("sub/first.KML", KmlPoint("first"));
    zip.add("second.kml", KmlPoint("second"));
    Check(Convert("kmz", "geojson", zip.file("comment")).find("\"first\"") != std::string::npos, "the first KML is chosen");
    Reports("kmz", "geojson", zip.file(), "other_kml_members_ignored", "1");
    zip.add("Doc.kml", KmlPoint("main"));
    Check(Convert("kmz", "geojson", zip.file()).find("\"main\"") != std::string::npos, "doc.kml is preferred");
    Check(Run("kmz", "geojson", "PK" + std::string(20, 'x') + zip.file()).failure == std::nullopt, "prepended bytes");
    const auto rows = Convert("kmz", "geojson", zip.file(), {{"flatten_points", "true"}});
    Check(rows.find("\"main\"") != std::string::npos, "KMZ rows");

    Rejected("kmz", "<kml/>", "not_kmz");
    Rejected("kmz", sample.substr(0, sample.size() - 30), "truncated");
    zip = {};
    Rejected("kmz", "PK" + zip.file(), "no_kml");
    zip.add("a.txt", "x");
    Rejected("kmz", zip.file(), "no_kml");
    const auto rejects = [](const char* code, unsigned method, unsigned flags, std::optional<std::uint32_t> declared = {}, std::optional<std::string> packed = {}) {
        ZipBuilder one;
        one.add("doc.kml", KmlPoint("x"), method, flags, declared, std::move(packed));
        Rejected("kmz", one.file(), code);
    };
    rejects("encrypted", 0, 1);
    rejects("unsupported_compression", 12, 0);
    rejects("invalid_archive", 0, 0, 5);
    rejects("invalid_archive", 8, 0, {}, "\x07garbage");
    rejects("unsupported_variant", 8, 0, 0xFFFFFFFF);
    rejects("limit_exceeded", 8, 0, 0xFFFFFFF0);
    // A stored deflate block: right size, one byte short, one byte long, wrong checksum.
    const auto kml = KmlPoint("x");
    const auto block = std::string("\1", 1) + FitWriter::number(kml.size(), 2, false) + FitWriter::number(~kml.size(), 2, false) + kml;
    ZipBuilder good;
    good.add("doc.kml", kml, 8, 0, {}, block);
    Check(bool(Run("kmz", "geojson", good.file())), "stored deflate block");
    rejects("invalid_archive", 8, 0, static_cast<std::uint32_t>(kml.size() - 1), block);
    rejects("invalid_archive", 8, 0, static_cast<std::uint32_t>(kml.size() + 1), block);
    rejects("invalid_archive", 8, 0, {}, block + "x");
    auto damaged = block;
    damaged[40] = '!';
    rejects("crc_mismatch", 8, 0, {}, damaged);
    ZipBuilder empty;
    empty.add("doc.kml", "<kml><GroundOverlay><name>o</name></GroundOverlay></kml>");
    Rejected("kmz", empty.file(), "no_vector_content");
}

// ---- TopoJSON ----
void TopoExact() {
    Equal(Convert("topojson", "geojson", Text(SampleOf("topojson").bytes)), Collection(Feature(Geometry("Point", "[102.0,0.5]"), R"({"name":"Dinagat"})", "\"a\"") + ","
        + Feature(Geometry("Polygon", "[[[102.0,1.0],[100.0,1.0],[100.0,0.0],[102.0,0.0],[102.0,1.0]]]"), "{}", "2") + ","
        + Feature(Geometry("Polygon", "[[[102.0,1.0],[102.0,0.0],[104.0,0.0],[104.0,1.0],[102.0,1.0]]]"), "{}")), "TopoJSON sample");
    // Unquantised, several objects, every type, third coordinates, null geometries, nested collections.
    const std::string source = R"({"type":"Topology","bbox":[0,0,9,9],"x":1,"objects":{"a":{"type":"MultiLineString","arcs":[[0,1],[-1]],"properties":{"folder":"f","n":{"k":[1]}}},)"
        R"("b":{"type":"GeometryCollection","geometries":[{"type":null,"id":5},{"type":"MultiPolygon","arcs":[[[2]],[[-3]]]},{"type":"MultiPoint","coordinates":[[1,2],[3,4,5]],"bbox":[1,2,3,4]},)"
        R"({"type":"LineString","arcs":[]},{"type":"GeometryCollection","geometries":[{"type":"Point","coordinates":[7,8],"properties":{"lost":1}},{"type":null},{"type":"LineString","arcs":[3]}]}]}},)"
        R"("arcs":[[[0,0,1],[1,1,2]],[[1,1,2],[2,0]],[[0,0],[1,0],[1,1],[0,0]],[[5,5]],[[1,1],[2,2]]]})";
    const auto result = Run("topojson", "geojson", source);
    Check(bool(result), "TopoJSON types");
    Equal(Text(result.bytes), R"({"type":"FeatureCollection","features":[)"
        + Feature(Geometry("MultiLineString", "[[[0,0,1],[1,1,2],[2,0]],[[1,1,2],[0,0,1]]]"), R"({"folder":"f","n":{"k":[1]},"folder_2":"a"})") + ","
        + Feature("null", R"({"folder":"b"})", "5") + "," + Feature(Geometry("MultiPolygon", "[[[[0,0],[1,0],[1,1],[0,0]]],[[[0,0],[1,1],[1,0],[0,0]]]]"), R"({"folder":"b"})") + ","
        + Feature(Geometry("MultiPoint", "[[1,2],[3,4,5]]"), R"({"folder":"b"})") + "," + Feature(Geometry("LineString", "[]"), R"({"folder":"b"})") + ","
        + Feature(R"({"type":"GeometryCollection","geometries":[)" + Geometry("Point", "[7,8]") + "," + Geometry("LineString", "[[5,5],[5,5]]") + "]}", R"({"folder":"b"})") + R"(],"bbox":[0,0,9,9]})" + "\n",
        "TopoJSON types");
    for (const auto& [name, value] : {std::pair{"arcs", "5"}, {"quantised", "false"}, {"unused_arcs_dropped", "1"}, {"topology_members_dropped", "1"}, {"bounding_boxes_dropped", "1"}, {"collapsed_lines_padded", "1"},
             {"null_geometries_dropped", "1"}, {"nested_properties_dropped", "1"}, {"rings_against_right_hand_rule", "1"}})
        Check(Reported(result, name) == value, std::string("TopoJSON report ") + name + "=" + Reported(result, name));
    const auto topology = [](const std::string& object, const std::string& arcs = "[[[0,0],[1,1]]]", const std::string& more = "") {
        return R"({"type":"Topology","objects":{"o":)" + object + R"(},"arcs":)" + arcs + more + "}";
    };
    Reports("topojson", "geojson", topology(R"({"type":"LineString","arcs":[0,0]})"), "arc_joins_mismatched", "1");
    Rejected("topojson", Text(SampleOf("wkt").bytes), "invalid_json");
    Rejected("topojson", R"({"type":"Point","coordinates":[1,2]})", "not_topojson");
    Rejected("topojson", R"({"type":"Topology","objects":{}})", "invalid_topology");
    Rejected("topojson", R"({"type":"Topology","arcs":[]})", "invalid_topology");
    for (const auto* object : {R"({"type":"LineString","arcs":[1]})", R"({"type":"LineString","arcs":[-2]})", R"({"type":"LineString","arcs":[0.5]})", R"({"type":"LineString"})", R"({"type":"Circle"})",
             R"({"type":"Polygon","arcs":[0]})", R"({"type":"Point"})", R"({"type":"Point","coordinates":["1",2]})", R"({"type":"Point","coordinates":[1]})", R"({"type":"LineString","arcs":[-9223372036854775808]})",
             R"({"type":"GeometryCollection"})", R"({"type":"LineString","arcs":[0],"id":true})", R"({"type":"LineString","arcs":[0],"properties":[]})", "3"})
        Rejected("topojson", topology(object), "invalid_topology");
    Rejected("topojson", topology(R"({"type":"LineString","arcs":[0]})", "[[[0]]]"), "invalid_topology");
    Rejected("topojson", topology(R"({"type":"LineString","arcs":[0]})", "[[[0,0],[1,1]]]", R"(,"transform":{"scale":[1],"translate":[0,0]})"), "invalid_topology");
    Rejected("topojson", topology(R"({"type":"LineString","arcs":[0]})", "[[[1e308,0],[1e308,1]]]", R"(,"transform":{"scale":[1,1],"translate":[0,0]})"), "invalid_topology");
    Rejected("topojson", topology(R"({"type":"Polygon","arcs":[[0]]})", "[[[0,0],[1,1],[2,2],[3,3]]]"), "invalid_ring");
    // The ends of a quantised ring may lie up to two grid steps apart, not more.
    const auto open = [](const std::string& last) {
        return R"({"type":"Topology","transform":{"scale":[0.5,0.5],"translate":[0,0]},"objects":{"a":{"type":"Polygon","arcs":[[0]]}},"arcs":[[[0,0],[9,0],[0,9],)" + last + "]]}";
    };
    Equal(Convert("topojson", "geojson", open("[-7,-9]")), Collection(Feature(Geometry("Polygon", "[[[0.0,0.0],[4.5,0.0],[4.5,4.5],[1.0,0.0],[0.0,0.0]]]"))), "ring closed within the grid");
    Reports("topojson", "geojson", open("[-7,-9]"), "rings_closed", "1");
    Rejected("topojson", open("[-6,-9]"), "invalid_ring");
    // A small file that refers to one arc many times is stopped by the budget.
    std::string arc = "[[0,0]", uses = "0";
    for (int i = 0; i < 2000; ++i) arc += ",[1,1]";
    for (int i = 0; i < 2000; ++i) uses += ",-1,0";
    Rejected("topojson", topology(R"({"type":"LineString","arcs":[)" + uses + "]}", "[" + arc + "]]"), "limit_exceeded");
    std::string deep = R"({"type":"Point","coordinates":[1,2]})";
    for (int i = 0; i < 120; ++i) deep = R"({"type":"GeometryCollection","geometries":[)" + deep + "]}";
    Check(bool(Run("topojson", "geojson", topology(deep))) || Run("topojson", "geojson", topology(deep)).failure->code == "limit_exceeded", "deep collections");
}

// ---- WKT ----
void WktExact() {
    const auto one = [](const std::string& wkt, const std::string& geometry) { Equal(Convert("wkt", "geojson", wkt), Collection(Feature(geometry)), wkt); };
    one("POINT(1 2)", Geometry("Point", "[1.0,2.0]"));
    one("  point z ( -1.5e1 +2 .5 ) ;\n\n", Geometry("Point", "[-15.0,2.0,0.5]"));
    one("PointZ(1 2 3)", Geometry("Point", "[1.0,2.0,3.0]"));
    one("POINT(1 2 3)", Geometry("Point", "[1.0,2.0,3.0]"));
    one("POINT M (1 2 3)", Geometry("Point", "[1.0,2.0]"));
    one("POINTM(1 2 3)", Geometry("Point", "[1.0,2.0]"));
    one("POINT ZM (1 2 3 4)", Geometry("Point", "[1.0,2.0,3.0]"));
    one("POINT(1 2 3 4)", Geometry("Point", "[1.0,2.0,3.0]"));
    one("GEOMETRYCOLLECTION M (POINT(1 2 3), POINT ZM (1 2 3 4))", R"({"type":"GeometryCollection","geometries":[)" + Geometry("Point", "[1.0,2.0]") + "," + Geometry("Point", "[1.0,2.0,3.0]") + "]}");
    for (const auto* text : {"point zm (1 2 3 4)", "POINTZ(1 2 3)", "\n LineString\nEMPTY", "SRID=4326;POINT(1 2)"}) Check(Formats().format("wkt")->sniff(Bytes(text)), text);
    for (const auto* text : {"Points of interest (draft)", "Point", "Point one: see below", "Polygon Z", "Polygon meshes (3D)"}) Check(!Formats().format("wkt")->sniff(Bytes(text)), text);
    one("POINT EMPTY", Geometry("Point", "[]"));
    one("LINESTRING(1 2,\n3 4)", Geometry("LineString", "[[1.0,2.0],[3.0,4.0]]"));
    one("LINEARRING(0 0,1 0,1 1,0 0)", Geometry("LineString", "[[0.0,0.0],[1.0,0.0],[1.0,1.0],[0.0,0.0]]"));
    one("POLYGON((0 0,9 0,9 9,0 0),(5 1,6 2,6 1,5 1))", Geometry("Polygon", "[[[0.0,0.0],[9.0,0.0],[9.0,9.0],[0.0,0.0]],[[5.0,1.0],[6.0,2.0],[6.0,1.0],[5.0,1.0]]]"));
    one("MULTIPOINT(1 2,3 4)", Geometry("MultiPoint", "[[1.0,2.0],[3.0,4.0]]"));
    one("MULTIPOINT((1 2),EMPTY,(3 4))", Geometry("MultiPoint", "[[1.0,2.0],[3.0,4.0]]"));
    one("MULTILINESTRING((1 2,3 4),(5 6,7 8))", Geometry("MultiLineString", "[[[1.0,2.0],[3.0,4.0]],[[5.0,6.0],[7.0,8.0]]]"));
    one("MULTIPOLYGON(((0 0,9 0,9 9,0 0)),EMPTY)", Geometry("MultiPolygon", "[[[[0.0,0.0],[9.0,0.0],[9.0,9.0],[0.0,0.0]]]]"));
    one("GEOMETRYCOLLECTION Z (POINT Z (1 2 3), GEOMETRYCOLLECTION EMPTY)", R"({"type":"GeometryCollection","geometries":[)" + Geometry("Point", "[1.0,2.0,3.0]") + R"(,{"type":"GeometryCollection","geometries":[]}]})");
    Reports("wkt", "geojson", "LINESTRING M (1 2 3, 4 5 6)", "m_values_dropped", "2");
    Reports("wkt", "geojson", "SRID=4326;POINT(1 2)\nSRID=4326;POINT(3 4)", "srid", "4326");
    Reports("wkt", "geojson", "MULTIPOINT((1 2),EMPTY)", "empty_parts_dropped", "1");
    const std::string projected = "SRID=3857;POINT (500000 6000000)\n";
    Equal(Convert("wkt", "wkt", projected), projected, "SRID kept");
    Check(Convert("wkt", "geojson", projected).find(R"("crs":{"type":"name","properties":{"name":"EPSG:3857"}})") != std::string::npos, "crs member");
    Rejected("wkt", projected, "unsupported_crs", "kml");
    Rejected("wkt", projected, "unsupported_crs", "tcx");
    const std::string all = "POINT (1.5 -2)\nPOINT EMPTY\nLINESTRING Z (1 2 3, 4 5 6)\nPOLYGON ((0 0, 9 0, 9 9, 0 0), (5 1, 6 2, 6 1, 5 1))\nMULTIPOINT ((1 2), (3 4))\n"
        "MULTILINESTRING ((1 2, 3 4), (5 6, 7 8))\nMULTIPOLYGON (((0 0, 9 0, 9 9, 0 0)), ((0 0, 1 0, 1 1, 0 0)))\nGEOMETRYCOLLECTION Z (POINT Z (1 2 0), LINESTRING Z (1 2 3, 4 5 6))\n";
    Equal(Convert("wkt", "wkt", all), all, "WKT identity");
    Equal(Convert("wkt", "wkt", Convert("geojson", "wkt", Convert("wkt", "geojson", all))), all, "WKT through GeoJSON");
    const auto result = Run("geojson", "wkt", Collection(Feature(Geometry("LineString", "[[1,2,3],[4,5]]"), R"({"a":1})", "1") + "," + Feature("null")));
    Equal(Text(result.bytes), "LINESTRING Z (1 2 3, 4 5 0)\n", "WKT mixed elevations");
    for (const auto* name : {"missing_elevations_written_as_zero", "properties_dropped", "feature_ids_dropped", "features_without_geometry_dropped"}) Check(Reported(result, name) == "1", name);
    Rejected("geojson", Collection(Feature("null")), "no_geometry", "wkt");

    for (const auto* bad : {"hello", "POINT(1 2", "POINT", "POINT(1 2))", "POINT(1 2) POINT(3 4)", "POINT((1 2))", "POINT(1,2)", "LINESTRING(1 2 3 4 5)", "LINESTRING(1 2,3 4 5)", "POINT Z (1 2)", "POINT(1)", "POINT(nan 2)",
             "POINT(1e999 2)", "POINT(0x10 2)", "LINESTRING(1 2)", "POLYGON((0 0,1 0,1 1,2 2))", "POLYGON((0 0,1 0,0 0))", "SRID=x;POINT(1 2)", "SRID=4326", "(1 2)", "POINT Q (1 2)", "\n\n", "LINESTRING(1 2,,3 4)"}) {
        const auto failed = Run("wkt", "geojson", bad);
        Check(!failed && !failed.failure->message.empty() && failed.bytes.empty(), std::string("WKT accepted: ") + bad);
    }
    for (const auto* curve : {"CIRCULARSTRING(0 0,1 1,2 0)", "TIN Z (((0 0 0,1 0 0,0 1 0,0 0 0)))", "TRIANGLE((0 0,1 0,0 1,0 0))", "GEOMETRYCOLLECTION(CURVEPOLYGON EMPTY)"}) Rejected("wkt", curve, "unsupported_geometry");
    Rejected("wkt", "GEOGCS[\"WGS 84\",DATUM[\"WGS_1984\"]]", "unsupported_variant");
    Rejected("wkt", "SRID=1;POINT(1 2)\nPOINT(1 2)", "mixed_reference_systems");
    Rejected("wkt", "POINT(\xFF)", "invalid_text");
    const auto nest = [](int depth) {
        std::string text;
        for (int i = 0; i < depth; ++i) text += "GEOMETRYCOLLECTION(";
        return text + "POINT(1 2)" + std::string(static_cast<std::size_t>(depth), ')');
    };
    Check(bool(Run("wkt", "wkt", nest(100))), "nesting at the limit");
    Rejected("wkt", nest(101), "limit_exceeded");
    Rejected("wkt", nest(100000), "limit_exceeded");
}

// What the geo capsule's shared encoder input and row flattening change or leave out is reported, once.
void SharedReports() {
    namespace models = arken::file_conversion::v1::models;
    const auto count = [](const registry::Report& report, std::string_view name) {
        std::string found;
        for (const auto& [key, value] : report)
            if (key == name) found += (found.empty() ? "" : "+") + value;
        return found;
    };
    const auto rows = [](double lat) {
        auto row = models::Value::Object();
        row.object.push_back({"lat", models::Value::Real(lat)});
        row.object.push_back({"lon", models::Value::Real(2)});
        row.object.push_back({"tags", models::Value::Array()});
        auto list = models::Value::Array();
        list.array.push_back(std::move(row));
        return list;
    };
    const auto wkt = geo2::EncodeWkt(rows(95)), tcx = geo2::EncodeTcx(rows(1));
    Check(wkt && Text(wkt.bytes) == "POINT (2 95)\n" && bool(tcx), "rows refused");
    for (const auto* name : {"rows_as_points", "nested_values_as_json"}) Check(count(wkt.report, name) == "1" && count(tcx.report, name) == "1", std::string("row report ") + name);
    Check(count(wkt.report, "positions_out_of_range") == "1", "row range report");
    auto point = models::Value::Object(), coordinates = models::Value::Array();
    for (const double n : {1.0, 2.0}) coordinates.array.push_back(models::Value::Real(n));
    point.object.push_back({"type", models::Value::Text("Point")});
    point.object.push_back({"coordinates", std::move(coordinates)});
    Check(count(geo2::EncodeWkt(point).report, "wrapped_geometry") == "1" && count(geo2::EncodeTcx(point).report, "wrapped_geometry") == "1", "wrapped geometry report");
    // A collection was described by its reader; the writer does not repeat it.
    const auto read = Run("geojson", "wkt", Feature(Geometry("Point", "[1,95,3,4]")));
    for (const auto* name : {"wrapped_feature", "positions_out_of_range", "positions_with_extra_elements", "extra_position_elements_dropped"})
        Check(read && count(read.report, name) == "1", std::string("counted once: ") + name + "=" + count(read.report, name));
    // flatten_points: members of the collection and its features have no place in the rows.
    const Options flat{{"flatten_points", "true"}};
    const auto author = Run("tcx", "geojson", Tcx(R"(<Courses><Course><Name>c</Name><Track><Trackpoint><Time>2020-01-01T00:00:00Z</Time><Position><LatitudeDegrees>1</LatitudeDegrees><LongitudeDegrees>2</LongitudeDegrees></Position></Trackpoint></Track></Course></Courses><Author><Name>a</Name></Author>)"), flat);
    Check(author && count(author.report, "collection_members_dropped") == "1", "TCX metadata in rows");
    const auto projected = Run("wkt", "geojson", "SRID=3857;POINT(1 2)", flat);
    Check(projected && count(projected.report, "collection_members_dropped") == "1" && count(projected.report, "srid") == "3857", "WKT reference system in rows");
    const auto topology = Run("topojson", "geojson", R"({"type":"Topology","bbox":[1,2,1,2],"arcs":[],"objects":{"a":{"type":"Point","id":7,"coordinates":[1,2,3,4]}}})", flat);
    for (const auto* name : {"bboxes_dropped", "feature_ids_dropped", "position_elements_dropped"}) Check(topology && count(topology.report, name) == "1", std::string("TopoJSON rows ") + name);
}

// ---- Shared proofs ----
const std::array<const char*, 5> readers{"tcx", "fit", "kmz", "topojson", "wkt"};
const std::array<const char*, 5> writers{"geojson", "kml", "gpx", "tcx", "wkt"};
// Repairs the FIT checksums so that mutations reach the message parser.
std::string Sealed(std::string bytes) {
    if (bytes.size() < 16) return bytes;
    const auto header = static_cast<std::size_t>(static_cast<unsigned char>(bytes[0]));
    if (header >= 14 && bytes.size() > 14) bytes.replace(12, 2, FitWriter::number(FitWriter::crc(std::string_view(bytes).substr(0, 12)), 2, false));
    bytes.replace(bytes.size() - 2, 2, FitWriter::number(FitWriter::crc(std::string_view(bytes).substr(0, bytes.size() - 2)), 2, false));
    return bytes;
}
std::string SealedKmz(std::string kml) { // mutated KML in a sound archive
    ZipBuilder zip;
    zip.add("doc.kml", kml);
    return zip.file();
}
void Sweeps() {
    for (const auto* format : readers) {
        const auto source = Text(SampleOf(format).bytes);
        for (std::size_t cut = 0; cut < source.size(); ++cut) {
            const auto result = Run(format, "geojson", std::string_view(source).substr(0, cut));
            // Only text cut after a complete geometry, or after the last bracket, is still a file.
            const bool whole = std::string_view(format) == "wkt" ? source[cut] == '\n' || (cut && source[cut - 1] == '\n') : cut + 1 == source.size() && source.back() == '\n';
            Check(whole ? bool(result) : !result && result.bytes.empty(), std::string(format) + " cut at " + std::to_string(cut));
        }
    }
    std::uint32_t seed = 20260131;
    const auto random = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
    unsigned accepted = 0;
    const auto kml = KmlPoint("x");
    for (const auto* format : readers)
        for (const auto& sample : Formats().samples()) {
            if (sample.format != format) continue;
            const std::string_view id = format;
            for (int round = 0; round < 4000; ++round) {
                auto bytes = id == "kmz" && round % 4 == 0 ? kml : Text(sample.bytes);
                const auto edits = 1 + random() % 2;
                for (unsigned e = 0; e < edits && !bytes.empty(); ++e) {
                    const auto at = random() % bytes.size();
                    switch (random() % 5) {
                    case 0: bytes[at] = static_cast<char>(random()); break;
                    case 1: bytes[at] = static_cast<char>(bytes[at] ^ (1 << random() % 8)); break;
                    case 2: bytes.erase(at, 1 + random() % 8); break;
                    case 3: bytes.insert(at, bytes.substr(random() % bytes.size(), 1 + random() % 40)); break;
                    default: bytes[at] = "0123456789-[]{}(),<>\"\xFF"[random() % 22]; break;
                    }
                }
                if (id == "fit" && bytes.size() > 20 && round % 8) {
                    if (round % 2) bytes.replace(4, 4, FitWriter::number(bytes.size() - static_cast<unsigned char>(bytes[0]) - 2, 4, false));
                    bytes = Sealed(std::move(bytes));
                }
                if (id == "kmz" && round % 4 == 0) bytes = SealedKmz(std::move(bytes));
                const auto* target = writers[random() % writers.size()];
                const auto result = Run(format, target, bytes, random() % 4 ? Options{} : Options{{"flatten_points", "true"}});
                ++checks;
                if (!result) {
                    Check(result.bytes.empty() && !result.failure->code.empty() && result.failure->code != "internal_failure", "untyped failure");
                } else {
                    ++accepted;
                    // Every writer's output is accepted by the matching reader.
                    const auto again = Run(target, "geojson", Text(result.bytes));
                    if (!again && std::string_view(target) != "geojson") // rows are not a FeatureCollection
                        Check(false, std::string(format) + " -> " + target + " wrote a file its reader rejects: " + again.failure->message + "\n" + Text(result.bytes).substr(0, 2000));
                }
            }
        }
    Check(accepted > 1500, "too few mutations were accepted: " + std::to_string(accepted));
}
void Limits() {
    for (const auto* format : readers) {
        const auto source = Text(SampleOf(format).bytes);
        const auto expected = Convert(format, "geojson", source);
        for (auto member : {&registry::Limits::maximumItems, &registry::Limits::maximumModelBytes, &registry::Limits::maximumSourceBytes, &registry::Limits::maximumOutputBytes}) {
            std::uint64_t low = 0, high = 1 << 26; // the smallest sufficient budget, by bisection
            while (low + 1 < high) {
                const auto middle = (low + high) / 2;
                registry::Limits limits;
                limits.*member = middle;
                const auto result = Run(format, "geojson", source, {}, limits);
                if (result) {
                    Check(Text(result.bytes) == expected, "a limit changed the output");
                    high = middle;
                } else {
                    const auto& code = result.failure->code;
                    Check(code == "limit_exceeded" || code == "source_limit" || code == "output_limit", "limit failure code " + code);
                    low = middle;
                }
            }
            Check(high > 1 && high < (1 << 26), "limit ignored");
        }
        Check(Convert(format, "geojson", source) == expected, "not deterministic");
    }
}
void Registry() {
    const std::array<std::array<std::string_view, 3>, 5> expected{{{"tcx", "tcx", "application/vnd.garmin.tcx+xml"}, {"fit", "fit", "application/vnd.ant.fit"},
        {"kmz", "kmz", "application/vnd.google-earth.kmz"}, {"topojson", "topojson", "application/topo+json"}, {"wkt", "wkt", "text/plain"}}};
    for (const auto& [id, extension, media] : expected) {
        const auto* info = Formats().format(id);
        Check(info && info->extensions.front() == extension && info->mediaType == media && info->family == "geo", "registration of " + std::string(id));
        Check(Formats().formatForFileName("A." + std::string(extension)) == info, "file name");
    }
    for (const auto& sample : Formats().samples()) {
        for (const auto* format : readers) Check(Formats().format(format)->sniff(sample.bytes) == (sample.format == format), "sniff " + sample.name + " as " + format);
        const bool ours = std::find(readers.begin(), readers.end(), sample.format) != readers.end();
        for (const auto* writer : writers) {
            const auto result = Run(sample.format, writer, Text(sample.bytes));
            Check(bool(result), sample.format + " " + sample.name + " to " + writer + (result ? "" : ": " + result.failure->message));
            const auto again = Run(sample.format, writer, Text(sample.bytes));
            Check(again.bytes == result.bytes && again.report == result.report, "not deterministic");
            if (ours) Check(bool(Run(sample.format, writer, Text(sample.bytes), {{"flatten_points", "true"}})), "flat rows");
        }
        if (ours) Check(Run(sample.format, "geojson", Text(sample.bytes), {{"flatten_points", "yes"}}).failure->code == "invalid_options", "option value");
    }
    Check(Run("wkt", "wkt", "POINT(1 2)", {{"pretty", "true"}}).failure->code == "invalid_options", "unknown option accepted");
    for (const auto* format : {"fit", "kmz", "topojson"}) Check(!Formats().canConvert("geojson", format), "read-only formats have no writer");
}
int ConvertFile(char** argv, int extra) { // --convert FROM TO INPUT OUTPUT [name=value ...], for oracle.py
    std::ifstream in(argv[4], std::ios::binary);
    const std::string source((std::istreambuf_iterator<char>(in)), {});
    registry::Options options;
    for (int i = 0; i < extra; ++i) {
        const std::string pair = argv[6 + i];
        options.set(pair.substr(0, pair.find('=')), pair.substr(pair.find('=') + 1));
    }
    const auto result = Formats().convert(argv[2], argv[3], Bytes(source), options);
    if (!result) {
        std::printf("%s: %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 2;
    }
    std::ofstream(argv[5], std::ios::binary).write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
    for (const auto& [name, value] : result.report) std::printf("%s=%s\n", name.c_str(), value.c_str());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) {
        std::printf("%s\n", std::string(geo2::revision).c_str());
        return 0;
    }
    if (argc >= 6 && !std::strcmp(argv[1], "--convert")) return ConvertFile(argv, argc - 6);
    try {
        TcxExact();
        TcxWriting();
        TcxLosses();
        TcxRejections();
        FitExact();
        FitOddFields();
        FitRejections();
        KmzExact();
        TopoExact();
        WktExact();
        SharedReports();
        Sweeps();
        Limits();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Geo2 format checks passed: %u\n", checks);
    return 0;
}
