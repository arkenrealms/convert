#include "arken_fmt_shapefile_v1/shapefile.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace shapefile = arken::fmt::shapefile;

shapefile::Limits Bounded(const registry::Limits& limits) {
    shapefile::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumNodes = limits.maximumItems;
    return bounded;
}
bool Read(const registry::Options& options, shapefile::Options& out) {
    std::string winding = "source", encoding = "auto";
    if (!options.choice("winding", {"source", "rfc7946"}, winding)) return false;
    if (!options.choice("encoding", {"auto", "utf-8", "windows-1252", "windows-1250", "windows-1251", "cp437", "iso-8859-1"}, encoding)) return false;
    out.winding = winding == "rfc7946" ? shapefile::Winding::rfc7946 : shapefile::Winding::source;
    using E = shapefile::Encoding;
    out.encoding = encoding == "utf-8" ? E::utf8 : encoding == "windows-1252" ? E::windows1252 : encoding == "windows-1250" ? E::windows1250
        : encoding == "windows-1251" ? E::windows1251 : encoding == "cp437" ? E::cp437 : encoding == "iso-8859-1" ? E::latin1 : E::automatic;
    if (const auto layer = options.text("layer")) out.layer = std::string(*layer);
    return true;
}
template <class Decode> auto Runner(Decode decode) {
    return [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        shapefile::Options chosen;
        if (!Read(options, chosen)) return registry::DecodeFailure("invalid_options", "An option has a value this format does not accept.");
        auto decoded = decode(source, chosen, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(decoded.failure->code, decoded.failure->message);
        registry::Decoded result;
        result.report = std::move(decoded.report);
        result.model = registry::MakeModel(registry::kind::data, std::move(decoded.collection));
        return result;
    };
}

// Written by pyshp 3.2.0 and Python's zipfile: a polygon with a hole and an island; a two-part
// PolyLineZ with measures; a zipped point layer with attributes, one shape null.
constexpr std::string_view polygonSample =
    "0000270a0000000000000000000000000000000000000000000000c2e803000005000000000000000000000000000000000000000000000000003940"
    "00000000000024400000000000000000000000000000000000000000000000000000000000000000000000010000008c050000000000000000000000"
    "000000000000000000000000000039400000000000002440030000000e00000000000000050000000a00000000000000000000000000000000000000"
    "000000000000000000000000000024400000000000002440000000000000244000000000000024400000000000000000000000000000000000000000"
    "000000000000000000000040000000000000004000000000000010400000000000000040000000000000104000000000000010400000000000000040"
    "000000000000104000000000000000400000000000000040000000000000344000000000000000000000000000003440000000000000144000000000"
    "00003940000000000000144000000000000034400000000000000000";
constexpr std::string_view lineSample =
    "0000270a0000000000000000000000000000000000000000000000a0e80300000d000000000000000000f83f00000000000004400000000000002440"
    "0000000000002640000000000000084000000000000028400000000000001c400000000000002040000000010000006a0d000000000000000000f83f"
    "00000000000004400000000000002440000000000000264002000000040000000000000002000000000000000000f83f000000000000044000000000"
    "0000104000000000000014400000000000001c4000000000000020400000000000002440000000000000264000000000000008400000000000002840"
    "00000000000008400000000000001840000000000000224000000000000028400000000000001c4000000000000020400000000000001c4000000000"
    "000020401d4a9cf4878207c81d4a9cf4878207c8";
constexpr std::string_view zipSample =
    "504b0304140000000800000021581474335d240000008c0000000a000000706c616365732e736870636050e762c00edc5e30333030c2b94c0e60cac1"
    "c3013b1f2f0019c385c32c2628660000504b030414000000080000002158f526a06b22000000740000000a000000706c616365732e736878636050e7"
    "62c00eac5e30333030c2b94c0e60cac1c3013b1f2f300262903d20b54c00504b030414000000080000002158d39563276f000000140100000a000000"
    "706c616365732e64626663ae61646462606038c8a0c9800df839faba4299ce2082074d3ec03f00ae144470a2c93b06b93a42996e20828b0955dedf1b"
    "cef401118c68fa835d5dfda04c1710c18126cfab10707849515ea9021c181a199b9842997a46a62146064626064646960a4e08350a5a9840c1000aa4"
    "00504b030414000000080000002158557f43af79000000910000000a000000706c616365732e70726a7377f577770e8e560212f1e1eec1f186961626"
    "4a3a2e8e21a1bed14a2e4842c1011eae41fe9e2ed14a08313363730b4363733d031d234b0b3d2353732323635333e3d8589d80204f5f57a009ee45a9"
    "a979e599c9194a3a067a06b13aa17e9e21407353d381e260214373135363234b2353434b4b1363a05600504b030414000000000000002158503c810e"
    "05000000050000000a000000706c616365732e6370675554462d38504b01021403140000000800000021581474335d240000008c0000000a00000000"
    "00000000000000800100000000706c616365732e736870504b0102140314000000080000002158f526a06b22000000740000000a0000000000000000"
    "00000080014c000000706c616365732e736878504b0102140314000000080000002158d39563276f000000140100000a000000000000000000000080"
    "0196000000706c616365732e646266504b0102140314000000080000002158557f43af79000000910000000a000000000000000000000080012d0100"
    "00706c616365732e70726a504b0102140314000000000000002158503c810e05000000050000000a00000000000000000000008001ce010000706c61"
    "6365732e637067504b0506000000000500050018010000fb0100000000";
std::vector<std::byte> FromHex(std::string_view hex) {
    const auto digit = [](char c) { return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); };
    std::vector<std::byte> bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) bytes.push_back(static_cast<std::byte>(digit(hex[i]) * 16 + digit(hex[i + 1])));
    return bytes;
}
} // namespace

void arken_fmt_shapefile_register(registry::Registry& target) {
    const registry::OptionSpec winding{"winding", "choice:source|rfc7946", "source",
        "Polygon ring direction: as stored (outer rings clockwise), or as RFC 7946 asks (outer rings counterclockwise, holes clockwise)."};

    registry::FormatInfo shp;
    shp.id = "shp"; shp.name = "Esri shapefile main file"; shp.family = "geo";
    shp.extensions = {"shp"}; shp.mediaType = "application/x-esri-shape";
    shp.sniff = shapefile::LooksLikeShp;
    target.addFormat(std::move(shp));
    registry::Decoder decoder;
    decoder.format = "shp"; decoder.model = std::string(registry::kind::data);
    decoder.options = {winding};
    decoder.notes = "Geometry only, as a GeoJSON FeatureCollection with empty properties: Null, Point, PolyLine, Polygon and MultiPoint with Z kept "
        "and M dropped and counted. MultiPatch is rejected. Coordinates are passed through unprojected.";
    decoder.run = Runner(shapefile::DecodeShp);
    target.addDecoder(std::move(decoder));

    registry::FormatInfo zip;
    zip.id = "shapezip"; zip.name = "Zipped Esri shapefile"; zip.family = "geo";
    zip.extensions = {"shz", "shp.zip"}; zip.mediaType = "application/zip";
    zip.sniff = shapefile::LooksLikeShapefileZip;
    target.addFormat(std::move(zip));
    registry::Decoder zipped;
    zipped.format = "shapezip"; zipped.model = std::string(registry::kind::data);
    zipped.options = {winding,
        {"layer", "text", "", "The shapefile to convert when the ZIP holds several: its base name, or its path without extension. Default: the first by name."},
        {"encoding", "choice:auto|utf-8|windows-1252|windows-1250|windows-1251|cp437|iso-8859-1", "auto",
            "Code page of the attribute text. auto reads the .cpg, then the .dbf language driver."}};
    zipped.notes = "One shapefile of the ZIP (.shp, .dbf, .shx, optional .prj and .cpg) as a GeoJSON FeatureCollection with dBASE C, N, F, L and D "
        "attributes as properties. Coordinates are passed through unprojected; the .prj is reported. Memo fields, MultiPatch and encryption are rejected.";
    zipped.run = Runner(shapefile::DecodeZip);
    target.addDecoder(std::move(zipped));

    target.addSample({"shp", "polygon-hole-island", FromHex(polygonSample)});
    target.addSample({"shp", "polylinez-measures", FromHex(lineSample)});
    target.addSample({"shapezip", "points-attributes", FromHex(zipSample)});
}
