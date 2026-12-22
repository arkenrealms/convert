#pragma once
#include "arken_fmt_geo_v1/geo.hpp"
#include <new>
#include <unordered_map>
#include <unordered_set>

// Private helpers of the geo capsule. Everything below reports a defect by throwing Abort,
// which the public entry points turn into a typed failure (see Guard).
namespace arken::fmt::geo::detail {
using models::Member;
using models::Value;
using models::ValueKind;

struct Abort {
    registry::Failure failure;
};
[[noreturn]] inline void Fail(std::string code, std::string message) {
    throw Abort{registry::Failure{std::move(code), std::move(message)}};
}

// Counts model nodes and bytes before they are allocated.
class Budget {
public:
    explicit Budget(const registry::Limits& limits) : items_(limits.maximumItems), bytes_(limits.maximumModelBytes) {}
    void take(std::uint64_t nodes, std::uint64_t textBytes = 0) {
        if (nodes > items_) Fail("limit_exceeded", "The file holds more values than this conversion admits.");
        items_ -= nodes;
        const std::uint64_t cost = nodes * sizeof(Member) + textBytes;
        if (textBytes > bytes_ || cost > bytes_)
            Fail("limit_exceeded", "The decoded data is larger than this conversion admits.");
        bytes_ -= cost;
    }

private:
    std::uint64_t items_, bytes_;
};

// Named counters that become Report entries, in first-use order. Zero counts are not listed.
class Counts {
public:
    void add(std::string_view name, std::uint64_t amount = 1) {
        if (!amount) return;
        for (auto& [known, value] : entries_)
            if (known == name) {
                value += amount;
                return;
            }
        entries_.emplace_back(std::string(name), amount);
    }
    [[nodiscard]] registry::Report report() const {
        registry::Report out;
        for (const auto& [name, value] : entries_) out.emplace_back(name, std::to_string(value));
        return out;
    }

private:
    std::vector<std::pair<std::string, std::uint64_t>> entries_;
};

// Output text with the size limit checked before every append.
class Output {
public:
    explicit Output(std::uint64_t maximum) : maximum_(maximum) {}
    void put(std::string_view text) {
        if (text.size() > maximum_ - text_.size())
            Fail("output_limit", "The converted file is larger than this conversion admits.");
        text_.append(text);
    }
    void put(char c) { put(std::string_view(&c, 1)); }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

private:
    std::uint64_t maximum_;
    std::string text_;
};

[[nodiscard]] inline bool IsSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
[[nodiscard]] std::string_view Trim(std::string_view) noexcept;
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
void AppendUtf8(std::string&, std::uint32_t codePoint);

[[nodiscard]] const Value* Find(const Value& object, std::string_view name) noexcept;
[[nodiscard]] inline bool IsNumber(const Value& v) noexcept {
    return v.kind == ValueKind::integer || v.kind == ValueKind::unsignedInteger || v.kind == ValueKind::real;
}
[[nodiscard]] double NumberOf(const Value&) noexcept;
void Put(Value& object, std::string name, Value value);

// Whole trimmed text as a finite decimal number (an optional leading '+' is admitted).
[[nodiscard]] std::optional<double> ParseReal(std::string_view) noexcept;
[[nodiscard]] std::optional<std::int64_t> ParseInteger(std::string_view) noexcept;
[[nodiscard]] bool IsDateTime(std::string_view, bool requireTime) noexcept;
[[nodiscard]] std::string FixedNumber(double); // shortest round-trip text without an exponent

// JSON (RFC 8259): strict reader, duplicate names rejected; compact or indented writer.
// `depth` is the nesting level at which the value will be placed.
[[nodiscard]] Value ParseJson(std::string_view, Budget&, Counts&, std::uint32_t depth = 0);
void WriteJson(const Value&, Output&, Counts&, bool pretty);
// Text of a scalar, or JSON text of an array or object.
[[nodiscard]] std::string ScalarText(const Value&, std::uint64_t maximum, Counts&);

struct Shape {
    std::uint64_t features = 0, positions = 0;
};
// Validates against RFC 7946 and returns a FeatureCollection, wrapping a Feature or geometry.
[[nodiscard]] Value Collection(Value, Budget&, Counts&);
void ValidateCollection(const Value&, Counts&, Shape&);
// Encoder input: a validated FeatureCollection, either `value` itself or built into `storage`.
// What building it changed is counted; a collection was already described by its reader.
[[nodiscard]] const Value& EncoderInput(const Value& value, Value& storage, const registry::Limits&, Counts&);
// Rejects a coordinate reference system other than WGS 84 and positions outside its range.
void RequireWgs84(const Value& collection);
[[nodiscard]] Value Flatten(const Value& collection, Budget&, Counts&);

// Signed area of a ring of positions in coordinate units: positive when counterclockwise.
[[nodiscard]] double RingArea(const Value& ring) noexcept;

// Per-vertex property columns of a feature ("coordinateProperties", or the older "coordTimes").
struct Columns {
    struct Column {
        std::string_view name;
        const Value* values;
    };
    std::vector<Column> list;
    bool nested = false;                                // one array per line instead of one per position
    std::vector<std::string_view> consumed;             // feature properties represented by the columns
    std::uint64_t mismatched = 0;                       // columns that are not parallel to the coordinates
    [[nodiscard]] const Value& at(const Column& c, std::size_t part, std::size_t index) const {
        return nested ? c.values->array[part].array[index] : c.values->array[index];
    }
    [[nodiscard]] bool consumes(std::string_view name) const noexcept {
        for (const auto candidate : consumed)
            if (candidate == name) return true;
        return false;
    }
};
[[nodiscard]] Columns VertexColumns(const Value& feature);

// Model builders shared by the KML and GPX readers.
[[nodiscard]] Value Position(Budget&, double lon, double lat, std::optional<double> ele);
[[nodiscard]] Value Geometry(Budget&, std::string_view type, Value coordinates);
[[nodiscard]] Value MakeText(Budget&, std::string_view);
[[nodiscard]] Value MakeFeature(Budget&, std::optional<Value> id, Value geometry, Value properties);
[[nodiscard]] Value TypedText(Budget&, std::string_view type, std::string_view text, Counts&);

// Properties under construction: a repeated name is stored under a new, unused one.
class Properties {
public:
    explicit Properties(Budget& budget, Counts& counts) : budget_(budget), counts_(counts) {}
    void add(std::string_view name, Value value);
    [[nodiscard]] bool has(std::string_view name) const { return index_.contains(std::string(name)); }
    [[nodiscard]] Value* find(std::string_view name);
    [[nodiscard]] Value take() { return std::move(object_); }

private:
    Budget& budget_;
    Counts& counts_;
    Value object_ = Value::Object();
    std::unordered_map<std::string, std::size_t> index_;
    std::unordered_map<std::string, std::uint64_t> next_;
};

// XML 1.0 with namespaces: bounded, DTDs rejected, only the predefined entities.
struct XmlAttribute {
    std::string_view prefix, name;
    std::size_t valueAt = 0, valueSize = 0;
};
struct XmlNode {
    std::string_view prefix, name;             // empty name: a text node
    std::uint32_t end = 0;                     // index after the last descendant
    std::uint32_t firstAttribute = 0, attributes = 0;
    std::size_t textAt = 0, textSize = 0;      // text node: decoded text; element: namespace name
    bool undeclared = false;                   // the prefix has no namespace declaration
    [[nodiscard]] bool isText() const noexcept { return name.empty(); }
};
struct XmlDocument {
    std::string source; // UTF-8; names point into it
    std::string arena;  // decoded text, attribute values and namespace names
    std::vector<XmlNode> nodes;
    std::vector<XmlAttribute> attributes;

    [[nodiscard]] std::string_view slice(std::size_t at, std::size_t size) const { return std::string_view(arena).substr(at, size); }
    [[nodiscard]] std::string_view space(std::uint32_t node) const { return slice(nodes[node].textAt, nodes[node].textSize); }
    [[nodiscard]] std::optional<std::string_view> attribute(std::uint32_t node, std::string_view name) const;
    // All character data below the node, in document order.
    [[nodiscard]] std::string text(std::uint32_t node) const;
    [[nodiscard]] bool hasElements(std::uint32_t node) const;
    template <class F> void eachChild(std::uint32_t node, F&& visit) const {
        for (auto child = node + 1; child < nodes[node].end; child = nodes[child].end)
            if (!nodes[child].isText()) visit(child);
    }
};
[[nodiscard]] std::unique_ptr<XmlDocument> ParseXml(registry::Bytes, const registry::Limits&, Counts&);
void PutEscaped(Output&, std::string_view, Counts&, bool attribute = false);
void PutElement(Output&, std::string_view name, std::string_view text, Counts&);

// Runs a codec body and converts Abort, allocation failure and the source limit to typed failures.
template <class Result, class Body> [[nodiscard]] Result Guard(Body&& body) noexcept {
    Result result;
    try {
        body(result);
    } catch (Abort& abort) {
        result = Result{};
        result.failure = std::move(abort.failure);
    } catch (const std::bad_alloc&) {
        result = Result{};
        result.failure = registry::Failure{"allocation_failed", "Not enough memory."};
    }
    return result;
}
void CheckSource(registry::Bytes, const registry::Limits&);
void Finish(DecodeResult&, Value collection, Budget&, Counts&, const DecodeOptions&);
void Finish(EncodeResult&, const Output&, const Counts&);
} // namespace arken::fmt::geo::detail
