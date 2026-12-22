#include "internal.hpp"
#include <cstdio>

namespace arken::fmt::biblio::detail {
bool ValidDay(int month, int day) { return month >= 1 && month <= 12 && day >= 1 && day <= (month == 2 ? 29 : month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31); }
namespace {
bool Number(std::string_view s, std::size_t minimum, std::size_t maximum, int& out) {
    if (s.size() < minimum || s.size() > maximum) return false;
    int value = 0;
    for (const char c : s) {
        if (!IsDigit(c)) return false;
        value = value * 10 + (c - '0');
    }
    out = value;
    return true;
}
int MonthNumber(std::string_view word) {
    static constexpr std::string_view names[] = {"january", "february", "march", "april", "may", "june", "july", "august",
        "september", "october", "november", "december"};
    static constexpr std::string_view seasons[] = {"spring", "summer", "autumn", "winter"};
    const auto w = Lower(word);
    if (w.size() >= 3)
        for (int i = 0; i < 12; ++i)
            if (names[i] == w || names[i].substr(0, 3) == w || (w.size() == 4 && names[i].substr(0, 4) == w)) return i + 1;
    for (int i = 0; i < 4; ++i)
        if (seasons[i] == w) return 21 + i;
    return w == "fall" ? 23 : 0;
}
bool ValidMonth(int m) { return (m >= 1 && m <= 12) || (m >= 21 && m <= 24); }
std::optional<DatePart> IsoPart(std::string_view s, bool& circa) {
    while (!s.empty() && (s.back() == '~' || s.back() == '?' || s.back() == '%')) {
        circa = true;
        s.remove_suffix(1);
    }
    if (const auto t = s.find_first_of("T "); t != std::string_view::npos && t == 10) s = s.substr(0, t); // time of day
    DatePart part;
    bool negative = false;
    if (!s.empty() && s.front() == 'Y') s.remove_prefix(1);
    if (!s.empty() && s.front() == '-') {
        negative = true;
        s.remove_prefix(1);
    }
    std::string_view fields[3];
    std::size_t count = 0;
    while (true) {
        if (count == 3) return std::nullopt;
        const auto dash = s.find('-');
        fields[count++] = s.substr(0, dash);
        if (dash == std::string_view::npos) break;
        s.remove_prefix(dash + 1);
    }
    if (!Number(fields[0], negative ? 1 : 3, 6, part.year)) return std::nullopt;
    // EDTF counts a year 0 (1 BC); CSL does not.
    if (negative) part.year = -part.year - 1;
    else if (part.year == 0) part.year = -1;
    part.hasYear = true;
    if (count > 1 && (!Number(fields[1], 1, 2, part.month) || !ValidMonth(part.month))) return std::nullopt;
    if (count > 2 && (!Number(fields[2], 1, 2, part.day) || !ValidDay(part.month, part.day))) return std::nullopt;
    return part;
}
}

std::optional<Date> ParseIsoDate(std::string_view s) {
    s = Trim(s);
    Date date;
    const auto slash = s.find('/');
    const auto first = IsoPart(s.substr(0, slash), date.circa);
    if (!first) return std::nullopt;
    date.parts.push_back(*first);
    if (slash != std::string_view::npos) {
        const auto end = s.substr(slash + 1);
        if (end.empty() || end == "..") { // open range
            date.parts.push_back(DatePart{0, 0, 0, true});
            return date;
        }
        const auto second = IsoPart(end, date.circa);
        if (!second) return std::nullopt;
        date.parts.push_back(*second);
    }
    return date;
}
std::optional<Date> ParseLooseDate(std::string_view s) {
    s = Trim(s);
    if (s.empty() || s.size() > 200) return std::nullopt;
    if (auto iso = ParseIsoDate(s)) return iso;
    if (s.front() == '-') return std::nullopt;
    DatePart ends[2];
    std::size_t current = 0;
    int pendingDay = 0; // "19 April"
    bool used = false;
    for (std::size_t i = 0; i < s.size();) {
        const bool digits = IsDigit(s[i]);
        if (!digits && !IsAlpha(s[i])) {
            if (static_cast<unsigned char>(s[i]) >= 0x80 && s.substr(i, 2) != "\xc2\xa0" && s.substr(i, 3) != "\xe2\x80\x93" && s.substr(i, 3) != "\xe2\x80\x94")
                return std::nullopt;
            i += static_cast<unsigned char>(s[i]) >= 0xe0 ? 3 : static_cast<unsigned char>(s[i]) >= 0x80 ? 2 : 1;
            continue;
        }
        const auto start = i;
        while (i < s.size() && (digits ? IsDigit(s[i]) : IsAlpha(s[i]))) ++i;
        const auto word = s.substr(start, i - start);
        auto* end = &ends[current];
        const auto advance = [&](DatePart next) {
            if (current == 1) return false;
            ends[++current] = next;
            end = &ends[current];
            return true;
        };
        int value = 0;
        if (digits && Number(word, 4, 4, value)) {
            if (value == 0) return std::nullopt;
            if (end->hasYear && !advance({})) return std::nullopt;
            end->year = value;
            end->hasYear = true;
        } else if (digits) {
            if (!Number(word, 1, 2, value) || value < 1 || value > 31) return std::nullopt;
            if (end->month == 0) {
                if (pendingDay) return std::nullopt;
                pendingDay = value;
            } else {
                if (end->month > 12) return std::nullopt;
                if (end->day && !advance(DatePart{end->year, end->month, 0, end->hasYear})) return std::nullopt;
                end->day = value;
            }
        } else {
            value = MonthNumber(word);
            if (!value) return std::nullopt;
            if (end->month && !advance(DatePart{end->year, 0, 0, end->hasYear})) return std::nullopt;
            end->month = value;
            if (pendingDay && value > 12) return std::nullopt;
            if (pendingDay) end->day = pendingDay;
            pendingDay = 0;
        }
        used = true;
    }
    if (!used || pendingDay) return std::nullopt;
    if (current == 1) { // "19-20 April 2016" and "Nov-Dec 2004": the year follows both ends
        if (!ends[0].hasYear && ends[1].hasYear) {
            ends[0].year = ends[1].year;
            ends[0].hasYear = true;
        } else if (ends[0].hasYear != ends[1].hasYear) return std::nullopt;
    }
    Date date;
    for (std::size_t i = 0; i <= current; ++i) {
        if (ends[i].day && !ValidDay(ends[i].month, ends[i].day)) return std::nullopt;
        date.parts.push_back(ends[i]);
    }
    return date;
}
std::optional<Date> ParseYear(std::string_view s) {
    s = Trim(s);
    bool circa = false;
    if (s.size() > 2 && s.front() == '[' && s.back() == ']') s = Trim(s.substr(1, s.size() - 2));
    for (const std::string_view prefix : {"circa", "ca.", "c.", "ca ", "~"})
        if (StartsWithNoCase(s, prefix)) {
            circa = true;
            s = Trim(s.substr(prefix.size()));
            break;
        }
    Date date;
    int year = 0;
    std::size_t at = 0;
    while (at < s.size() && IsDigit(s[at])) ++at;
    if (Number(s.substr(0, at), 4, 4, year) && year) { // "0000" is EDTF for 1 BC
        auto rest = Trim(s.substr(at));
        if (!rest.empty()) { // a second year after a dash or a slash
            const auto digit = rest.find_first_of("0123456789");
            if (digit == std::string_view::npos || digit > 6) return ParseIsoDate(s);
            const auto separator = Trim(rest.substr(0, digit));
            int second = 0;
            if (separator != "-" && separator != "--" && separator != "/" && separator != "\xe2\x80\x93") return ParseIsoDate(s);
            if (!Number(rest.substr(digit), 4, 4, second) || !second) return ParseIsoDate(s);
            date.parts = {DatePart{year, 0, 0, true}, DatePart{second, 0, 0, true}};
        } else date.parts = {DatePart{year, 0, 0, true}};
        date.circa = circa;
        return date;
    }
    auto iso = ParseIsoDate(s);
    if (iso) iso->circa = iso->circa || circa;
    return iso;
}

Value DateValue(Context& context, const Date& date) {
    auto value = Value::Object();
    if (!date.parts.empty()) {
        const bool season = date.parts.size() == 1 && date.parts.front().month > 12;
        auto list = Value::Array();
        for (const auto& part : date.parts) {
            auto one = Value::Array();
            one.array.push_back(Value::Integer(part.year));
            if (part.month && !season) one.array.push_back(Value::Integer(part.month));
            if (part.month && part.day && !season) one.array.push_back(Value::Integer(part.day));
            for (std::size_t i = 0; i <= one.array.size(); ++i) context.node();
            list.array.push_back(std::move(one));
        }
        Put(context, value, "date-parts", std::move(list));
        if (season) Put(context, value, "season", Value::Integer(date.parts.front().month - 20));
    }
    if (date.circa) Put(context, value, "circa", Value::Boolean(true));
    PutText(context, value, "literal", date.literal);
    return value;
}
Date DateFrom(const Value& value) { // a normalised CSL date
    Date date;
    date.literal = TextOf(value, "literal");
    if (const auto* circa = Find(value, "circa")) date.circa = circa->boolean;
    if (const auto* list = Find(value, "date-parts"))
        for (const auto& one : list->array) {
            DatePart part;
            part.hasYear = true;
            if (!one.array.empty()) part.year = static_cast<int>(one.array[0].integer);
            if (one.array.size() > 1) part.month = static_cast<int>(one.array[1].integer);
            if (one.array.size() > 2) part.day = static_cast<int>(one.array[2].integer);
            date.parts.push_back(part);
        }
    if (const auto* season = Find(value, "season"); season && date.parts.size() == 1 && !date.parts.front().month)
        date.parts.front().month = 20 + static_cast<int>(season->integer);
    return date;
}
std::string FormatIsoDate(const Date& date) {
    if (date.parts.empty()) return date.literal;
    std::string out;
    for (const auto& part : date.parts) {
        char buffer[48];
        if (!out.empty()) out += '/';
        if (part.year == 0 && !out.empty()) {
            out += "..";
            continue;
        }
        const int year = part.year < 0 ? -part.year - 1 : part.year;
        std::snprintf(buffer, sizeof buffer, "%s%04d", part.year < -1 ? "-" : "", year);
        out += buffer;
        if (part.month) {
            std::snprintf(buffer, sizeof buffer, "-%02d", part.month);
            out += buffer;
        }
        if (part.month && part.day) {
            std::snprintf(buffer, sizeof buffer, "-%02d", part.day);
            out += buffer;
        }
        if (date.circa && &part == &date.parts.front()) out += '~';
    }
    return out;
}
} // namespace arken::fmt::biblio::detail
