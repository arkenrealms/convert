#pragma once
#include "content_line.hpp"
#include <array>

// Rows of flat columns: the column table of a format, building rows while reading, and
// resolving column names while writing. Also date-times, durations and content hashes.
namespace arken::fmt::vcard {
struct Def {
    std::string_view base;                       // column name
    bool repeat;                                 // may legitimately repeat (an array with ReadOptions::arrays)
    bool list;                                   // main value is a comma-separated text list
    std::initializer_list<std::string_view> subs; // further columns "<base>_<sub>"
    unsigned components = 0;                     // iCalendar: component mask
};
struct Item {
    std::vector<std::pair<std::string_view, Value>> cells; // "" is the main value; names point into Def tables
    void set(std::string_view sub, Value value) {
        for (auto& cell : cells)
            if (cell.first == sub) { cell.second = std::move(value); return; }
        cells.emplace_back(sub, std::move(value));
    }
    void text(std::string_view sub, std::string value) {
        if (!value.empty()) set(sub, Value::Text(std::move(value)));
    }
    [[nodiscard]] const Value* get(std::string_view sub) const {
        for (const auto& cell : cells)
            if (cell.first == sub) return &cell.second;
        return nullptr;
    }
    // Refers to the cell: comparing it copies nothing.
    [[nodiscard]] std::string_view str(std::string_view sub) const {
        const auto* value = get(sub);
        return value ? std::string_view(value->text) : std::string_view{};
    }
};
struct Budget {
    std::uint64_t nodes, bytes;
    explicit Budget(const registry::Limits& limits) : nodes(limits.maximumItems), bytes(limits.maximumModelBytes) {}
    void charge(std::uint64_t textBytes);
};
// One entry while reading: items per column definition, plus unmapped text properties.
struct Row {
    std::vector<std::vector<Item>> items;
    std::map<std::string, std::vector<std::string>> other;
    explicit Row(std::size_t definitions) : items(definitions) {}
    void clear() {
        for (auto& list : items) list.clear();
        other.clear();
    }
};
void AppendRow(Value& rows, std::span<const Def>, Row&, const Value* leading, std::string_view leadingName,
               bool arrays, Budget&, Counts&);

struct Alias { std::string_view name, base, sub, type; };
// One entry while writing. All cells are text (numbers and booleans converted); list
// columns given as arrays keep their exact items in `lists`.
struct WriteItem {
    std::map<std::string_view, std::string> cells;
    std::vector<std::string> list;
    [[nodiscard]] std::string str(std::string_view sub) const {
        const auto it = cells.find(sub);
        return it == cells.end() ? std::string{} : it->second;
    }
};
struct WriteRow {
    std::vector<std::vector<WriteItem>> items; // per definition, in number order
    std::vector<std::pair<std::string, std::string>> other; // X-NAME, text
    std::string leading;
    bool empty = true;
};
class RowReader {
public:
    RowReader(std::span<const Def> defs, std::span<const Alias> aliases, std::string_view leading, const registry::Limits&, Counts&);
    // The rows of the model: an array of objects or a single object.
    [[nodiscard]] std::span<const Value> rows(const Value& model) const;
    void read(const Value& row, WriteRow& out);
private:
    struct Target { int def = -1; std::uint32_t number = 1; std::string_view sub, type; bool leading = false; std::string other; };
    [[nodiscard]] Target resolve(std::string_view name) const;
    [[nodiscard]] bool scalar(const Value&, std::string& out);
    std::span<const Def> defs_;
    std::span<const Alias> aliases_;
    std::string_view leading_;
    std::uint64_t nodes_, maximumNodes_;
    Counts& counts_;
    std::map<std::string, Target, std::less<>> cache_;
};
[[nodiscard]] std::vector<std::string> ListItems(const WriteItem&); // exact list, or the main text split at commas

struct Stamp {
    int year = 0, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    bool time = false;
    enum class Zone { none, utc, offset } zone = Zone::none;
    int offsetMinutes = 0;
    std::string fraction; // digits after the point
    auto key() const { return std::array<int, 6>{year, month, day, hour, minute, second}; }
};
// Basic (20260131T120000Z) and extended (2026-01-31T12:00:00+01:00, blank for T) forms.
[[nodiscard]] std::optional<Stamp> ParseStamp(std::string_view);
[[nodiscard]] std::string Rfc3339(const Stamp&);
[[nodiscard]] std::string Basic(const Stamp&); // without fraction; "Z" or "+0100" as present
[[nodiscard]] bool ToUtc(Stamp&);              // applies an offset; false outside years 0..9999
[[nodiscard]] bool ValidDuration(std::string_view);
[[nodiscard]] std::optional<std::int64_t> ParseInteger(std::string_view);
[[nodiscard]] std::optional<std::string> GeoPair(std::string_view, char separator); // "lat,lon" from , or ; or geo:
[[nodiscard]] bool LooksLikeUri(std::string_view);
// A UUID (version 8) made of SHA-256(content).
[[nodiscard]] std::string ContentUuid(std::string_view content);
} // namespace arken::fmt::vcard
