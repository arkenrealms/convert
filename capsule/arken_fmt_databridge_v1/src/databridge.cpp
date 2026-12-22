#include "arken_fmt_databridge_v1/databridge.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>

namespace arken::fmt::databridge {
namespace {
namespace doc = arken::document::v1;
namespace models = arken::file_conversion::v1::models;
using doc::tabular::CellKind;
using doc::tabular::TableCell;
using models::Member;
using models::ValueKind;

struct Stop { Error error; };
[[noreturn]] void Fail(Error error) { throw Stop{error}; }

template <class T, class F> Result<T> Guard(F&& body) noexcept {
    Result<T> result;
    try {
        body(result);
    } catch (const Stop& stop) {
        result = {};
        result.error = stop.error;
    } catch (...) { // std::bad_alloc or std::length_error
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}

// Running total compared with a limit before the matching allocation.
class Budget {
public:
    Budget(std::uint64_t limit, Error error) : left_(limit), error_(error) {}
    void charge(std::uint64_t count, std::uint64_t each = 1) {
        if (each && count > left_ / each) Fail(error_);
        left_ -= count * each;
    }

private:
    std::uint64_t left_;
    Error error_;
};

bool ValidUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto at = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
        const unsigned lead = at(i);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        const std::size_t length = lead >= 0xc2 && lead <= 0xdf ? 2 : (lead & 0xf0) == 0xe0 ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        if (!length || s.size() - i < length) return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((at(i + k) & 0xc0) != 0x80) return false;
        const unsigned second = at(i + 1);
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) || (lead == 0xf0 && second < 0x90)
            || (lead == 0xf4 && second > 0x8f))
            return false;
        i += length;
    }
    return true;
}
void RequireUtf8(std::string_view s) {
    if (!ValidUtf8(s)) Fail(Error::invalid_model);
}
bool EqualsNoCase(std::string_view s, std::string_view lower) {
    if (s.size() != lower.size()) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i] >= 'A' && s[i] <= 'Z' ? static_cast<char>(s[i] - 'A' + 'a') : s[i];
        if (c != lower[i]) return false;
    }
    return true;
}
bool Digit(char c) { return c >= '0' && c <= '9'; }

bool IsJsonNumber(std::string_view s) {
    std::size_t p = 0;
    const auto digits = [&] {
        const auto start = p;
        while (p < s.size() && Digit(s[p])) ++p;
        return p > start;
    };
    if (p < s.size() && s[p] == '-') ++p;
    if (p < s.size() && s[p] == '0') ++p;
    else if (!digits()) return false;
    if (p < s.size() && s[p] == '.') {
        ++p;
        if (!digits()) return false;
    }
    if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
        ++p;
        if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
        if (!digits()) return false;
    }
    return p == s.size();
}

// Shortest text that reads back as the same binary64 value; the caller excludes NaN and infinities.
std::string RealText(double value) {
    char buffer[64];
    const auto end = number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
    return std::string(buffer, end);
}

// The number a cell's lexical form denotes, or nothing when binary64 or a 64-bit integer
// cannot hold it at the precision written (identifiers, long decimals, overflow): the
// caller then keeps the text instead of rounding it.
bool ParseNumber(std::string_view s, Value& out) {
    if (s.size() > 1 && s.front() == '+' && s[1] != '-') s.remove_prefix(1);
    if (s.empty()) return false;
    const bool negative = s.front() == '-';
    const auto magnitude = negative ? s.substr(1) : s;
    // Only decimal digits, one point and an exponent: excludes "inf", "nan" and "+-1".
    if (magnitude.empty() || !(Digit(magnitude.front()) || magnitude.front() == '.')) return false;
    const auto* first = s.data();
    const auto* last = first + s.size();
    const bool integral = std::all_of(magnitude.begin(), magnitude.end(), Digit);
    if (integral && !(negative && magnitude.find_first_not_of('0') == std::string_view::npos)) {
        std::int64_t whole = 0;
        if (std::from_chars(first, last, whole).ec == std::errc{}) {
            out = Value::Integer(whole);
            return true;
        }
        std::uint64_t large = 0;
        if (!negative && std::from_chars(first, last, large).ec == std::errc{}) {
            out = Value::Unsigned(large);
            return true;
        }
    }
    double real = 0;
    const auto parsed = number_text::FromChars(first, last, real);
    if (parsed.ec != std::errc{} || parsed.ptr != last || !std::isfinite(real)) return false;
    // Significant digits as written; an integer's trailing zeros are significant.
    constexpr std::size_t maximumDigits = 800;
    if (magnitude.size() > maximumDigits) return false;
    std::string digits;
    for (const char c : magnitude) {
        if (c == 'e' || c == 'E') break;
        if (c != '.' && !(digits.empty() && c == '0')) digits.push_back(c);
    }
    if (!integral)
        while (!digits.empty() && digits.back() == '0') digits.pop_back();
    if (digits.empty()) {
        if (real != 0) return false;
    } else {
        char buffer[maximumDigits + 16];
        const auto written = number_text::ToChars(buffer, buffer + sizeof buffer, real, std::chars_format::scientific,
                                           static_cast<int>(digits.size()) - 1);
        if (written.ec != std::errc{}) return false;
        std::string back;
        for (const char* p = buffer; p != written.ptr && *p != 'e'; ++p)
            if (Digit(*p)) back.push_back(*p);
        if (back != digits) return false;
    }
    out = Value::Real(real);
    return true;
}

// Calendar-checked YYYY-MM-DD, hh:mm:ss[.f] or YYYY-MM-DDThh:mm:ss[.f]; a UTC offset is
// admitted only on a date-time and only when `offset` is not null (set when one is present).
bool IsTimestamp(std::string_view s, bool* offset) {
    const auto two = [&](std::size_t at) { return (s[at] - '0') * 10 + (s[at + 1] - '0'); };
    const auto shaped = [&](std::string_view pattern) {
        if (s.size() < pattern.size()) return false;
        for (std::size_t i = 0; i < pattern.size(); ++i)
            if (pattern[i] == '0' ? !Digit(s[i]) : s[i] != pattern[i]) return false;
        return true;
    };
    bool dated = false;
    if (shaped("0000-00-00")) {
        const int year = two(0) * 100 + two(2), month = two(5), day = two(8);
        if (month < 1 || month > 12) return false;
        const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        const int days = month == 2 ? (leap ? 29 : 28) : (month == 4 || month == 6 || month == 9 || month == 11) ? 30 : 31;
        if (day < 1 || day > days) return false;
        s.remove_prefix(10);
        if (s.empty()) return true;
        if (s.front() != 'T') return false;
        s.remove_prefix(1);
        dated = true;
    }
    if (!shaped("00:00:00") || two(0) > 23 || two(3) > 59 || two(6) > 59) return false;
    s.remove_prefix(8);
    if (!s.empty() && s.front() == '.') {
        std::size_t p = 1;
        while (p < s.size() && Digit(s[p])) ++p;
        if (p < 2 || p > 10) return false;
        s.remove_prefix(p);
    }
    if (s.empty()) return true;
    if (!dated || !offset) return false;
    *offset = true;
    if (s == "Z") return true;
    return s.size() == 6 && (shaped("+00:00") || shaped("-00:00")) && two(1) <= 23 && two(4) <= 59;
}

void Count(Report& report, std::string_view name, std::uint64_t value) {
    if (value) report.emplace_back(std::string(name), std::to_string(value));
}
void State(Report& report, std::string_view name, std::uint64_t value) {
    report.emplace_back(std::string(name), std::to_string(value));
}

// JSON text (RFC 8259) of a value, compact or indented by two spaces.
struct JsonCounts {
    std::uint64_t base64 = 0, timestamps = 0;
};
class JsonText {
public:
    JsonText(bool pretty, Budget& budget, JsonCounts& counts) : pretty_(pretty), budget_(budget), counts_(counts) {}
    [[nodiscard]] std::string write(const Value& value) {
        out_.clear();
        node(value, 0);
        return std::move(out_);
    }

private:
    void put(std::string_view s) {
        budget_.charge(s.size());
        out_.append(s);
    }
    void line(std::uint32_t depth) {
        if (!pretty_) return;
        budget_.charge(1 + std::uint64_t{depth} * 2);
        out_.push_back('\n');
        out_.append(std::size_t{depth} * 2, ' ');
    }
    void text(std::string_view s) {
        RequireUtf8(s);
        put("\"");
        std::size_t start = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const auto c = static_cast<unsigned char>(s[i]);
            if (c >= 0x20 && c != '"' && c != '\\') continue;
            put(s.substr(start, i - start));
            start = i + 1;
            switch (c) {
                case '"': put("\\\""); break;
                case '\\': put("\\\\"); break;
                case '\b': put("\\b"); break;
                case '\f': put("\\f"); break;
                case '\n': put("\\n"); break;
                case '\r': put("\\r"); break;
                case '\t': put("\\t"); break;
                default: {
                    const char escape[] = {'\\', 'u', '0', '0', static_cast<char>('0' + (c >> 4)), "0123456789abcdef"[c & 15]};
                    put(std::string_view(escape, sizeof escape));
                }
            }
        }
        put(s.substr(start));
        put("\"");
    }
    // Recursion is bounded by maximumValueDepth.
    void node(const Value& value, std::uint32_t depth) {
        switch (value.kind) {
            case ValueKind::null: put("null"); return;
            case ValueKind::boolean: put(value.boolean ? "true" : "false"); return;
            case ValueKind::integer: put(std::to_string(value.integer)); return;
            case ValueKind::unsignedInteger: put(std::to_string(value.unsignedInteger)); return;
            case ValueKind::real: {
                if (!std::isfinite(value.real)) Fail(Error::unrepresentable_number);
                auto number = RealText(value.real);
                if (number.find_first_of(".e") == std::string::npos) number += ".0"; // stays a real for typed readers
                put(number);
                return;
            }
            case ValueKind::text: text(value.text); return;
            case ValueKind::timestamp:
                ++counts_.timestamps;
                text(value.text);
                return;
            case ValueKind::bytes: base64(value.bytes); return;
            case ValueKind::array:
                if (depth >= models::maximumValueDepth) Fail(Error::depth_limit);
                put("[");
                for (std::size_t i = 0; i < value.array.size(); ++i) {
                    if (i) put(",");
                    line(depth + 1);
                    node(value.array[i], depth + 1);
                }
                if (!value.array.empty()) line(depth);
                put("]");
                return;
            case ValueKind::object:
                if (depth >= models::maximumValueDepth) Fail(Error::depth_limit);
                put("{");
                for (std::size_t i = 0; i < value.object.size(); ++i) {
                    if (i) put(",");
                    line(depth + 1);
                    text(value.object[i].name);
                    put(pretty_ ? ": " : ":");
                    node(value.object[i].value, depth + 1);
                }
                if (!value.object.empty()) line(depth);
                put("}");
                return;
        }
        Fail(Error::invalid_model);
    }
    void base64(const std::vector<std::byte>& bytes) {
        ++counts_.base64;
        put("\"");
        put(encode(bytes, budget_));
        put("\"");
    }

public:
    static std::string encode(const std::vector<std::byte>& bytes, Budget& budget) {
        static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const std::uint64_t groups = bytes.size() / 3 + (bytes.size() % 3 != 0);
        budget.charge(groups, 4);
        std::string out;
        out.reserve(static_cast<std::size_t>(groups) * 4);
        for (std::size_t i = 0; i < bytes.size(); i += 3) {
            const std::size_t have = std::min<std::size_t>(3, bytes.size() - i);
            std::uint32_t group = 0;
            for (std::size_t k = 0; k < 3; ++k) group = group << 8 | (k < have ? std::to_integer<std::uint32_t>(bytes[i + k]) : 0u);
            for (std::size_t k = 0; k < 4; ++k) out.push_back(k <= have ? alphabet[group >> (18 - 6 * k) & 63] : '=');
        }
        return out;
    }

private:
    bool pretty_;
    Budget& budget_;
    JsonCounts& counts_;
    std::string out_;
};

// Unique names in column order, exactly as the converter's CSV to JSON writer makes them:
// an empty name becomes column_N, a repeated one gains _2, _3, ...
std::string UniqueName(std::string name, std::size_t column, std::set<std::string>& used,
                       std::map<std::string, std::uint64_t>& next, std::uint64_t& renamed) {
    bool changed = false;
    if (name.empty()) {
        name = "column_" + std::to_string(column + 1);
        changed = true;
    }
    if (used.count(name)) {
        changed = true;
        auto& suffix = next.try_emplace(name, 2).first->second; // taken names stay taken, so never restart
        std::string candidate;
        do candidate = name + "_" + std::to_string(suffix++);
        while (used.count(candidate));
        name = std::move(candidate);
    }
    used.insert(name);
    if (changed) ++renamed;
    return name;
}

struct Extent {
    std::uint64_t rows = 0, columns = 0, ragged = 0;
};
template <class Rows> Extent Measure(const Rows& rows, const Limits& limits) {
    Extent extent;
    extent.rows = rows.size();
    for (const auto& row : rows) extent.columns = std::max<std::uint64_t>(extent.columns, row.size());
    for (const auto& row : rows) extent.ragged += row.size() != extent.columns;
    if (extent.rows > limits.maximumRows) Fail(Error::row_limit);
    if (extent.columns > limits.maximumColumns) Fail(Error::column_limit);
    if (extent.columns && extent.rows > limits.maximumCells / extent.columns) Fail(Error::cell_limit);
    return extent;
}

// A known kind, and no content in a cell that says it is empty.
void RequireCell(const TableCell& cell) {
    if (cell.kind > CellKind::error || (cell.kind == CellKind::empty && !cell.value.empty())) Fail(Error::invalid_model);
}
struct CellCounts {
    std::uint64_t numbersAsText = 0, normalized = 0, datesAsText = 0, booleansAsText = 0, errors = 0, source = 0, empty = 0;
};
Value FromCell(const TableCell& cell, EmptyCells emptyCells, CellCounts& counts) {
    RequireCell(cell);
    RequireUtf8(cell.value);
    if (!cell.formatted.empty()) ++counts.source;
    switch (cell.kind) {
        case CellKind::empty:
            ++counts.empty;
            return emptyCells == EmptyCells::text ? Value::Text({}) : Value::Null();
        case CellKind::text: return Value::Text(cell.value);
        case CellKind::number: {
            Value number;
            if (!ParseNumber(cell.value, number)) {
                ++counts.numbersAsText;
                return Value::Text(cell.value);
            }
            const auto text = number.kind == ValueKind::integer ? std::to_string(number.integer)
                : number.kind == ValueKind::unsignedInteger ? std::to_string(number.unsignedInteger) : RealText(number.real);
            counts.normalized += text != cell.value;
            return number;
        }
        case CellKind::boolean:
            if (EqualsNoCase(cell.value, "true")) return Value::Boolean(true);
            if (EqualsNoCase(cell.value, "false")) return Value::Boolean(false);
            ++counts.booleansAsText;
            return Value::Text(cell.value);
        case CellKind::date:
            if (bool offset = false; IsTimestamp(cell.value, &offset)) return Value::Timestamp(cell.value);
            ++counts.datesAsText;
            return Value::Text(cell.value);
        case CellKind::error:
            ++counts.errors;
            return Value::Text(cell.value);
    }
    Fail(Error::invalid_model);
}

struct ValueCounts {
    std::uint64_t nested = 0, nulls = 0, emptyText = 0, base64 = 0, timestamps = 0, nonFinite = 0;
};
TableCell ToCell(const Value& value, Budget& text, Budget& model, ValueCounts& counts, JsonCounts& json) {
    TableCell cell;
    const auto set = [&](CellKind kind, std::string content) {
        cell.kind = kind;
        cell.value = std::move(content);
    };
    switch (value.kind) {
        case ValueKind::null: ++counts.nulls; return cell;
        case ValueKind::boolean: set(CellKind::boolean, value.boolean ? "true" : "false"); return cell;
        case ValueKind::integer: set(CellKind::number, std::to_string(value.integer)); return cell;
        case ValueKind::unsignedInteger: set(CellKind::number, std::to_string(value.unsignedInteger)); return cell;
        case ValueKind::real:
            if (std::isfinite(value.real)) {
                set(CellKind::number, RealText(value.real));
            } else {
                ++counts.nonFinite;
                set(CellKind::text, std::isnan(value.real) ? "NaN" : value.real < 0 ? "-Infinity" : "Infinity");
            }
            return cell;
        case ValueKind::text:
        case ValueKind::timestamp:
            RequireUtf8(value.text);
            model.charge(value.text.size());
            if (value.kind == ValueKind::timestamp && IsTimestamp(value.text, nullptr)) {
                set(CellKind::date, value.text);
                return cell;
            }
            counts.timestamps += value.kind == ValueKind::timestamp;
            if (value.text.empty()) {
                ++counts.emptyText; // the table readers also hold an empty string as an empty cell
                return cell;
            }
            set(CellKind::text, value.text);
            return cell;
        case ValueKind::bytes: {
            ++counts.base64;
            auto encoded = JsonText::encode(value.bytes, text);
            model.charge(encoded.size());
            if (!encoded.empty()) set(CellKind::text, std::move(encoded));
            return cell;
        }
        case ValueKind::array:
        case ValueKind::object: {
            ++counts.nested;
            auto encoded = JsonText(false, text, json).write(value);
            model.charge(encoded.size());
            set(CellKind::text, std::move(encoded));
            return cell;
        }
    }
    Fail(Error::invalid_model);
}
TableCell TextCell(std::string_view text, Budget& model) {
    RequireUtf8(text);
    model.charge(text.size());
    TableCell cell;
    if (!text.empty()) {
        cell.kind = CellKind::text;
        cell.value = std::string(text);
    }
    return cell;
}
// Charges a rows x columns table before it is allocated and returns it filled with empty cells.
Table MakeTable(std::uint64_t rows, std::uint64_t columns, const Limits& limits, Budget& model) {
    if (rows > limits.maximumRows) Fail(Error::row_limit);
    if (columns > limits.maximumColumns) Fail(Error::column_limit);
    if (columns && rows > limits.maximumCells / columns) Fail(Error::cell_limit);
    model.charge(rows, sizeof(std::vector<TableCell>));
    model.charge(rows * columns, sizeof(TableCell));
    Table table;
    table.columns = columns;
    table.rows.reserve(static_cast<std::size_t>(rows));
    for (std::uint64_t r = 0; r < rows; ++r) table.rows.emplace_back(static_cast<std::size_t>(columns));
    return table;
}

const Value& Select(const Value& root, std::string_view path) {
    const Value* at = &root;
    if (path.empty()) return root;
    if (path.front() != '/' || !ValidUtf8(path)) Fail(Error::data_path_invalid);
    for (std::size_t p = 0; p < path.size();) {
        const auto end = std::min(path.find('/', p + 1), path.size());
        std::string token;
        for (std::size_t i = p + 1; i < end; ++i) {
            if (path[i] != '~') {
                token.push_back(path[i]);
                continue;
            }
            if (++i >= end || (path[i] != '0' && path[i] != '1')) Fail(Error::data_path_invalid);
            token.push_back(path[i] == '0' ? '~' : '/');
        }
        p = end;
        const Value* next = nullptr;
        if (at->kind == ValueKind::object) {
            for (const auto& member : at->object)
                if (member.name == token) {
                    next = &member.value;
                    break;
                }
        } else if (at->kind == ValueKind::array) {
            std::uint64_t index = 0;
            const auto parsed = std::from_chars(token.data(), token.data() + token.size(), index);
            if (parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() && (token.size() == 1 || token[0] != '0')
                && index < at->array.size())
                next = &at->array[static_cast<std::size_t>(index)];
        }
        if (!next) Fail(Error::data_path_not_found);
        at = next;
    }
    return *at;
}
} // namespace

Result<Value> TableToData(const Table& table, const TableToDataOptions& options, const Limits& limits) noexcept {
    return Guard<Value>([&](Result<Value>& result) {
        const bool objects = options.shape == TableShape::objects;
        const bool omit = options.emptyCells == EmptyCells::omit;
        if (!objects && omit) Fail(Error::invalid_options); // omitting would shift the columns
        const auto extent = Measure(table.rows, limits);
        const std::uint64_t rows = objects && extent.rows ? extent.rows - 1 : extent.rows;
        Budget nodes(limits.maximumNodes, Error::item_limit), model(limits.maximumModelBytes, Error::model_limit);
        nodes.charge(1);
        nodes.charge(rows, extent.columns + 1);
        model.charge(rows, sizeof(Value));
        model.charge(rows * extent.columns, objects ? sizeof(Member) : sizeof(Value));

        CellCounts counts;
        std::vector<std::string> names;
        std::uint64_t renamed = 0;
        if (objects && extent.rows) {
            std::set<std::string> used;
            std::map<std::string, std::uint64_t> next;
            const auto& header = table.rows.front();
            for (std::size_t i = 0; i < extent.columns; ++i) {
                std::string name = i < header.size() ? header[i].value : std::string();
                RequireUtf8(name);
                if (i < header.size()) {
                    RequireCell(header[i]);
                    counts.source += !header[i].formatted.empty();
                }
                names.push_back(UniqueName(std::move(name), i, used, next, renamed));
                model.charge(rows + 2, names.back().size()); // every row repeats the name
            }
        }
        const TableCell absent;
        result.value = Value::Array();
        result.value.array.reserve(static_cast<std::size_t>(rows));
        for (std::size_t r = objects ? 1 : 0; r < table.rows.size(); ++r) {
            const auto& source = table.rows[r];
            result.value.array.push_back(objects ? Value::Object() : Value::Array());
            auto& row = result.value.array.back();
            if (objects) row.object.reserve(static_cast<std::size_t>(extent.columns));
            else row.array.reserve(static_cast<std::size_t>(extent.columns));
            for (std::size_t c = 0; c < extent.columns; ++c) {
                const auto& cell = c < source.size() ? source[c] : absent;
                model.charge(cell.value.size());
                auto value = FromCell(cell, options.emptyCells, counts);
                if (omit && cell.kind == CellKind::empty) continue;
                if (objects) row.object.push_back(Member{names[c], std::move(value)});
                else row.array.push_back(std::move(value));
            }
        }
        auto& report = result.report;
        report.emplace_back("table_shape", objects ? "objects" : "arrays");
        State(report, "data_rows", rows);
        State(report, "columns", extent.columns);
        Count(report, "column_names_renamed", renamed);
        if (objects && extent.rows && !rows) Count(report, "column_names_without_rows_dropped", extent.columns);
        Count(report, "ragged_rows_padded", extent.ragged);
        Count(report, omit ? "empty_cells_omitted" : options.emptyCells == EmptyCells::text ? "empty_cells_as_text" : "empty_cells_as_null", counts.empty);
        Count(report, "numbers_kept_as_text", counts.numbersAsText);
        Count(report, "number_spellings_normalized", counts.normalized);
        Count(report, "booleans_kept_as_text", counts.booleansAsText);
        Count(report, "dates_kept_as_text", counts.datesAsText);
        Count(report, "error_cells_as_text", counts.errors);
        Count(report, "cell_source_text_dropped", counts.source);
    });
}

Result<Table> DataToTable(const Value& root, const DataToTableOptions& options, const Limits& limits) noexcept {
    return Guard<Table>([&](Result<Table>& result) {
        const Value& data = Select(root, options.dataPath);
        Budget text(limits.maximumTextBytes, Error::text_limit), model(limits.maximumModelBytes, Error::model_limit);
        ValueCounts counts;
        JsonCounts json;
        const auto convert = [&](const Value& value) { return ToCell(value, text, model, counts, json); };
        auto& table = result.value;
        std::string shape;
        std::uint64_t missing = 0, ragged = 0, vacant = 0;
        if (data.kind == ValueKind::object) {
            shape = "name_value";
            table = MakeTable(std::uint64_t{data.object.size()} + 1, 2, limits, model);
            table.rows[0][0] = TextCell("name", model);
            table.rows[0][1] = TextCell("value", model);
            std::set<std::string_view> seen;
            for (std::size_t i = 0; i < data.object.size(); ++i) {
                const auto& member = data.object[i];
                if (!seen.insert(member.name).second) Fail(Error::duplicate_member);
                table.rows[i + 1][0] = TextCell(member.name, model);
                table.rows[i + 1][1] = convert(member.value);
            }
        } else if (data.kind != ValueKind::array) {
            Fail(Error::not_table_data);
        } else if (data.array.empty()) {
            shape = "empty";
        } else {
            const auto group = [](const Value& value) {
                return value.kind == ValueKind::object ? 0 : value.kind == ValueKind::array ? 1 : 2;
            };
            const int kind = group(data.array.front());
            for (const auto& row : data.array)
                if (group(row) != kind) Fail(Error::mixed_rows);
            if (data.array.size() > limits.maximumRows) Fail(Error::row_limit);
            if (kind == 0) {
                shape = "objects";
                std::map<std::string_view, std::size_t> index; // views into the caller's data
                std::vector<std::string_view> names;
                for (const auto& row : data.array)
                    for (const auto& member : row.object)
                        if (index.try_emplace(member.name, names.size()).second) {
                            if (names.size() >= limits.maximumColumns) Fail(Error::column_limit);
                            names.push_back(member.name);
                        }
                if (names.empty()) {
                    vacant = data.array.size();
                } else {
                    table = MakeTable(std::uint64_t{data.array.size()} + 1, names.size(), limits, model);
                    for (std::size_t c = 0; c < names.size(); ++c) table.rows[0][c] = TextCell(names[c], model);
                    std::vector<std::size_t> last(names.size(), 0); // row number that last set the column
                    for (std::size_t r = 1; r < table.rows.size(); ++r) {
                        const auto& members = data.array[r - 1].object;
                        for (const auto& member : members) {
                            const auto c = index.find(member.name)->second;
                            if (last[c] == r) Fail(Error::duplicate_member);
                            last[c] = r;
                            table.rows[r][c] = convert(member.value);
                        }
                        missing += names.size() - members.size();
                    }
                }
            } else if (kind == 1) {
                shape = "arrays";
                std::size_t columns = 0;
                for (const auto& row : data.array) columns = std::max(columns, row.array.size());
                if (!columns) {
                    vacant = data.array.size();
                } else {
                    table = MakeTable(data.array.size(), columns, limits, model);
                    for (std::size_t r = 0; r < table.rows.size(); ++r) {
                        const auto& source = data.array[r].array;
                        ragged += source.size() != columns;
                        for (std::size_t c = 0; c < source.size(); ++c) table.rows[r][c] = convert(source[c]);
                    }
                }
            } else {
                shape = "values";
                table = MakeTable(std::uint64_t{data.array.size()} + 1, 1, limits, model);
                table.rows[0][0] = TextCell("value", model);
                for (std::size_t r = 1; r < table.rows.size(); ++r) table.rows[r][0] = convert(data.array[r - 1]);
            }
        }
        auto& report = result.report;
        report.emplace_back("data_shape", shape);
        State(report, "rows", table.rows.size());
        State(report, "columns", table.columns);
        if (!options.dataPath.empty()) report.emplace_back("data_outside_path_dropped", "true");
        Count(report, "rows_without_values_dropped", vacant);
        Count(report, "ragged_rows_padded", ragged);
        Count(report, "missing_members_as_empty", missing);
        Count(report, "null_values_as_empty", counts.nulls);
        Count(report, "empty_text_as_empty", counts.emptyText);
        Count(report, "nested_values_as_json", counts.nested);
        Count(report, "binary_values_as_base64", counts.base64 + json.base64);
        Count(report, "timestamps_as_text", counts.timestamps + json.timestamps);
        Count(report, "non_finite_numbers_as_text", counts.nonFinite);
    });
}

Result<Document> TableToDocument(const Table& table, const TableToDocumentOptions& options, const Limits& limits) noexcept {
    return Guard<Document>([&](Result<Document>& result) {
        const auto extent = Measure(table.rows, limits);
        if (!extent.rows || !extent.columns) Fail(Error::empty_table);
        const std::uint64_t rows = extent.rows + !options.headerRow;
        if (rows > limits.maximumRows) Fail(Error::row_limit);
        if (rows > limits.maximumCells / extent.columns) Fail(Error::cell_limit);
        Budget model(limits.maximumModelBytes, Error::model_limit);
        model.charge(rows, sizeof(doc::Row));
        model.charge(rows * extent.columns, sizeof(doc::Cell));
        std::uint64_t sourceText = 0, returns = 0;
        const auto fill = [&](doc::Cell& target, std::string_view content) {
            if (content.empty()) return;
            RequireUtf8(content);
            model.charge(sizeof(doc::Run) + content.size());
            auto& text = target.emplace_back().text;
            if (content.find('\r') == std::string_view::npos) {
                text = std::string(content);
                return;
            }
            ++returns; // the document model breaks lines with LF only
            text.reserve(content.size());
            for (std::size_t i = 0; i < content.size(); ++i) {
                if (content[i] != '\r') text.push_back(content[i]);
                else if (i + 1 == content.size() || content[i + 1] != '\n') text.push_back('\n');
            }
        };
        doc::Block block;
        block.kind = doc::BlockKind::table;
        block.rows.reserve(static_cast<std::size_t>(rows));
        if (!options.headerRow) {
            auto& header = block.rows.emplace_back(static_cast<std::size_t>(extent.columns));
            for (std::size_t c = 0; c < header.size(); ++c) fill(header[c], "column_" + std::to_string(c + 1));
        }
        for (const auto& source : table.rows) {
            auto& row = block.rows.emplace_back(static_cast<std::size_t>(extent.columns));
            for (std::size_t c = 0; c < source.size(); ++c) {
                RequireCell(source[c]);
                fill(row[c], source[c].value);
                sourceText += !source[c].formatted.empty();
            }
        }
        result.value.blocks.push_back(std::move(block));
        State(result.report, "table_rows", extent.rows);
        State(result.report, "columns", extent.columns);
        if (!options.headerRow) result.report.emplace_back("header_row_generated", "true");
        Count(result.report, "ragged_rows_padded", extent.ragged);
        Count(result.report, "cell_source_text_dropped", sourceText);
        Count(result.report, "cells_with_line_breaks_normalized", returns);
    });
}

Result<Table> DocumentToTable(const Document& document, const DocumentToTableOptions& options, const Limits& limits) noexcept {
    return Guard<Table>([&](Result<Table>& result) {
        std::uint64_t tables = 0;
        const doc::Block* chosen = nullptr;
        for (const auto& block : document.blocks)
            if (block.kind == doc::BlockKind::table && tables++ == options.tableIndex) chosen = &block;
        if (!tables) Fail(Error::no_table);
        if (!chosen) Fail(Error::table_not_found);
        const auto extent = Measure(chosen->rows, limits);
        if (!extent.columns) Fail(Error::empty_table);
        Budget model(limits.maximumModelBytes, Error::model_limit);
        auto& table = result.value;
        table = MakeTable(extent.rows, extent.columns, limits, model);
        std::uint64_t links = 0, formatted = 0, inferred = 0;
        for (std::size_t r = 0; r < chosen->rows.size(); ++r)
            for (std::size_t c = 0; c < chosen->rows[r].size(); ++c) {
                std::string text;
                for (const auto& run : chosen->rows[r][c]) {
                    model.charge(run.text.size());
                    text += run.text;
                    links += !run.link.empty();
                    formatted += run.bold || run.italic;
                }
                if (text.empty()) continue;
                RequireUtf8(text);
                auto& cell = table.rows[r][c];
                cell.kind = CellKind::text;
                if (options.inferTypes) {
                    if (IsJsonNumber(text)) cell.kind = CellKind::number;
                    else if (EqualsNoCase(text, "true") || EqualsNoCase(text, "false")) cell.kind = CellKind::boolean;
                    inferred += cell.kind != CellKind::text;
                }
                cell.value = std::move(text);
            }
        State(result.report, "table_index", options.tableIndex);
        State(result.report, "tables_in_document", tables);
        State(result.report, "rows", extent.rows);
        State(result.report, "columns", extent.columns);
        Count(result.report, "other_blocks_dropped", document.blocks.size() - 1);
        Count(result.report, "ragged_rows_padded", extent.ragged);
        Count(result.report, "cell_links_dropped", links);
        Count(result.report, "formatted_runs_flattened", formatted);
        Count(result.report, "cells_with_inferred_type", inferred);
    });
}

Result<Document> DataToDocument(const Value& data, const Limits& limits) noexcept {
    return Guard<Document>([&](Result<Document>& result) {
        Budget text(std::min(limits.maximumTextBytes, limits.maximumModelBytes), Error::text_limit);
        JsonCounts counts;
        doc::Block block;
        block.kind = doc::BlockKind::code_block;
        block.language = "json";
        block.runs.emplace_back().text = JsonText(true, text, counts).write(data);
        State(result.report, "json_bytes", block.runs.front().text.size());
        Count(result.report, "binary_values_as_base64", counts.base64);
        Count(result.report, "timestamps_as_text", counts.timestamps);
        result.value.blocks.push_back(std::move(block));
    });
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_model: return "invalid_model";
        case Error::duplicate_member: return "duplicate_member";
        case Error::depth_limit: return "depth_limit";
        case Error::row_limit: return "row_limit";
        case Error::column_limit: return "column_limit";
        case Error::cell_limit: return "cell_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::text_limit: return "text_limit";
        case Error::not_table_data: return "not_table_data";
        case Error::mixed_rows: return "mixed_rows";
        case Error::data_path_invalid: return "data_path_invalid";
        case Error::data_path_not_found: return "data_path_not_found";
        case Error::unrepresentable_number: return "unrepresentable_number";
        case Error::empty_table: return "empty_table";
        case Error::no_table: return "no_table";
        case Error::table_not_found: return "table_not_found";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::invalid_options: return "Empty cells can be omitted only when rows are written as objects.";
        case Error::invalid_model: return "The decoded content is inconsistent or holds text that is not UTF-8.";
        case Error::duplicate_member: return "An object repeats a member name, so it has no single row of values.";
        case Error::depth_limit: return "The data is nested more deeply than 256 levels.";
        case Error::row_limit: return "The table has more rows than this conversion admits.";
        case Error::column_limit: return "The table has more columns than this conversion admits.";
        case Error::cell_limit: return "The table has more cells than this conversion admits.";
        case Error::item_limit: return "The table has more cells than structured data output admits.";
        case Error::model_limit: return "The converted content needs more memory than this conversion admits.";
        case Error::text_limit: return "The JSON text is longer than this conversion admits.";
        case Error::not_table_data: return "The data is a single value, not a list of rows or an object, so it cannot become a table.";
        case Error::mixed_rows: return "The list mixes objects, lists and plain values, so its items are not rows of one table.";
        case Error::data_path_invalid: return "The data_path option must be a JSON Pointer such as /results/items.";
        case Error::data_path_not_found: return "The data_path option names nothing in this data.";
        case Error::unrepresentable_number: return "The data holds NaN or an infinity where JSON text is needed, and JSON cannot express it.";
        case Error::empty_table: return "The table has no cells.";
        case Error::no_table: return "The document has no table.";
        case Error::table_not_found: return "The document has fewer tables than the table_index option asks for.";
        case Error::allocation_failed: return "Memory could not be allocated for the conversion.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::databridge
