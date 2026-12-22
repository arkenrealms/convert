#include "fields.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::vcard {
namespace {
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool AllDigits(std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), Digit); }
int Number(std::string_view digits) {
    int value = 0;
    for (const char c : digits) value = value * 10 + (c - '0');
    return value;
}
std::string Pad(int value, int width) {
    auto text = std::to_string(value);
    return text.size() < static_cast<std::size_t>(width) ? std::string(static_cast<std::size_t>(width) - text.size(), '0') + text : text;
}
int DaysInMonth(int year, int month) {
    constexpr int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : days[month - 1];
}
std::uint32_t Rotate(std::uint32_t v, int by) { return (v >> by) | (v << (32 - by)); }
std::array<std::uint8_t, 32> Sha256(std::string_view content) {
    static constexpr std::uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string padded(content);
    padded.push_back(static_cast<char>(0x80));
    while (padded.size() % 64 != 56) padded.push_back('\0');
    const std::uint64_t bits = static_cast<std::uint64_t>(content.size()) * 8;
    for (int shift = 56; shift >= 0; shift -= 8) padded.push_back(static_cast<char>((bits >> shift) & 0xFF));
    for (std::size_t block = 0; block < padded.size(); block += 64) {
        std::uint32_t w[64];
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = 0;
            for (std::size_t j = 0; j < 4; ++j) w[i] = (w[i] << 8) | static_cast<std::uint8_t>(padded[block + i * 4 + j]);
        }
        for (std::size_t i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (Rotate(w[i - 15], 7) ^ Rotate(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7]
                 + (Rotate(w[i - 2], 17) ^ Rotate(w[i - 2], 19) ^ (w[i - 2] >> 10));
        std::uint32_t v[8];
        std::copy(h, h + 8, v);
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t t1 = v[7] + (Rotate(v[4], 6) ^ Rotate(v[4], 11) ^ Rotate(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const std::uint32_t t2 = (Rotate(v[0], 2) ^ Rotate(v[0], 13) ^ Rotate(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int j = 7; j > 0; --j) v[j] = v[j - 1];
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; ++i) h[i] += v[i];
    }
    std::array<std::uint8_t, 32> digest{};
    for (std::size_t i = 0; i < 32; ++i) digest[i] = static_cast<std::uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
    return digest;
}
}

void Budget::charge(std::uint64_t textBytes) {
    if (!nodes) Fail("item_limit", "The file has more values than this conversion admits.");
    --nodes;
    const std::uint64_t cost = textBytes + sizeof(Value) + 48;
    if (cost > bytes) Fail("model_limit", "The file needs more memory than this conversion admits.");
    bytes -= cost;
}

void AppendRow(Value& rows, std::span<const Def> defs, Row& row, const Value* leading, std::string_view leadingName,
               bool arrays, Budget& budget, Counts& counts) {
    auto object = Value::Object();
    budget.charge(0);
    const auto put = [&](Value& into, std::string name, Value value) {
        budget.charge(name.size() + value.text.size());
        for (const auto& element : value.array) budget.charge(element.text.size());
        into.object.push_back({std::move(name), std::move(value)});
    };
    if (leading) put(object, std::string(leadingName), *leading);
    for (std::size_t d = 0; d < defs.size(); ++d) {
        const auto& def = defs[d];
        auto& items = row.items[d];
        std::erase_if(items, [](const Item& item) { return item.cells.empty(); });
        if (items.empty()) continue;
        if (arrays && def.repeat) {
            auto array = Value::Array();
            for (auto& item : items) {
                if (def.subs.size() == 0) {
                    budget.charge(item.cells[0].second.text.size());
                    array.array.push_back(std::move(item.cells[0].second));
                    continue;
                }
                budget.charge(0);
                auto entry = Value::Object();
                for (auto& [sub, value] : item.cells) put(entry, sub.empty() ? "value" : std::string(sub), std::move(value));
                array.array.push_back(std::move(entry));
            }
            budget.charge(def.base.size());
            object.object.push_back({std::string(def.base), std::move(array)});
            continue;
        }
        if (!def.repeat && items.size() > 1) counts.add("unexpected_repeats", items.size() - 1);
        for (std::size_t i = 0; i < items.size(); ++i) {
            std::string prefix(def.base);
            if (i) prefix += "_" + std::to_string(i + 1);
            for (auto& [sub, value] : items[i].cells) put(object, sub.empty() ? prefix : prefix + "_" + std::string(sub), std::move(value));
        }
    }
    for (auto& [name, values] : row.other)
        for (std::size_t i = 0; i < values.size(); ++i)
            put(object, i ? name + "_" + std::to_string(i + 1) : name, Value::Text(std::move(values[i])));
    rows.array.push_back(std::move(object));
}

RowReader::RowReader(std::span<const Def> defs, std::span<const Alias> aliases, std::string_view leading,
                     const registry::Limits& limits, Counts& counts)
    : defs_(defs), aliases_(aliases), leading_(leading), nodes_(0), maximumNodes_(limits.maximumItems), counts_(counts) {}

std::span<const Value> RowReader::rows(const Value& model) const {
    using Kind = arken::file_conversion::v1::models::ValueKind;
    if (model.kind == Kind::object) return {&model, 1};
    if (model.kind != Kind::array) Fail("unsupported_structure", "The data must be an array of objects, one per entry.");
    if (model.array.empty()) Fail("no_entries", "The data contains no entries.");
    if (model.array.size() > maximumNodes_) Fail("item_limit", "The data has more entries than this conversion admits.");
    for (const auto& row : model.array)
        if (row.kind != Kind::object) Fail("unsupported_structure", "The data must be an array of objects, one per entry.");
    return model.array;
}
RowReader::Target RowReader::resolve(std::string_view raw) const {
    Target target;
    const auto trimmed = Trim(raw);
    if (trimmed.size() > 256) return target;
    if (StartsNoCase(trimmed, "X-")) {
        auto name = trimmed.substr(0, trimmed.find('_')); // a repeat number follows the underscore
        const bool valid = name.size() > 2 && std::all_of(name.begin(), name.end(), [](char c) {
            return Digit(c) || c == '-' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
        if (valid && (name.size() == trimmed.size() || AllDigits(trimmed.substr(name.size() + 1)))) target.other = Upper(name);
        return target;
    }
    auto name = Lower(trimmed);
    for (auto& c : name)
        if (c == ' ' || c == '-') c = '_';
    if (!leading_.empty() && name == leading_) { target.leading = true; return target; }
    std::size_t best = 0;
    for (std::size_t d = 0; d < defs_.size(); ++d) {
        const auto& def = defs_[d];
        if (name.size() < def.base.size() || def.base.size() <= best || name.compare(0, def.base.size(), def.base) != 0) continue;
        std::string_view rest = std::string_view(name).substr(def.base.size());
        Target found;
        if (!rest.empty()) {
            if (rest[0] != '_') continue;
            rest.remove_prefix(1);
            std::size_t digits = 0;
            while (digits < rest.size() && Digit(rest[digits])) ++digits;
            if (digits) {
                if (digits > 6 || (digits < rest.size() && rest[digits] != '_')) continue;
                found.number = static_cast<std::uint32_t>(Number(rest.substr(0, digits)));
                if (!found.number) continue;
                rest.remove_prefix(digits);
                if (!rest.empty()) rest.remove_prefix(1);
                else rest = {};
            }
            if (!rest.empty()) {
                const auto sub = std::find(def.subs.begin(), def.subs.end(), rest);
                if (sub == def.subs.end()) continue;
                found.sub = *sub;
            } else if (name.back() == '_') continue;
        }
        found.def = static_cast<int>(d);
        best = def.base.size();
        target = std::move(found);
    }
    if (target.def >= 0) return target;
    for (const auto& alias : aliases_)
        if (alias.name == name)
            for (std::size_t d = 0; d < defs_.size(); ++d)
                if (defs_[d].base == alias.base) {
                    target.def = static_cast<int>(d);
                    target.sub = alias.sub;
                    target.type = alias.type;
                    // Typed aliases ("mobile", "work_phone") are items of their own.
                    if (!alias.type.empty()) target.number = 1'000'000 + static_cast<std::uint32_t>(&alias - aliases_.data());
                }
    return target;
}
bool RowReader::scalar(const Value& value, std::string& out) {
    using Kind = arken::file_conversion::v1::models::ValueKind;
    switch (value.kind) {
        case Kind::null: out.clear(); return true;
        case Kind::boolean: out = value.boolean ? "true" : "false"; return true;
        case Kind::integer: out = std::to_string(value.integer); return true;
        case Kind::unsignedInteger: out = std::to_string(value.unsignedInteger); return true;
        case Kind::real: {
            if (!std::isfinite(value.real)) return false;
            char buffer[64];
            const bool whole = std::fabs(value.real) < 1e15 && value.real == std::floor(value.real);
            const auto result = whole ? std::to_chars(buffer, buffer + sizeof buffer, static_cast<std::int64_t>(value.real))
                                      : arken::number_text::ToChars(buffer, buffer + sizeof buffer, value.real);
            out.assign(buffer, result.ptr);
            return true;
        }
        case Kind::text: case Kind::timestamp: out = value.text; return true;
        case Kind::bytes: case Kind::array: case Kind::object: break;
    }
    return false;
}
void RowReader::read(const Value& row, WriteRow& out) {
    using Kind = arken::file_conversion::v1::models::ValueKind;
    out.items.assign(defs_.size(), {});
    out.other.clear();
    out.leading.clear();
    out.empty = true;
    std::map<std::pair<int, std::uint32_t>, WriteItem> items;
    const auto count = [&] {
        if (++nodes_ > maximumNodes_) Fail("item_limit", "The data has more values than this conversion admits.");
    };
    const auto ignored = [&](std::string_view name) {
        counts_.add("fields_ignored");
        if (ValidUtf8(name)) {
            std::string shown;
            for (const char c : name.substr(0, 64))
                if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F) shown.push_back(c);
            counts_.name("ignored_field", shown);
        }
    };
    const auto store = [&](int def, std::uint32_t number, std::string_view sub, std::string_view type, std::string text, std::string_view name) {
        if (Trim(text).empty()) return;
        auto& item = items[{def, number}];
        if (!item.list.empty()) { ignored(name); return; } // the same list already came as an array
        if (!item.cells.emplace(sub, std::move(text)).second) { ignored(name); return; }
        if (!type.empty()) item.cells.emplace("type", std::string(type));
        out.empty = false;
    };
    for (const auto& member : row.object) {
        count();
        auto known = cache_.find(member.name);
        if (known == cache_.end()) {
            if (cache_.size() >= 65536) cache_.clear();
            known = cache_.emplace(member.name, resolve(member.name)).first;
        }
        const auto& target = known->second;
        std::string text;
        if (target.leading || !target.other.empty()) {
            if (!scalar(member.value, text)) { ignored(member.name); continue; }
            if (target.leading) out.leading = std::move(text);
            else if (!text.empty()) out.other.emplace_back(target.other, std::move(text));
            continue;
        }
        if (target.def < 0) {
            if (member.value.kind != Kind::null && !(member.value.kind == Kind::text && member.value.text.empty())) ignored(member.name);
            continue;
        }
        if (scalar(member.value, text)) {
            store(target.def, target.number, target.sub, target.type, std::move(text), member.name);
            continue;
        }
        const auto& def = defs_[static_cast<std::size_t>(target.def)];
        if (member.value.kind != Kind::array && member.value.kind != Kind::object) { ignored(member.name); continue; }
        const std::span<const Value> elements = member.value.kind == Kind::array ? std::span<const Value>(member.value.array)
                                                                                 : std::span<const Value>(&member.value, 1);
        if (def.list && target.sub.empty()) {
            WriteItem list;
            for (const auto& element : elements) {
                count();
                if (!scalar(element, text)) ignored(member.name);
                else if (!text.empty()) list.list.push_back(text);
            }
            if (list.list.empty()) continue;
            if (items.emplace(std::pair{target.def, target.number}, std::move(list)).second) out.empty = false;
            else ignored(member.name);
            continue;
        }
        if (elements.size() > maximumPropertiesPerEntry) Fail("item_limit", "One entry repeats a value more often than this conversion admits.");
        std::uint32_t number = target.number;
        for (const auto& element : elements) {
            count();
            if (element.kind == Kind::object && target.sub.empty()) {
                for (const auto& cell : element.object) {
                    count();
                    const auto name = Lower(Trim(cell.name));
                    const auto sub = std::find(def.subs.begin(), def.subs.end(), std::string_view(name));
                    if ((name != "value" && sub == def.subs.end()) || !scalar(cell.value, text)) { ignored(member.name); continue; }
                    store(target.def, number, name == "value" ? std::string_view{} : *sub, {}, std::move(text), member.name);
                }
            } else if (scalar(element, text)) store(target.def, number, target.sub, target.type, std::move(text), member.name);
            else ignored(member.name);
            ++number;
        }
    }
    for (auto& [key, item] : items) out.items[static_cast<std::size_t>(key.first)].push_back(std::move(item));
}
std::vector<std::string> ListItems(const WriteItem& item) {
    if (!item.list.empty()) return item.list;
    std::vector<std::string> out;
    const auto text = item.str("");
    for (std::size_t start = 0; start <= text.size();) {
        const auto end = std::min(text.find(',', start), text.size());
        const auto part = Trim(std::string_view(text).substr(start, end - start));
        if (!part.empty()) out.emplace_back(part);
        start = end + 1;
    }
    return out;
}

std::optional<Stamp> ParseStamp(std::string_view s) {
    s = Trim(s);
    Stamp stamp;
    const auto take = [&](std::size_t count, int& into) {
        if (s.size() < count || !AllDigits(s.substr(0, count))) return false;
        into = Number(s.substr(0, count));
        s.remove_prefix(count);
        return true;
    };
    const auto skip = [&](char c) {
        if (s.empty() || s[0] != c) return false;
        s.remove_prefix(1);
        return true;
    };
    if (!take(4, stamp.year)) return std::nullopt;
    const bool dashed = skip('-');
    if (!take(2, stamp.month) || (dashed && !skip('-')) || !take(2, stamp.day)) return std::nullopt;
    if (stamp.month < 1 || stamp.month > 12 || stamp.day < 1 || stamp.day > DaysInMonth(stamp.year, stamp.month)) return std::nullopt;
    if (s.empty() || s == "Z") return stamp; // "20131210Z" is a date in Google's calendars
    if (!skip('T') && !skip('t') && !skip(' ')) return std::nullopt;
    stamp.time = true;
    if (!take(2, stamp.hour)) return std::nullopt;
    const bool colons = skip(':');
    if (!take(2, stamp.minute)) return std::nullopt;
    if (colons ? skip(':') : (!s.empty() && Digit(s[0]))) {
        if (!take(2, stamp.second)) return std::nullopt;
        if (skip('.') || skip(',')) {
            std::size_t digits = 0;
            while (digits < s.size() && Digit(s[digits])) ++digits;
            if (!digits || digits > 9) return std::nullopt;
            stamp.fraction = s.substr(0, digits);
            s.remove_prefix(digits);
        }
    }
    if (stamp.hour > 23 || stamp.minute > 59 || stamp.second > 60) return std::nullopt;
    if (s.empty()) return stamp;
    if (s == "Z" || s == "z") { stamp.zone = Stamp::Zone::utc; return stamp; }
    const int sign = s[0] == '-' ? -1 : 1;
    if (!skip('+') && !skip('-')) return std::nullopt;
    int hours = 0, minutes = 0;
    if (!take(2, hours)) return std::nullopt;
    if (!s.empty()) {
        (void)skip(':');
        if (!take(2, minutes)) return std::nullopt;
    }
    if (!s.empty() || hours > 23 || minutes > 59) return std::nullopt;
    stamp.zone = Stamp::Zone::offset;
    stamp.offsetMinutes = sign * (hours * 60 + minutes);
    return stamp;
}
namespace {
std::string Offset(int minutes, std::string_view separator) {
    const int size = minutes < 0 ? -minutes : minutes;
    return (minutes < 0 ? "-" : "+") + Pad(size / 60, 2) + std::string(separator) + Pad(size % 60, 2);
}
}
std::string Rfc3339(const Stamp& s) {
    auto out = Pad(s.year, 4) + "-" + Pad(s.month, 2) + "-" + Pad(s.day, 2);
    if (!s.time) return out;
    out += "T" + Pad(s.hour, 2) + ":" + Pad(s.minute, 2) + ":" + Pad(s.second, 2);
    if (!s.fraction.empty()) out += "." + s.fraction;
    if (s.zone == Stamp::Zone::utc) out += "Z";
    if (s.zone == Stamp::Zone::offset) out += Offset(s.offsetMinutes, ":");
    return out;
}
std::string Basic(const Stamp& s) {
    auto out = Pad(s.year, 4) + Pad(s.month, 2) + Pad(s.day, 2);
    if (!s.time) return out;
    out += "T" + Pad(s.hour, 2) + Pad(s.minute, 2) + Pad(s.second, 2);
    if (s.zone == Stamp::Zone::utc) out += "Z";
    if (s.zone == Stamp::Zone::offset) out += Offset(s.offsetMinutes, "");
    return out;
}
bool ToUtc(Stamp& s) {
    if (s.zone == Stamp::Zone::offset) {
        int minutes = s.hour * 60 + s.minute - s.offsetMinutes;
        if (minutes < 0) { minutes += 1440; --s.day; }
        else if (minutes >= 1440) { minutes -= 1440; ++s.day; }
        s.hour = minutes / 60;
        s.minute = minutes % 60;
        if (s.day < 1) {
            if (--s.month < 1) { s.month = 12; --s.year; }
            if (s.year < 0) return false;
            s.day = DaysInMonth(s.year, s.month);
        } else if (s.day > DaysInMonth(s.year, s.month)) {
            s.day = 1;
            if (++s.month > 12) { s.month = 1; ++s.year; }
            if (s.year > 9999) return false;
        }
        s.offsetMinutes = 0;
    }
    s.zone = Stamp::Zone::utc;
    return true;
}
bool ValidDuration(std::string_view s) {
    if (!s.empty() && (s[0] == '+' || s[0] == '-')) s.remove_prefix(1);
    if (s.size() < 3 || s[0] != 'P') return false;
    s.remove_prefix(1);
    std::string_view order = "WD";
    bool any = false, time = false;
    while (!s.empty()) {
        if (s[0] == 'T') {
            if (time) return false;
            time = true;
            order = "HMS";
            s.remove_prefix(1);
            if (s.empty()) return false;
            continue;
        }
        std::size_t digits = 0;
        while (digits < s.size() && Digit(s[digits])) ++digits;
        if (!digits || digits > 9 || digits == s.size()) return false;
        const auto at = order.find(s[digits]);
        if (at == std::string_view::npos) return false;
        order.remove_prefix(at + 1);
        s.remove_prefix(digits + 1);
        any = true;
    }
    return any;
}
std::optional<std::int64_t> ParseInteger(std::string_view s) {
    s = Trim(s);
    if (!s.empty() && s[0] == '+') s.remove_prefix(1);
    std::int64_t value = 0;
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (s.empty() || result.ec != std::errc{} || result.ptr != s.data() + s.size()) return std::nullopt;
    return value;
}
std::optional<std::string> GeoPair(std::string_view s, char separator) {
    s = Trim(s);
    if (StartsNoCase(s, "geo:")) s.remove_prefix(4);
    if (const auto parameters = s.find(','); parameters != std::string_view::npos) // geo:1,2;u=5
        s = s.substr(0, s.find(';', parameters));
    const auto at = s.find_first_of(",;");
    if (at == std::string_view::npos) return std::nullopt;
    const auto number = [](std::string_view t, double limit) -> std::optional<std::string> {
        t = Trim(t);
        if (!t.empty() && t[0] == '+') t.remove_prefix(1);
        double value = 0;
        if (t.empty() || t.size() > 40) return std::nullopt;
        const auto result = arken::number_text::FromChars(t.data(), t.data() + t.size(), value, std::chars_format::fixed);
        if (result.ec != std::errc{} || result.ptr != t.data() + t.size() || !std::isfinite(value) || std::fabs(value) > limit) return std::nullopt;
        return std::string(t);
    };
    const auto latitude = number(s.substr(0, at), 90), longitude = number(s.substr(at + 1), 180);
    if (!latitude || !longitude) return std::nullopt;
    return *latitude + separator + *longitude;
}
bool LooksLikeUri(std::string_view s) {
    const auto colon = s.find(':');
    if (colon == std::string_view::npos || colon < 2 || colon + 1 == s.size()) return false;
    for (std::size_t i = 0; i < colon; ++i) {
        const char c = s[i];
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter && (i == 0 || (!Digit(c) && c != '+' && c != '-' && c != '.'))) return false;
    }
    return s.find_first_of(" \t\r\n\"<>\\") == std::string_view::npos;
}
std::string ContentUuid(std::string_view content) {
    auto digest = Sha256(content);
    digest[6] = static_cast<std::uint8_t>((digest[6] & 0x0F) | 0x80);
    digest[8] = static_cast<std::uint8_t>((digest[8] & 0x3F) | 0x80);
    std::string out;
    for (std::size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        out.push_back("0123456789abcdef"[digest[i] >> 4]);
        out.push_back("0123456789abcdef"[digest[i] & 15]);
    }
    return out;
}
} // namespace arken::fmt::vcard
