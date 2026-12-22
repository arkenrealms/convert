#pragma once
#include "arken_fmt_databridge_v1/databridge.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <charconv>
#include <cmath>
#include <functional>
#include <set>
#include <stdexcept>

// Test-only stand-ins for real format capsules: CSV <-> table, JSON <-> data and a document
// dump/reader. They share no code with the bridges, so they double as an independent check.
namespace stubs {
namespace bridge = arken::fmt::databridge;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace doc = arken::document::v1;
using bridge::Document;
using bridge::Table;
using bridge::Value;
using doc::tabular::CellKind;
using doc::tabular::TableCell;
using models::ValueKind;

inline std::string_view Text(registry::Bytes bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
inline std::vector<std::byte> Bytes(std::string_view s) {
    const auto view = std::as_bytes(std::span(s.data(), s.size()));
    return {view.begin(), view.end()};
}

class JsonParser {
public:
    explicit JsonParser(std::string_view s, bool unique = true) : s_(s), unique_(unique) {}
    Value run() {
        auto value = node(0);
        space();
        if (p_ != s_.size()) bad();
        return value;
    }

private:
    [[noreturn]] static void bad() { throw std::runtime_error("json"); }
    char peek() const { return p_ < s_.size() ? s_[p_] : '\0'; }
    void space() { while (p_ < s_.size() && std::string_view(" \t\r\n").find(s_[p_]) != std::string_view::npos) ++p_; }
    void expect(std::string_view word) {
        if (s_.substr(p_, word.size()) != word) bad();
        p_ += word.size();
    }
    unsigned hex() {
        unsigned value = 0;
        if (s_.size() - p_ < 4 || std::from_chars(s_.data() + p_, s_.data() + p_ + 4, value, 16).ptr != s_.data() + p_ + 4) bad();
        p_ += 4;
        return value;
    }
    static void append(std::string& out, unsigned u) {
        if (u < 0x80) out.push_back(static_cast<char>(u));
        else if (u < 0x800) { out.push_back(static_cast<char>(0xc0 | u >> 6)); out.push_back(static_cast<char>(0x80 | (u & 63))); }
        else {
            if (u < 0x10000) out.push_back(static_cast<char>(0xe0 | u >> 12));
            else { out.push_back(static_cast<char>(0xf0 | u >> 18)); out.push_back(static_cast<char>(0x80 | (u >> 12 & 63))); }
            out.push_back(static_cast<char>(0x80 | (u >> 6 & 63)));
            out.push_back(static_cast<char>(0x80 | (u & 63)));
        }
    }
    std::string string() {
        expect("\"");
        std::string out;
        for (;;) {
            if (p_ >= s_.size() || static_cast<unsigned char>(s_[p_]) < 0x20) bad();
            const char c = s_[p_++];
            if (c == '"') return out;
            if (c != '\\') { out.push_back(c); continue; }
            const char e = peek();
            ++p_;
            const auto at = std::string_view("\"\\/bfnrt").find(e);
            if (e != 'u' && at != std::string_view::npos) { out.push_back("\"\\/\b\f\n\r\t"[at]); continue; }
            if (e != 'u') bad();
            unsigned u = hex();
            if (u >= 0xdc00 && u <= 0xdfff) bad();
            if (u >= 0xd800 && u <= 0xdbff) {
                expect("\\u");
                const unsigned low = hex();
                if (low < 0xdc00 || low > 0xdfff) bad();
                u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
            }
            append(out, u);
        }
    }
    Value node(unsigned depth) {
        if (depth > models::maximumValueDepth) bad();
        space();
        const char c = peek();
        if (c == '"') return Value::Text(string());
        if (c == 't') { expect("true"); return Value::Boolean(true); }
        if (c == 'f') { expect("false"); return Value::Boolean(false); }
        if (c == 'n') { expect("null"); return Value::Null(); }
        if (c == '[') {
            auto value = Value::Array();
            ++p_; space();
            if (peek() == ']') { ++p_; return value; }
            for (;;) {
                value.array.push_back(node(depth + 1));
                space();
                if (peek() == ',') { ++p_; continue; }
                expect("]");
                return value;
            }
        }
        if (c == '{') {
            auto value = Value::Object();
            std::set<std::string> seen;
            ++p_; space();
            if (peek() == '}') { ++p_; return value; }
            for (;;) {
                space();
                auto name = string();
                if (!seen.insert(name).second && unique_) bad();
                space(); expect(":");
                value.object.push_back({std::move(name), node(depth + 1)});
                space();
                if (peek() == ',') { ++p_; continue; }
                expect("}");
                return value;
            }
        }
        const auto end = std::min(s_.find_first_not_of("0123456789+-.eE", p_), s_.size());
        const auto* first = s_.data() + p_;
        const auto* last = s_.data() + end;
        if (first == last) bad();
        const auto text = s_.substr(p_, end - p_);
        p_ = end;
        if (text.find_first_of(".eE") == std::string_view::npos && text != "-0") {
            std::int64_t whole = 0;
            if (const auto r = std::from_chars(first, last, whole); r.ec == std::errc{} && r.ptr == last) return Value::Integer(whole);
            std::uint64_t large = 0;
            if (const auto r = std::from_chars(first, last, large); r.ec == std::errc{} && r.ptr == last) return Value::Unsigned(large);
        }
        double real = 0;
        if (const auto r = arken::number_text::FromChars(first, last, real); r.ec != std::errc{} || r.ptr != last) bad();
        return Value::Real(real);
    }
    std::string_view s_;
    bool unique_;
    std::size_t p_ = 0;
};

inline void WriteJsonString(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '"' || c == '\\') {
            char escape[8];
            std::snprintf(escape, sizeof escape, "\\u%04x", u);
            out += escape;
        } else {
            out += c;
        }
    }
    out += '"';
}
inline void WriteJson(std::string& out, const Value& v) {
    char buffer[64];
    switch (v.kind) {
        case ValueKind::null: out += "null"; break;
        case ValueKind::boolean: out += v.boolean ? "true" : "false"; break;
        case ValueKind::integer: out += std::to_string(v.integer); break;
        case ValueKind::unsignedInteger: out += std::to_string(v.unsignedInteger); break;
        case ValueKind::real: std::snprintf(buffer, sizeof buffer, "%.17g", v.real); out += buffer; break;
        case ValueKind::text: case ValueKind::timestamp: WriteJsonString(out, v.text); break;
        case ValueKind::bytes: throw std::runtime_error("bytes");
        case ValueKind::array:
            out += '[';
            for (std::size_t i = 0; i < v.array.size(); ++i) { if (i) out += ','; WriteJson(out, v.array[i]); }
            out += ']';
            break;
        case ValueKind::object:
            out += '{';
            for (std::size_t i = 0; i < v.object.size(); ++i) {
                if (i) out += ',';
                WriteJsonString(out, v.object[i].name);
                out += ':';
                WriteJson(out, v.object[i].value);
            }
            out += '}';
            break;
    }
}

// RFC 4180 with JSON-number and true/false inference, padded to a rectangle.
inline Table ReadCsv(std::string_view s) {
    Table table;
    std::vector<TableCell> row;
    std::string field;
    std::size_t p = 0;
    const auto number = [](std::string_view f) {
        double d = 0;
        const auto body = f.substr(!f.empty() && f[0] == '-');
        if (body.empty() || body[0] < '0' || body[0] > '9' || (body.size() > 1 && body[0] == '0' && body[1] >= '0' && body[1] <= '9')) return false;
        const auto dot = body.find('.');
        if (dot != std::string_view::npos && (dot + 1 >= body.size() || body[dot + 1] < '0' || body[dot + 1] > '9')) return false;
        const auto r = arken::number_text::FromChars(f.data(), f.data() + f.size(), d);
        return r.ptr == f.data() + f.size();
    };
    const auto cell = [&] {
        TableCell c;
        if (!field.empty()) c.kind = number(field) ? CellKind::number : field == "true" || field == "false" ? CellKind::boolean : CellKind::text;
        c.value = std::move(field);
        field.clear();
        row.push_back(std::move(c));
    };
    while (p < s.size()) {
        if (s[p] == '"') {
            for (++p;; ++p) {
                if (p >= s.size()) throw std::runtime_error("csv");
                if (s[p] != '"') { field += s[p]; continue; }
                if (++p < s.size() && s[p] == '"') { field += '"'; continue; }
                break;
            }
        } else {
            while (p < s.size() && s[p] != ',' && s[p] != '\n' && s[p] != '\r') field += s[p++];
        }
        if (p < s.size() && s[p] == ',') {
            ++p;
            cell();
            if (p == s.size()) cell();
            continue;
        }
        if (p < s.size() && s[p] == '\r') ++p;
        if (p < s.size() && s[p] == '\n') ++p;
        cell();
        table.rows.push_back(std::move(row));
        row.clear();
    }
    if (!row.empty()) table.rows.push_back(std::move(row));
    for (const auto& r : table.rows) table.columns = std::max<std::uint64_t>(table.columns, r.size());
    for (auto& r : table.rows) r.resize(table.columns);
    return table;
}
inline std::string CsvText(const Table& table) {
    std::string out;
    for (const auto& row : table.rows) {
        for (std::size_t c = 0; c < row.size(); ++c) {
            if (c) out += ',';
            const auto& value = row[c].value;
            if (value.find_first_of(",\"\r\n") == std::string::npos) { out += value; continue; }
            out += '"';
            for (const char ch : value) { if (ch == '"') out += '"'; out += ch; }
            out += '"';
        }
        out += '\n';
    }
    return out;
}
// Tables as "|a|b|" lines, code blocks as "```language" fences, everything else as plain lines.
inline std::string WriteDump(const Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        const auto join = [](const std::vector<doc::Run>& runs) { std::string text; for (const auto& run : runs) text += run.text; return text; };
        if (block.kind == doc::BlockKind::code_block) { out += "```" + block.language + "\n" + join(block.runs) + "\n```\n"; continue; }
        if (block.kind != doc::BlockKind::table) { out += join(block.runs) + "\n"; continue; }
        for (const auto& row : block.rows) {
            out += '|';
            for (const auto& cell : row) out += join(cell) + "|";
            out += '\n';
        }
    }
    return out;
}
inline Document ReadDump(std::string_view s) {
    Document document;
    bool open = false;
    for (std::size_t p = 0; p < s.size();) {
        const auto end = std::min(s.find('\n', p), s.size());
        const auto line = s.substr(p, end - p);
        p = end + 1;
        if (line.empty() || line[0] != '|') {
            open = false;
            if (line.empty()) continue;
            document.blocks.emplace_back().runs.push_back({std::string(line), {}, false, false});
            continue;
        }
        if (!open) document.blocks.emplace_back().kind = doc::BlockKind::table;
        open = true;
        auto& row = document.blocks.back().rows.emplace_back();
        for (std::size_t c = 1; c < line.size();) {
            const auto stop = std::min(line.find('|', c), line.size());
            auto& cell = row.emplace_back();
            if (stop > c) cell.push_back({std::string(line.substr(c, stop - c)), {}, false, false});
            c = stop + 1;
        }
    }
    return document;
}

template <class T> void AddStub(registry::Registry& target, const std::string& id, std::string_view kind,
                                std::function<T(std::string_view)> read, std::function<std::string(const T&)> write) {
    registry::FormatInfo info;
    info.id = info.name = id;
    info.family = std::string(kind);
    info.extensions = {id};
    info.mediaType = "text/x-" + id;
    target.addFormat(std::move(info));
    registry::Decoder decoder;
    decoder.format = id;
    decoder.model = std::string(kind);
    decoder.run = [read, kind](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        try {
            registry::Decoded result;
            result.model = registry::MakeModel(kind, read(Text(source)));
            return result;
        } catch (const std::runtime_error&) {
            return registry::DecodeFailure("malformed", "The stub source is malformed.");
        }
    };
    target.addDecoder(std::move(decoder));
    registry::Encoder encoder;
    encoder.format = id;
    encoder.model = std::string(kind);
    encoder.run = [write](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        result.bytes = Bytes(write(registry::ModelAs<T>(model)));
        return result;
    };
    target.addEncoder(std::move(encoder));
}
inline registry::Registry Formats() {
    registry::Registry target;
    AddStub<Table>(target, "csv", registry::kind::table, ReadCsv, CsvText);
    AddStub<Value>(target, "json", registry::kind::data, [](std::string_view s) { return JsonParser(s).run(); },
                   [](const Value& v) { std::string out; WriteJson(out, v); return out; });
    AddStub<Document>(target, "dump", registry::kind::document, ReadDump, WriteDump);
    arken_fmt_databridge_register(target);
    return target;
}
} // namespace stubs
