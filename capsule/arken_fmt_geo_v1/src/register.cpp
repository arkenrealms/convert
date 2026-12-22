#include "arken_fmt_geo_v1/geo.hpp"
#include <algorithm>

namespace {
namespace geo = arken::fmt::geo;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;

// The start of the file as text, without a byte-order mark; UTF-16 is reduced to its low bytes.
std::string Head(registry::Bytes bytes) {
    std::string head;
    for (const auto b : bytes.first(std::min<std::size_t>(bytes.size(), 8192)))
        if (b != std::byte{0} && b != std::byte{0xEF} && b != std::byte{0xBB} && b != std::byte{0xBF} && b != std::byte{0xFE} && b != std::byte{0xFF})
            head.push_back(static_cast<char>(b));
    head.erase(0, std::min(head.find_first_not_of(" \t\r\n"), head.size()));
    return head;
}
bool Holds(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }
bool SniffXml(registry::Bytes bytes, std::string_view tag) {
    const auto head = Head(bytes);
    return head.starts_with('<') && Holds(head, tag);
}
bool SniffGeoJson(registry::Bytes bytes) {
    const auto head = Head(bytes);
    return head.starts_with('{') && Holds(head, "\"type\"")
        && (Holds(head, "\"FeatureCollection\"") || Holds(head, "\"Feature\"") || Holds(head, "\"coordinates\"") || Holds(head, "\"GeometryCollection\""));
}

using DecodeFunction = geo::DecodeResult (*)(registry::Bytes, const registry::Limits&, const geo::DecodeOptions&) noexcept;
using EncodeFunction = geo::EncodeResult (*)(const models::Value&, const registry::Limits&, const geo::EncodeOptions&) noexcept;

void AddDecoder(registry::Registry& target, std::string format, DecodeFunction decode, std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.options = {{"flatten_points", "boolean", "false",
        "Produce an array of flat rows, one per position (lat, lon, ele and the properties), instead of a FeatureCollection."}};
    decoder.notes = std::move(notes);
    decoder.run = [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        geo::DecodeOptions selected;
        if (!options.boolean("flatten_points", selected.flattenPoints))
            return registry::DecodeFailure("invalid_options", "flatten_points must be true or false.");
        auto decoded = decode(source, limits, selected);
        if (!decoded) return registry::DecodeFailure(decoded.failure->code, decoded.failure->message);
        registry::Decoded result;
        result.report = std::move(decoded.report);
        result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
        return result;
    };
    target.addDecoder(std::move(decoder));
}
void AddEncoder(registry::Registry& target, std::string format, EncodeFunction encode, std::vector<registry::OptionSpec> specs, std::string notes, bool lossy) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::data);
    encoder.options = std::move(specs);
    encoder.notes = std::move(notes);
    encoder.lossy = lossy;
    encoder.run = [encode](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        geo::EncodeOptions selected;
        if (!options.boolean("pretty", selected.pretty)) return registry::EncodeFailure("invalid_options", "pretty must be true or false.");
        std::string lines = "trk";
        if (!options.choice("lines_as", {"trk", "rte"}, lines)) return registry::EncodeFailure("invalid_options", "lines_as must be trk or rte.");
        selected.linesAsRoutes = lines == "rte";
        auto encoded = encode(registry::ModelAs<models::Value>(model), limits, selected);
        if (!encoded) return registry::EncodeFailure(encoded.failure->code, encoded.failure->message);
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = std::move(encoded.report);
        return result;
    };
    target.addEncoder(std::move(encoder));
}
void AddFormat(registry::Registry& target, std::string id, std::string name, std::string mediaType, std::function<bool(registry::Bytes)> sniff) {
    registry::FormatInfo info;
    info.extensions = {id};
    info.id = std::move(id);
    info.name = std::move(name);
    info.family = "geo";
    info.mediaType = std::move(mediaType);
    info.sniff = std::move(sniff);
    target.addFormat(std::move(info));
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
} // namespace

void arken_fmt_geo_register(registry::Registry& target) {
    AddFormat(target, "geojson", "GeoJSON", "application/geo+json", SniffGeoJson);
    AddFormat(target, "kml", "Keyhole Markup Language (KML)", "application/vnd.google-earth.kml+xml",
        [](registry::Bytes bytes) { return SniffXml(bytes, "<kml") || SniffXml(bytes, "<kml:kml"); });
    AddFormat(target, "gpx", "GPS Exchange Format (GPX)", "application/gpx+xml", [](registry::Bytes bytes) { return SniffXml(bytes, "<gpx"); });

    AddDecoder(target, "geojson", geo::DecodeGeoJson,
        "RFC 7946, validated: geometry types, positions, closed rings, bbox and required members. A bare Feature or geometry is wrapped in a "
        "FeatureCollection. Foreign members are kept. TopoJSON, newline-delimited GeoJSON and text sequences are rejected.");
    AddDecoder(target, "kml", geo::DecodeKml,
        "KML 2.x placemarks: Point, LineString, LinearRing, Polygon with holes, MultiGeometry, Model location and gx:Track/MultiTrack. Name, "
        "description, times and ExtendedData become properties; folders are flattened into a folder property. Styles, views, overlays and network "
        "links are dropped and counted; no link is followed. KMZ, DTDs and entities are rejected.");
    AddDecoder(target, "gpx", geo::DecodeGpx,
        "GPX 1.0 and 1.1: wpt to Point, rte to LineString, trk to MultiLineString. Elevation is the third coordinate; values along a line (time, "
        "heart rate, ...) are arrays in the property coordinateProperties. DTDs and entities are rejected.");

    AddEncoder(target, "geojson", geo::EncodeGeoJson, {{"pretty", "boolean", "false", "Indent the JSON."}},
        "Writes a GeoJSON FeatureCollection. The data must be GeoJSON, or an array of flat objects with lat and lon members.", false);
    AddEncoder(target, "kml", geo::EncodeKml, {},
        "KML 2.2. Properties without a KML element become ExtendedData text; lines with times become gx:Track. WGS 84 only. Data must be GeoJSON, or an "
        "array of flat objects with lat and lon members.", true);
    AddEncoder(target, "gpx", geo::EncodeGpx, {{"lines_as", "choice:trk|rte", "trk", "Write a LineString as a track or as a route."}},
        "GPX 1.1. Points become wpt, lines trk; polygon rings are written as track segments. Properties without a GPX element are kept in "
        "extensions. WGS 84 only. Data must be GeoJSON, or an array of flat objects with lat and lon members.", true);

    AddSample(target, "geojson", "point-and-polygon",
        R"({"type":"FeatureCollection","features":[{"type":"Feature","id":"a1","geometry":{"type":"Point","coordinates":[-122.5,37.25,12.5]},"properties":{"name":"Caf\u00e9","count":3,"open":true}},)"
        R"({"type":"Feature","geometry":{"type":"Polygon","coordinates":[[[0,0],[10,0],[10,10],[0,10],[0,0]],[[2,2],[2,4],[4,4],[4,2],[2,2]]]},"properties":null}]})");
    AddSample(target, "geojson", "bare-geometry", R"({"type":"LineString","coordinates":[[8.5,47.25],[8.75,47.5]]})");
    AddSample(target, "kml", "folder",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>Trip</name>"
        "<Style id=\"s\"/><Folder><name>Stops</name><Placemark id=\"p1\"><name>Pier &amp; Bay</name><styleUrl>#s</styleUrl>"
        "<ExtendedData><Data name=\"rating\"><value>5</value></Data></ExtendedData><Point><coordinates>-122.5,37.25,3</coordinates></Point></Placemark></Folder>"
        "<Placemark><name>Area</name><Polygon><outerBoundaryIs><LinearRing><coordinates>0,0 4,0 4,4 0,4 0,0</coordinates></LinearRing></outerBoundaryIs>"
        "</Polygon></Placemark></Document></kml>\n");
    AddSample(target, "gpx", "waypoint-and-track",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"arken\" xmlns=\"http://www.topografix.com/GPX/1/1\">"
        "<wpt lat=\"47.25\" lon=\"8.5\"><ele>410.5</ele><time>2026-01-31T12:00:00Z</time><name>Start</name></wpt>"
        "<trk><name>Walk</name><trkseg><trkpt lat=\"47.25\" lon=\"8.5\"><ele>410.5</ele><time>2026-01-31T12:00:00Z</time></trkpt>"
        "<trkpt lat=\"47.5\" lon=\"8.75\"><ele>415</ele><time>2026-01-31T12:10:00Z</time></trkpt></trkseg></trk></gpx>\n");
}
