#include "arken_fmt_geo_v1/geo_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>

// GPX 1.0 and 1.1 reader, GPX 1.1 writer.
namespace arken::fmt::geo {
namespace detail {
namespace {
using Node = std::uint32_t;
// Properties without a GPX element are written to, and read back from, <extensions> in this
// namespace, with their JSON type.
constexpr std::string_view propertyNamespace = "urn:arken:convert:properties:1";
constexpr std::size_t maximumColumns = 128;

enum class Kind { text, real, integer, time, fix };
struct Field {
    std::string_view name;
    Kind kind;
};
// Children of wpt, rtept and trkpt in schema order (links follow src).
constexpr std::array<Field, 18> pointFields{{{"time", Kind::time}, {"magvar", Kind::real}, {"geoidheight", Kind::real}, {"name", Kind::text},
    {"cmt", Kind::text}, {"desc", Kind::text}, {"src", Kind::text}, {"links", Kind::text}, {"sym", Kind::text}, {"type", Kind::text},
    {"fix", Kind::fix}, {"sat", Kind::integer}, {"hdop", Kind::real}, {"vdop", Kind::real}, {"pdop", Kind::real},
    {"ageofdgpsdata", Kind::real}, {"dgpsid", Kind::integer}, {"ele", Kind::real}}};
// Children of rte and trk in schema order.
constexpr std::array<Field, 7> lineFields{{{"name", Kind::text}, {"cmt", Kind::text}, {"desc", Kind::text}, {"src", Kind::text},
    {"links", Kind::text}, {"number", Kind::integer}, {"type", Kind::text}}};

class GpxReader {
public:
    GpxReader(const XmlDocument& document, Budget& budget, Counts& counts, Shape& shape)
        : doc_(document), budget_(budget), counts_(counts), shape_(shape) {}

    std::string_view version() const noexcept { return version_; }

    Value run() {
        if (doc_.nodes[0].name != "gpx") Fail("not_gpx", "The XML root element is not gpx.");
        const auto space = doc_.space(0);
        const auto declared = doc_.attribute(0, "version");
        if (space.ends_with("/GPX/1/0") || (!space.ends_with("/GPX/1/1") && declared && Trim(*declared) == "1.0")) version_ = "1.0";
        if (declared && Trim(*declared) != "1.0" && Trim(*declared) != "1.1")
            Fail("unsupported_version", "Only GPX 1.0 and GPX 1.1 are supported.");
        budget_.take(3, 64);
        auto collection = Value::Object();
        Put(collection, "type", Value::Text("FeatureCollection"));
        features_ = Value::Array();
        Properties metadata(budget_, counts_);
        if (const auto creator = doc_.attribute(0, "creator"); creator && !creator->empty()) metadata.add("creator", MakeText(budget_, *creator));
        std::vector<Node> links;
        std::optional<Value> bounds;
        const auto describe = [&](Node child) { // GPX 1.0 keeps these directly below gpx
            const auto name = doc_.nodes[child].name;
            if (name == "name" || name == "desc" || name == "keywords") {
                metadata.add(name, leaf(child));
            } else if (name == "time") {
                metadata.add(name, typed(child, Kind::time));
            } else if (name == "author") {
                author(child, metadata);
            } else if (name == "email") {
                metadata.add("author_email", leaf(child));
            } else if (name == "link" || name == "url" || name == "urlname") {
                links.push_back(child);
            } else if (name == "bounds" && !bounds) {
                bounds = this->bounds(child);
            } else {
                counts_.add("metadata_elements_dropped");
            }
        };
        doc_.eachChild(0, [&](Node child) {
            const auto name = doc_.nodes[child].name;
            if (!gpx(child)) {
                counts_.add("elements_dropped");
            } else if (name == "wpt") {
                waypoint(child);
            } else if (name == "rte") {
                route(child);
            } else if (name == "trk") {
                track(child);
            } else if (name == "metadata") {
                doc_.eachChild(child, describe);
            } else if (name == "extensions") {
                counts_.add("file_extensions_dropped");
            } else {
                describe(child);
            }
        });
        if (!links.empty()) metadata.add("links", linkList(links));
        if (bounds) Put(collection, "bbox", std::move(*bounds));
        auto described = metadata.take();
        if (!described.object.empty()) Put(collection, "metadata", std::move(described));
        Put(collection, "features", std::move(features_));
        counts_.add("positions_out_of_range", outOfRange_);
        return collection;
    }

private:
    struct Columns {
        std::vector<std::string> names;
        std::vector<std::vector<Value>> cells; // current line, one list per name
        std::vector<Value> lines;              // finished lines per name (tracks)
        std::unordered_map<std::string, std::size_t> index;
    };

    // In the namespace of the root element; without a declaration, under the same prefix as the root.
    [[nodiscard]] bool gpx(Node n) const {
        const auto &node = doc_.nodes[n], &root = doc_.nodes[0];
        return node.undeclared == root.undeclared && (!root.undeclared || node.prefix == root.prefix) && doc_.space(n) == doc_.space(0);
    }
    Value leaf(Node n) {
        if (doc_.hasElements(n)) counts_.add("inline_markup_removed");
        return MakeText(budget_, doc_.text(n));
    }
    Value typed(Node n, Kind kind) {
        const auto text = doc_.text(n);
        const auto trimmed = Trim(text);
        if (kind == Kind::real) return TypedText(budget_, "real", text, counts_);
        if (kind == Kind::integer) return TypedText(budget_, "integer", text, counts_);
        if (kind == Kind::time && IsDateTime(trimmed, true)) {
            budget_.take(1, trimmed.size());
            return Value::Timestamp(std::string(trimmed));
        }
        return leaf(n);
    }
    void author(Node n, Properties& metadata) {
        if (!doc_.hasElements(n)) { // GPX 1.0
            metadata.add("author", leaf(n));
            return;
        }
        doc_.eachChild(n, [&](Node child) {
            const auto name = doc_.nodes[child].name;
            const auto id = doc_.attribute(child, "id"), domain = doc_.attribute(child, "domain");
            if (name == "name") {
                metadata.add("author", leaf(child));
            } else if (name == "email" && id && domain) {
                metadata.add("author_email", MakeText(budget_, std::string(*id) + "@" + std::string(*domain)));
            } else {
                counts_.add("metadata_elements_dropped");
            }
        });
    }
    std::optional<Value> bounds(Node n) {
        std::array<double, 4> box{};
        constexpr std::array<std::string_view, 4> names{"minlon", "minlat", "maxlon", "maxlat"};
        for (std::size_t i = 0; i < 4; ++i) {
            const auto text = doc_.attribute(n, names[i]);
            const auto value = text ? ParseReal(*text) : std::nullopt;
            if (!value) {
                counts_.add("invalid_bounds_dropped");
                return std::nullopt;
            }
            box[i] = *value;
        }
        if (box[1] > box[3]) {
            counts_.add("invalid_bounds_dropped");
            return std::nullopt;
        }
        budget_.take(5);
        auto out = Value::Array();
        for (const double v : box) out.array.push_back(Value::Real(v));
        return out;
    }
    // GPX 1.1 link elements, or the GPX 1.0 url and urlname pair, as {href, text, type} objects.
    Value linkList(const std::vector<Node>& nodes) {
        budget_.take(1);
        auto list = Value::Array();
        const auto put = [&](Value& link, std::string_view name, Value value) {
            budget_.take(1, name.size());
            Put(link, std::string(name), std::move(value));
        };
        bool urlOpen = false;
        for (const auto n : nodes) {
            const auto name = doc_.nodes[n].name;
            if (name == "urlname") {
                if (!urlOpen) {
                    counts_.add("elements_dropped");
                    continue;
                }
                put(list.array.back(), "text", leaf(n));
                urlOpen = false;
                continue;
            }
            budget_.take(1);
            auto link = Value::Object();
            if (name == "url") {
                put(link, "href", leaf(n));
                urlOpen = true;
            } else {
                const auto href = doc_.attribute(n, "href");
                put(link, "href", href ? MakeText(budget_, *href) : leaf(n)); // some writers put the address in the text
                bool text = false, type = false;
                doc_.eachChild(n, [&](Node child) {
                    const auto part = doc_.nodes[child].name;
                    if (part == "text" && !text) {
                        put(link, "text", leaf(child));
                        text = true;
                    } else if (part == "type" && !type) {
                        put(link, "type", leaf(child));
                        type = true;
                    } else {
                        counts_.add("elements_dropped");
                    }
                });
                urlOpen = false;
            }
            list.array.push_back(std::move(link));
        }
        return list;
    }

    // Every leaf element below `n` becomes a property under its local name. A name that is
    // repeated within one owner becomes an array.
    void extensions(Node n, Properties& properties, const auto& reserved, std::unordered_map<std::string, std::uint32_t>& seen) {
        for (Node i = n; i < doc_.nodes[n].end; ++i) {
            const auto& node = doc_.nodes[i];
            if (node.isText()) continue;
            if (doc_.space(i) == propertyNamespace && node.name == "property") {
                if (const auto name = doc_.attribute(i, "name")) {
                    properties.add(*name, stored(i));
                    i = node.end - 1;
                    continue;
                }
            }
            std::uint32_t attributes = 0;
            for (auto a = node.firstAttribute; a < node.firstAttribute + node.attributes; ++a)
                attributes += doc_.attributes[a].prefix != "xmlns" && !(doc_.attributes[a].prefix.empty() && doc_.attributes[a].name == "xmlns");
            counts_.add("extension_attributes_dropped", attributes);
            if (i == n && node.name == "extensions") continue;
            const bool leafNode = node.end == i + 1 || (doc_.nodes[i + 1].isText() && doc_.nodes[i + 1].end == node.end);
            if (!leafNode || (node.end == i + 1 && attributes)) continue;
            std::string name(node.name);
            const bool standard = name == "time" || std::any_of(reserved.begin(), reserved.end(), [&](const Field& f) { return f.name == name; });
            if (standard || name == "coordinateProperties") name.insert(0, "extension_");
            auto value = MakeText(budget_, doc_.text(i));
            const auto times = ++seen[name];
            if (times == 1) {
                properties.add(name, std::move(value));
            } else if (auto* existing = properties.find(name)) {
                if (times == 2) {
                    budget_.take(1);
                    auto list = Value::Array();
                    list.array.push_back(std::move(*existing));
                    *existing = std::move(list);
                }
                existing->array.push_back(std::move(value));
            }
        }
    }
    Value stored(Node n) {
        const auto type = doc_.attribute(n, "type").value_or("text");
        const auto text = doc_.text(n);
        if (type == "null") {
            budget_.take(1);
            return Value::Null();
        }
        if (type == "json") {
            Counts ignored;
            return ParseJson(text, budget_, ignored, 8); // the value sits up to eight levels below the collection
        }
        return TypedText(budget_, type, text, counts_);
    }
    // Reads the children of a point, route or track that are not themselves positions.
    template <std::size_t N> Value describe(Node n, const std::array<Field, N>& fields, std::string_view skip) {
        Properties properties(budget_, counts_);
        std::vector<Node> links, others;
        doc_.eachChild(n, [&](Node child) {
            const auto name = doc_.nodes[child].name;
            if (!gpx(child)) {
                others.push_back(child);
            } else if (name == skip) {
                return;
            } else if (name == "link" || name == "url" || name == "urlname") {
                links.push_back(child);
            } else if (const auto* field = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return f.name == name; });
                       field != fields.end() && name != "links") {
                if (properties.has(name)) {
                    counts_.add("repeated_elements_dropped");
                } else {
                    properties.add(name, typed(child, field->kind));
                }
            } else if ((name == "course" || name == "speed") && !properties.has(name)) { // GPX 1.0
                properties.add(name, typed(child, Kind::real));
            } else {
                others.push_back(child);
            }
        });
        if (!links.empty()) properties.add("links", linkList(links));
        std::unordered_map<std::string, std::uint32_t> seen;
        for (const auto other : others) extensions(other, properties, fields, seen);
        return properties.take();
    }
    Value coordinate(Node n) {
        const auto lat = doc_.attribute(n, "lat"), lon = doc_.attribute(n, "lon");
        const auto y = lat ? ParseReal(*lat) : std::nullopt, x = lon ? ParseReal(*lon) : std::nullopt;
        if (!x || !y) Fail("invalid_coordinates", "A GPX point has no numeric 'lat' and 'lon' attributes.");
        const double longitude = x.value_or(0), latitude = y.value_or(0);
        if (std::fabs(longitude) > 180 || std::fabs(latitude) > 90) ++outOfRange_;
        std::optional<double> ele;
        doc_.eachChild(n, [&](Node child) {
            if (!ele && doc_.nodes[child].name == "ele" && gpx(child)) ele = ParseReal(doc_.text(child));
        });
        ++shape_.positions;
        return Position(budget_, longitude, latitude, ele);
    }
    void feature(Value geometry, Value properties) {
        features_.array.push_back(MakeFeature(budget_, std::nullopt, std::move(geometry), std::move(properties)));
        ++shape_.features;
    }
    void waypoint(Node n) {
        auto position = coordinate(n);
        feature(Geometry(budget_, "Point", std::move(position)), describe(n, pointFields, ""));
    }
    // Positions of one rte or trkseg; per-point values go to `columns`.
    Value line(Node n, std::string_view pointName, Columns& columns) {
        budget_.take(1);
        auto positions = Value::Array();
        for (auto& cells : columns.cells) cells.clear();
        doc_.eachChild(n, [&](Node child) {
            if (doc_.nodes[child].name != pointName || !gpx(child)) return;
            auto position = coordinate(child);
            const auto row = positions.array.size();
            auto values = describe(child, pointFields, "");
            for (auto& member : values.object) {
                if (member.name == "ele" && position.array.size() > 2 && IsNumber(member.value)) continue; // the third coordinate
                std::string name = member.name == "time" ? "times" : member.name == "times" ? "point_times" : member.name;
                // Renaming can meet another value of this point; each column holds one value per position.
                for (auto known = columns.index.find(name); known != columns.index.end() && columns.cells[known->second].size() > row;
                     known = columns.index.find(name)) {
                    name.insert(0, "point_");
                    counts_.add("renamed_properties");
                }
                auto [it, added] = columns.index.try_emplace(name, columns.names.size());
                if (added) {
                    if (columns.names.size() >= maximumColumns)
                        Fail("limit_exceeded", "The points of a GPX line carry more distinct values than this conversion admits.");
                    columns.names.push_back(name);
                    columns.cells.emplace_back();
                    columns.lines.push_back(Value::Array());
                }
                fill(columns.cells[it->second], row);
                columns.cells[it->second].push_back(std::move(member.value));
            }
            positions.array.push_back(std::move(position));
        });
        for (auto& cells : columns.cells) fill(cells, positions.array.size());
        return positions;
    }
    void fill(std::vector<Value>& cells, std::size_t size) {
        if (cells.size() >= size) return;
        budget_.take(size - cells.size());
        cells.resize(size);
    }
    void putColumns(Value& properties, Value columns) {
        if (columns.object.empty()) return;
        budget_.take(1, 20);
        for (const auto& member : properties.object) // only an arken property element can hold this name
            if (member.name == "coordinateProperties") Fail("invalid_gpx", "The GPX stores the reserved property coordinateProperties.");
        Put(properties, "coordinateProperties", std::move(columns));
    }
    // A line needs two positions in GeoJSON: a lone one becomes a Point with its own values.
    void lonely(Node n, std::string_view pointName) {
        counts_.add("single_point_lines_as_points");
        --shape_.positions; // read again below
        doc_.eachChild(n, [&](Node child) {
            if (doc_.nodes[child].name == pointName && gpx(child)) waypoint(child);
        });
    }
    void route(Node n) {
        Columns columns;
        auto properties = describe(n, lineFields, "rtept");
        auto positions = line(n, "rtept", columns);
        if (positions.array.size() < 2) {
            const bool lone = !positions.array.empty();
            if (!lone) counts_.add("empty_lines");
            feature(Value::Null(), std::move(properties));
            if (lone) lonely(n, "rtept");
            return;
        }
        auto values = Value::Object();
        for (std::size_t c = 0; c < columns.names.size(); ++c) {
            budget_.take(1, columns.names[c].size());
            auto list = Value::Array();
            list.array = std::move(columns.cells[c]);
            Put(values, columns.names[c], std::move(list));
        }
        putColumns(properties, std::move(values));
        feature(Geometry(budget_, "LineString", std::move(positions)), std::move(properties));
    }
    void track(Node n) {
        Columns columns;
        std::vector<Node> lone;
        auto properties = describe(n, lineFields, "trkseg");
        budget_.take(1);
        auto lines = Value::Array();
        doc_.eachChild(n, [&](Node segment) {
            if (doc_.nodes[segment].name != "trkseg" || !gpx(segment)) return;
            doc_.eachChild(segment, [&](Node child) {
                if (doc_.nodes[child].name != "trkpt" || !gpx(child))
                    counts_.add(doc_.nodes[child].name == "extensions" ? "segment_extensions_dropped" : "elements_dropped");
            });
            auto positions = line(segment, "trkpt", columns);
            if (positions.array.size() < 2) {
                if (positions.array.empty()) {
                    counts_.add("empty_lines");
                } else {
                    lone.push_back(segment);
                }
                return;
            }
            for (std::size_t c = 0; c < columns.names.size(); ++c) {
                auto& finished = columns.lines[c].array;
                while (finished.size() < lines.array.size()) { // earlier segments did not carry this value
                    const auto size = lines.array[finished.size()].array.size();
                    budget_.take(1 + size);
                    auto blank = Value::Array();
                    blank.array.resize(size);
                    finished.push_back(std::move(blank));
                }
                budget_.take(1);
                auto list = Value::Array();
                list.array = std::move(columns.cells[c]);
                columns.cells[c] = {};
                finished.push_back(std::move(list));
            }
            lines.array.push_back(std::move(positions));
        });
        if (lines.array.empty()) {
            if (lone.empty()) counts_.add("tracks_without_positions");
            feature(Value::Null(), std::move(properties));
        } else {
            auto values = Value::Object();
            for (std::size_t c = 0; c < columns.names.size(); ++c) {
                // Values seen only in a segment that became a Point are held there.
                const auto& segments = columns.lines[c].array;
                if (std::all_of(segments.begin(), segments.end(), [](const Value& cells) {
                        return std::all_of(cells.array.begin(), cells.array.end(), [](const Value& v) { return v.kind == ValueKind::null; });
                    }))
                    continue;
                budget_.take(1, columns.names[c].size());
                Put(values, columns.names[c], std::move(columns.lines[c]));
            }
            putColumns(properties, std::move(values));
            feature(Geometry(budget_, "MultiLineString", std::move(lines)), std::move(properties));
        }
        for (const auto segment : lone) lonely(segment, "trkpt");
    }

    const XmlDocument& doc_;
    Budget& budget_;
    Counts& counts_;
    Shape& shape_;
    std::string_view version_ = "1.1";
    Value features_;
    std::uint64_t outOfRange_ = 0;
};

using Entries = std::vector<std::pair<std::string_view, const Value*>>;

class GpxWriter {
public:
    GpxWriter(Counts& counts, std::uint64_t maximum, bool routes)
        : points_(maximum), routes_(maximum), tracks_(maximum), counts_(counts), maximum_(maximum), linesAsRoutes_(routes) {}

    void run(const Value& collection, Output& out) {
        out.put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"arken-convert\" xmlns=\"http://www.topografix.com/GPX/1/1\" xmlns:p=\"");
        out.put(propertyNamespace);
        out.put("\">\n");
        metadata(collection, out);
        for (const auto& feature : Find(collection, "features")->array) this->feature(feature);
        out.put(points_.text());
        out.put(routes_.text());
        out.put(tracks_.text());
        out.put("</gpx>\n");
    }

private:
    [[nodiscard]] static bool isText(const Value* v) noexcept { return v && (v->kind == ValueKind::text || v->kind == ValueKind::timestamp); }

    void metadata(const Value& collection, Output& out) {
        const auto* source = Find(collection, "metadata");
        const auto pick = [&](std::string_view member, std::string_view alternative) -> const Value* {
            const auto* v = source ? Find(*source, member) : nullptr;
            if (isText(v)) return v;
            v = alternative.empty() ? nullptr : Find(collection, alternative);
            return isText(v) ? v : nullptr;
        };
        const auto *name = pick("name", "name"), *desc = pick("desc", "description"), *author = pick("author", ""), *email = pick("author_email", ""),
                   *keywords = pick("keywords", ""), *time = pick("time", "");
        const auto* links = source ? Find(*source, "links") : nullptr;
        if (links && !validLinks(*links)) links = nullptr;
        if (time && !IsDateTime(time->text, true)) time = nullptr;
        const auto at = email ? email->text.find('@') : std::string::npos;
        if (at == std::string::npos || at == 0 || at + 1 == email->text.size()) email = nullptr;
        const auto* box = Find(collection, "bbox");
        if (box) {
            const auto size = box->array.size();
            const double west = NumberOf(box->array[0]), south = NumberOf(box->array[1]), east = NumberOf(box->array[size / 2]),
                         north = NumberOf(box->array[size / 2 + 1]);
            if (std::fabs(west) > 180 || std::fabs(east) > 180 || std::fabs(south) > 90 || std::fabs(north) > 90 || size > 6) {
                box = nullptr;
                counts_.add("bboxes_dropped");
            }
        }
        for (const auto& member : collection.object)
            if (member.name != "type" && member.name != "features" && member.name != "metadata" && member.name != "bbox" && &member.value != name
                && &member.value != desc)
                counts_.add("collection_members_dropped");
        if (source) {
            if (source->kind != ValueKind::object) counts_.add("collection_members_dropped");
            for (const auto& member : source->object) {
                const auto* v = &member.value;
                if (v != name && v != desc && v != author && v != email && v != keywords && v != time && v != links)
                    counts_.add("metadata_members_dropped");
            }
        }
        if (!name && !desc && !author && !email && !keywords && !time && !links && !box) return;
        out.put("<metadata>");
        if (name) PutElement(out, "name", name->text, counts_);
        if (desc) PutElement(out, "desc", desc->text, counts_);
        if (author || email) {
            out.put("<author>");
            if (author) PutElement(out, "name", author->text, counts_);
            if (email) {
                out.put("<email id=\"");
                PutEscaped(out, std::string_view(email->text).substr(0, at), counts_, true);
                out.put("\" domain=\"");
                PutEscaped(out, std::string_view(email->text).substr(at + 1), counts_, true);
                out.put("\"/>");
            }
            out.put("</author>");
        }
        if (links) putLinks(out, *links);
        if (time) PutElement(out, "time", time->text, counts_);
        if (keywords) PutElement(out, "keywords", keywords->text, counts_);
        if (box) {
            const auto half = box->array.size() / 2;
            out.put("<bounds");
            attribute(out, "minlat", box->array[1]);
            attribute(out, "minlon", box->array[0]);
            attribute(out, "maxlat", box->array[half + 1]);
            attribute(out, "maxlon", box->array[half]);
            out.put("/>");
        }
        out.put("</metadata>\n");
    }
    static void attribute(Output& out, std::string_view name, const Value& number) {
        out.put(' ');
        out.put(name);
        out.put("=\"");
        out.put(FixedNumber(NumberOf(number)));
        out.put('"');
    }
    // An array of {href, text?, type?} text objects.
    static bool validLinks(const Value& v) {
        if (v.kind != ValueKind::array || v.array.empty()) return false;
        return std::all_of(v.array.begin(), v.array.end(), [](const Value& link) {
            return isText(Find(link, "href")) && std::all_of(link.object.begin(), link.object.end(), [](const Member& m) {
                return isText(&m.value) && (m.name == "href" || m.name == "text" || m.name == "type");
            });
        });
    }
    void putLinks(Output& out, const Value& links) {
        for (const auto& link : links.array) {
            out.put("<link href=\"");
            PutEscaped(out, Find(link, "href")->text, counts_, true);
            out.put("\">");
            for (const std::string_view part : {"text", "type"})
                if (const auto* v = Find(link, part)) PutElement(out, part, v->text, counts_);
            out.put("</link>");
        }
    }
    // Text of a property that is valid as the content of the GPX element, or nothing.
    std::optional<std::string> fits(Kind kind, const Value& v) const {
        const bool text = isText(&v);
        const double number = IsNumber(v) ? NumberOf(v) : 0;
        switch (kind) {
            case Kind::text: return text ? std::optional(v.text) : std::nullopt;
            case Kind::real: return IsNumber(v) && std::isfinite(number) ? std::optional(FixedNumber(number)) : std::nullopt;
            case Kind::integer: return v.kind == ValueKind::integer && v.integer >= 0 ? std::optional(std::to_string(v.integer)) : std::nullopt;
            case Kind::time: return text && IsDateTime(v.text, true) ? std::optional(v.text) : std::nullopt;
            case Kind::fix:
                return text && (v.text == "none" || v.text == "2d" || v.text == "3d" || v.text == "dgps" || v.text == "pps") ? std::optional(v.text)
                                                                                                                            : std::nullopt;
        }
        return std::nullopt;
    }
    template <std::size_t N> void fields(Output& out, const std::array<Field, N>& known, const Entries& entries, const Value* elevation) {
        std::vector<bool> used(entries.size());
        for (const auto& field : known) {
            if (field.name == "ele") continue;
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (used[i] || entries[i].first != field.name) continue;
                if (field.name == "links") {
                    if (!validLinks(*entries[i].second)) break;
                    putLinks(out, *entries[i].second);
                } else {
                    const bool limited = (field.name == "dgpsid" && entries[i].second->integer > 1023)
                        || (field.name == "magvar" && !(NumberOf(*entries[i].second) >= 0 && NumberOf(*entries[i].second) < 360));
                    const auto text = limited ? std::nullopt : fits(field.kind, *entries[i].second);
                    if (!text) break;
                    PutElement(out, field.name, *text, counts_);
                }
                used[i] = true;
                break;
            }
        }
        bool open = false;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& [name, value] = entries[i];
            if (used[i]) continue;
            // The elevation is written from the third coordinate; a different property value is kept.
            if (name == "ele" && elevation && IsNumber(*value) && NumberOf(*value) == NumberOf(*elevation)) continue;
            if (!open) out.put("<extensions>");
            open = true;
            property(out, name, *value);
        }
        if (open) out.put("</extensions>");
    }
    void property(Output& out, std::string_view name, const Value& v) {
        out.put("<p:property name=\"");
        PutEscaped(out, name, counts_, true);
        out.put('"');
        std::string_view type;
        if (v.kind == ValueKind::null) type = "null";
        if (v.kind == ValueKind::boolean) type = "boolean";
        if (v.kind == ValueKind::integer) type = "integer";
        if (v.kind == ValueKind::real) type = "real";
        if (v.kind == ValueKind::unsignedInteger || v.kind == ValueKind::array || v.kind == ValueKind::object) type = "json";
        if (!type.empty()) {
            out.put(" type=\"");
            out.put(type);
            out.put('"');
        }
        if (v.kind == ValueKind::null) {
            out.put("/>");
            return;
        }
        out.put('>');
        PutEscaped(out, ScalarText(v, maximum_, counts_), counts_);
        out.put("</p:property>");
        counts_.add("properties_as_extensions");
    }
    void point(Output& out, std::string_view element, const Value& position, const Entries& entries) {
        out.put('<');
        out.put(element);
        attribute(out, "lat", position.array[1]);
        attribute(out, "lon", position.array[0]);
        out.put('>');
        const Value* elevation = position.array.size() > 2 ? &position.array[2] : nullptr;
        if (!elevation)
            for (const auto& [name, value] : entries)
                if (name == "ele" && IsNumber(*value) && std::isfinite(NumberOf(*value))) elevation = value;
        if (elevation) PutElement(out, "ele", FixedNumber(NumberOf(*elevation)), counts_);
        if (position.array.size() > 3) counts_.add("position_elements_dropped", position.array.size() - 3);
        fields(out, pointFields, entries, elevation);
        out.put("</");
        out.put(element);
        out.put(">\n");
    }
    void feature(const Value& feature) {
        for (const auto& member : feature.object) {
            if (member.name == "id") counts_.add("feature_ids_dropped");
            if (member.name == "bbox") counts_.add("bboxes_dropped");
            if (member.name != "id" && member.name != "bbox" && member.name != "type" && member.name != "geometry" && member.name != "properties")
                counts_.add("feature_members_dropped");
        }
        const auto& geometry = *Find(feature, "geometry");
        std::vector<const Value*> points;
        std::vector<Line> lines;
        if (geometry.kind == ValueKind::object) collect(geometry, points, lines);
        if (points.empty() && lines.empty()) {
            counts_.add("features_without_geometry_dropped");
            return;
        }
        const auto columns = VertexColumns(feature);
        counts_.add("coordinate_properties_dropped", columns.mismatched);
        Entries entries;
        const auto& properties = *Find(feature, "properties");
        for (const auto& member : properties.object) {
            if (columns.consumes(member.name)) continue;
            // 'description' is the common GeoJSON name for desc.
            const bool alias = member.name == "description" && isText(&member.value) && !Find(properties, "desc");
            entries.emplace_back(alias ? std::string_view("desc") : std::string_view(member.name), &member.value);
        }
        if (points.size() > 1) counts_.add("multipoints_as_waypoints");
        for (std::size_t i = 0; i < points.size(); ++i) {
            auto own = entries;
            if (lines.empty()) add(own, columns, 0, i);
            point(points_, "wpt", *points[i], own);
        }
        if (lines.empty()) return;
        const bool route = linesAsRoutes_ && lines.size() == 1 && lines[0].open;
        auto& out = route ? routes_ : tracks_;
        out.put(route ? "<rte>" : "<trk>");
        fields(out, lineFields, entries, nullptr);
        out.put('\n');
        for (std::size_t l = 0; l < lines.size(); ++l) {
            if (!route) out.put("<trkseg>\n");
            for (std::size_t i = 0; i < lines[l].positions->array.size(); ++i) {
                Entries own;
                add(own, columns, l, i);
                point(out, route ? "rtept" : "trkpt", lines[l].positions->array[i], own);
            }
            if (!route) out.put("</trkseg>\n");
        }
        out.put(route ? "</rte>\n" : "</trk>\n");
    }
    static void add(Entries& entries, const Columns& columns, std::size_t part, std::size_t index) {
        for (const auto& column : columns.list) {
            const auto& cell = columns.at(column, part, index);
            if (cell.kind != ValueKind::null) entries.emplace_back(column.name == "times" ? std::string_view("time") : column.name, &cell);
        }
    }
    struct Line {
        const Value* positions;
        bool open; // a LineString rather than part of something else
    };
    void collect(const Value& geometry, std::vector<const Value*>& points, std::vector<Line>& lines) { // recursion bounded by the validator
        for (const auto& member : geometry.object)
            if (member.name != "type" && member.name != "coordinates" && member.name != "geometries")
                counts_.add(member.name == "bbox" ? "bboxes_dropped" : "geometry_members_dropped");
        if (const auto* parts = Find(geometry, "geometries")) {
            counts_.add("geometry_collections_split");
            for (const auto& part : parts->array) collect(part, points, lines);
            return;
        }
        const auto& type = Find(geometry, "type")->text;
        const auto& coordinates = *Find(geometry, "coordinates");
        if (coordinates.array.empty()) return;
        if (type == "Point") {
            points.push_back(&coordinates);
        } else if (type == "MultiPoint") {
            for (const auto& position : coordinates.array) points.push_back(&position);
        } else if (type == "LineString") {
            lines.push_back({&coordinates, true});
        } else if (type == "MultiLineString") {
            for (const auto& line : coordinates.array) lines.push_back({&line, false});
        } else if (type == "Polygon") {
            counts_.add("polygons_as_tracks");
            for (const auto& ring : coordinates.array) lines.push_back({&ring, false});
        } else {
            counts_.add("polygons_as_tracks", coordinates.array.size());
            for (const auto& polygon : coordinates.array)
                for (const auto& ring : polygon.array) lines.push_back({&ring, false});
        }
    }

    Output points_, routes_, tracks_;
    Counts& counts_;
    std::uint64_t maximum_;
    bool linesAsRoutes_;
};
} // namespace
} // namespace detail

DecodeResult DecodeGpx(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        Counts counts;
        Budget budget(limits);
        const auto document = ParseXml(source, limits, counts);
        Shape shape;
        GpxReader reader(*document, budget, counts, shape);
        auto collection = reader.run();
        result.report = {{"gpx_version", std::string(reader.version())}, {"features", std::to_string(shape.features)},
            {"positions", std::to_string(shape.positions)}};
        Finish(result, std::move(collection), budget, counts, options);
    });
}
EncodeResult EncodeGpx(const models::Value& value, const registry::Limits& limits, const EncodeOptions& options) noexcept {
    return detail::Guard<EncodeResult>([&](EncodeResult& result) {
        using namespace detail;
        Counts counts;
        Value storage;
        const auto& collection = EncoderInput(value, storage, limits, counts);
        RequireWgs84(collection);
        Output out(limits.maximumOutputBytes);
        GpxWriter(counts, limits.maximumOutputBytes, options.linesAsRoutes).run(collection, out);
        Finish(result, out, counts);
    });
}
} // namespace arken::fmt::geo
