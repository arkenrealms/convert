#include "arken_fmt_geo2_v1/geo2.hpp"
#include "samples.hpp"
#include <algorithm>
#include <cstring>

namespace {
namespace geo2 = arken::fmt::geo2;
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
bool Holds(registry::Bytes bytes, std::string_view part) { // in the ZIP directory or a local header
    const auto* text = reinterpret_cast<const char*>(bytes.data());
    return std::string_view(text, bytes.size()).find(part) != std::string_view::npos;
}
bool SniffTcx(registry::Bytes bytes) {
    const auto head = Head(bytes);
    return head.starts_with('<') && head.find("TrainingCenterDatabase") != std::string::npos;
}
bool SniffFit(registry::Bytes bytes) { return bytes.size() >= 12 && std::memcmp(bytes.data() + 8, ".FIT", 4) == 0; }
bool SniffKmz(registry::Bytes bytes) {
    return bytes.size() >= 30 && std::memcmp(bytes.data(), "PK\3\4", 4) == 0 && (Holds(bytes, ".kml") || Holds(bytes, ".KML"));
}
bool SniffTopoJson(registry::Bytes bytes) {
    const auto head = Head(bytes);
    return head.starts_with('{') && head.find("\"Topology\"") != std::string::npos;
}
bool SniffWkt(registry::Bytes bytes) {
    auto head = Head(bytes).substr(0, 256);
    for (auto& c : head)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (head.starts_with("SRID=")) return true;
    // Ordinary text may begin with "Point" as well: require what follows the type name.
    for (const std::string_view word : {"POINT", "LINESTRING", "POLYGON", "MULTIPOINT", "MULTILINESTRING", "MULTIPOLYGON", "GEOMETRYCOLLECTION", "LINEARRING"}) {
        if (!head.starts_with(word)) continue;
        auto at = head.find_first_not_of(" \t\r\n", word.size());
        while (at < head.size() && (head[at] == 'Z' || head[at] == 'M')) ++at;
        at = at < head.size() ? head.find_first_not_of(" \t\r\n", at) : std::string::npos;
        return at != std::string::npos && (head[at] == '(' || head.compare(at, 5, "EMPTY") == 0);
    }
    return false;
}

using DecodeFunction = geo2::DecodeResult (*)(registry::Bytes, const registry::Limits&, const geo2::DecodeOptions&) noexcept;
using EncodeFunction = geo2::EncodeResult (*)(const models::Value&, const registry::Limits&) noexcept;

void AddDecoder(registry::Registry& target, std::string format, DecodeFunction decode, std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.options = {{"flatten_points", "boolean", "false",
        "Produce an array of flat rows, one per position (lat, lon, ele and the properties), instead of a FeatureCollection."}};
    decoder.notes = std::move(notes);
    decoder.run = [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        geo2::DecodeOptions selected;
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
void AddEncoder(registry::Registry& target, std::string format, EncodeFunction encode, std::string notes) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::data);
    encoder.notes = std::move(notes);
    encoder.lossy = true;
    encoder.run = [encode](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        auto encoded = encode(registry::ModelAs<models::Value>(model), limits);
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
template <std::size_t N> std::string_view Text(const std::array<unsigned char, N>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), N}; }
} // namespace

void arken_fmt_geo2_register(registry::Registry& target) {
    AddFormat(target, "tcx", "Garmin Training Center XML (TCX)", "application/vnd.garmin.tcx+xml", SniffTcx);
    AddFormat(target, "fit", "Garmin FIT activity", "application/vnd.ant.fit", SniffFit);
    AddFormat(target, "kmz", "Zipped KML (KMZ)", "application/vnd.google-earth.kmz", SniffKmz);
    AddFormat(target, "topojson", "TopoJSON", "application/topo+json", SniffTopoJson);
    AddFormat(target, "wkt", "Well-Known Text geometry (WKT)", "text/plain", SniffWkt);

    AddDecoder(target, "tcx", geo2::DecodeTcx,
        "Training Center Database v2. Each activity and course becomes one LineString; altitude is the third coordinate; times, distance, heart rate (hr), "
        "cadence (cad), speed and power are arrays in the property coordinateProperties, laps a property. Course points become Points. Workouts and folders "
        "are dropped and counted. DTDs and entities are rejected.");
    AddDecoder(target, "fit", geo2::DecodeFit,
        "FIT protocol 1 and 2, checksums verified: record, lap, session, course and course point messages, normal and compressed timestamps, both byte orders. "
        "One LineString per session with the values of every record in coordinateProperties. Developer fields and other messages are dropped and counted. "
        "Files without an activity or course (settings, workouts, monitoring, weight) are rejected.");
    AddDecoder(target, "kmz", geo2::DecodeKmz,
        "The KML document of the archive (doc.kml, otherwise the first .kml), read like a .kml file. Images and other members are ignored and counted. "
        "Encrypted, split and ZIP64 archives are rejected; no link is followed.");
    AddDecoder(target, "topojson", geo2::DecodeTopoJson,
        "TopoJSON 1.0: every geometry type, shared and reversed arcs, quantised or not. Each geometry of each object becomes a feature with its id and "
        "properties; with several objects the property folder names the object.");
    AddDecoder(target, "wkt", geo2::DecodeWkt,
        "One geometry per line, the seven simple-feature types with Z and M (M is dropped and counted), EMPTY, and the EWKT prefix SRID=n;. Curves, surfaces, "
        "triangles and coordinate system descriptions are rejected.");

    AddEncoder(target, "tcx", geo2::EncodeTcx,
        "Training Center Database v2. Lines with times become activities, other lines courses with placeholder times, points course points. Lap totals that the "
        "data lacks are computed. Other properties are dropped and counted. WGS 84 only.");
    AddEncoder(target, "wkt", geo2::EncodeWkt, "One geometry per line, with Z when any position has an elevation. Properties and ids are dropped and counted.");

    AddSample(target, "tcx", "activity",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<TrainingCenterDatabase xmlns=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2\"><Activities>"
        "<Activity Sport=\"Biking\"><Id>2026-01-31T12:00:00Z</Id><Lap StartTime=\"2026-01-31T12:00:00Z\"><TotalTimeSeconds>600</TotalTimeSeconds>"
        "<DistanceMeters>1500.5</DistanceMeters><Calories>40</Calories><Intensity>Active</Intensity><TriggerMethod>Manual</TriggerMethod><Track>"
        "<Trackpoint><Time>2026-01-31T12:00:00Z</Time><Position><LatitudeDegrees>47.25</LatitudeDegrees><LongitudeDegrees>8.5</LongitudeDegrees></Position>"
        "<AltitudeMeters>410.5</AltitudeMeters><DistanceMeters>0</DistanceMeters><HeartRateBpm><Value>98</Value></HeartRateBpm><Cadence>80</Cadence></Trackpoint>"
        "<Trackpoint><Time>2026-01-31T12:10:00Z</Time><Position><LatitudeDegrees>47.5</LatitudeDegrees><LongitudeDegrees>8.75</LongitudeDegrees></Position>"
        "<AltitudeMeters>415</AltitudeMeters><DistanceMeters>1500.5</DistanceMeters><HeartRateBpm><Value>141</Value></HeartRateBpm></Trackpoint>"
        "</Track></Lap></Activity></Activities></TrainingCenterDatabase>\n");
    AddSample(target, "fit", "activity", Text(geo2::detail::fitSample));
    AddSample(target, "kmz", "two-placemarks", Text(geo2::detail::kmzSample));
    AddSample(target, "topojson", "shared-arcs",
        R"({"type":"Topology","transform":{"scale":[0.5,0.25],"translate":[100,0]},"objects":{"example":{"type":"GeometryCollection","geometries":[)"
        R"({"type":"Point","id":"a","properties":{"name":"Dinagat"},"coordinates":[4,2]},{"type":"Polygon","id":2,"arcs":[[0,1]]},{"type":"Polygon","arcs":[[-2,2]]}]}},)"
        R"("arcs":[[[4,4],[-4,0],[0,-4],[4,0]],[[4,0],[0,4]],[[4,0],[4,0],[0,4],[-4,0]]]})");
    AddSample(target, "wkt", "geometries",
        "POINT Z (8.5 47.25 410)\nLINESTRING (8.5 47.25, 8.75 47.5)\nGEOMETRYCOLLECTION (POLYGON ((0 0, 4 0, 4 4, 0 0)), MULTIPOINT ((1 2), (3 4)))\n");
}
