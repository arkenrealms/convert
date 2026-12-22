#include "detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace arken::fmt::shapefile::detail {
namespace {
constexpr std::uint64_t headerBytes = 100;
constexpr double noDataLimit = -1e38; // M values below this mean "no data" (Esri white paper)
enum class Family { null, point, polyline, polygon, multipoint, multipatch, unknown };
Family FamilyOf(std::uint32_t type) {
    switch (type) {
    case 0: return Family::null;
    case 1: case 11: case 21: return Family::point;
    case 3: case 13: case 23: return Family::polyline;
    case 5: case 15: case 25: return Family::polygon;
    case 8: case 18: case 28: return Family::multipoint;
    case 31: return Family::multipatch;
    default: return Family::unknown;
    }
}
bool HasZ(std::uint32_t type) { return type > 10 && type < 20; }
bool HasM(std::uint32_t type) { return type > 10 && type < 30; }
void CheckType(std::uint32_t type) {
    const auto family = FamilyOf(type);
    if (family == Family::multipatch)
        Fail("multipatch_unsupported", "The shapefile holds MultiPatch (3D surface) shapes, which GeoJSON geometries cannot represent.");
    if (family == Family::unknown) Fail("unsupported_shape_type", "The shapefile uses a shape type that the format does not define.");
}

Value TypeAndCoordinates(const char* type, Value coordinates) {
    Value geometry = Value::Object();
    geometry.object.reserve(2);
    geometry.object.push_back({"type", Value::Text(type)});
    geometry.object.push_back({"coordinates", std::move(coordinates)});
    return geometry;
}

// Coordinates of one record, read in place.
struct Points {
    Bytes data;
    std::uint64_t xy = 0, z = 0; // offsets; z is meaningful when hasZ
    bool hasZ = false;
    [[nodiscard]] double x(std::uint64_t i) const { return LeDouble(data, xy + 16 * i); }
    [[nodiscard]] double y(std::uint64_t i) const { return LeDouble(data, xy + 16 * i + 8); }
    [[nodiscard]] double height(std::uint64_t i) const { return LeDouble(data, z + 8 * i); }
    [[nodiscard]] Value position(std::uint64_t i) const {
        Value value = Value::Array();
        value.array.reserve(hasZ ? 3 : 2);
        value.array.push_back(Value::Real(x(i)));
        value.array.push_back(Value::Real(y(i)));
        if (hasZ) value.array.push_back(Value::Real(height(i)));
        return value;
    }
    void charge(std::uint64_t count, Budget& budget) const { budget.nodes(count * (hasZ ? 4 : 3) + 1); }
    [[nodiscard]] Value line(std::uint64_t first, std::uint64_t count, Budget& budget) const {
        charge(count, budget);
        Value value = Value::Array();
        value.array.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) value.array.push_back(position(first + i));
        return value;
    }
};
struct Box {
    double x0 = std::numeric_limits<double>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    void add(double x, double y) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    [[nodiscard]] bool holds(const Box& o) const { return x0 <= o.x0 && y0 <= o.y0 && x1 >= o.x1 && y1 >= o.y1; }
};
struct Ring {
    std::uint64_t first = 0, count = 0; // stored points
    bool close = false;                 // the first point must be repeated
    Box box;
    double area2 = 0;                   // twice the signed area, relative to the first point: negative = clockwise
};

// Outer ring edges sorted into horizontal bands, so that locating a point does not visit
// every edge. The number of bands is halved until the band lists stay linear in the edges.
class RingIndex {
public:
    RingIndex(const Points& points, const Ring& ring, Budget& budget) : points_(points), ring_(ring) {
        extent_ = ring.box.y1 - ring.box.y0;
        std::uint64_t bands = std::clamp<std::uint64_t>(ring.count / 8, 1, 65536);
        if (!std::isfinite(extent_) || !(extent_ > 0)) bands = 1;
        for (;; bands = std::max<std::uint64_t>(1, bands / 4)) {
            budget.steps(ring.count + bands);
            start_.assign(static_cast<std::size_t>(bands) + 1, 0);
            std::uint64_t total = 0;
            for (std::uint64_t i = 0; i < ring.count && (bands == 1 || total <= 4 * ring.count); ++i) {
                const auto [low, high] = span(i);
                total += high - low + 1;
                // Difference counts: +1 where the edge's bands begin, -1 after they end.
                ++start_[low];
                if (high + 1 < bands) --start_[high + 1];
            }
            if (bands == 1 || total <= 4 * ring.count) {
                // Running coverage gives the length of each band's list; turn it into offsets.
                std::int64_t cover = 0, offset = 0;
                for (std::uint64_t b = 0; b < bands; ++b) {
                    cover += start_[b];
                    start_[b] = offset;
                    offset += cover;
                }
                start_[bands] = offset;
                edges_.resize(static_cast<std::size_t>(offset));
                break;
            }
        }
        auto next = start_;
        for (std::uint64_t i = 0; i < ring.count; ++i) {
            const auto [low, high] = span(i);
            for (auto b = low; b <= high; ++b) edges_[static_cast<std::size_t>(next[b]++)] = static_cast<std::uint32_t>(i);
        }
    }
    // 1 inside, 0 on the boundary, -1 outside.
    [[nodiscard]] int locate(double x, double y, Budget& budget) const {
        const auto b = band(y);
        budget.steps(static_cast<std::uint64_t>(start_[b + 1] - start_[b]) + 1);
        bool inside = false;
        for (auto at = start_[b]; at < start_[b + 1]; ++at) {
            const std::uint64_t i = edges_[static_cast<std::size_t>(at)];
            const auto p = ring_.first + i, q = ring_.first + (i + 1 == ring_.count ? 0 : i + 1);
            const double ax = points_.x(p), ay = points_.y(p), bx = points_.x(q), by = points_.y(q);
            const double cross = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
            if (cross == 0 && x >= std::min(ax, bx) && x <= std::max(ax, bx) && y >= std::min(ay, by) && y <= std::max(ay, by)) return 0;
            if ((ay > y) != (by > y) && x < ax + (y - ay) / (by - ay) * (bx - ax)) inside = !inside;
        }
        return inside ? 1 : -1;
    }

private:
    [[nodiscard]] std::size_t band(double y) const {
        const auto bands = start_.size() - 1;
        if (bands == 1) return 0;
        const double t = (y - ring_.box.y0) / extent_ * static_cast<double>(bands);
        if (!(t > 0)) return 0;
        return t >= static_cast<double>(bands) ? bands - 1 : static_cast<std::size_t>(t);
    }
    [[nodiscard]] std::pair<std::size_t, std::size_t> span(std::uint64_t i) const {
        const auto a = band(points_.y(ring_.first + i)), b = band(points_.y(ring_.first + (i + 1 == ring_.count ? 0 : i + 1)));
        return {std::min(a, b), std::max(a, b)};
    }
    const Points& points_;
    const Ring& ring_;
    double extent_ = 0;
    std::vector<std::int64_t> start_;
    std::vector<std::uint32_t> edges_;
};

// Rings of a valid polygon do not cross, so a hole lies wholly inside or outside an outer
// ring but may touch it: points on the boundary do not vote. The hole's points are sampled,
// then its edge midpoints when every sampled point touches.
bool Contains(const RingIndex& outer, const Points& points, const Ring& hole, Budget& budget) {
    const std::uint64_t samples = std::min<std::uint64_t>(hole.count, 9);
    for (const bool midpoints : {false, true}) {
        int votes = 0;
        for (std::uint64_t s = 0; s < samples; ++s) {
            const auto i = hole.count * s / samples;
            double x = points.x(hole.first + i), y = points.y(hole.first + i);
            if (midpoints) {
                const auto j = hole.first + (i + 1 == hole.count ? 0 : i + 1);
                x = x / 2 + points.x(j) / 2;
                y = y / 2 + points.y(j) / 2;
            }
            votes += outer.locate(x, y, budget);
        }
        if (votes) return votes > 0;
    }
    return true; // the hole runs along the outer ring
}

Value Polygon(const Points& points, std::vector<Ring>& rings, Winding winding, Budget& budget, GeometryStats& stats) {
    std::vector<std::size_t> outers, holes;
    for (std::size_t r = 0; r < rings.size(); ++r) {
        auto& ring = rings[r];
        const auto last = ring.first + ring.count - 1;
        ring.close = points.x(ring.first) != points.x(last) || points.y(ring.first) != points.y(last);
        const double ox = points.x(ring.first), oy = points.y(ring.first);
        double px = 0, py = 0;
        for (std::uint64_t i = 0; i < ring.count; ++i) {
            const double x = points.x(ring.first + i), y = points.y(ring.first + i);
            ring.box.add(x, y);
            ring.area2 += px * (y - oy) - (x - ox) * py;
            px = x - ox;
            py = y - oy;
        }
        if (ring.close) ++stats.ringsClosed;
        if (ring.count + (ring.close ? 1 : 0) < 4) ++stats.degenerateRings;
        (ring.area2 < 0 ? outers : holes).push_back(r);
    }
    stats.holes += holes.size();
    // Each polygon: its outer ring, then its holes in file order.
    std::vector<std::vector<std::size_t>> polygons;
    if (outers.empty()) {
        // Every ring winds counterclockwise: read them as separate outer rings.
        stats.holes -= holes.size();
        ++stats.withoutOuterRing;
        for (const auto r : holes) polygons.push_back({r});
    } else {
        for (const auto r : outers) polygons.push_back({r});
        std::vector<std::unique_ptr<RingIndex>> index(outers.size());
        std::vector<std::size_t> candidates, orphans;
        for (const auto h : holes) {
            budget.steps(outers.size());
            candidates.clear();
            for (std::size_t o = 0; o < outers.size(); ++o)
                if (rings[outers[o]].box.holds(rings[h].box)) candidates.push_back(o);
            // The smallest containing outer ring is the hole's own (islands inside holes nest).
            budget.steps(candidates.size() * 8);
            std::stable_sort(candidates.begin(), candidates.end(), [&](std::size_t a, std::size_t b) {
                return rings[outers[a]].area2 > rings[outers[b]].area2; // both negative
            });
            bool placed = false;
            for (const auto o : candidates) {
                if (!index[o]) index[o] = std::make_unique<RingIndex>(points, rings[outers[o]], budget);
                if (!Contains(*index[o], points, rings[h], budget)) continue;
                polygons[o].push_back(h);
                placed = true;
                break;
            }
            if (!placed) orphans.push_back(h);
        }
        for (const auto h : orphans) polygons.push_back({h});
        stats.orphanHoles += orphans.size();
        stats.holes -= orphans.size();
    }
    const auto build = [&](const std::vector<std::size_t>& members) {
        budget.nodes(1);
        Value polygon = Value::Array();
        polygon.array.reserve(members.size());
        for (std::size_t m = 0; m < members.size(); ++m) {
            const auto& ring = rings[members[m]];
            const auto total = ring.count + (ring.close ? 1 : 0);
            points.charge(total, budget);
            Value line = Value::Array();
            line.array.reserve(static_cast<std::size_t>(total));
            for (std::uint64_t i = 0; i < ring.count; ++i) line.array.push_back(points.position(ring.first + i));
            if (ring.close) line.array.push_back(points.position(ring.first));
            const bool clockwise = ring.area2 < 0, wantClockwise = m != 0;
            if (winding == Winding::rfc7946 && ring.area2 != 0 && clockwise != wantClockwise) {
                std::reverse(line.array.begin(), line.array.end());
                ++stats.ringsReversed;
            }
            stats.positions += total;
            polygon.array.push_back(std::move(line));
        }
        return polygon;
    };
    if (polygons.size() == 1) return TypeAndCoordinates("Polygon", build(polygons.front()));
    budget.nodes(1);
    Value all = Value::Array();
    all.array.reserve(polygons.size());
    for (const auto& members : polygons) all.array.push_back(build(members));
    return TypeAndCoordinates("MultiPolygon", std::move(all));
}

// Records one after another, as the main file stores them.
std::vector<RecordSpan> Scan(Bytes shp, std::uint64_t end, const Budget& budget) {
    std::vector<RecordSpan> records;
    for (std::uint64_t at = headerBytes; at < end;) {
        if (end - at < 12) Fail("truncated", "The shapefile ends inside a record header.");
        const std::uint64_t length = std::uint64_t(Be32(shp, at + 4)) * 2;
        if (length < 4) Fail("invalid_record", "A shapefile record is too short to hold a shape type.");
        if (length > end - at - 8) Fail("truncated", "A shapefile record runs past the end of the file.");
        if (records.size() >= budget.remainingNodes() / 4) Fail("item_limit", "The shapefile holds more records than this conversion admits.");
        records.push_back({at + 8, length});
        at += 8 + length;
    }
    return records;
}
// Record positions from the index file, or the reason it cannot be used.
std::string_view ReadIndex(Bytes shp, Bytes shx, const Budget& budget, std::vector<RecordSpan>& records) {
    if (shx.size() < headerBytes || Be32(shx, 0) != 9994) return "not_an_index";
    const std::uint64_t declared = std::uint64_t(Be32(shx, 24)) * 2;
    if (declared < headerBytes || declared > shx.size() || (declared - headerBytes) % 8) return "invalid_length";
    const auto count = (declared - headerBytes) / 8;
    if (count > budget.remainingNodes() / 4) Fail("item_limit", "The shapefile holds more records than this conversion admits.");
    records.reserve(static_cast<std::size_t>(count));
    std::uint64_t used = headerBytes;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto entry = headerBytes + 8 * i;
        const std::uint64_t offset = std::uint64_t(Be32(shx, entry)) * 2;
        if (offset == 0 && Be32(shx, entry + 4) == 0) { // a removed shape
            records.push_back({});
            continue;
        }
        if (offset < headerBytes || !Range(shp, offset, 12)) return "offset_out_of_range";
        // The record's own header states its length; some writers store another one in the index.
        const std::uint64_t length = std::uint64_t(Be32(shp, offset + 4)) * 2;
        if (length < 4 || !Range(shp, offset + 8, length)) return "offset_not_a_record";
        used += 8 + length;
        if (used > shp.size()) return "overlapping_records";
        records.push_back({offset + 8, length});
    }
    return {};
}
} // namespace

std::string_view ShapeTypeName(std::uint32_t type) noexcept {
    switch (type) {
    case 0: return "Null";
    case 1: return "Point";
    case 3: return "PolyLine";
    case 5: return "Polygon";
    case 8: return "MultiPoint";
    case 11: return "PointZ";
    case 13: return "PolyLineZ";
    case 15: return "PolygonZ";
    case 18: return "MultiPointZ";
    case 21: return "PointM";
    case 23: return "PolyLineM";
    case 25: return "PolygonM";
    case 28: return "MultiPointM";
    case 31: return "MultiPatch";
    default: return "unknown";
    }
}

MainFile OpenMainFile(Bytes shp, std::optional<Bytes> shx, const Budget& budget, GeometryStats& stats) {
    if (shp.size() < 4 || Be32(shp, 0) != 9994) Fail("wrong_magic", "The file is not a shapefile main file (.shp).");
    if (shp.size() < headerBytes) Fail("truncated", "The shapefile ends inside its header.");
    if (Le32(shp, 28) != 1000) Fail("unsupported_version", "The shapefile version is not 1000, the only one the format defines.");
    const std::uint64_t declared = std::uint64_t(Be32(shp, 24)) * 2;
    if (declared < headerBytes) Fail("invalid_header", "The shapefile header declares a length shorter than the header.");
    if (declared > shp.size()) Fail("truncated", "The shapefile is shorter than its header declares.");
    MainFile file;
    file.shapeType = Le32(shp, 32);
    CheckType(file.shapeType);
    for (int i = 0; i < 4; ++i) file.box[i] = LeDouble(shp, 36 + 8 * std::uint64_t(i));
    stats.trailingBytes = shp.size() - declared;
    if (shx) {
        file.indexProblem = ReadIndex(shp, *shx, budget, file.records);
        if (file.indexProblem.empty()) {
            file.usedIndex = true;
            // The index is authoritative; say when the main file holds more than it lists.
            std::uint64_t scanned = 0, listed = 0;
            for (std::uint64_t at = headerBytes; declared - at >= 12; ++scanned) {
                const std::uint64_t length = std::uint64_t(Be32(shp, at + 4)) * 2;
                if (length < 4 || length > declared - at - 8) break;
                at += 8 + length;
            }
            for (const auto& record : file.records)
                if (record.length) ++listed;
            if (scanned > listed) file.recordsOutsideIndex = scanned - listed;
            return file;
        }
        file.records.clear();
    }
    file.records = Scan(shp, declared, budget);
    return file;
}

Value ReadGeometry(Bytes shp, const RecordSpan& record, std::uint32_t fileType, Winding winding, Budget& budget, GeometryStats& stats) {
    if (record.length < 4) {
        ++stats.nullGeometries;
        return Value::Null();
    }
    const auto content = shp.subspan(static_cast<std::size_t>(record.offset), static_cast<std::size_t>(record.length));
    const auto type = Le32(content, 0);
    CheckType(type);
    const auto family = FamilyOf(type);
    if (family == Family::null) {
        ++stats.nullGeometries;
        if (content.size() > 4) ++stats.paddedRecords;
        return Value::Null();
    }
    if (type != fileType) ++stats.otherTypes;
    const auto need = [&](std::uint64_t size) {
        if (size > content.size()) Fail("invalid_record", "A shapefile record is shorter than its shape needs.");
    };
    const auto measure = [&](double m) {
        if (std::isfinite(m) && m >= noDataLimit) ++stats.measures;
        else ++stats.measuresNoData;
    };
    Points points;
    points.data = content;
    points.hasZ = HasZ(type);
    std::uint64_t count = 1, parts = 0, partsAt = 0, used = 0;
    if (family == Family::point) {
        need(points.hasZ ? 28 : 20);
        points.xy = 4;
        points.z = 20;
        used = points.hasZ ? 28 : 20;
        if (HasM(type) && content.size() - used >= 8) { // the measure is optional
            measure(LeDouble(content, used));
            used += 8;
        }
    } else {
        const bool hasParts = family != Family::multipoint;
        need(hasParts ? 44 : 40);
        if (hasParts) parts = Le32(content, 36);
        count = Le32(content, hasParts ? 40 : 36);
        partsAt = 44;
        points.xy = hasParts ? 44 + 4 * parts : 40;
        used = points.xy + 16 * count; // below 2^37: no overflow
        need(used);
        if (points.hasZ) {
            points.z = used + 16;
            used += 16 + 8 * count;
            // Writers of empty shapes leave the ranges out.
            if (count == 0 && used > content.size()) used -= 16;
            need(used);
        }
        if (HasM(type) && content.size() - used >= 16 + 8 * count) { // optional block
            for (std::uint64_t i = 0; i < count; ++i) measure(LeDouble(content, used + 16 + 8 * i));
            used += 16 + 8 * count;
        }
        if (hasParts && parts == 0 && count != 0) Fail("invalid_part_index", "A shapefile record has points that belong to no part.");
    }
    if (content.size() > used) ++stats.paddedRecords;

    if (family == Family::point && std::isnan(points.x(0)) && std::isnan(points.y(0))) count = 0; // the usual empty point
    if (count == 0) {
        ++stats.emptyGeometries;
        budget.nodes(2);
        const char* name = family == Family::point ? "Point" : family == Family::polyline ? "LineString"
            : family == Family::polygon ? "Polygon" : "MultiPoint";
        return TypeAndCoordinates(name, Value::Array());
    }
    for (std::uint64_t i = 0; i < count; ++i)
        if (!std::isfinite(points.x(i)) || !std::isfinite(points.y(i)))
            Fail("invalid_coordinate", "The shapefile holds a coordinate that is not a finite number.");
    if (points.hasZ) {
        for (std::uint64_t i = 0; i < count && points.hasZ; ++i) points.hasZ = std::isfinite(points.height(i));
        if (points.hasZ) stats.hasZ = true;
        else ++stats.zDropped;
    }
    budget.nodes(1); // "type"
    if (family == Family::point) {
        points.charge(1, budget);
        ++stats.positions;
        return TypeAndCoordinates("Point", points.position(0));
    }
    if (family == Family::multipoint) {
        stats.positions += count;
        return TypeAndCoordinates("MultiPoint", points.line(0, count, budget));
    }
    // Parts: ascending start indices; the first is 0.
    std::vector<Ring> lines;
    std::uint64_t start = 0;
    budget.bytes(parts * sizeof(Ring));
    lines.reserve(static_cast<std::size_t>(parts));
    for (std::uint64_t p = 0; p < parts; ++p) {
        const std::uint64_t first = Le32(content, partsAt + 4 * p);
        const std::uint64_t next = p + 1 < parts ? Le32(content, partsAt + 4 * (p + 1)) : count;
        if (first != start || next < first || next > count) Fail("invalid_part_index", "A shapefile record has part indices that are out of order or out of range.");
        start = next;
        if (next == first) {
            ++stats.emptyParts;
            continue;
        }
        Ring line;
        line.first = first;
        line.count = next - first;
        lines.push_back(line);
    }
    if (family == Family::polygon) return Polygon(points, lines, winding, budget, stats);
    stats.positions += count;
    for (const auto& line : lines)
        if (line.count < 2) ++stats.shortLines;
    if (lines.size() == 1) return TypeAndCoordinates("LineString", points.line(lines[0].first, lines[0].count, budget));
    budget.nodes(1);
    Value all = Value::Array();
    all.array.reserve(lines.size());
    for (const auto& line : lines) all.array.push_back(points.line(line.first, line.count, budget));
    return TypeAndCoordinates("MultiLineString", std::move(all));
}
} // namespace arken::fmt::shapefile::detail
