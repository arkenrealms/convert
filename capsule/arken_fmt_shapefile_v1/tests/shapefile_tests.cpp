#include "arken_fmt_shapefile_v1/shapefile.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace shapefile = arken::fmt::shapefile;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using File = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- JSON text of a data tree, for exact comparisons and for the pyshp oracle.
void Quote(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c));
            out += buffer;
        } else out += c;
    }
    out += '"';
}
bool markReals = false; // write whole real numbers as 2.0, so that the oracle can compare types
void Json(std::string& out, const models::Value& value) {
    using K = models::ValueKind;
    char buffer[40];
    switch (value.kind) {
    case K::null: out += "null"; break;
    case K::boolean: out += value.boolean ? "true" : "false"; break;
    case K::integer: out += std::to_string(value.integer); break;
    case K::unsignedInteger: out += std::to_string(value.unsignedInteger); break;
    case K::real: out.append(buffer, arken::number_text::ToChars(buffer, buffer + sizeof buffer, value.real).ptr);
        if (markReals && std::trunc(value.real) == value.real && std::string_view(buffer, 40).substr(0, static_cast<std::size_t>(arken::number_text::ToChars(buffer, buffer + sizeof buffer, value.real).ptr - buffer)).find('e') == std::string_view::npos) out += ".0";
        break;
    case K::text: case K::timestamp: Quote(out, value.text); break;
    case K::bytes: throw std::runtime_error("unexpected bytes value");
    case K::array:
        out += '[';
        for (std::size_t i = 0; i < value.array.size(); ++i) {
            if (i) out += ',';
            Json(out, value.array[i]);
        }
        out += ']';
        break;
    case K::object:
        out += '{';
        for (std::size_t i = 0; i < value.object.size(); ++i) {
            if (i) out += ',';
            Quote(out, value.object[i].name);
            out += ':';
            Json(out, value.object[i].value);
        }
        out += '}';
    }
}
std::string Json(const models::Value& value) {
    std::string out;
    Json(out, value);
    return out;
}

// ---- Writers for test files.
struct Out {
    File bytes;
    Out& u8(unsigned v) { bytes.push_back(static_cast<std::byte>(v & 0xff)); return *this; }
    Out& le16(unsigned v) { return u8(v).u8(v >> 8); }
    Out& le32(std::uint32_t v) { return le16(v & 0xffff).le16(v >> 16); }
    Out& be32(std::uint32_t v) { return u8(v >> 24).u8(v >> 16).u8(v >> 8).u8(v); }
    Out& real(double v) {
        const auto bits = std::bit_cast<std::uint64_t>(v);
        return le32(static_cast<std::uint32_t>(bits)).le32(static_cast<std::uint32_t>(bits >> 32));
    }
    Out& text(std::string_view v) { for (const char c : v) u8(static_cast<unsigned char>(c)); return *this; }
    Out& pad(std::size_t count) { bytes.insert(bytes.end(), count, std::byte{0}); return *this; }
    Out& add(const File& v) { bytes.insert(bytes.end(), v.begin(), v.end()); return *this; }
};
void SetBe32(File& file, std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) file[at + std::size_t(i)] = static_cast<std::byte>(v >> (24 - 8 * i)); }
void SetLe32(File& file, std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) file[at + std::size_t(i)] = static_cast<std::byte>(v >> (8 * i)); }

File MainHeader(std::uint32_t type, std::size_t size) {
    Out out;
    out.be32(9994).pad(20).be32(static_cast<std::uint32_t>(size / 2)).le32(1000).le32(type);
    out.real(-1).real(-2).real(3).real(4.5).pad(32);
    return out.bytes;
}
File Shp(std::uint32_t type, const std::vector<File>& contents) {
    std::size_t size = 100;
    for (const auto& c : contents) size += 8 + c.size();
    Out out;
    out.add(MainHeader(type, size));
    std::uint32_t number = 1;
    for (const auto& c : contents) out.be32(number++).be32(static_cast<std::uint32_t>(c.size() / 2)).add(c);
    return out.bytes;
}
File Shx(std::uint32_t type, const std::vector<File>& contents) {
    Out out;
    out.add(MainHeader(type, 100 + 8 * contents.size()));
    std::size_t at = 100;
    for (const auto& c : contents) {
        out.be32(static_cast<std::uint32_t>(at / 2)).be32(static_cast<std::uint32_t>(c.size() / 2));
        at += 8 + c.size();
    }
    return out.bytes;
}
using Line = std::vector<std::array<double, 4>>; // x, y, z, m
enum class M { none, some };
File Multi(std::uint32_t type, const std::vector<Line>& lines, M m = M::none) {
    const bool parts = type % 10 != 8, z = type > 10 && type < 20;
    std::size_t count = 0;
    for (const auto& l : lines) count += l.size();
    Out out;
    out.le32(type).pad(32);
    if (parts) out.le32(static_cast<std::uint32_t>(lines.size()));
    out.le32(static_cast<std::uint32_t>(count));
    std::size_t start = 0;
    if (parts)
        for (const auto& l : lines) {
            out.le32(static_cast<std::uint32_t>(start));
            start += l.size();
        }
    for (const auto& l : lines) for (const auto& p : l) out.real(p[0]).real(p[1]);
    if (z) {
        out.pad(16);
        for (const auto& l : lines) for (const auto& p : l) out.real(p[2]);
    }
    if (m == M::some) {
        out.pad(16);
        for (const auto& l : lines) for (const auto& p : l) out.real(p[3]);
    }
    return out.bytes;
}
File Point(double x, double y) { return Out{}.le32(1).real(x).real(y).bytes; }
File Null() { return Out{}.le32(0).bytes; }

struct Field { std::string name; char type; unsigned width, decimals = 0; };
File DbfOf(const std::vector<Field>& fields, const std::vector<std::string>& records, unsigned driver = 0, unsigned version = 3) {
    unsigned length = 1;
    for (const auto& f : fields) length += f.width;
    Out out;
    out.u8(version).u8(124).u8(1).u8(1).le32(static_cast<std::uint32_t>(records.size()));
    out.le16(static_cast<unsigned>(33 + 32 * fields.size())).le16(length).pad(17).u8(driver).pad(2);
    for (const auto& f : fields) out.text(f.name).pad(11 - f.name.size()).u8(static_cast<unsigned char>(f.type)).pad(4).u8(f.width).u8(f.decimals).pad(14);
    out.u8(13);
    for (const auto& r : records) {
        Check(r.size() == length, "test record length");
        out.text(r);
    }
    out.u8(26);
    return out.bytes;
}
std::uint32_t Crc(const File& bytes) {
    std::uint32_t c = 0xffffffffu;
    for (const auto b : bytes) {
        c ^= std::to_integer<std::uint32_t>(b);
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}
struct Entry {
    std::string name;
    File bytes;
    unsigned flags = 0, method = 0;
    std::uint32_t expanded = 0; // 0 = the stored size
    bool wide = false;          // sizes and offset in a ZIP64 extra field
};
File ZipOf(const std::vector<Entry>& entries, bool end64 = false) {
    Out out, directory;
    for (const auto& e : entries) {
        const auto at = static_cast<std::uint32_t>(out.bytes.size()), size = static_cast<std::uint32_t>(e.bytes.size());
        const auto expanded = e.expanded ? e.expanded : size, crc = Crc(e.bytes);
        const auto name = static_cast<unsigned>(e.name.size());
        out.le32(0x04034b50).le16(20).le16(e.flags).le16(e.method).le32(0).le32(crc).le32(size).le32(expanded).le16(name).le16(0).text(e.name).add(e.bytes);
        directory.le32(0x02014b50).le16(20).le16(20).le16(e.flags).le16(e.method).le32(0).le32(crc);
        const std::uint32_t none = 0xffffffffu;
        directory.le32(e.wide ? none : size).le32(e.wide ? none : expanded).le16(name).le16(e.wide ? 28 : 0).le16(0).pad(8).le32(e.wide ? none : at).text(e.name);
        if (e.wide) directory.le16(1).le16(24).le32(expanded).le32(0).le32(size).le32(0).le32(at).le32(0);
    }
    const auto start = static_cast<std::uint32_t>(out.bytes.size()), size = static_cast<std::uint32_t>(directory.bytes.size());
    const auto count = static_cast<unsigned>(entries.size());
    out.add(directory.bytes);
    const auto end = static_cast<std::uint32_t>(out.bytes.size());
    if (end64) {
        out.le32(0x06064b50).le32(44).le32(0).le16(45).le16(45).le32(0).le32(0).le32(count).le32(0).le32(count).le32(0).le32(size).le32(0).le32(start).le32(0);
        out.le32(0x07064b50).le32(0).le32(end).le32(0).le32(1);
        out.le32(0x06054b50).le16(0).le16(0).le16(0xffff).le16(0xffff).le32(0xffffffffu).le32(0xffffffffu).le16(0);
    } else out.le32(0x06054b50).le16(0).le16(0).le16(count).le16(count).le32(size).le32(start).le16(0);
    return out.bytes;
}

// ---- Helpers over the results.
std::string Reported(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
std::string Geometry(const File& file, const shapefile::Options& options = {}) {
    const auto decoded = shapefile::DecodeShp(file, options);
    if (!decoded) return "error:" + decoded.failure->code;
    std::string out;
    for (const auto& feature : decoded.collection.object[1].value.array) {
        if (!out.empty()) out += ' ';
        Json(out, feature.object[1].value);
    }
    return out;
}
std::string Collection(const shapefile::DecodeResult& decoded) { return decoded ? Json(decoded.collection) : "error:" + decoded.failure->code; }
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n  got      " + actual + "\n  expected " + expected);
}

const Line outer{{0, 0, 1, 1}, {0, 10, 2, 2}, {10, 10, 3, 3}, {10, 0, 4, 4}, {0, 0, 1, 1}};
const Line hole{{2, 2, 5, 5}, {4, 2, 6, 6}, {4, 4, 7, 7}, {2, 4, 8, 8}, {2, 2, 5, 5}};
Line Scaled(const Line& line, double scale, double dx, double dy) {
    auto out = line;
    for (auto& p : out) {
        p[0] = p[0] * scale + dx;
        p[1] = p[1] * scale + dy;
    }
    return out;
}
Line Reversed(const Line& line) { return Line(line.rbegin(), line.rend()); }

void Shapes() {
    const double none = -1.7976931348623157e308;
    Equal(Json(shapefile::DecodeShp(Shp(1, {Point(1.5, -2), Null()})).collection),
        R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"Point","coordinates":[1.5,-2]},"properties":{}},{"type":"Feature","geometry":null,"properties":{}}]})",
        "feature collection shape");
    Equal(Geometry(Shp(11, {Out{}.le32(11).real(1).real(2).real(3).real(4).bytes, Out{}.le32(11).real(1).real(2).real(3).bytes})),
        R"({"type":"Point","coordinates":[1,2,3]} {"type":"Point","coordinates":[1,2,3]})", "PointZ with and without M");
    Equal(Geometry(Shp(21, {Out{}.le32(21).real(1).real(2).real(9).bytes})), R"({"type":"Point","coordinates":[1,2]})", "PointM");
    for (const std::uint32_t type : {8u, 18u, 28u})
        for (const auto m : {M::none, M::some}) {
            const auto file = Shp(type, {Multi(type, {{{1, 2, 3, 4}, {5, 6, 7, none}}}, type == 8 ? M::none : m)});
            Equal(Geometry(file), type == 18 ? R"({"type":"MultiPoint","coordinates":[[1,2,3],[5,6,7]]})" : R"({"type":"MultiPoint","coordinates":[[1,2],[5,6]]})", "MultiPoint");
            const auto report = shapefile::DecodeShp(file).report;
            const bool some = type != 8 && m == M::some;
            Check(Reported(report, "measures_dropped") == (some ? "1" : "") && Reported(report, "empty_measures_dropped") == (some ? "1" : ""), "measure counts");
            Check(Reported(report, "z") == (type == 18 ? "true" : "false") && Reported(report, "positions") == "2", "MultiPoint report");
        }
    for (const std::uint32_t type : {3u, 13u, 23u})
        for (const auto m : {M::none, M::some}) {
            const auto use = type == 3 ? M::none : m;
            const bool z = type == 13;
            Equal(Geometry(Shp(type, {Multi(type, {{{1, 2, 3, 4}, {5, 6, 7, 8}}}, use), Multi(type, {{{1, 2, 3, 4}, {5, 6, 7, 8}}, {{9, 8, 7, 6}, {5, 4, 3, 2}}}, use)})),
                z ? R"({"type":"LineString","coordinates":[[1,2,3],[5,6,7]]} {"type":"MultiLineString","coordinates":[[[1,2,3],[5,6,7]],[[9,8,7],[5,4,3]]]})"
                  : R"({"type":"LineString","coordinates":[[1,2],[5,6]]} {"type":"MultiLineString","coordinates":[[[1,2],[5,6]],[[9,8],[5,4]]]})", "PolyLine");
        }
    for (const std::uint32_t type : {5u, 15u, 25u}) {
        const auto file = Shp(type, {Multi(type, {outer, hole}, type == 5 ? M::none : M::some)});
        Equal(Geometry(file), type == 15 ? R"({"type":"Polygon","coordinates":[[[0,0,1],[0,10,2],[10,10,3],[10,0,4],[0,0,1]],[[2,2,5],[4,2,6],[4,4,7],[2,4,8],[2,2,5]]]})"
            : R"({"type":"Polygon","coordinates":[[[0,0],[0,10],[10,10],[10,0],[0,0]],[[2,2],[4,2],[4,4],[2,4],[2,2]]]})", "Polygon with hole");
        shapefile::Options options;
        options.winding = shapefile::Winding::rfc7946;
        if (type == 5) Equal(Geometry(file, options), R"({"type":"Polygon","coordinates":[[[0,0],[10,0],[10,10],[0,10],[0,0]],[[2,2],[2,4],[4,4],[4,2],[2,2]]]})", "RFC 7946 winding");
        Check(Reported(shapefile::DecodeShp(file, options).report, "rings_reversed") == "2", "reversed ring count");
    }
    // Empty shapes keep their type; an empty point is NaN, NaN.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    Equal(Geometry(Shp(1, {Point(nan, nan)})), R"({"type":"Point","coordinates":[]})", "empty point");
    Equal(Geometry(Shp(3, {Multi(3, {})})), R"({"type":"LineString","coordinates":[]})", "empty line");
    Equal(Geometry(Shp(15, {Multi(15, {})})), R"({"type":"Polygon","coordinates":[]})", "empty polygon");
    Equal(Geometry(Shp(8, {Multi(8, {{}})})), R"({"type":"MultiPoint","coordinates":[]})", "empty multipoint");
    Equal(Geometry(Shp(1, {})), "", "no records");
    // A height that is not a number removes the heights of its geometry only.
    const auto noHeight = Shp(11, {Out{}.le32(11).real(1).real(2).real(nan).bytes, Out{}.le32(11).real(1).real(2).real(3).bytes});
    Equal(Geometry(noHeight), R"({"type":"Point","coordinates":[1,2]} {"type":"Point","coordinates":[1,2,3]})", "NaN height");
    Check(Reported(shapefile::DecodeShp(noHeight).report, "z_dropped_not_finite") == "1", "NaN height count");
    // Points without a part belong to nothing.
    auto stray = Shp(5, {Multi(5, {outer})});
    SetLe32(stray, 108 + 36, 0);
    Equal(Geometry(stray), R"({"type":"Polygon","coordinates":[]})", "points without a part");
    Check(Reported(shapefile::DecodeShp(stray).report, "points_outside_parts_dropped") == "5", "stray point count");
    // Stale bytes between records, even whole stale records, are skipped to the next number.
    const auto three = Shp(1, {Point(1, 2), Point(3, 4), Point(5, 6)});
    for (const auto& stale : {File(6, std::byte{0}), File(200, std::byte{0x40}), File(three.begin() + 100, three.begin() + 128)}) {
        Out gapped;
        gapped.add(File(three.begin(), three.begin() + 128)).add(stale).add(File(three.begin() + 128, three.end()));
        SetBe32(gapped.bytes, 24, static_cast<std::uint32_t>(gapped.bytes.size() / 2));
        Equal(Geometry(gapped.bytes), R"({"type":"Point","coordinates":[1,2]} {"type":"Point","coordinates":[3,4]} {"type":"Point","coordinates":[5,6]})", "stale bytes");
        Check(Reported(shapefile::DecodeShp(gapped.bytes).report, "unused_bytes_between_records") == std::to_string(stale.size()), "stale byte count");
    }
    Out tail;
    tail.add(three).pad(500);
    SetBe32(tail.bytes, 24, static_cast<std::uint32_t>(tail.bytes.size() / 2));
    Check(Reported(shapefile::DecodeShp(tail.bytes).report, "features") == "3" && Reported(shapefile::DecodeShp(tail.bytes).report, "unused_bytes_between_records") == "500", "zeros after the records");
    tail.bytes[tail.bytes.size() - 1] = std::byte{1};
    Equal(Geometry(tail.bytes), "error:invalid_record", "damaged record header");
    auto numbers = three;
    SetBe32(numbers, 128, 9);
    Equal(Geometry(numbers), R"({"type":"Point","coordinates":[1,2]} {"type":"Point","coordinates":[3,4]} {"type":"Point","coordinates":[5,6]})", "record numbers out of order");
    Check(Reported(shapefile::DecodeShp(numbers).report, "records_numbered_out_of_order") == "2", "misnumbered count");
    // Tolerated and counted: unclosed rings, empty parts, unused record bytes, mixed types, bytes after the end.
    auto open = outer;
    open.pop_back();
    auto file = Shp(5, {Multi(5, {open, {}}), Point(1, 2)});
    Equal(Geometry(file), R"({"type":"Polygon","coordinates":[[[0,0],[0,10],[10,10],[10,0],[0,0]]]} {"type":"Point","coordinates":[1,2]})", "unclosed ring");
    file.push_back(std::byte{1});
    auto report = shapefile::DecodeShp(file).report;
    Check(Reported(report, "rings_closed") == "1" && Reported(report, "empty_parts_dropped") == "1" && Reported(report, "records_of_other_type") == "1"
        && Reported(report, "trailing_bytes_ignored") == "1", "tolerance counts");
    file = Shp(1, {Out{}.add(Point(1, 2)).pad(6).bytes, Out{}.le32(0).pad(2).bytes});
    Check(Reported(shapefile::DecodeShp(file).report, "records_with_unused_bytes") == "2", "padding count");
    Check(Reported(shapefile::DecodeShp(file).report, "bounding_box") == "-1,-2,3,4.5", "bounding box");
    Equal(Geometry(Shp(3, {Multi(3, {{{1, 2, 0, 0}}})})), R"({"type":"LineString","coordinates":[[1,2]]})", "one-point line");
}

// Outer rings [o] and holes [h]: which polygon does each ring end up in?
std::string Rings(const std::vector<Line>& lines, std::string* orphans = nullptr) {
    const auto decoded = shapefile::DecodeShp(Shp(5, {Multi(5, lines)}));
    Check(bool(decoded), "polygon failed");
    if (orphans) *orphans = Reported(decoded.report, "holes_outside_outer_rings");
    const auto& geometry = decoded.collection.object[1].value.array[0].object[1].value;
    std::string out;
    const auto one = [&](const models::Value& polygon) {
        out += '(';
        for (const auto& ring : polygon.array) {
            std::size_t found = lines.size();
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (lines[i][0][0] == ring.array[0].array[0].real && lines[i][0][1] == ring.array[0].array[1].real && lines[i].size() == ring.array.size()
                    && lines[i][1][0] == ring.array[1].array[0].real) found = i;
            out += std::to_string(found);
        }
        out += ')';
    };
    if (geometry.object[0].value.text == "Polygon") one(geometry.object[1].value);
    else for (const auto& polygon : geometry.object[1].value.array) one(polygon);
    return out;
}
void Assembly() {
    const auto O = [](double s, double x, double y) { return Scaled(outer, s, x, y); };
    const auto H = [](double s, double x, double y) { return Reversed(Scaled(outer, s, x, y)); };
    Equal(Rings({O(1, 0, 0), O(1, 20, 0), H(0.1, 22, 2), H(0.1, 2, 2), H(0.1, 5, 5)}), "(034)(12)", "holes in two outer rings");
    // Land, lake, island, pond on the island: the smallest containing outer ring wins, in any file order.
    Equal(Rings({O(10, 0, 0), H(8, 10, 10), O(4, 20, 20), H(1, 25, 25)}), "(01)(23)", "nested island");
    Equal(Rings({H(1, 25, 25), O(4, 20, 20), H(8, 10, 10), O(10, 0, 0)}), "(10)(32)", "nested island, reversed file order");
    // The box of a concave outer ring holds a hole that belongs to another polygon.
    const Line l{{0, 0, 0, 0}, {0, 100, 0, 0}, {10, 100, 0, 0}, {10, 10, 0, 0}, {100, 10, 0, 0}, {100, 0, 0, 0}, {0, 0, 0, 0}};
    Equal(Rings({l, O(4, 30, 30), H(1, 35, 35), H(0.2, 3, 50)}), "(03)(12)", "concave outer ring");
    // A hole touching its outer ring at a vertex, at the box edge, and one running along it.
    const Line touching{{0, 5, 0, 0}, {5, 2, 0, 0}, {5, 8, 0, 0}, {0, 5, 0, 0}};
    Equal(Rings({O(1, 0, 0), O(1, 20, 0), touching}), "(02)(1)", "touching hole");
    const Line inscribed{{0, 5, 0, 0}, {5, 0, 0, 0}, {10, 5, 0, 0}, {5, 10, 0, 0}, {0, 5, 0, 0}};
    Equal(Rings({O(1, 20, 0), O(1, 0, 0), inscribed}), "(0)(12)", "inscribed hole");
    std::string orphans;
    Equal(Rings({O(1, 0, 0), H(1, 50, 0)}, &orphans), "(0)(1)", "hole outside its only outer ring");
    Check(orphans == "1", "orphan count");
    Equal(Rings({H(1, 0, 0), H(1, 20, 0)}), "(0)(1)", "counterclockwise only");
    // Every ring wound the wrong way: the counterclockwise square holds the clockwise one.
    Equal(Rings({O(0.2, 3, 3), H(1, 0, 0), H(1, 20, 0)}, &orphans), "(10)(2)", "reversed winding");
    Check(orphans.empty(), "reversed winding left orphans");
    // Orientation of a small ring far from the origin, where the plain shoelace sum cancels.
    Equal(Rings({O(1e-3, 5e8, 5e8), O(1e-3, 6e8, 5e8), H(1e-4, 5e8 + 0.003, 5e8 + 0.003)}), "(02)(1)", "far from the origin");

    // Many edges: the banded search must agree with the geometry. A comb-shaped outer ring with a
    // hole in every tooth, beside a second one with the same box.
    Line comb{{0, 0, 0, 0}};
    std::vector<Line> rings;
    const int teeth = 2000;
    for (int i = 0; i < teeth; ++i) {
        comb.push_back({i * 10.0, 100, 0, 0});
        comb.push_back({i * 10.0 + 6, 100, 0, 0});
        comb.push_back({i * 10.0 + 6, 5, 0, 0});
        comb.push_back({i * 10.0 + 10, 5, 0, 0});
    }
    comb.push_back({teeth * 10.0, 0, 0, 0});
    comb.push_back({0, 0, 0, 0});
    rings.push_back(comb);
    rings.push_back(O(2000, -1, -1)); // holds the comb: larger, so the comb is preferred where it applies
    std::string first = "(0", second = "(1";
    for (int i = 0; i < 40; ++i) {
        rings.push_back(H(0.2, i * 500 + 2, 40 + i)); // in a tooth
        first += std::to_string(rings.size() - 1);
        rings.push_back(H(0.2, i * 500 + 7, 40 + i)); // between teeth
        second += std::to_string(rings.size() - 1);
    }
    Equal(Rings(rings), first + ")" + second + ")", "comb");
    // The work budget is a typed failure.
    shapefile::Limits limits;
    limits.maximumAssemblySteps = 10'000;
    const auto bounded = shapefile::DecodeShp(Shp(5, {Multi(5, rings)}), {}, limits);
    Check(!bounded && bounded.failure->code == "polygon_complexity_limit", "assembly budget ignored");
}

std::string CodeOf(const File& file, const shapefile::Limits& limits = {}) {
    const auto decoded = shapefile::DecodeShp(file, {}, limits);
    if (!decoded) Check(decoded.collection.kind == models::ValueKind::null && decoded.report.empty(), "a failure carried a result");
    return decoded ? "ok" : decoded.failure->code;
}
void ShpRejections() {
    const auto good = Shp(5, {Multi(5, {outer, hole})});
    for (std::size_t cut = 0; cut < good.size(); ++cut) Check(CodeOf(File(good.begin(), good.begin() + std::ptrdiff_t(cut))) != "ok", "truncated main file accepted");
    auto bad = good;
    bad[0] = std::byte{1};
    Equal(CodeOf(bad), "wrong_magic", "magic");
    bad = good; SetLe32(bad, 28, 999);
    Equal(CodeOf(bad), "unsupported_version", "version");
    bad = good; SetLe32(bad, 32, 31);
    Equal(CodeOf(bad), "multipatch_unsupported", "MultiPatch file");
    bad = good; SetLe32(bad, 108, 31);
    Equal(CodeOf(bad), "multipatch_unsupported", "MultiPatch record");
    bad = good; SetLe32(bad, 108, 7);
    Equal(CodeOf(bad), "unsupported_shape_type", "unknown record type");
    bad = good; SetBe32(bad, 24, 49);
    Equal(CodeOf(bad), "invalid_header", "short declared length");
    // The length a writer leaves when it stops before closing the file: never an empty success.
    bad = good; SetBe32(bad, 24, 50);
    Equal(CodeOf(bad), "invalid_header", "records behind an empty declared length");
    bad = Shp(5, {}); bad.resize(200);
    Equal(CodeOf(bad), "ok", "zeros behind an empty file");
    bad = Shp(1, {Point(1, 2), Point(3, 4)}); SetBe32(bad, 24, 64);
    const auto cutShort = shapefile::DecodeShp(bad);
    Check(bool(cutShort) && Reported(cutShort.report, "features") == "1" && Reported(cutShort.report, "records_after_declared_length") == "1", "records past the declared length not reported");
    bad = good; SetBe32(bad, 104, 1);
    Equal(CodeOf(bad), "invalid_record", "one-word record");
    bad = good; SetBe32(bad, 104, 0xffffffffu);
    Equal(CodeOf(bad), "truncated", "huge record");
    for (const std::uint32_t parts : {0u, 0xffffffffu, 0x40000000u}) {
        bad = good; SetLe32(bad, 108 + 36, parts);
        Equal(CodeOf(bad), parts ? "invalid_record" : "ok", "part count");
    }
    bad = good; SetLe32(bad, 108 + 40, 0xffffffffu);
    Equal(CodeOf(bad), "invalid_record", "point count");
    for (const std::uint32_t index : {11u, 0xffffffffu}) {
        bad = good; SetLe32(bad, 108 + 48, index);
        Equal(CodeOf(bad), "invalid_part_index", "part index");
    }
    bad = good; SetLe32(bad, 108 + 44, 1);
    Equal(CodeOf(bad), "invalid_part_index", "first part index");
    Equal(CodeOf(Shp(1, {Point(1, std::numeric_limits<double>::infinity())})), "invalid_coordinate", "infinite coordinate");
    Equal(CodeOf(Shp(3, {Multi(3, {{{1, 2, 0, 0}, {std::nan(""), 2, 0, 0}}})})), "invalid_coordinate", "NaN coordinate");

    // Limits at their boundary. One point: 3 + 4 + "type", array, two numbers.
    const auto point = Shp(1, {Point(1, 2)});
    shapefile::Limits limits;
    std::uint64_t nodes = 0;
    while (limits.maximumNodes = ++nodes, CodeOf(point, limits) != "ok") Check(CodeOf(point, limits) == "item_limit" && nodes < 100, "node limit code");
    Check(nodes >= 11 && nodes <= 13, "node limit boundary moved: " + std::to_string(nodes));
    limits = {};
    limits.maximumSourceBytes = point.size();
    Equal(CodeOf(point, limits), "ok", "source limit boundary");
    --limits.maximumSourceBytes;
    Equal(CodeOf(point, limits), "source_limit", "source limit");
    // One-point rings are refused before the ring lists are built.
    limits.maximumSourceBytes = 1u << 20;
    limits.maximumNodes = 1000;
    limits.maximumModelBytes = 100'000;
    Equal(CodeOf(Shp(5, {Multi(5, std::vector<Line>(5000, Line(1)))}), limits), "item_limit", "tiny rings");
    limits = {};
    limits.maximumModelBytes = 1000;
    Equal(CodeOf(good, limits), "model_limit", "model limit");
}

const std::vector<File> twoPoints{Point(1, 2), Point(3, 4)};
std::vector<Entry> Members(const File& dbf, const std::string& cpg = "", const std::string& stem = "a") {
    std::vector<Entry> out{{stem + ".shp", Shp(1, twoPoints)}, {stem + ".shx", Shx(1, twoPoints)}, {stem + ".dbf", dbf}};
    if (!cpg.empty()) out.push_back({stem + ".cpg", Out{}.text(cpg).bytes});
    return out;
}
std::string Properties(const shapefile::DecodeResult& decoded) {
    if (!decoded) return "error:" + decoded.failure->code;
    std::string out;
    for (const auto& feature : decoded.collection.object[1].value.array) {
        if (!out.empty()) out += ' ';
        Json(out, feature.object[2].value);
    }
    return out;
}
std::string One(char type, const std::string& text, unsigned decimals = 0, std::string_view counter = {}) {
    const auto file = ZipOf(Members(DbfOf({{"F", type, static_cast<unsigned>(text.size()), decimals}}, {" " + text}), "UTF-8"));
    const auto decoded = shapefile::DecodeZip(file);
    auto out = decoded ? Json(decoded.collection.object[1].value.array[0].object[2].value.object[0].value) : "error:" + decoded.failure->code;
    if (!counter.empty()) out += "/" + Reported(decoded.report, counter);
    return out;
}
void Attributes() {
    Equal(One('N', "   42"), "42", "integer");
    Equal(One('N', "+42 "), "42", "plus sign");
    Equal(One('N', "-9223372036854775808"), "-9223372036854775808", "smallest integer");
    Equal(One('N', "18446744073709551615"), "18446744073709551615", "unsigned integer");
    Equal(One('N', "18446744073709551616", 0, "integers_rounded"), "18446744073709551616/1", "integer beyond 64 bits");
    Equal(One('N', "2.0"), "2", "whole number with a point in an integer field");
    Equal(One('N', "2.5"), "2.5", "fraction in an integer field");
    Equal(One('N', " 0.1000", 4), "0.1", "decimal");
    Equal(One('F', "1.5e+003"), "1500", "float");
    Equal(One('N', "     "), "null", "blank number");
    Equal(One('N', "*****", 0, "numbers_overflowed"), "null/1", "overflow marks");
    for (const char* text : {"1,5", "abc", "nan", "inf", "1e999", "--1", "+-1", "1 2"}) Equal(One('N', text, 2, "numbers_invalid"), "null/1", "invalid number");
    Equal(One('N', std::string("7\0junk", 6)), "7", "number ended by NUL");
    for (const char c : std::string("TtYy1")) Equal(One('L', std::string(1, c)), "true", "true");
    for (const char c : std::string("FfNn0")) Equal(One('L', std::string(1, c)), "false", "false");
    Equal(One('L', "?") + One('L', " ") + One('L', std::string(1, '\0')), "nullnullnull", "unknown logical");
    Equal(One('L', "x", 0, "logicals_invalid"), "null/1", "invalid logical");
    Equal(One('D', "20240229"), "\"2024-02-29\"", "date");
    Equal(One('D', "        ") + One('D', "00000000") + One('D', std::string(8, '\0')), "nullnullnull", "empty dates");
    for (const char* text : {"20230229", "20241301", "20240100", "2024-1-1", "19000229", "00000101"}) Equal(One('D', text, 0, "dates_invalid"), std::string("\"") + text + "\"/1", "invalid date");
    Equal(One('C', "  a b  "), "\"  a b\"", "text keeps leading blanks");
    Equal(One('C', "    "), "\"\"", "blank text");
    Equal(One('C', "caf\xc3", 0, "text_cut_characters"), "\"caf\"/1", "UTF-8 cut by the field width");
    Equal(One('C', "caf\xc3 "), "error:invalid_text", "invalid UTF-8");
    for (const char type : std::string("MBIOT@+GPYXW07")) Equal(One(type, "    "), "error:unsupported_field_type", "field type");

    // Encodings: .cpg first, then the language driver, then what the bytes say.
    struct Case { std::string cpg; unsigned driver; std::string bytes, expected, name, source; };
    const std::vector<Case> cases{
        {"UTF-8", 0x57, "\xc3\xa9  ", "\xc3\xa9", "utf-8", "cpg"},
        {"1252", 0, "\x80\xe9  ", "\xe2\x82\xac\xc3\xa9", "windows-1252", "cpg"},
        {"ANSI 1250", 0, "\xb9\xe8  ", "\xc4\x85\xc4\x8d", "windows-1250", "cpg"},
        {"windows-1251\r\n", 0, "\xc6\xff  ", "\xd0\x96\xd1\x8f", "windows-1251", "cpg"},
        {"OEM 437", 0, "\x82\xe1  ", "\xc3\xa9\xc3\x9f", "cp437", "cpg"},
        {"ISO-8859-1", 0, "\xe9\x80  ", "\xc3\xa9\xc2\x80", "iso-8859-1", "cpg"},
        {"88591", 0, "\xe9   ", "\xc3\xa9", "iso-8859-1", "cpg"},
        {"", 0x57, "\xe9   ", "\xc3\xa9", "windows-1252", "language_driver"},
        {"", 0x03, "\xe9   ", "\xc3\xa9", "windows-1252", "language_driver"},
        {"", 0x01, "\x82   ", "\xc3\xa9", "cp437", "language_driver"},
        {"", 0xc8, "\xe8   ", "\xc4\x8d", "windows-1250", "language_driver"},
        {"", 0xc9, "\xc6   ", "\xd0\x96", "windows-1251", "language_driver"},
        {"", 0, "\xc3\xa9  ", "\xc3\xa9", "utf-8", "assumed"},
        {"", 0, "\xe9   ", "\xc3\xa9", "windows-1252", "assumed"},
        {"", 0, "caf\xe9", "caf\xc3\xa9", "windows-1252", "assumed"},
        {"<!DOCTYPE html>\n<html><body>Not found</body></html>", 0x57, "\xe9   ", "\xc3\xa9", "windows-1252", "language_driver"},
        {"", 0x4d, "abcd", "abcd", "cp936", "language_driver"},
    };
    for (const auto& c : cases) {
        const auto decoded = shapefile::DecodeZip(ZipOf(Members(DbfOf({{"T", 'C', 4}}, {" " + c.bytes, " x   "}, c.driver), c.cpg)));
        Equal(Properties(decoded), "{\"T\":\"" + c.expected + "\"} {\"T\":\"x\"}", "encoding " + c.name);
        Check(Reported(decoded.report, "encoding") == c.name && Reported(decoded.report, "encoding_source") == c.source, "encoding report " + c.name);
    }
    const auto gbk = ZipOf(Members(DbfOf({{"T", 'C', 4}}, {" \xc4\xe3  ", " x   "}, 0x4d)));
    Equal(Properties(shapefile::DecodeZip(gbk)), "error:unsupported_encoding", "code page without a table");
    shapefile::Options options;
    options.encoding = shapefile::Encoding::windows1252;
    Equal(Properties(shapefile::DecodeZip(gbk, options)), "{\"T\":\"\xc3\x84\xc3\xa3\"} {\"T\":\"x\"}", "encoding option");
    Check(Reported(shapefile::DecodeZip(ZipOf(Members(DbfOf({{"T", 'C', 1}}, {" \x81", " x"}), "1252"))).report, "text_undefined_characters") == "1", "undefined byte count");

    // Rows: deleted ones keep the alignment; the longer side is kept whole.
    const std::vector<Field> id{{"ID", 'N', 2}};
    auto decoded = shapefile::DecodeZip(ZipOf(Members(DbfOf(id, {"* 1", "  2"}))));
    Equal(Properties(decoded), R"(null {"ID":2})", "deleted record");
    Check(Reported(decoded.report, "deleted_records") == "1", "deleted count");
    decoded = shapefile::DecodeZip(ZipOf(Members(DbfOf(id, {"  1"}))));
    Equal(Properties(decoded), R"({"ID":1} null)", "missing attribute row");
    Check(Reported(decoded.report, "shapes_without_attributes") == "1", "missing row count");
    decoded = shapefile::DecodeZip(ZipOf(Members(DbfOf(id, {"  1", "  2", "  3"}))));
    Equal(Json(decoded.collection.object[1].value.array[2]), R"({"type":"Feature","geometry":null,"properties":{"ID":3}})", "missing shape");
    Check(Reported(decoded.report, "attributes_without_shapes") == "1", "missing shape count");
    // Field names: repeated ones are renamed, never merged.
    decoded = shapefile::DecodeZip(ZipOf(Members(DbfOf({{"A", 'N', 1}, {"A", 'N', 1}, {"A_1", 'N', 1}}, {" 123", " 456"}))));
    Equal(Properties(decoded), R"({"A":1,"A_1":2,"A_1_1":3} {"A":4,"A_1":5,"A_1_1":6})", "repeated field names");
    Check(Reported(decoded.report, "fields_renamed") == "2", "renamed count");
    // Text wider than 255 bytes keeps its high byte in the decimal count.
    auto wide = DbfOf({{"W", 'C', 300}}, {" " + std::string(300, 'w'), " " + std::string(300, 'v')});
    wide[32 + 17] = std::byte{1};
    Equal(Properties(shapefile::DecodeZip(ZipOf(Members(wide)))), "{\"W\":\"" + std::string(300, 'w') + "\"} {\"W\":\"" + std::string(300, 'v') + "\"}", "wide text");

    const auto table = DbfOf({{"ID", 'N', 2}, {"T", 'C', 3}}, {"  1abc", "  2def"});
    const auto code = [&](const File& dbf) {
        const auto r = shapefile::DecodeZip(ZipOf(Members(dbf)));
        return r ? std::string("ok") : r.failure->code;
    };
    for (std::size_t cut = 0; cut + 1 < table.size(); ++cut) Check(code(File(table.begin(), table.begin() + std::ptrdiff_t(cut))) != "ok", "truncated table accepted");
    Equal(code(File(table.begin(), table.end() - 1)), "ok", "missing end marker");
    for (const unsigned version : {0u, 1u, 2u, 4u, 0x8cu, 0xffu}) {
        auto bad = table;
        bad[0] = std::byte(version);
        Equal(code(bad), "unsupported_dbf_version", "table version");
    }
    auto bad = table;
    bad[32 + 64] = std::byte{0x0a}; // the terminator after a line-ending conversion
    Equal(code(bad), "ok", "other terminator");
    bad = table; SetLe32(bad, 4, 0xffffffffu);
    Equal(code(bad), "truncated", "row count");
    // Rows the header does not count are reported; padding is not.
    bad = table; SetLe32(bad, 4, 1);
    auto partial = shapefile::DecodeZip(ZipOf(Members(bad)));
    Check(bool(partial) && Reported(partial.report, "attribute_bytes_after_last_record") == "6", "uncounted rows not reported");
    bad = table; bad.resize(bad.size() + 50);
    partial = shapefile::DecodeZip(ZipOf(Members(bad)));
    Check(bool(partial) && Reported(partial.report, "attribute_bytes_after_last_record").empty(), "padding reported");
    // Fields without width make the work per row independent of the file size.
    std::vector<Field> hollow(1000, Field{"Z", 'C', 0});
    Equal(code(DbfOf(hollow, std::vector<std::string>(2'000'000, " "))), "item_limit", "rows of empty fields");
    Equal(code(DbfOf(hollow, std::vector<std::string>(200'000, " "))), "item_limit", "values of empty fields");
    bad = table; bad[10] = std::byte{0};
    Equal(code(bad), "invalid_dbf_header", "record length");
    bad = table; bad[10] = std::byte{5};
    Equal(code(bad), "invalid_dbf_header", "record shorter than its fields");
}

void Archives() {
    const auto table = DbfOf({{"ID", 'N', 2}}, {"  1", "  2"});
    const std::string expected = R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"Point","coordinates":[1,2]},"properties":{"ID":1}},{"type":"Feature","geometry":{"type":"Point","coordinates":[3,4]},"properties":{"ID":2}}]})";
    Equal(Collection(shapefile::DecodeZip(ZipOf(Members(table)))), expected, "zipped shapefile");
    auto wide = Members(table);
    for (auto& e : wide) e.wide = true;
    Equal(Collection(shapefile::DecodeZip(ZipOf(wide))), expected, "ZIP64 sizes");
    Equal(Collection(shapefile::DecodeZip(ZipOf(wide, true))), expected, "ZIP64 end record");

    // Layers: by name, by path, ambiguous, unknown; case is folded; macOS forks are not layers.
    std::vector<Entry> several;
    const auto add = [&](const std::string& stem, const std::string& id) {
        for (auto& e : Members(DbfOf({{"ID", 'N', 2}}, {"  " + id, "  0"}), "", stem)) several.push_back(std::move(e));
    };
    add("two/Roads", "2"); add("one/roads", "1"); add("one/Lakes", "3");
    several.push_back({"__MACOSX/one/._Aaa.shp", Shp(1, {})});
    several.push_back({"readme.txt", Out{}.text("hello").bytes});
    const auto zip = ZipOf(several);
    const auto pick = [&](const std::string& layer) {
        shapefile::Options options;
        options.layer = layer;
        return shapefile::DecodeZip(zip, options);
    };
    Equal(Properties(pick("")), R"({"ID":3} {"ID":0})", "first layer by name");
    Equal(Properties(pick("Roads")), R"({"ID":2} {"ID":0})", "layer by base name");
    Equal(Properties(pick("ONE/ROADS")), R"({"ID":1} {"ID":0})", "layer by path, any case");
    Equal(Properties(pick("ROADS")), "error:ambiguous_layer", "ambiguous layer");
    Equal(Properties(pick("rivers")), "error:layer_not_found", "unknown layer");
    const auto report = pick("").report;
    Check(Reported(report, "layer") == "one/Lakes" && Reported(report, "layer_count") == "3" && Reported(report, "layer_not_converted") == "one/roads"
        && Reported(report, "other_files_ignored") == "2", "layer report");

    // Missing members.
    auto less = Members(table);
    less.erase(less.begin() + 1);
    Equal(Collection(shapefile::DecodeZip(ZipOf(less))), expected, "no index");
    less.pop_back();
    const auto bare = shapefile::DecodeZip(ZipOf(less));
    Equal(Properties(bare), "{} {}", "no table");
    Check(Reported(bare.report, "attributes_missing") == "true" && Reported(bare.report, "index_missing") == "true", "missing member report");
    Equal(Collection(shapefile::DecodeZip(ZipOf({{"a.dbf", table}}))), "error:no_shapefile", "no main file");
    Equal(Collection(shapefile::DecodeZip(ZipOf({}))), "error:no_shapefile", "empty archive");
    less = Members(table);
    less.push_back({"A.SHP", Shp(1, {})});
    Equal(Collection(shapefile::DecodeZip(ZipOf(less))), "error:duplicate_member", "duplicate member");

    // The index is authoritative when usable: a gap in the main file, a removed shape, a reordering.
    const auto indexed = [&](const File& shp, const File& shx) { return shapefile::DecodeZip(ZipOf({{"a.shp", shp}, {"a.shx", shx}})); };
    const auto shapes = [&](const shapefile::DecodeResult& r) {
        if (!r) return "error:" + r.failure->code;
        std::string out;
        for (const auto& f : r.collection.object[1].value.array) Json(out, f.object[1].value.object.empty() ? f.object[1].value : f.object[1].value.object[1].value);
        return out;
    };
    const auto shp = Shp(1, twoPoints), shx = Shx(1, twoPoints);
    auto changed = shx;
    SetBe32(changed, 100, 50 + 14); SetBe32(changed, 108, 50);
    Equal(shapes(indexed(shp, changed)), "[3,4][1,2]", "reordered index");
    changed = shx; SetBe32(changed, 100, 0); SetBe32(changed, 104, 0);
    auto result = indexed(shp, changed);
    Equal(shapes(result), "null[3,4]", "removed shape");
    Check(Reported(result.report, "records_outside_index") == "1", "record outside the index");
    result = indexed(shp, Shx(1, {}));
    Equal(shapes(result), "[1,2][3,4]", "index without records");
    Check(Reported(result.report, "index_ignored") == "lists_no_records", "index without records not reported");
    changed = shp; SetBe32(changed, 24, 50);
    result = indexed(changed, shx);
    Equal(shapes(result), "[1,2][3,4]", "good index beside an unfinished header");
    Check(Reported(result.report, "trailing_bytes_ignored").empty(), "converted records reported as ignored");
    Equal(shapes(indexed(changed, Shx(1, {}))), "error:invalid_header", "unfinished main and index files");
    Out gap;
    gap.add(File(shp.begin(), shp.begin() + 128)).pad(10).add(File(shp.begin() + 128, shp.end()));
    SetBe32(gap.bytes, 24, static_cast<std::uint32_t>(gap.bytes.size() / 2));
    changed = shx; SetBe32(changed, 108, 50 + 14 + 5);
    Equal(shapes(indexed(gap.bytes, changed)), "[1,2][3,4]", "gap between records");
    struct Bad { std::size_t at; std::uint32_t value; std::string reason; };
    for (const auto& [at, value, reason] : std::vector<Bad>{{0, 1, "not_an_index"}, {24, 51, "invalid_length"}, {24, 0xffffffffu, "invalid_length"},
             {100, 0xffffffffu, "offset_out_of_range"}, {100, 10, "offset_out_of_range"}, {100, 52, "offset_not_a_record"}, {108, 50, ""}}) {
        changed = shx; SetBe32(changed, at, value);
        result = indexed(shp, changed);
        if (reason.empty()) Equal(shapes(result), "[1,2][1,2]", "index naming a record twice");
        else {
            Equal(shapes(result), "[1,2][3,4]", "unusable index");
            Check(Reported(result.report, "index_ignored") == reason, "index problem " + Reported(result.report, "index_ignored"));
        }
    }
    // Many entries naming one large record are refused, so an index cannot multiply the output.
    std::vector<File> big{Multi(8, {Line(100)})};
    Out bomb;
    bomb.add(MainHeader(8, 100 + 8 * 50));
    for (int i = 0; i < 50; ++i) bomb.be32(50).be32(820);
    result = indexed(Shp(8, big), bomb.bytes);
    Check(bool(result) && Reported(result.report, "index_ignored") == "overlapping_records" && Reported(result.report, "features") == "1", "index bomb");

    // Projections are reported, never applied.
    const auto projection = [&](const std::string& wkt) { return shapefile::DecodeZip(ZipOf({{"a.shp", shp}, {"a.dbf", table}, {"a.prj", Out{}.text(wkt).bytes}})).report; };
    const std::string wgs = R"(GEOGCS["GCS_WGS_1984",DATUM["D_WGS_1984",SPHEROID["WGS_1984",6378137.0,298.257223563]],PRIMEM["Greenwich",0.0],UNIT["Degree",0.0174532925199433]])";
    for (const auto& text : {wgs, "\xef\xbb\xbf" + wgs + "\r\n", std::string(R"(GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]]])"),
             std::string(R"(GEOGCRS["WGS 84",ENSEMBLE["World Geodetic System 1984 ensemble",MEMBER["x"]]])")}) {
        const auto r = projection(text);
        Check(Reported(r, "crs_wgs84") == "true" && Reported(r, "warning").empty(), "WGS 84 not recognised");
    }
    Check(Reported(projection(wgs), "crs_wkt") == wgs && Reported(projection(wgs), "crs_name") == "GCS_WGS_1984", "WKT report");
    for (const auto& text : {R"(PROJCS["WGS_1984_UTM_Zone_33N",)" + wgs + R"(,PROJECTION["Transverse_Mercator"]])",
             std::string(R"(GEOGCS["NAD83",DATUM["North_American_Datum_1983"]])"), std::string(R"(GEOGCS["WGS 72",DATUM["WGS_1972"]])"), std::string("garbage"), std::string(" ")})
        Check(Reported(projection(text), "crs_wgs84") == "false" && !Reported(projection(text), "warning").empty(), "missing projection warning");
    Check(!Reported(shapefile::DecodeZip(ZipOf(Members(table))).report, "warning").empty(), "missing .prj warning");

    // ZIP rejections.
    const auto zipCode = [&](std::vector<Entry> entries, const shapefile::Limits& limits = {}) {
        const auto r = shapefile::DecodeZip(ZipOf(entries), {}, limits);
        return r ? std::string("ok") : r.failure->code;
    };
    auto entries = Members(table);
    entries[0].flags = 1;
    Equal(zipCode(entries), "zip_encrypted", "encrypted member");
    entries = Members(table); entries[0].method = 12;
    Equal(zipCode(entries), "zip_unsupported", "bzip2 member");
    entries = Members(table); entries[0].expanded = 4;
    Equal(zipCode(entries), "zip_malformed", "stored size mismatch");
    entries = Members(table); entries[0].method = 8;
    Equal(zipCode(entries), "zip_corrupt_member", "garbage deflate stream");
    entries = Members(table); entries[0].method = 8; entries[0].expanded = 400'000'000;
    Equal(zipCode(entries), "zip_malformed", "impossible ratio");
    // Members of other layers are not read, so their problems do not matter.
    entries = Members(table); entries.push_back({"b.shp", {}, 1, 99});
    Equal(zipCode(entries), "ok", "encrypted other layer");
    auto file = ZipOf(Members(table));
    file[40] ^= std::byte{1};
    Equal(Collection(shapefile::DecodeZip(file)), "error:zip_corrupt_member", "checksum");
    shapefile::Limits limits;
    std::uint64_t total = 0;
    for (const auto& e : Members(table)) total += e.bytes.size();
    limits.maximumExpandedBytes = total;
    Equal(zipCode(Members(table), limits), "ok", "expansion limit boundary");
    --limits.maximumExpandedBytes;
    Equal(zipCode(Members(table), limits), "expansion_limit", "expansion limit");
    limits = {};
    limits.maximumZipEntries = 3;
    Equal(zipCode(Members(table), limits), "ok", "entry limit boundary");
    --limits.maximumZipEntries;
    Equal(zipCode(Members(table), limits), "zip_entry_limit", "entry limit");
}

bool Finite(const models::Value& value) {
    if (value.kind == models::ValueKind::real) return std::isfinite(value.real);
    for (const auto& v : value.array) if (!Finite(v)) return false;
    for (const auto& m : value.object) if (!Finite(m.value)) return false;
    return true;
}
struct Random {
    std::uint64_t state;
    std::uint32_t next() {
        state ^= state << 13; state ^= state >> 7; state ^= state << 17;
        return static_cast<std::uint32_t>(state >> 16);
    }
};
void Mutate(File& file, Random& random) {
    static constexpr std::uint32_t special[] = {0, 1, 0x7f, 0xff, 0x7fffffff, 0x80000000u, 0xffffffffu, 100, 50};
    for (auto edits = 1 + random.next() % 6; edits && !file.empty(); --edits) {
        const auto at = random.next() % file.size();
        switch (random.next() % 5) {
        case 0: file[at] = static_cast<std::byte>(random.next()); break;
        case 1: file[at] ^= static_cast<std::byte>(1u << (random.next() % 8)); break;
        case 2: if (at + 4 <= file.size()) SetLe32(file, at, special[random.next() % std::size(special)]); break;
        case 3: if (at + 4 <= file.size()) SetBe32(file, at, special[random.next() % std::size(special)]); break;
        default: file.resize(random.next() % 4 ? file.size() : at); break;
        }
    }
}
void Mutations() {
    // Members are mutated before they are packed, so that the checksum does not hide them.
    const auto table = DbfOf({{"ID", 'N', 4, 1}, {"T", 'C', 6}, {"L", 'L', 1}, {"D", 'D', 8}, {"F", 'F', 7, 2}},
        {"  1.5caf\xc3\xa9 T20240229   1.25", "*   2abcdefF********1e5    "}, 0);
    const std::vector<File> records{Multi(15, {outer, hole, Scaled(outer, 1, 20, 0)}, M::some), Null()};
    const std::vector<File> lines{Multi(13, {outer, hole}, M::some), Multi(13, {})};
    const std::string prj = R"(GEOGCS["GCS_WGS_1984",DATUM["D_WGS_1984"]])";
    std::vector<std::vector<Entry>> seeds{
        {{"a.shp", Shp(15, records)}, {"a.shx", Shx(15, records)}, {"a.dbf", table}, {"a.prj", Out{}.text(prj).bytes}, {"a.cpg", Out{}.text("1252").bytes}},
        {{"a.shp", Shp(13, lines)}, {"a.shx", Shx(13, lines)}, {"a.dbf", table}}};
    Random random{0x9e3779b97f4a7c15ull};
    unsigned accepted = 0;
    const auto test = [&](const shapefile::DecodeResult& decoded, const shapefile::DecodeResult& again) {
        Check(Collection(decoded) == Collection(again) && decoded.report == again.report, "decoding is not deterministic");
        if (decoded) {
            ++accepted;
            Check(Finite(decoded.collection) && decoded.collection.object.size() == 2, "mutated file gave an invalid tree");
        } else Check(!decoded.failure->code.empty() && !decoded.failure->message.empty(), "untyped failure");
    };
    for (int round = 0; round < 40'000; ++round) {
        auto entries = seeds[random.next() % seeds.size()];
        auto& victim = entries[random.next() % entries.size()];
        Mutate(victim.bytes, random);
        const auto zip = ZipOf(entries);
        test(shapefile::DecodeZip(zip), shapefile::DecodeZip(zip));
        test(shapefile::DecodeShp(entries[0].bytes), shapefile::DecodeShp(entries[0].bytes));
    }
    Check(accepted > 1000, "mutation sweep never accepted a file");
    registry::Registry formats;
    arken_fmt_shapefile_register(formats);
    const auto& packed = formats.samples()[2].bytes;
    for (std::size_t cut = 0; cut < packed.size(); ++cut) Check(!shapefile::DecodeZip(std::span(packed).first(cut)), "truncated archive accepted");
    for (int round = 0; round < 40'000; ++round) {
        auto zip = packed;
        Mutate(zip, random);
        test(shapefile::DecodeZip(zip), shapefile::DecodeZip(zip));
        (void)shapefile::LooksLikeShapefileZip(zip);
    }
}

void Adversarial() {
    // Interleaved rings whose boxes all contain each other: quadratic without the step budget.
    std::vector<Line> rings;
    for (int i = 0; i < 20'000; ++i) rings.push_back(Scaled(outer, 1 + i * 0.001, -i * 0.001, -i * 0.001));
    for (int i = 0; i < 20'000; ++i) rings.push_back(Reversed(Scaled(outer, 0.1, 1 + i * 1e-5, 1)));
    const auto file = Shp(5, {Multi(5, rings)});
    shapefile::Limits limits;
    limits.maximumNodes = 10'000'000;
    limits.maximumModelBytes = 1ull << 31;
    limits.maximumAssemblySteps = 200'000'000; // a fifth of the default, for sanitizer builds
    const auto started = std::chrono::steady_clock::now();
    const auto decoded = shapefile::DecodeShp(file, {}, limits);
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    Check(!decoded && decoded.failure->code == "polygon_complexity_limit", "quadratic assembly not bounded");
    std::printf("adversarial assembly stopped after %.2f s\n", seconds);
}

void Registry() {
    registry::Registry formats;
    arken_fmt_shapefile_register(formats);
    Check(formats.formatForFileName("Roads.SHP")->id == "shp" && formats.formatForFileName("a.shz")->id == "shapezip"
        && formats.formatForFileName("a.shp.zip")->id == "shapezip" && !formats.formatForFileName("a.zip"), "extension lookup");
    // A stand-in for the JSON writer another capsule registers for the data model.
    registry::FormatInfo info;
    info.id = "tree"; info.name = "tree"; info.family = "data"; info.extensions = {"tree"}; info.mediaType = "text/plain";
    formats.addFormat(info);
    registry::Encoder encoder;
    encoder.format = "tree"; encoder.model = "data";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const char c : Json(registry::ModelAs<models::Value>(model))) out.bytes.push_back(static_cast<std::byte>(c));
        return out;
    };
    formats.addEncoder(encoder);
    const auto text = [](const registry::Registry::Conversion& c) {
        return c ? std::string(reinterpret_cast<const char*>(c.bytes.data()), c.bytes.size()) : "error:" + c.failure->code;
    };
    const std::vector<std::string> expected{
        R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"MultiPolygon","coordinates":[[[[0,0],[0,10],[10,10],[10,0],[0,0]],[[2,2],[4,2],[4,4],[2,4],[2,2]]],[[[20,0],[20,5],[25,5],[20,0]]]]},"properties":{}}]})",
        R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"MultiLineString","coordinates":[[[1.5,2.5,3],[4,5,6]],[[7,8,9],[10,11,12]]]},"properties":{}}]})",
        "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[2.25,48.5]},\"properties\":{\"NAME\":\"P\xc3\xa4rnu\",\"POP\":12345,\"AREA\":1.25,\"OK\":true,\"SEEN\":\"2024-02-29\"}},"
        "{\"type\":\"Feature\",\"geometry\":null,\"properties\":{\"NAME\":\"B\",\"POP\":null,\"AREA\":null,\"OK\":null,\"SEEN\":null}}]}"};
    Check(formats.samples().size() == expected.size(), "sample count");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& sample = formats.samples()[i];
        const auto converted = formats.convert(sample.format, "tree", sample.bytes);
        Equal(text(converted), expected[i], "sample " + sample.name);
        Check(converted.route == "decode:data:encode", "route");
        for (const auto* id : {"shp", "shapezip"}) Check(formats.format(id)->sniff(sample.bytes) == (sample.format == id), "sniff");
        for (const auto& decoder : formats.decoders()) {
            if (decoder.format != sample.format) continue;
            for (const auto& spec : decoder.options) {
                registry::Options options;
                options.set(spec.name, spec.defaultValue);
                Equal(text(formats.convert(sample.format, "tree", sample.bytes, options)), expected[i], "default of option " + spec.name);
                options.set(spec.name, "bogus");
                Equal(text(formats.convert(sample.format, "tree", sample.bytes, options)), spec.name == "layer" ? "error:layer_not_found" : "error:invalid_options", "bad option value");
            }
        }
    }
    const auto& zip = formats.samples()[2].bytes;
    registry::Options options;
    options.set("layer", "places");
    Equal(text(formats.convert("shapezip", "tree", zip, options)), expected[2], "layer option");
    options = {};
    options.set("encoding", "windows-1251");
    Check(text(formats.convert("shapezip", "tree", zip, options)).find("P\xd0\x93\xc2\xa4rnu") != std::string::npos, "encoding option");
    options = {};
    options.set("layer", "x");
    Equal(text(formats.convert("shp", "tree", formats.samples()[0].bytes, options)), "error:invalid_options", "undeclared option");
    registry::Limits limits;
    limits.maximumItems = 10;
    Equal(text(formats.convert("shapezip", "tree", zip, {}, limits)), "error:item_limit", "registry item limit");
}

int Dump(int argc, char** argv) {
    markReals = true;
    std::ifstream in(argv[3], std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto bytes = std::as_bytes(std::span(data));
    shapefile::Options options;
    if (argc > 4) options.layer = argv[4];
    shapefile::Limits limits; // corpus files are larger than one server conversion admits
    limits.maximumSourceBytes = 1ull << 30;
    limits.maximumNodes = 50'000'000;
    limits.maximumModelBytes = 8ull << 30;
    const auto decoded = std::string_view(argv[2]) == "shp" ? shapefile::DecodeShp(bytes, options, limits) : shapefile::DecodeZip(bytes, options, limits);
    std::string out = "{";
    if (!decoded) {
        out += "\"error\":";
        Quote(out, decoded.failure->code);
    } else {
        out += "\"report\":[";
        for (const auto& [name, value] : decoded.report) {
            if (out.back() != '[') out += ',';
            out += '[';
            Quote(out, name);
            out += ',';
            Quote(out, value);
            out += ']';
        }
        out += "],\"collection\":";
        Json(out, decoded.collection);
    }
    out += "}\n";
    std::fwrite(out.data(), 1, out.size(), stdout);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(shapefile::revision).c_str());
            return 0;
        }
    // --json shp|shapezip FILE [LAYER]: used by oracle_pyshp.py.
    if (argc >= 4 && !std::strcmp(argv[1], "--json")) return Dump(argc, argv);
    try {
        Shapes();
        Assembly();
        ShpRejections();
        Attributes();
        Archives();
        Registry();
        Adversarial();
        Mutations();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Shapefile format checks passed: %u\n", checks);
    return 0;
}
