#include "arken_fmt_geo_v1/geo.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace geo = arken::fmt::geo;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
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
        return r;
    }();
    return formats;
}
registry::Registry::Conversion Run(std::string_view from, std::string_view to, std::string_view source,
    std::initializer_list<std::pair<const char*, const char*>> options = {}, const registry::Limits& limits = {}) {
    registry::Options selected;
    for (const auto& [name, value] : options) selected.set(name, value);
    return Formats().convert(from, to, Bytes(source), selected, limits);
}
std::string Convert(std::string_view from, std::string_view to, std::string_view source, std::initializer_list<std::pair<const char*, const char*>> options = {}) {
    const auto result = Run(from, to, source, options);
    if (!result) throw std::runtime_error("conversion failed: " + result.failure->code + ": " + result.failure->message + " for " + std::string(source.substr(0, 300)));
    return Text(result.bytes);
}
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n  actual:   " + actual + "\n  expected: " + expected);
}
void Rejected(std::string_view from, std::string_view source, std::string_view code, std::string_view to = "geojson") {
    const auto result = Run(from, to, source);
    Check(!result && result.failure->code == code && result.bytes.empty() && !result.failure->message.empty(),
        "expected " + std::string(code) + ", got " + (result ? "success" : result.failure->code) + " for " + std::string(source.substr(0, 200)));
}
std::string Reported(const registry::Registry::Conversion& result, std::string_view name) {
    for (const auto& [key, value] : result.report)
        if (key == name) return value;
    return {};
}
std::string Collection(const std::string& features) { return R"({"type":"FeatureCollection","features":[)" + features + "]}"; }
std::string Feature(const std::string& geometry, const std::string& properties = "null") {
    return R"({"type":"Feature","geometry":)" + geometry + R"(,"properties":)" + properties + "}";
}
std::string Kml(const std::string& body) { return R"(<kml xmlns="http://www.opengis.net/kml/2.2" xmlns:gx="http://www.google.com/kml/ext/2.2"><Document>)" + body + "</Document></kml>"; }
std::string Gpx(const std::string& body) { return R"(<gpx version="1.1" creator="t" xmlns="http://www.topografix.com/GPX/1/1">)" + body + "</gpx>"; }

void GeoJsonExact() {
    // Every geometry type, 2-D and 3-D positions, foreign members, ids and boxes survive unchanged.
    const std::string everything = R"({"type":"FeatureCollection","bbox":[-10.0,-20.5,30,40],"name":"n","features":[)"
        + Feature(R"({"type":"Point","coordinates":[1,2.5,-3]})", R"({"a":null,"b":[1,{"c":"\u0001\n"}],"big":18446744073709551615,"s":-9223372036854775808,"f":1e-07})") + ","
        + Feature(R"({"type":"MultiPoint","coordinates":[[1,2],[3,4]]})", "{}") + "," + Feature(R"({"type":"LineString","coordinates":[[1,2],[3,4]]})") + ","
        + Feature(R"({"type":"MultiLineString","coordinates":[[[1,2],[3,4]],[[5,6],[7,8]]]})") + ","
        + Feature(R"({"type":"Polygon","coordinates":[[[0,0],[9,0],[9,9],[0,0]],[[5,1],[6,2],[6,1],[5,1]]]})") + ","
        + Feature(R"({"type":"MultiPolygon","coordinates":[[[[0,0],[9,0],[9,9],[0,0]]]]})") + ","
        + Feature(R"({"type":"GeometryCollection","geometries":[{"type":"Point","coordinates":[1,2]},{"type":"GeometryCollection","geometries":[]}]})") + ","
        + R"({"type":"Feature","id":7,"bbox":[170,0,-170,5],"geometry":null,"properties":{},"extra":true}]})";
    Equal(Convert("geojson", "geojson", everything), everything + "\n", "GeoJSON identity");
    Equal(Convert("geojson", "geojson", "\xEF\xBB\xBF " + everything + "\n"), everything + "\n", "byte-order mark");
    const auto pretty = Convert("geojson", "geojson", everything, {{"pretty", "true"}});
    Check(pretty != everything && pretty.find("\n  \"bbox\": [-10.0, -20.5, 30, 40],\n") != std::string::npos, "pretty output");
    Equal(Convert("geojson", "geojson", pretty), everything + "\n", "pretty output re-read");
    const std::string point = R"({"type":"Point","coordinates":[1,2]})";
    Equal(Convert("geojson", "geojson", point), Collection(Feature(point)) + "\n", "bare geometry");
    Equal(Convert("geojson", "geojson", Feature(point)), Collection(Feature(point)) + "\n", "bare feature");
    for (const auto* type : {"Point", "MultiPoint", "LineString", "MultiLineString", "Polygon", "MultiPolygon"}) {
        const auto empty = R"({"type":")" + std::string(type) + R"(","coordinates":[]})";
        const auto result = Run("geojson", "geojson", empty);
        Check(result && Reported(result, "empty_geometries") == "1", "empty coordinates");
        Check(bool(Run("geojson", "kml", empty)), "empty coordinates to KML");
        Check(Run("geojson", "gpx", empty).report.size() > 0, "empty coordinates to GPX");
        Check(Run("geojson", "geojson", empty, {{"flatten_points", "true"}}).failure->code == "no_points", "empty coordinates flattened");
    }
    auto result = Run("geojson", "geojson", R"({"type":"Polygon","coordinates":[[[0,0],[0,9],[9,9],[0,0]]]})");
    Check(Reported(result, "rings_against_right_hand_rule") == "1", "winding count");
    result = Run("geojson", "geojson", R"({"type":"Point","coordinates":[181,2,3,4]})");
    Check(Reported(result, "positions_out_of_range") == "1" && Reported(result, "positions_with_extra_elements") == "1", "position counts");
    Check(Text(Run("geojson", "geojson", R"({"type":"Point","coordinates":[1e-999,-0]})").bytes).find("[0.0,-0.0]") != std::string::npos, "underflow and negative zero");
}
void GeoJsonRejections() {
    Rejected("geojson", R"([1,2])", "not_geojson");
    Rejected("geojson", R"({"a":1})", "not_geojson");
    Rejected("geojson", R"({"type":"point","coordinates":[1,2]})", "not_geojson");
    Rejected("geojson", R"({"type":"Topology","objects":{}})", "unsupported_variant");
    Rejected("geojson", "\x1E{\"type\":\"Point\",\"coordinates\":[1,2]}", "unsupported_variant");
    Rejected("geojson", "{\"type\":\"Point\",\"coordinates\":[1,2]}\n{\"type\":\"Point\",\"coordinates\":[1,2]}", "invalid_json");
    Rejected("geojson", R"({"type":"Point"})", "invalid_geometry");
    for (const auto* bad : {"[1]", "[1,\"2\"]", "[[1,2]]", "[null,1]"})
        Rejected("geojson", R"({"type":"Point","coordinates":)" + std::string(bad) + "}", "invalid_position");
    Rejected("geojson", R"({"type":"LineString","coordinates":[[1,2]]})", "invalid_geometry");
    Rejected("geojson", R"({"type":"LineString","coordinates":{"a":1}})", "invalid_geometry");
    Rejected("geojson", R"({"type":"MultiLineString","coordinates":[[]]})", "invalid_geometry");
    Rejected("geojson", R"({"type":"MultiPolygon","coordinates":[[]]})", "invalid_geometry");
    Rejected("geojson", R"({"type":"Polygon","coordinates":[[[0,0],[1,0],[0,0]]]})", "invalid_ring");
    Rejected("geojson", R"({"type":"Polygon","coordinates":[[[0,0],[1,0],[1,1],[0,1]]]})", "invalid_ring");
    Rejected("geojson", R"({"type":"GeometryCollection","geometries":{}})", "invalid_geometry");
    Rejected("geojson", R"({"type":"GeometryCollection","geometries":[null]})", "invalid_geometry");
    Rejected("geojson", Collection(Feature(R"({"type":"Circle","coordinates":[1,2]})")), "invalid_geometry");
    Rejected("geojson", R"({"type":"FeatureCollection"})", "invalid_feature");
    Rejected("geojson", Collection(R"({"type":"Point","coordinates":[1,2]})"), "invalid_feature");
    Rejected("geojson", Collection("null"), "invalid_feature");
    Rejected("geojson", R"({"type":"Feature","geometry":null})", "invalid_feature");
    Rejected("geojson", R"({"type":"Feature","properties":null})", "invalid_feature");
    Rejected("geojson", R"({"type":"Feature","geometry":null,"properties":[]})", "invalid_feature");
    Rejected("geojson", R"({"type":"Feature","id":true,"geometry":null,"properties":null})", "invalid_feature");
    Rejected("geojson", R"({"type":"Point","coordinates":[1,2],"properties":{}})", "forbidden_member");
    for (const auto* bad : {"[1,2]", "[1,2,3,4,5]", "[0,5,1,4]", "{}", "[1,2,3,\"4\"]"})
        Rejected("geojson", R"({"type":"Point","coordinates":[1,2],"bbox":)" + std::string(bad) + "}", "invalid_bbox");
    for (const auto* bad : {"{\"type\":\"Point\",}", "{'type':1}", "{\"a\":01}", "{\"a\":1.}", "{\"a\":+1}", "{\"a\":\"\\x\"}", "{\"a\":\"\t\"}", "{\"a\":nul0}",
             "{\"a\":NaN}", "{\"a\" 1}", "{\"a\":[1 2]}", "hello", "{\"a\":1}x"})
        Rejected("geojson", bad, "invalid_json");
    Rejected("geojson", R"({"a":1,"a":2})", "duplicate_name");
    Rejected("geojson", R"({"a":"\ud800"})", "invalid_text");
    Rejected("geojson", "{\"a\":\"\xC0\x80\"}", "invalid_text");
    Rejected("geojson", R"({"a":1e999})", "number_range");
    Rejected("geojson", std::string(1000, '['), "limit_exceeded");
    Rejected("geojson", std::string(255, '['), "truncated");
}
void KmlExact() {
    const std::string body = "<name>Doc</name><Style id=\"x\"/><StyleMap id=\"y\"/><Schema id=\"sc\" name=\"S\"><SimpleField name=\"pop\" type=\"int\"/>"
        "<SimpleField name=\"area\" type=\"double\"/><SimpleField name=\"cap\" type=\"bool\"/></Schema>"
        "<Folder><name>A</name><Folder><name>B</name><Placemark id=\"p\"><name>N &lt;1&gt;</name><description><![CDATA[<b>hi</b> & bye]]></description>"
        "<styleUrl>#x</styleUrl><TimeStamp><when>2020-01-02T03:04:05Z</when></TimeStamp><LookAt><range>1</range></LookAt>"
        "<ExtendedData><Data name=\"k\"><displayName>K</displayName><value>v</value></Data><Data name=\"name\"><value>w</value></Data>"
        "<SchemaData schemaUrl=\"#sc\"><SimpleData name=\"pop\">12</SimpleData><SimpleData name=\"area\">1.5</SimpleData><SimpleData name=\"cap\">1</SimpleData>"
        "<SimpleData name=\"other\">z</SimpleData></SchemaData></ExtendedData>"
        "<Point><altitudeMode>absolute</altitudeMode><coordinates>\n 1.5,2.5,3 </coordinates></Point></Placemark></Folder></Folder>"
        "<Placemark><MultiGeometry><LineString><coordinates>1,2 3,4</coordinates></LineString><MultiGeometry><LineString><coordinates>5, 6 7, 8</coordinates></LineString>"
        "</MultiGeometry></MultiGeometry></Placemark>"
        "<Placemark><MultiGeometry><Point><coordinates>1,2</coordinates></Point><LinearRing><coordinates>0,0 1,0 1,1 0,0</coordinates></LinearRing></MultiGeometry></Placemark>"
        "<Placemark><Polygon><outerBoundaryIs><LinearRing><coordinates>0,0 0,9 9,9 9,0</coordinates></LinearRing></outerBoundaryIs>"
        "<innerBoundaryIs><LinearRing><coordinates>1,1 2,1 2,2 1,1</coordinates></LinearRing></innerBoundaryIs></Polygon></Placemark>"
        "<Placemark><name>none</name></Placemark><GroundOverlay/><NetworkLink><Link><href>http://x/</href></Link></NetworkLink>";
    const auto result = Run("kml", "geojson", Kml(body));
    Check(bool(result), "KML rejected");
    Equal(Text(result.bytes),
        R"({"type":"FeatureCollection","name":"Doc","features":[)"
        R"({"type":"Feature","id":"p","geometry":{"type":"Point","coordinates":[1.5,2.5,3.0]},"properties":{"name":"N <1>","description":"<b>hi</b> & bye","timestamp":"2020-01-02T03:04:05Z","k":"v","name_2":"w","pop":12,"area":1.5,"cap":true,"other":"z","folder":"A/B"}},)"
        R"({"type":"Feature","geometry":{"type":"MultiLineString","coordinates":[[[1.0,2.0],[3.0,4.0]],[[5.0,6.0],[7.0,8.0]]]},"properties":{}},)"
        R"({"type":"Feature","geometry":{"type":"GeometryCollection","geometries":[{"type":"Point","coordinates":[1.0,2.0]},{"type":"LineString","coordinates":[[0.0,0.0],[1.0,0.0],[1.0,1.0],[0.0,0.0]]}]},"properties":{}},)"
        R"({"type":"Feature","geometry":{"type":"Polygon","coordinates":[[[0.0,0.0],[9.0,0.0],[9.0,9.0],[0.0,9.0],[0.0,0.0]],[[1.0,1.0],[2.0,2.0],[2.0,1.0],[1.0,1.0]]]},"properties":{}},)"
        R"({"type":"Feature","geometry":null,"properties":{"name":"none"}}]})" "\n", "KML mapping");
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{{"features", "5"}, {"styles_dropped", "2"}, {"style_references_dropped", "1"},
             {"views_dropped", "1"}, {"display_names_dropped", "1"}, {"renamed_properties", "1"}, {"geometry_settings_dropped", "1"}, {"nested_collections_flattened", "1"},
             {"rings_closed", "1"}, {"rings_rewound", "2"}, {"overlays_dropped", "1"}, {"network_links_dropped", "1"}})
        Check(Reported(result, name) == value, std::string("KML report ") + name + " = " + Reported(result, name));
    // Tracks keep their times, through GeoJSON and back.
    const auto track = Kml("<Placemark><gx:Track><when>2020-01-01T00:00:00Z</when><when>2020-01-01T00:01:00Z</when><gx:coord>1 2 3</gx:coord><gx:coord>4 5 6</gx:coord></gx:Track></Placemark>");
    const std::string expected = R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"LineString","coordinates":[[1.0,2.0,3.0],[4.0,5.0,6.0]]},"properties":{"coordinateProperties":{"times":["2020-01-01T00:00:00Z","2020-01-01T00:01:00Z"]}}}]})" "\n";
    Equal(Convert("kml", "geojson", track), expected, "gx:Track");
    Equal(Convert("kml", "geojson", Convert("geojson", "kml", expected)), expected, "gx:Track round trip");
}
void KmlMore() {
    // Older and looser files: other namespaces, none at all, an undeclared gx prefix, bare roots, character sets.
    const std::string expected = Collection(Feature(R"({"type":"Point","coordinates":[1.0,2.0]})", "{\"name\":\"\xC3\xA9\"}")) + "\n";
    const std::string placemark = "<Placemark><name>\xC3\xA9</name><Point><coordinates>1,2</coordinates></Point></Placemark>";
    Equal(Convert("kml", "geojson", "<kml xmlns='http://earth.google.com/kml/2.1'>" + placemark + "</kml>"), expected, "KML 2.1");
    Equal(Convert("kml", "geojson", "<kml>" + placemark + "</kml>"), expected, "KML without a namespace");
    Equal(Convert("kml", "geojson", placemark), expected, "bare Placemark");
    Equal(Convert("kml", "geojson", "<?xml version='1.0' encoding='ISO-8859-1'?><kml><Placemark><name>\xE9</name><Point><coordinates>1,2</coordinates></Point></Placemark></kml>"), expected, "ISO-8859-1");
    std::string wide = "\xFF\xFE";
    for (const char c : std::string("<kml><Placemark><name>~</name><Point><coordinates>1,2</coordinates></Point></Placemark></kml>")) {
        wide.push_back(c == '~' ? '\xE9' : c);
        wide.push_back('\0');
    }
    Equal(Convert("kml", "geojson", wide), expected, "UTF-16");
    Equal(Convert("kml", "geojson", "<k:kml xmlns:k='http://www.opengis.net/kml/2.2'><k:Placemark><k:name>\xC3\xA9</k:name><k:Point><k:coordinates>1,2</k:coordinates></k:Point></k:Placemark></k:kml>"), expected, "prefixed KML");
    auto result = Run("kml", "geojson", "<kml><Placemark><gx:Track><when>a</when><gx:coord>1 2</gx:coord></gx:Track></Placemark></kml>");
    Check(result && Reported(result, "undeclared_namespace_prefixes") == "2" && Reported(result, "degenerate_geometries") == "1", "undeclared gx prefix");
    result = Run("kml", "geojson", Kml("<Placemark><LineString><coordinates/></LineString></Placemark><Placemark><Model><Location><longitude>1</longitude><latitude>2</latitude></Location></Model></Placemark>"));
    Check(result && Reported(result, "empty_geometries") == "1" && Reported(result, "models_as_points") == "1", "empty line and model");
    Check(bool(Run("kml", "geojson", Kml(""))), "empty document");
    Rejected("kml", Kml("<NetworkLink/>"), "no_vector_content");
    Rejected("kml", "<kml><NetworkLinkControl><Update><Change><Placemark/></Change></Update></NetworkLinkControl></kml>", "no_vector_content");
    // Track arrays: typed by the schema, null where a track lacks them, dropped when not parallel.
    result = Run("kml", "geojson", Kml("<Schema id='s'><gx:SimpleArrayField name='hr' type='int'/></Schema><Placemark><gx:MultiTrack>"
        "<gx:Track><when>2020</when><when>2021</when><gx:coord>1 2</gx:coord><gx:coord>3 4</gx:coord><ExtendedData><SchemaData schemaUrl='#s'>"
        "<gx:SimpleArrayData name='hr'><gx:value>80</gx:value><gx:value/></gx:SimpleArrayData><gx:SimpleArrayData name='short'><gx:value>1</gx:value></gx:SimpleArrayData></SchemaData></ExtendedData></gx:Track>"
        "<gx:Track><gx:coord>5 6</gx:coord><gx:coord/><gx:coord>7 8</gx:coord></gx:Track></gx:MultiTrack></Placemark>"));
    const auto arrays = Collection(Feature(R"({"type":"MultiLineString","coordinates":[[[1.0,2.0],[3.0,4.0]],[[5.0,6.0],[7.0,8.0]]]})",
        R"({"coordinateProperties":{"times":[["2020","2021"],[null,null]],"hr":[[80,null],[null,null]]}})")) + "\n";
    Equal(Text(result.bytes), arrays, "track arrays");
    Check(Reported(result, "track_arrays_dropped") == "1" && Reported(result, "missing_track_positions") == "1", "track array report");
    Check(Convert("kml", "geojson", Convert("geojson", "kml", arrays)).find(R"("hr":[["80",null],[null,null]])") != std::string::npos, "track arrays round trip");
    // Tuples: extra numbers are dropped only when the tuple is unambiguous.
    result = Run("kml", "geojson", Kml("<Placemark><LineString><coordinates>1,2,3,4,5 6 , 7 8,9,</coordinates></LineString></Placemark>"));
    Check(result && Text(result.bytes).find("[[1.0,2.0,3.0],[6.0,7.0],[8.0,9.0]]") != std::string::npos && Reported(result, "position_elements_dropped") == "2", "tolerated tuples");
    Rejected("kml", "<gpx/>", "not_kml");
    Rejected("kml", "PK\x03\x04zip", "archive_input");
    for (const auto* bad : {"1", "1,x", "1,2, 3,4", "1,2,3,4,x", "1,,3", "nan,1", "1;2"})
        Rejected("kml", Kml("<Placemark><LineString><coordinates>" + std::string(bad) + "</coordinates></LineString></Placemark>"), "invalid_coordinates");
    Rejected("kml", Kml("<Placemark><Point><coordinates>1,2 3,4</coordinates></Point></Placemark>"), "invalid_geometry");
    // Values survive a KML round trip; types become text and are counted.
    const auto rich = Collection(Feature(R"({"type":"Point","coordinates":[1.0,2.0,3.0]})", "{\"name\":\"a\",\"description\":\"<i>&\\\"\",\"k\\\"<\":\"line\\nbreak\",\"folder\":\"F\"}")) + "\n";
    Equal(Convert("kml", "geojson", Convert("geojson", "kml", rich)), rich, "KML round trip");
    result = Run("geojson", "kml", Collection(Feature("null", R"({"n":1.5,"b":true,"o":{"x":[1]},"z":null,"c":"\u0001"})")));
    const auto text = Text(result.bytes);
    Check(result && result.lossy && text.find("<value>{\"x\":[1]}</value>") != std::string::npos && text.find("<Data name=\"z\"></Data>") != std::string::npos, "typed values to KML");
    Check(Reported(result, "typed_values_as_text") == "2" && Reported(result, "nested_values_as_json") == "1" && Reported(result, "invalid_xml_characters_replaced") == "1", "KML writer report");
    Rejected("geojson", R"({"type":"Point","coordinates":[181,2]})", "coordinate_range", "kml");
    Rejected("geojson", R"({"type":"FeatureCollection","crs":{"type":"name","properties":{"name":"urn:ogc:def:crs:EPSG::3857"}},"features":[]})", "unsupported_crs", "gpx");
    Check(bool(Run("geojson", "kml", R"({"type":"FeatureCollection","crs":{"type":"name","properties":{"name":"urn:ogc:def:crs:OGC:1.3:CRS84"}},"features":[]})")), "CRS84");
}
void GpxExact() {
    const std::string body = "<metadata><name>M</name><author><name>Me</name><email id=\"a\" domain=\"b.c\"/></author><link href=\"http://l\"><text>L</text></link>"
        "<time>2020-01-01T00:00:00Z</time><bounds minlat=\"1\" minlon=\"2\" maxlat=\"3\" maxlon=\"4\"/></metadata>"
        "<wpt lat=\"1.5\" lon=\"2.5\"><ele>10</ele><time>2020-01-01T00:00:00Z</time><name>W</name><sym>Flag</sym><sat>7</sat><hdop>1.5</hdop>"
        "<extensions><g:x xmlns:g=\"urn:g\"><g:hr>90</g:hr><g:name>gn</g:name><g:r>1</g:r><g:r>2</g:r></g:x></extensions></wpt>"
        "<rte><name>R</name><number>4</number><rtept lat=\"1\" lon=\"2\"/><rtept lat=\"3\" lon=\"4\"><name>end</name></rtept></rte>"
        "<trk><name>T</name><trkseg><trkpt lat=\"1\" lon=\"2\"><ele>5.5</ele><time>2020-01-01T00:00:00Z</time></trkpt><trkpt lat=\"1\" lon=\"3\"><time>2020-01-01T00:00:01Z</time></trkpt></trkseg>"
        "<trkseg><trkpt lat=\"1\" lon=\"2\"/><trkpt lat=\"1\" lon=\"3\"><extensions><hr>88</hr></extensions></trkpt></trkseg><trkseg/>"
        "<trkseg><trkpt lat=\"8\" lon=\"9\"><cmt>alone</cmt></trkpt></trkseg></trk>";
    const auto result = Run("gpx", "geojson", Gpx(body));
    Check(bool(result), "GPX rejected");
    const std::string expected =
        R"({"type":"FeatureCollection","bbox":[2.0,1.0,4.0,3.0],"metadata":{"creator":"t","name":"M","author":"Me","author_email":"a@b.c","time":"2020-01-01T00:00:00Z","links":[{"href":"http://l","text":"L"}]},"features":[)"
        R"({"type":"Feature","geometry":{"type":"Point","coordinates":[2.5,1.5,10.0]},"properties":{"ele":10.0,"time":"2020-01-01T00:00:00Z","name":"W","sym":"Flag","sat":7,"hdop":1.5,"hr":"90","extension_name":"gn","r":["1","2"]}},)"
        R"({"type":"Feature","geometry":{"type":"LineString","coordinates":[[2.0,1.0],[4.0,3.0]]},"properties":{"name":"R","number":4,"coordinateProperties":{"name":[null,"end"]}}},)"
        R"({"type":"Feature","geometry":{"type":"MultiLineString","coordinates":[[[2.0,1.0,5.5],[3.0,1.0]],[[2.0,1.0],[3.0,1.0]]]},"properties":{"name":"T","coordinateProperties":{"times":[["2020-01-01T00:00:00Z","2020-01-01T00:00:01Z"],[null,null]],"hr":[[null,null],[null,"88"]]}}},)"
        R"({"type":"Feature","geometry":{"type":"Point","coordinates":[9.0,8.0]},"properties":{"cmt":"alone"}}]})" "\n";
    Equal(Text(result.bytes), expected, "GPX mapping");
    Check(Reported(result, "features") == "4" && Reported(result, "positions") == "8" && Reported(result, "empty_lines") == "1" && Reported(result, "single_point_lines_as_points") == "1", "GPX report");
    // GeoJSON -> GPX -> GeoJSON: waypoints are written first; creator and lines_as aside, nothing changes.
    const auto again = Convert("gpx", "geojson", Convert("geojson", "gpx", expected, {{"lines_as", "rte"}}));
    Equal(Convert("gpx", "geojson", Convert("geojson", "gpx", again, {{"lines_as", "rte"}})), again, "GPX round trip is stable");
    for (const auto* part : {R"("hr":"90")", R"("extension_name":"gn")", R"("r":["1","2"])", R"("name":[null,"end"])", R"("hr":[[null,null],[null,"88"]])", R"("author_email":"a@b.c")",
             R"("bbox":[2.0,1.0,4.0,3.0])", R"("number":4)", R"("links":[{"href":"http://l","text":"L"}])"})
        Check(again.find(part) != std::string::npos, std::string("GPX round trip lost ") + part);
    const std::string typed = Collection(Feature(R"({"type":"Point","coordinates":[1.0,2.0]})", R"({"i":1,"f":2.0,"b":false,"z":null,"o":{"a":[1,2.5]},"t":" x ","u":18446744073709551615,"time":"noon"})")) + "\n";
    Equal(Convert("gpx", "geojson", Convert("geojson", "gpx", typed)), Convert("geojson", "geojson", R"({"type":"FeatureCollection","metadata":{"creator":"arken-convert"},)" + typed.substr(28)), "typed properties through GPX");
    Check(Convert("geojson", "gpx", typed).find("<time>") == std::string::npos, "an invalid time was written as a GPX time");
    // GPX 1.0
    const auto old = Run("gpx", "geojson", R"(<gpx version="1.0" creator="c" xmlns="http://www.topografix.com/GPX/1/0"><author>A</author><email>e@f</email><url>u</url><urlname>n</urlname><wpt lat="1" lon="2"><url>w</url><urlname>x</urlname></wpt><trk><trkseg><trkpt lat="1" lon="2"><course>9.5</course><speed>1</speed></trkpt><trkpt lat="1" lon="2"/></trkseg></trk></gpx>)");
    Equal(Text(old.bytes), R"({"type":"FeatureCollection","metadata":{"creator":"c","author":"A","author_email":"e@f","links":[{"href":"u","text":"n"}]},"features":[{"type":"Feature","geometry":{"type":"Point","coordinates":[2.0,1.0]},"properties":{"links":[{"href":"w","text":"x"}]}},)"
        R"({"type":"Feature","geometry":{"type":"MultiLineString","coordinates":[[[2.0,1.0],[2.0,1.0]]]},"properties":{"coordinateProperties":{"course":[[9.5,null]],"speed":[[1.0,null]]}}}]})" "\n", "GPX 1.0");
    Check(Reported(old, "gpx_version") == "1.0", "GPX version");
    const auto shapes = Run("geojson", "gpx", Collection(Feature(R"({"type":"Polygon","coordinates":[[[0,0],[9,0],[9,9],[0,0]]]})") + "," + Feature(R"({"type":"MultiPoint","coordinates":[[1,2],[3,4]]})") + "," + Feature("null")));
    Check(shapes && Reported(shapes, "polygons_as_tracks") == "1" && Reported(shapes, "multipoints_as_waypoints") == "1" && Reported(shapes, "features_without_geometry_dropped") == "1", "GPX writer report");
    Rejected("gpx", "<kml/>", "not_gpx");
    Rejected("gpx", "<gpx version=\"2.0\"/>", "unsupported_version");
    Rejected("gpx", Gpx("<wpt lat=\"1\"/>"), "invalid_coordinates");
    Rejected("gpx", Gpx("<wpt lat=\"1\" lon=\"x\"/>"), "invalid_coordinates");
}
void Flattened() {
    const auto points = Collection(Feature(R"({"type":"Point","coordinates":[1,2]})", R"({"name":"a","lat":"x","o":{"b":1}})") + "," + Feature(R"({"type":"Point","coordinates":[3,4,5]})", R"({"ele":5})"));
    geo::DecodeOptions options;
    options.flattenPoints = true;
    auto rows = geo::DecodeGeoJson(Bytes(points), {}, options);
    Check(rows && rows.value.kind == models::ValueKind::array && rows.value.array.size() == 2, "rows");
    const auto& first = rows.value.array[0].object;
    Check(first.size() == 6 && first[0].name == "lat" && first[1].name == "lon" && first[2].name == "ele" && first[2].value.kind == models::ValueKind::null
        && first[4].name == "property_lat" && first[5].value.text == "{\"b\":1}", "flat row");
    Check(rows.value.array[1].object.size() == 3, "repeated elevation");
    Equal(Convert("geojson", "geojson", points, {{"flatten_points", "true"}}),
        Collection(Feature(R"({"type":"Point","coordinates":[1.0,2.0]})", R"({"name":"a","property_lat":"x","o":"{\"b\":1}"})") + "," + Feature(R"({"type":"Point","coordinates":[3.0,4.0,5.0]})", "{}")) + "\n", "rows to points");
    const auto track = Gpx("<trk><name>T</name><trkseg><trkpt lat=\"1\" lon=\"2\"><time>2020-01-01T00:00:00Z</time><name>q</name></trkpt><trkpt lat=\"1\" lon=\"3\"/></trkseg></trk>");
    rows = geo::DecodeGpx(Bytes(track), {}, options);
    Check(rows && rows.value.array.size() == 2 && rows.value.array[0].object.size() == 7 && rows.value.array[0].object[5].name == "time" && rows.value.array[0].object[6].name == "point_name", "track rows");
    // Table-like rows: text cells and other column names.
    auto row = models::Value::Object();
    row.object = {{"Latitude", models::Value::Text(" 4.5 ")}, {"LNG", models::Value::Integer(7)}, {"altitude", models::Value::Text("")}, {"city", models::Value::Text("X")}};
    auto table = models::Value::Array();
    table.array.push_back(row);
    Equal(Text(geo::EncodeGeoJson(table).bytes), Collection(Feature(R"({"type":"Point","coordinates":[7.0,4.5]})", R"({"city":"X"})")) + "\n", "table rows");
    row.object[0].value = models::Value::Null();
    table.array.push_back(row);
    Check(geo::EncodeKml(table).failure->code == "not_geographic", "row without latitude accepted");
    table.array = {models::Value::Integer(1)};
    Check(geo::EncodeGpx(table).failure->code == "not_geographic", "array of numbers accepted");
    Check(geo::EncodeGpx(models::Value::Text("x")).failure->code == "not_geojson", "text accepted");
}
void XmlRejections() {
    for (const auto* format : {"kml", "gpx"}) {
        const std::string open = std::string("<") + format + ">", close = std::string("</") + format + ">";
        Rejected(format, "<!DOCTYPE x [<!ENTITY a \"b\">]>" + open + close, "doctype_forbidden");
        Rejected(format, open + "&nbsp;" + close, "invalid_xml");
        for (const auto* bad : {"<a></b>", "<a b=1/>", "<a b='1' b='2'/>", "<a b='<'/>", "&#0;", "&#xD800;", "& ", "]]>", "<!-- a -- b -->", "<1/>", "<a b='1'c='2'/>", "<?xml version='1.0'?>", "<!x>"})
            Rejected(format, open + bad + close, "invalid_xml");
        Rejected(format, open + close + "x", "invalid_xml");
        Rejected(format, open + close + open + close, "invalid_xml");
        Rejected(format, open + "\x01" + close, "invalid_text");
        Rejected(format, open + "\xEF\xBF\xBF" + close, "invalid_text");
        Rejected(format, open + "\xFF" + close, "invalid_text");
        Rejected(format, "<?xml version='1.0' encoding='Shift_JIS'?>" + open + close, "unsupported_encoding");
        Rejected(format, "<?xml version='1.1'?>" + open + close, "unsupported_xml_version");
        std::string deep = open;
        for (int i = 0; i < 300; ++i) deep += "<a>";
        Rejected(format, deep, "limit_exceeded");
        std::string many = open + "<a";
        for (int i = 0; i < 300; ++i) many += " a" + std::to_string(i) + "=''";
        Rejected(format, many + "/>" + close, "limit_exceeded");
    }
}
std::vector<std::pair<std::string, std::string>> Corpus() {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& sample : Formats().samples()) out.emplace_back(sample.format, Text(sample.bytes));
    out.emplace_back("kml", Kml("<Folder><name>F</name><Placemark><gx:MultiTrack><gx:Track><when>2020</when><when/><gx:coord>1 2 3</gx:coord><gx:coord>4 5</gx:coord></gx:Track></gx:MultiTrack>"
        "<ExtendedData xmlns:z='urn:z'><z:a q='1'>&#x41;</z:a><![CDATA[x]]></ExtendedData></Placemark></Folder>"));
    out.emplace_back("kml", Kml("<Schema id='s'><gx:SimpleArrayField name='hr' type='int'/></Schema><Placemark><gx:Track><when>2020</when><when>2021</when><gx:coord>1 2</gx:coord><gx:coord>3 4</gx:coord>"
        "<ExtendedData><SchemaData schemaUrl='#s'><gx:SimpleArrayData name='hr'><gx:value>80</gx:value><gx:value/></gx:SimpleArrayData></SchemaData></ExtendedData></gx:Track></Placemark>"
        "<Placemark><Polygon><outerBoundaryIs><LinearRing><coordinates>0,0,1,2 4,0 4,4</coordinates></LinearRing></outerBoundaryIs><innerBoundaryIs><LinearRing><coordinates>1,1 2,1 2,2 1,1</coordinates></LinearRing>"
        "</innerBoundaryIs></Polygon></Placemark>"));
    out.emplace_back("gpx", Gpx("<metadata><bounds minlat='1' minlon='1' maxlat='2' maxlon='2'/></metadata><rte><rtept lat='1' lon='1'/></rte><trk><trkseg><trkpt lat='1' lon='2'><extensions><a>1</a></extensions></trkpt>"
        "<trkpt lat='1' lon='3'><link href='x'><text>y</text></link></trkpt></trkseg><trkseg><trkpt lat='1' lon='2'/><trkpt lat='1' lon='2'/></trkseg></trk>"));
    return out;
}
void Sweeps() {
    const auto exercise = [](const std::string& format, const std::string& source) {
        for (const auto* target : {"geojson", "kml", "gpx"}) {
            const auto result = Run(format, target, source);
            Check(bool(result) != result.failure.has_value() && (result ? !result.bytes.empty() : result.bytes.empty() && !result.failure->code.empty()), "partial result");
            if (!result) Check(result.failure->code != "internal_failure", "untyped failure");
            // Whatever is written must be accepted again by the matching reader.
            if (result) Check(bool(Run(target, "geojson", Text(result.bytes))), std::string("own output rejected: ") + target + "\n" + source + "\n" + Text(result.bytes));
        }
        (void)Run(format, "geojson", source, {{"flatten_points", "true"}});
    };
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto random = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return seed;
    };
    static constexpr std::string_view tokens[] = {"<", ">", "\"", "[", "]", "{", "}", ",", ":", "&", "/", "-", "1e308", "null", "[]", "{}", "<a>", "</a>", "\\u", "0", " ", "]]>", "<![CDATA[", "\xFF", "999"};
    for (const auto& [format, source] : Corpus()) {
        const auto last = source.find_last_not_of(" \n");
        for (std::size_t cut = 0; cut <= last; ++cut) {
            const auto result = Run(format, "geojson", std::string_view(source).substr(0, cut));
            Check(!result && result.bytes.empty(), "truncated input accepted");
        }
        for (int round = 0; round < 3000; ++round) {
            auto changed = source;
            for (auto edits = 1 + random() % 3; edits > 0; --edits) {
                const auto at = random() % changed.size();
                switch (random() % 4) {
                    case 0: changed[at] = static_cast<char>(random() & 0xFF); break;
                    case 1: changed.erase(at, 1 + random() % 8); break;
                    case 2: changed.insert(at, tokens[random() % std::size(tokens)]); break;
                    default: changed.insert(at, changed.substr(random() % changed.size(), random() % 40)); break;
                }
                if (changed.empty()) changed = " ";
            }
            exercise(format, changed);
        }
    }
}
void LimitsAndDeterminism() {
    for (const auto& [format, source] : Corpus()) {
        for (const auto* target : {"geojson", "kml", "gpx"}) {
            const auto result = Run(format, target, source);
            Check(result && Run(format, target, source).bytes == result.bytes, "not deterministic");
            registry::Limits limits;
            limits.maximumOutputBytes = result.bytes.size();
            Check(bool(Run(format, target, source, {}, limits)), "exact output limit refused");
            --limits.maximumOutputBytes;
            Check(Run(format, target, source, {}, limits).failure->code == "output_limit", "output limit ignored");
            limits = {};
            limits.maximumSourceBytes = source.size();
            Check(bool(Run(format, target, source, {}, limits)), "exact source limit refused");
            --limits.maximumSourceBytes;
            Check(Run(format, target, source, {}, limits).failure->code == "source_limit", "source limit ignored");
            // The smallest item and model budgets that work are found by bisection; one less fails with a type.
            for (const bool items : {true, false}) {
                std::uint64_t low = 0, high = items ? 100'000 : 64 * 1024 * 1024;
                const auto run = [&](std::uint64_t value) {
                    registry::Limits l;
                    (items ? l.maximumItems : l.maximumModelBytes) = value;
                    return Run(format, target, source, {}, l);
                };
                while (high - low > 1) {
                    const auto middle = low + (high - low) / 2;
                    (run(middle) ? high : low) = middle;
                }
                Check(low > 0 && run(low).failure->code == "limit_exceeded" && bool(run(high)), "model limit boundary");
            }
        }
    }
    // Copying a large property into every row is refused rather than expanded.
    std::string line = "[0,0]";
    for (int i = 0; i < 20000; ++i) line += ",[0,1]";
    const auto bomb = Collection(Feature(R"({"type":"LineString","coordinates":[)" + line + "]}", "{\"t\":\"" + std::string(1'000'000, 'x') + "\"}"));
    Check(Run("geojson", "geojson", bomb, {{"flatten_points", "true"}}).failure->code == "limit_exceeded", "row expansion not bounded");
    Check(bool(Run("geojson", "gpx", bomb)), "large line refused");
}
// Defects found by the independent review.
void Review() {
    // Renamed per-point values never share a column.
    const auto clash = Convert("gpx", "geojson", Gpx(R"(<trk><trkseg><trkpt lat="1" lon="2"><extensions><times>a</times><point_times>b</point_times></extensions></trkpt>)"
        R"(<trkpt lat="1" lon="3"><extensions><times>c</times><point_times>d</point_times></extensions></trkpt></trkseg></trk>)"));
    Check(clash.find(R"("coordinateProperties":{"point_times":[["a","c"]],"point_point_times":[["b","d"]]})") != std::string::npos, "column clash: " + clash);
    // An undeclared root prefix is tolerated, not read as an empty file.
    const auto undeclared = Convert("gpx", "geojson", R"(<x:gpx version="1.1"><x:wpt lat="1" lon="2"><x:name>n</x:name></x:wpt></x:gpx>)");
    Check(undeclared.find(R"("coordinates":[2.0,1.0])") != std::string::npos && undeclared.find(R"("name":"n")") != std::string::npos, "undeclared prefix: " + undeclared);
    // Everything flatten_points leaves out is counted.
    const auto flat = Run("geojson", "geojson", R"({"type":"FeatureCollection","bbox":[0,0,1,1],"title":"t","features":[{"type":"Feature","extra":1,"bbox":[0,0,1,1],)"
        R"("geometry":{"type":"Point","coordinates":[1,2,3,4,5],"note":1,"bbox":[0,0,1,1]},"properties":null}]})", {{"flatten_points", "true"}});
    for (const auto& [name, count] : {std::pair{"bboxes_dropped", "3"}, {"collection_members_dropped", "1"}, {"feature_members_dropped", "1"},
             {"geometry_members_dropped", "1"}, {"position_elements_dropped", "2"}})
        Check(flat && Reported(flat, name) == count, std::string("flatten report ") + name);
    // A writer reports what it did to rows from another reader.
    auto row = models::Value::Object();
    row.object.push_back({"lat", models::Value::Real(95)});
    row.object.push_back({"lon", models::Value::Real(2)});
    row.object.push_back({"tags", models::Value::Array()});
    auto rows = models::Value::Array();
    rows.array.push_back(std::move(row));
    const auto encoded = geo::EncodeGeoJson(rows);
    const auto counted = [&](std::string_view name) {
        for (const auto& [key, value] : encoded.report)
            if (key == name) return value == "1";
        return false;
    };
    Check(encoded && counted("nested_values_as_json") && counted("rows_as_points") && counted("positions_out_of_range"), "row report");
    // JSON stored in an extension stays within the model's nesting limit.
    const auto nested = [](std::size_t depth) {
        return Gpx(R"(<wpt lat="1" lon="2"><extensions><p:property xmlns:p="urn:arken:convert:properties:1" name="a" type="json">)" + std::string(depth, '[')
            + std::string(depth, ']') + "</p:property></extensions></wpt>");
    };
    Check(bool(Run("gpx", "geojson", nested(240))), "nested JSON property refused");
    Check(!geo::DecodeGpx(Bytes(nested(255))), "nested JSON property exceeds the model depth");
    // A Model without the optional Location has no geometry; an unusable Location is still refused.
    const auto model = Run("kml", "geojson", Kml("<Placemark><Model/></Placemark><Placemark><Point><coordinates>1,2</coordinates></Point></Placemark>"));
    Check(model && Reported(model, "features") == "2" && Reported(model, "empty_geometries") == "1", "model without a location");
    Rejected("kml", Kml("<Placemark><Model><Location><longitude>1</longitude></Location></Model></Placemark>"), "invalid_coordinates");
    // A long folder name is not copied for every container below it (this took minutes).
    std::string folders = "<Folder><name>" + std::string(8'000'000, 'f') + "</name>";
    for (int i = 0; i < 400'000; ++i) folders += "<Folder/>";
    Check(bool(Run("kml", "geojson", Kml(folders + "</Folder>"))), "many folders refused");
    // Distinct array names over many tracks are limited while they are collected.
    std::string tracks = "<Placemark><MultiGeometry>";
    for (int i = 0; i < 40'000; ++i)
        tracks += "<gx:Track><gx:coord>1 2</gx:coord><gx:coord>1 3</gx:coord><ExtendedData><SchemaData><gx:SimpleArrayData name=\"n" + std::to_string(i)
            + "\"><gx:value/><gx:value/></gx:SimpleArrayData></SchemaData></ExtendedData></gx:Track>";
    Check(Run("kml", "geojson", Kml(tracks + "</MultiGeometry></Placemark>")).failure->code == "limit_exceeded", "track names not limited");
}
void Registry() {
    for (const auto* id : {"geojson", "kml", "gpx"}) {
        const auto* info = Formats().format(id);
        Check(info && info->family == "geo" && Formats().formatForFileName(std::string("A.") + id) == info, "format lookup");
        for (const auto* to : {"geojson", "kml", "gpx"}) Check(Formats().canConvert(id, to), "route missing");
        for (const auto& sample : Formats().samples()) Check(info->sniff(sample.bytes) == (sample.format == id), "sniffing");
    }
    const auto point = R"({"type":"Point","coordinates":[1,2]})";
    Check(Run("geojson", "geojson", point, {{"quality", "1"}}).failure->code == "invalid_options", "unknown option");
    Check(Run("geojson", "geojson", point, {{"pretty", "yes"}}).failure->code == "invalid_options", "malformed option");
    Check(Run("geojson", "geojson", point, {{"flatten_points", "1"}}).failure->code == "invalid_options", "malformed flatten_points");
    Check(Run("geojson", "gpx", point, {{"lines_as", "x"}}).failure->code == "invalid_options", "malformed lines_as");
}
// Qualification helper for tests/oracle.py: --convert FROM TO INPUT OUTPUT [name=value...]
int File(int argc, char** argv) {
    std::string source;
    if (auto* in = std::fopen(argv[4], "rb")) {
        char buffer[65536];
        for (std::size_t n = 0; (n = std::fread(buffer, 1, sizeof buffer, in)) > 0;) source.append(buffer, n);
        std::fclose(in);
    }
    registry::Options options;
    for (int i = 6; i < argc; ++i)
        if (const char* equals = std::strchr(argv[i], '=')) options.set(std::string(argv[i], static_cast<std::size_t>(equals - argv[i])), equals + 1);
    const auto result = Formats().convert(argv[2], argv[3], Bytes(source), options);
    if (!result) {
        std::printf("%s: %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 2;
    }
    for (const auto& [name, value] : result.report) std::printf("%s=%s\n", name.c_str(), value.c_str());
    auto* out = std::fopen(argv[5], "wb");
    if (!out) return 1;
    const bool written = std::fwrite(result.bytes.data(), 1, result.bytes.size(), out) == result.bytes.size();
    return std::fclose(out) == 0 && written ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(geo::revision).c_str());
            return 0;
        }
    if (argc >= 6 && !std::strcmp(argv[1], "--convert")) return File(argc, argv);
    try {
        GeoJsonExact();
        GeoJsonRejections();
        KmlExact();
        KmlMore();
        GpxExact();
        Flattened();
        XmlRejections();
        Review();
        Registry();
        LimitsAndDeterminism();
        Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Geographic format checks passed: %u\n", checks);
    return 0;
}
