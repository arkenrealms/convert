#include "detail.hpp"
#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace arken::fmt::avro::detail {
namespace {
// ---- Bounded JSON (RFC 8259, plus the bare NaN/Infinity literals some writers emit for defaults)
struct JsonMember;
struct Json {
    enum class Kind : std::uint8_t { null, boolean, number, string, array, object } kind = Kind::null;
    std::string text; // string value or number lexeme
    std::vector<Json> items;
    std::vector<JsonMember> members;
    [[nodiscard]] const Json* find(std::string_view name) const;
    [[nodiscard]] const std::string* string(std::string_view name) const;
};
struct JsonMember {
    std::string name;
    Json value;
};
const Json* Json::find(std::string_view name) const {
    for (auto it = members.rbegin(); it != members.rend(); ++it) // the last duplicate wins, as in the Java reader
        if (it->name == name) return &it->value;
    return nullptr;
}
const std::string* Json::string(std::string_view name) const {
    const auto* value = find(name);
    return value && value->kind == Kind::string ? &value->text : nullptr;
}

class JsonReader {
public:
    JsonReader(std::string_view text, std::uint64_t maximumNodes) : text_(text), nodes_(maximumNodes) {}
    Json read() {
        Json root;
        value(root, 1);
        space();
        if (at_ != text_.size()) bad();
        return root;
    }

private:
    [[noreturn]] static void bad() { Fail(Error::invalid_schema, "the schema is not valid JSON"); }
    void space() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r')) ++at_;
    }
    [[nodiscard]] char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }
    bool literal(std::string_view word) {
        if (text_.substr(at_, word.size()) != word) return false;
        at_ += word.size();
        return true;
    }
    void value(Json& out, std::uint32_t depth) {
        if (depth > maximumSchemaDepth) Fail(Error::depth_limit, "the schema is nested too deeply");
        if (nodes_ == 0) Fail(Error::schema_limit);
        --nodes_;
        space();
        const char c = peek();
        if (c == '{') {
            ++at_;
            out.kind = Json::Kind::object;
            space();
            if (peek() == '}') { ++at_; return; }
            for (;;) {
                space();
                if (peek() != '"') bad();
                out.members.emplace_back();
                out.members.back().name = string();
                space();
                if (peek() != ':') bad();
                ++at_;
                value(out.members.back().value, depth + 1);
                space();
                const char next = peek();
                ++at_;
                if (next == '}') return;
                if (next != ',') bad();
            }
        }
        if (c == '[') {
            ++at_;
            out.kind = Json::Kind::array;
            space();
            if (peek() == ']') { ++at_; return; }
            for (;;) {
                out.items.emplace_back();
                value(out.items.back(), depth + 1);
                space();
                const char next = peek();
                ++at_;
                if (next == ']') return;
                if (next != ',') bad();
            }
        }
        if (c == '"') { out.kind = Json::Kind::string; out.text = string(); return; }
        if (literal("null")) return;
        if (literal("true") || literal("false")) { out.kind = Json::Kind::boolean; return; }
        out.kind = Json::Kind::number;
        if (literal("NaN") || literal("Infinity") || literal("-Infinity")) return;
        number(out);
    }
    void number(Json& out) {
        const auto start = at_;
        const auto digits = [&] {
            const auto from = at_;
            while (peek() >= '0' && peek() <= '9') ++at_;
            if (at_ == from) bad();
        };
        if (peek() == '-') ++at_;
        if (peek() == '0') ++at_;
        else digits();
        if (peek() == '.') { ++at_; digits(); }
        if (peek() == 'e' || peek() == 'E') {
            ++at_;
            if (peek() == '+' || peek() == '-') ++at_;
            digits();
        }
        out.text.assign(text_.substr(start, at_ - start));
    }
    std::uint32_t hex4() {
        if (text_.size() - at_ < 4) bad();
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[at_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(c - 'A' + 10);
            else bad();
        }
        return v;
    }
    static void append(std::string& out, std::uint32_t c) {
        const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
        if (c < 0x80) put(c);
        else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
        else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 0x3f)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
    }
    std::string string() {
        ++at_; // opening quote, checked by the caller
        std::string out;
        for (;;) {
            if (at_ >= text_.size()) bad();
            const char c = text_[at_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) bad();
            if (c != '\\') { out.push_back(c); continue; }
            const char escape = peek();
            ++at_;
            switch (escape) {
                case '"': case '\\': case '/': out.push_back(escape); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t unit = hex4();
                    if (unit >= 0xdc00 && unit < 0xe000) bad();
                    if (unit >= 0xd800 && unit < 0xdc00) {
                        if (!literal("\\u")) bad();
                        const std::uint32_t low = hex4();
                        if (low < 0xdc00 || low >= 0xe000) bad();
                        unit = 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
                    }
                    append(out, unit);
                    break;
                }
                default: bad();
            }
        }
    }
    std::string_view text_;
    std::size_t at_ = 0;
    std::uint64_t nodes_;
};

// ---- Schema ---------------------------------------------------------------
std::optional<Kind> Primitive(std::string_view name) {
    constexpr std::pair<std::string_view, Kind> names[] = {{"null", Kind::null}, {"boolean", Kind::boolean},
        {"int", Kind::int32}, {"long", Kind::int64}, {"float", Kind::float32}, {"double", Kind::float64},
        {"bytes", Kind::bytes}, {"string", Kind::string}};
    for (const auto& [text, kind] : names)
        if (text == name) return kind;
    return std::nullopt;
}
std::optional<std::uint64_t> Whole(const Json& object, std::string_view name) {
    const auto* value = object.find(name);
    if (!value || value->kind != Json::Kind::number || value->text.empty()) return std::nullopt;
    std::uint64_t parsed = 0;
    const auto* end = value->text.data() + value->text.size();
    const auto result = std::from_chars(value->text.data(), end, parsed);
    if (result.ec != std::errc{} || result.ptr != end || parsed > 0x7fffffffull) return std::nullopt;
    return parsed;
}

class SchemaBuilder {
public:
    explicit SchemaBuilder(Info& info) : info_(info) {}
    Schema build(const Json& json) {
        schema_.root = type(json, "");
        return std::move(schema_);
    }

private:
    std::uint32_t add(Type value) {
        schema_.types.push_back(std::move(value));
        return static_cast<std::uint32_t>(schema_.types.size() - 1);
    }
    std::uint32_t reference(const std::string& name, const std::string& space) {
        if (const auto kind = Primitive(name)) {
            // Plain primitives share one node each.
            const auto slot = static_cast<std::size_t>(*kind);
            if (!primitives_[slot]) {
                Type made;
                made.kind = *kind;
                primitives_[slot] = add(std::move(made)) + 1;
            }
            return primitives_[slot] - 1;
        }
        if (name.find('.') == std::string::npos && !space.empty())
            if (const auto it = named_.find(space + "." + name); it != named_.end()) return it->second;
        if (const auto it = named_.find(name); it != named_.end()) return it->second;
        Fail(Error::invalid_schema, "undefined type '" + Printable(name) + "'");
    }
    void checkName(std::string_view name, bool dots) {
        if (name.empty()) Fail(Error::invalid_schema, "a name is empty");
        bool start = true, standard = true;
        for (const char c : name) {
            const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
            if (dots && c == '.') { standard = standard && !start; start = true; continue; }
            standard = standard && (letter || (!start && c >= '0' && c <= '9'));
            start = false;
        }
        if (!standard || start) ++info_.nonstandardNames;
    }
    // Reads name/namespace, returns the full name and replaces `space` with the inner namespace.
    std::string fullName(const Json& json, std::string& space) {
        const auto* name = json.string("name");
        if (!name) Fail(Error::invalid_schema, "a named type has no name");
        std::string full;
        if (name->find('.') != std::string::npos) full = *name;
        else {
            if (const auto* declared = json.string("namespace")) space = *declared;
            // Checked before joining: every nested definition repeats an inherited namespace.
            if (space.size() + name->size() >= maximumNameBytes) Fail(Error::schema_limit, "a type name is too long");
            full = space.empty() ? *name : space + "." + *name;
        }
        if (full.size() > maximumNameBytes) Fail(Error::schema_limit, "a type name is too long");
        if (Primitive(*name)) Fail(Error::invalid_schema, "a named type uses the primitive name '" + *name + "'");
        checkName(full, true);
        const auto dot = full.rfind('.');
        space = dot == std::string::npos ? std::string() : full.substr(0, dot);
        return full;
    }
    void define(const std::string& name, std::uint32_t index) {
        const auto [it, fresh] = named_.emplace(name, index);
        if (fresh) return;
        // Some writers repeat a fixed or enum definition instead of referring to it. An
        // identical repetition is unambiguous; anything else is a conflict.
        const auto& before = schema_.types[it->second];
        const auto& after = schema_.types[index];
        if (after.kind != Kind::record && before.kind == after.kind && before.size == after.size && before.symbols == after.symbols
            && before.logical == after.logical && before.precision == after.precision && before.scale == after.scale) {
            it->second = index;
            return;
        }
        Fail(Error::invalid_schema, "type '" + Printable(name) + "' is defined twice");
    }
    std::uint32_t type(const Json& json, const std::string& space) {
        if (json.kind == Json::Kind::string) return reference(json.text, space);
        if (json.kind == Json::Kind::array) {
            Type made;
            made.kind = Kind::unionType;
            made.branches.reserve(json.items.size());
            for (const auto& item : json.items) {
                const auto branch = type(item, space);
                const auto kind = schema_.types[branch].kind;
                if (kind == Kind::unionType) Fail(Error::invalid_schema, "a union directly contains a union");
                if (kind != Kind::null) ++made.valueBranches;
                made.branches.push_back(branch);
            }
            return add(std::move(made));
        }
        if (json.kind != Json::Kind::object) Fail(Error::invalid_schema, "a type is not a name, object or array");
        const auto* declared = json.find("type");
        if (!declared) Fail(Error::invalid_schema, "a type object has no type attribute");
        if (declared->kind != Json::Kind::string) { // {"type": {"type": ...}}: a harmless wrapper
            if (json.find("logicalType")) ++info_.logicalTypesIgnored;
            return type(*declared, space);
        }
        const std::string& name = declared->text;
        if (name == "record" || name == "error") return record(json, space);
        Type made;
        if (name == "enum") {
            std::string inner = space;
            made.kind = Kind::enumeration;
            made.name = fullName(json, inner);
            const auto* symbols = json.find("symbols");
            if (!symbols || symbols->kind != Json::Kind::array) Fail(Error::invalid_schema, "an enum has no symbols");
            made.symbols.reserve(symbols->items.size());
            for (const auto& symbol : symbols->items) {
                if (symbol.kind != Json::Kind::string) Fail(Error::invalid_schema, "an enum symbol is not a string");
                made.symbols.push_back(symbol.text);
            }
        } else if (name == "fixed") {
            std::string inner = space;
            made.kind = Kind::fixed;
            made.name = fullName(json, inner);
            const auto size = Whole(json, "size");
            if (!size) Fail(Error::invalid_schema, "a fixed type has no valid size");
            made.size = *size;
        } else if (name == "array" || name == "map") {
            const bool isArray = name == "array";
            const auto* item = json.find(isArray ? "items" : "values");
            if (!item) Fail(Error::invalid_schema, isArray ? "an array has no items" : "a map has no values");
            made.kind = isArray ? Kind::array : Kind::map;
            made.item = type(*item, space);
        } else if (const auto kind = Primitive(name)) {
            if (!json.find("logicalType")) return reference(name, space);
            made.kind = *kind;
        } else {
            if (json.find("logicalType")) ++info_.logicalTypesIgnored;
            return reference(name, space);
        }
        logical(json, made);
        const bool named = !made.name.empty();
        const auto index = add(std::move(made));
        if (named) define(std::string(schema_.types[index].name), index);
        return index;
    }
    std::uint32_t record(const Json& json, std::string space) {
        if (json.find("logicalType")) ++info_.logicalTypesIgnored;
        Type made;
        made.kind = Kind::record;
        made.name = fullName(json, space);
        const std::string name = made.name;
        const auto index = add(std::move(made));
        define(name, index); // before the fields, so that they may refer to it
        const auto* fields = json.find("fields");
        if (!fields || fields->kind != Json::Kind::array) Fail(Error::invalid_schema, "record '" + Printable(name) + "' has no fields array");
        std::vector<Field> list;
        list.reserve(fields->items.size());
        std::set<std::string_view> seen;
        for (const auto& item : fields->items) {
            const auto* fieldName = item.string("name");
            const auto* fieldType = item.find("type");
            if (!fieldName || !fieldType) Fail(Error::invalid_schema, "a field of '" + Printable(name) + "' has no name or type");
            checkName(*fieldName, false);
            if (!seen.insert(*fieldName).second) Fail(Error::invalid_schema, "field '" + Printable(*fieldName) + "' is repeated");
            list.push_back({*fieldName, type(*fieldType, space)});
        }
        schema_.types[index].fields = std::move(list);
        return index;
    }
    // Per the specification an unknown or invalid logical type is ignored and the underlying type used.
    void logical(const Json& json, Type& made) {
        const auto* attribute = json.find("logicalType");
        if (!attribute) return;
        const std::string_view name = attribute->text;
        struct Rule { std::string_view name; Kind kind; Logical logical; };
        constexpr Rule rules[] = {{"uuid", Kind::string, Logical::uuid}, {"date", Kind::int32, Logical::date},
            {"time-millis", Kind::int32, Logical::timeMillis}, {"time-micros", Kind::int64, Logical::timeMicros},
            {"timestamp-millis", Kind::int64, Logical::timestampMillis}, {"timestamp-micros", Kind::int64, Logical::timestampMicros},
            {"timestamp-nanos", Kind::int64, Logical::timestampNanos},
            {"local-timestamp-millis", Kind::int64, Logical::localTimestampMillis},
            {"local-timestamp-micros", Kind::int64, Logical::localTimestampMicros},
            {"local-timestamp-nanos", Kind::int64, Logical::localTimestampNanos},
            {"big-decimal", Kind::bytes, Logical::bigDecimal}};
        for (const auto& rule : rules)
            if (rule.name == name && rule.kind == made.kind) { made.logical = rule.logical; return; }
        if (name == "uuid" && made.kind == Kind::fixed && made.size == 16) { made.logical = Logical::uuid; return; }
        if (name == "duration" && made.kind == Kind::fixed && made.size == 12) { made.logical = Logical::duration; return; }
        if (name == "decimal" && (made.kind == Kind::bytes || made.kind == Kind::fixed)) {
            const auto precision = Whole(json, "precision");
            const auto scale = json.find("scale") ? Whole(json, "scale") : std::optional<std::uint64_t>(0);
            // Largest precision that a fixed of n bytes holds: floor(log10(2^(8n-1) - 1)).
            const bool fits = made.kind == Kind::bytes
                || (made.size > 0 && precision && *precision <= (made.size * 8 - 1) * 30'103 / 100'000);
            if (precision && *precision > 0 && scale && *scale <= *precision && *scale <= 4096 && fits) {
                made.logical = Logical::decimal;
                made.precision = static_cast<std::uint32_t>(*precision);
                made.scale = static_cast<std::uint32_t>(*scale);
                return;
            }
        }
        ++info_.logicalTypesIgnored;
    }
    Info& info_;
    Schema schema_;
    std::uint32_t primitives_[8] = {};
    std::map<std::string, std::uint32_t, std::less<>> named_;
};
}

std::string_view KindName(Kind kind) noexcept {
    switch (kind) {
        case Kind::null: return "null"; case Kind::boolean: return "boolean"; case Kind::int32: return "int";
        case Kind::int64: return "long"; case Kind::float32: return "float"; case Kind::float64: return "double";
        case Kind::bytes: return "bytes"; case Kind::string: return "string"; case Kind::record: return "record";
        case Kind::enumeration: return "enum"; case Kind::array: return "array"; case Kind::map: return "map";
        case Kind::unionType: return "union"; case Kind::fixed: return "fixed";
    }
    return "unknown";
}
Schema ParseSchema(std::string_view json, const Limits& limits, Info& info) {
    if (json.size() > limits.maximumSchemaBytes) Fail(Error::schema_limit);
    if (!ValidUtf8(json)) Fail(Error::invalid_schema, "the schema is not UTF-8");
    const Json parsed = JsonReader(json, limits.maximumSchemaNodes).read();
    return SchemaBuilder(info).build(parsed);
}
} // namespace arken::fmt::avro::detail
