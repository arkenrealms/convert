#include "detail.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>

namespace arken::fmt::shapefile {
namespace {
using namespace detail;
constexpr std::string_view members[] = {"shp", "dbf", "shx", "prj", "cpg"};
constexpr std::size_t maximumListedLayers = 100, maximumWktBytes = 4096;

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
std::string RealText(double value) {
    char buffer[32];
    const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, end.ptr);
}
void Count(registry::Report& report, const char* name, std::uint64_t value) {
    if (value) report.push_back({name, std::to_string(value)});
}

struct Layer {
    const ZipEntry* files[std::size(members)] = {};
    bool repeated[std::size(members)] = {};
    std::string stem; // path without extension
    [[nodiscard]] std::string_view base() const {
        const auto slash = stem.rfind('/');
        return slash == std::string::npos ? std::string_view(stem) : std::string_view(stem).substr(slash + 1);
    }
};
// Shapefiles in the archive by lowercased path without extension, in name order.
std::vector<Layer> Layers(const Zip& zip, std::uint64_t& otherFiles) {
    std::map<std::string, Layer, std::less<>> byStem;
    std::uint64_t files = 0;
    for (const auto& entry : zip.entries()) {
        const auto& name = entry.name;
        if (name.empty() || name.back() == '/') continue;
        ++files;
        const auto slash = name.rfind('/');
        const auto baseAt = slash == std::string::npos ? 0 : slash + 1;
        const auto dot = name.rfind('.');
        // macOS stores resource forks as "__MACOSX/.../._name.shp".
        if (dot == std::string::npos || dot <= baseAt || name.compare(baseAt, 2, "._") == 0) continue;
        const auto extension = Lower(std::string_view(name).substr(dot + 1));
        const auto* member = std::find(std::begin(members), std::end(members), extension);
        if (member == std::end(members)) continue;
        const auto which = static_cast<std::size_t>(member - std::begin(members));
        auto& layer = byStem[Lower(std::string_view(name).substr(0, dot))];
        if (layer.files[which]) layer.repeated[which] = true;
        layer.files[which] = &entry;
        if (which == 0 || layer.stem.empty()) layer.stem = name.substr(0, dot);
    }
    std::vector<Layer> layers;
    for (auto& [key, layer] : byStem) {
        if (!layer.files[0]) continue;
        for (const auto* file : layer.files) files -= file ? 1 : 0;
        for (const bool repeated : layer.repeated) files -= repeated ? 1 : 0;
        layers.push_back(std::move(layer));
    }
    otherFiles = files;
    return layers;
}
const Layer& Choose(const std::vector<Layer>& layers, const std::string& wanted) {
    if (layers.empty()) Fail("no_shapefile", "The ZIP archive holds no shapefile (.shp).");
    if (wanted.empty()) return layers.front();
    // The exact spelling first, then without regard to ASCII case; a path, then a base name.
    for (const bool fold : {false, true}) {
        const auto same = [&](std::string_view a) { return fold ? Lower(a) == Lower(wanted) : a == wanted; };
        for (const auto& layer : layers)
            if (same(layer.stem)) return layer;
        const Layer* found = nullptr;
        for (const auto& layer : layers) {
            if (!same(layer.base())) continue;
            if (found) Fail("ambiguous_layer", "Several shapefiles in the ZIP archive have this base name; give the layer option the path without extension.");
            found = &layer;
        }
        if (found) return *found;
    }
    Fail("layer_not_found", "The ZIP archive holds no shapefile with the name given by the layer option.");
}

// The coordinate reference system's WKT: reported, never applied.
void DescribeProjection(std::span<const std::byte> bytes, registry::Report& report) {
    auto raw = Text(bytes);
    if (raw.starts_with("\xef\xbb\xbf")) raw.remove_prefix(3);
    while (!raw.empty() && (static_cast<std::uint8_t>(raw.back()) <= ' ')) raw.remove_suffix(1);
    while (!raw.empty() && (static_cast<std::uint8_t>(raw.front()) <= ' ')) raw.remove_prefix(1);
    if (raw.empty()) {
        report.push_back({"crs_wgs84", "false"});
        report.push_back({"warning", "The .prj is empty: the coordinate system is unknown and coordinates are passed through unchanged."});
        return;
    }
    const auto quoted = [&](std::string_view text) {
        const auto open = text.find('"');
        if (open == std::string_view::npos) return std::string_view{};
        const auto close = text.find('"', open + 1);
        return close == std::string_view::npos ? std::string_view{} : text.substr(open + 1, close - open - 1);
    };
    const auto key = [](std::string_view text) {
        std::string out;
        for (const char c : text.substr(0, 256))
            if (const char l = Lower(c); (l >= 'a' && l <= 'z') || (l >= '0' && l <= '9')) out += l;
        return out;
    };
    const auto root = key(raw.substr(0, std::min(raw.find('['), std::size_t{64})));
    const bool geographic = root == "geogcs" || root == "geogcrs" || root == "geodcrs" || root == "geographiccrs" || root == "geodeticcrs";
    std::string datum;
    const auto folded = Lower(raw.substr(0, 65536));
    for (const std::string_view word : {"datum[", "ensemble["})
        if (const auto at = folded.find(word); at != std::string::npos && datum.empty()) datum = key(quoted(raw.substr(at)));
    if (datum.starts_with("d")) datum.erase(0, 1); // Esri's "D_" prefix
    const bool wgs84 = geographic && (datum.starts_with("wgs1984") || datum.starts_with("wgs84") || datum.starts_with("worldgeodeticsystem1984"));

    TextStats ignored;
    const auto decoded = [&](std::string_view text) {
        return DecodeText(text, ValidUtf8(text) ? Encoding::utf8 : Encoding::windows1252, false, ignored);
    };
    if (const auto name = quoted(raw); !name.empty() && name.size() <= 256) report.push_back({"crs_name", decoded(name)});
    if (raw.size() <= maximumWktBytes) report.push_back({"crs_wkt", decoded(raw)});
    else report.push_back({"crs_wkt_omitted_bytes", std::to_string(raw.size())});
    report.push_back({"crs_wgs84", wgs84 ? "true" : "false"});
    if (!wgs84)
        report.push_back({"warning", "The .prj does not name WGS 84 longitude and latitude: coordinates are passed through unprojected, so the output is not standard GeoJSON."});
}

void Assemble(DecodeResult& result, Bytes shp, const MainFile& file, const Dbf* table, const Options& options, Budget& budget, GeometryStats& geometry) {
    DbfStats attributes;
    const std::uint64_t shapes = file.records.size(), rows = table ? table->rows() : 0, features = std::max(shapes, rows);
    if (features > budget.remainingNodes() / 4) Fail("item_limit", "The shapefile holds more records than this conversion admits.");
    budget.nodes(3 + 4 * features);
    Value list = Value::Array();
    list.array.reserve(static_cast<std::size_t>(features));
    for (std::uint64_t i = 0; i < features; ++i) {
        Value feature = Value::Object();
        feature.object.reserve(3);
        feature.object.push_back({"type", Value::Text("Feature")});
        feature.object.push_back({"geometry", i < shapes ? ReadGeometry(shp, file.records[static_cast<std::size_t>(i)], file.shapeType, options.winding, budget, geometry) : Value::Null()});
        feature.object.push_back({"properties", !table ? Value::Object() : i < rows ? table->row(i, budget, attributes) : Value::Null()});
        list.array.push_back(std::move(feature));
    }
    result.collection = Value::Object();
    result.collection.object.reserve(2);
    result.collection.object.push_back({"type", Value::Text("FeatureCollection")});
    result.collection.object.push_back({"features", std::move(list)});

    auto& report = result.report;
    report.push_back({"shape_type", std::string(ShapeTypeName(file.shapeType))});
    report.push_back({"features", std::to_string(features)});
    report.push_back({"positions", std::to_string(geometry.positions)});
    report.push_back({"z", geometry.hasZ ? "true" : "false"});
    if (shapes && std::all_of(std::begin(file.box), std::end(file.box), [](double v) { return std::isfinite(v); }))
        report.push_back({"bounding_box", RealText(file.box[0]) + "," + RealText(file.box[1]) + "," + RealText(file.box[2]) + "," + RealText(file.box[3])});
    Count(report, "null_geometries", geometry.nullGeometries);
    Count(report, "empty_geometries", geometry.emptyGeometries);
    Count(report, "measures_dropped", geometry.measures);
    Count(report, "empty_measures_dropped", geometry.measuresNoData);
    Count(report, "z_dropped_not_finite", geometry.zDropped);
    Count(report, "empty_parts_dropped", geometry.emptyParts);
    Count(report, "one_point_lines", geometry.shortLines);
    Count(report, "holes", geometry.holes);
    Count(report, "holes_outside_outer_rings", geometry.orphanHoles);
    Count(report, "polygons_without_outer_ring", geometry.withoutOuterRing);
    Count(report, "polygons_wound_backwards", geometry.reversedWinding);
    Count(report, "rings_closed", geometry.ringsClosed);
    Count(report, "degenerate_rings", geometry.degenerateRings);
    Count(report, "rings_reversed", geometry.ringsReversed);
    Count(report, "records_of_other_type", geometry.otherTypes);
    Count(report, "records_with_unused_bytes", geometry.paddedRecords);
    Count(report, "trailing_bytes_ignored", geometry.trailingBytes);
    Count(report, "records_after_declared_length", geometry.recordsAfterEnd);
    Count(report, "unused_bytes_between_records", geometry.gapBytes);
    Count(report, "records_numbered_out_of_order", geometry.misnumbered);
    Count(report, "points_outside_parts_dropped", geometry.strayPoints);
    Count(report, "records_outside_index", file.recordsOutsideIndex);
    if (!file.indexProblem.empty()) report.push_back({"index_ignored", std::string(file.indexProblem)});
    if (!table) return;
    report.push_back({"fields", std::to_string(table->fields().size())});
    report.push_back({"encoding", table->encodingName()});
    report.push_back({"encoding_source", std::string(table->encodingSource())});
    Count(report, "fields_renamed", table->renamedFields());
    Count(report, "unused_bytes_per_record", table->paddingPerRecord());
    Count(report, "attribute_bytes_after_last_record", table->bytesAfterRows());
    Count(report, "deleted_records", attributes.deleted);
    Count(report, "shapes_without_attributes", shapes > rows ? shapes - rows : 0);
    Count(report, "attributes_without_shapes", rows > shapes ? rows - shapes : 0);
    Count(report, "numbers_overflowed", attributes.overflowed);
    Count(report, "numbers_invalid", attributes.invalidNumbers);
    Count(report, "integers_rounded", attributes.roundedIntegers);
    Count(report, "logicals_invalid", attributes.invalidLogicals);
    Count(report, "dates_invalid", attributes.invalidDates);
    Count(report, "record_markers_unknown", attributes.unknownFlags);
    Count(report, "text_cut_characters", attributes.text.cutCharacters);
    Count(report, "text_undefined_characters", attributes.text.undefinedCharacters);
}

template <class Work> DecodeResult Guard(Bytes source, const Limits& limits, Work work) {
    DecodeResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The source file is larger than this conversion admits.");
        work(result);
    } catch (Problem& problem) {
        result = {};
        result.failure = registry::Failure{std::move(problem.code), std::move(problem.message)};
    } catch (const std::bad_alloc&) {
        result = {};
        result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."};
    }
    return result;
}
} // namespace

DecodeResult DecodeShp(std::span<const std::byte> source, const Options& options, const Limits& limits) {
    return Guard(source, limits, [&](DecodeResult& result) {
        Budget budget(limits);
        GeometryStats geometry;
        const auto file = OpenMainFile(source, std::nullopt, budget, geometry);
        Assemble(result, source, file, nullptr, options, budget, geometry);
        result.report.push_back({"warning", "A .shp file alone carries no attributes and no coordinate system: convert a ZIP of the whole shapefile to keep them."});
    });
}

DecodeResult DecodeZip(std::span<const std::byte> source, const Options& options, const Limits& limits) {
    return Guard(source, limits, [&](DecodeResult& result) {
        Zip zip(source, limits);
        std::uint64_t otherFiles = 0;
        const auto layers = Layers(zip, otherFiles);
        const auto& layer = Choose(layers, options.layer);
        if (std::find(std::begin(layer.repeated), std::end(layer.repeated), true) != std::end(layer.repeated))
            Fail("duplicate_member", "The ZIP archive holds the same shapefile member twice.");
        std::optional<std::vector<std::byte>> data[std::size(members)];
        for (std::size_t m = 0; m < std::size(members); ++m)
            if (layer.files[m]) data[m] = zip.read(*layer.files[m]);
        const auto& [shp, dbf, shx, prj, cpg] = data;

        result.report.push_back({"layer", layer.stem});
        result.report.push_back({"layer_count", std::to_string(layers.size())});
        if (layers.size() > 1) {
            for (std::size_t i = 0; i < layers.size() && i < maximumListedLayers; ++i)
                if (&layers[i] != &layer) result.report.push_back({"layer_not_converted", layers[i].stem});
        }
        Count(result.report, "other_files_ignored", otherFiles);
        Budget budget(limits);
        GeometryStats geometry;
        const auto file = OpenMainFile(*shp, shx ? std::optional<Bytes>(*shx) : std::nullopt, budget, geometry);
        std::optional<Dbf> table;
        const auto page = cpg ? std::optional(CodePageFromCpg(Text(*cpg))) : std::nullopt;
        if (page && page->name.empty()) result.report.push_back({"cpg_ignored", "true"});
        if (dbf) table.emplace(*dbf, page, options.encoding, budget);
        Assemble(result, *shp, file, table ? &*table : nullptr, options, budget, geometry);
        if (!shx) result.report.push_back({"index_missing", "true"});
        if (!dbf) {
            result.report.push_back({"attributes_missing", "true"});
            result.report.push_back({"warning", "The shapefile has no .dbf: features carry no attributes."});
        }
        if (prj) DescribeProjection(*prj, result.report);
        else {
            result.report.push_back({"crs_wgs84", "false"});
            result.report.push_back({"warning", "The shapefile has no .prj: the coordinate system is unknown and coordinates are passed through unchanged."});
        }
    });
}

bool LooksLikeShp(std::span<const std::byte> bytes) noexcept {
    return bytes.size() >= 100 && Be32(bytes, 0) == 9994 && Le32(bytes, 28) == 1000;
}
bool LooksLikeShapefileZip(std::span<const std::byte> bytes) noexcept {
    try {
        if (bytes.size() < 22 || Le16(bytes, 0) != 0x4b50) return false;
        const Zip zip(bytes, Limits{});
        std::uint64_t ignored = 0;
        return !Layers(zip, ignored).empty();
    } catch (...) {
        return false;
    }
}
} // namespace arken::fmt::shapefile
