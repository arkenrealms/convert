#include "dates.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace arken::fmt::stats::detail {
namespace {
template <std::size_t N>
bool OneOf(std::string_view name, const std::array<std::string_view, N>& names) {
    return std::find(names.begin(), names.end(), name) != names.end();
}
bool StartsWith(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }
bool Digit(char c) { return c >= '0' && c <= '9'; }
std::string Upper(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}
// "DATE9." -> "DATE", "E8601DT26.6" -> "E8601DT", "YYMMDDD10" -> "YYMMDDD"
std::string BaseName(std::string_view format) {
    std::string name = Upper(format);
    while (!name.empty() && name.back() == ' ') name.pop_back();
    const auto dropDigits = [&] { while (!name.empty() && Digit(name.back())) name.pop_back(); };
    dropDigits();
    if (!name.empty() && name.back() == '.') {
        name.pop_back();
        dropDigits();
    }
    return name;
}
constexpr std::int64_t daysTo1970From1960 = 3653;     // 1960-01-01 .. 1970-01-01
constexpr std::int64_t daysTo1970From1582 = 141428;   // 1582-10-14 .. 1970-01-01
constexpr std::int64_t firstDay = -719162, lastDay = 2932896; // 0001-01-01 and 9999-12-31, from 1970

std::int64_t FloorDiv(std::int64_t a, std::int64_t b) {
    const auto q = a / b;
    return a % b != 0 && (a < 0) != (b < 0) ? q - 1 : q;
}
// Days since 1970-01-01 of a proleptic Gregorian date, and back.
std::int64_t DaysFromCivil(std::int64_t y, int m, int d) {
    y -= m <= 2;
    const std::int64_t era = FloorDiv(y, 400);
    const std::int64_t yoe = y - era * 400;
    const std::int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void AppendDate(std::string& out, std::int64_t days) {
    const std::int64_t z = days + 719468;
    const std::int64_t era = FloorDiv(z, 146097);
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const int day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    const int year = static_cast<int>(yoe + era * 400 + (month <= 2));
    char text[48];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", year, month, day);
    out += text;
}
void AppendTime(std::string& out, std::int64_t second, std::int64_t fraction, int digits, bool leap) {
    char text[80];
    std::snprintf(text, sizeof(text), "%02d:%02d:%02d", static_cast<int>(second / 3600),
                  static_cast<int>(second / 60 % 60), static_cast<int>(second % 60) + (leap ? 1 : 0));
    out += text;
    if (fraction == 0) return;
    std::snprintf(text, sizeof(text), "%0*lld", digits, static_cast<long long>(fraction));
    std::string tail(text);
    while (!tail.empty() && tail.back() == '0') tail.pop_back();
    out += '.';
    out += tail;
}
// value (in units of 10^-shift seconds) as whole seconds plus a decimal fraction, using the
// fewest decimals that give the same binary64 value, and never more than microseconds of it.
struct Instant { std::int64_t seconds = 0, fraction = 0; int digits = 0; };
bool Split(double value, int shift, Instant& out) {
    if (!std::isfinite(value) || std::fabs(value) > 1e15) return false;
    double power = 1;
    std::int64_t scaled = 0;
    int used = 0;
    for (int digits = 0; digits + shift <= 6; ++digits, power *= 10) {
        if (std::fabs(value) * power > 9e18) break;
        const double rounded = std::nearbyint(value * power);
        scaled = static_cast<std::int64_t>(rounded);
        used = digits;
        if (rounded / power == value) break;
    }
    const int total = used + shift;
    std::int64_t unit = 1;
    for (int i = 0; i < total; ++i) unit *= 10;
    out.seconds = FloorDiv(scaled, unit);
    out.fraction = scaled - out.seconds * unit;
    out.digits = total;
    return true;
}
// seconds are counted from midnight of the epoch day; epochDays is that day from 1970.
bool AppendDateTime(std::string& out, const Instant& at, std::int64_t epochDays, bool dateOnlyAtMidnight, bool leap) {
    const std::int64_t day = FloorDiv(at.seconds, 86400);
    const std::int64_t second = at.seconds - day * 86400;
    if (day < firstDay - epochDays || day > lastDay - epochDays) return false;
    AppendDate(out, day + epochDays);
    if (dateOnlyAtMidnight && second == 0 && at.fraction == 0) return true;
    out += 'T';
    AppendTime(out, second, at.fraction, at.digits, leap);
    return true;
}
bool AppendDays(std::string& out, double value) {
    if (std::fabs(value) > 1e7) return false;
    if (value == std::floor(value)) {
        const auto day = static_cast<std::int64_t>(value) - daysTo1970From1960;
        if (day < firstDay || day > lastDay) return false;
        AppendDate(out, day);
        return true;
    }
    Instant at;
    return Split(value * 86400, 0, at) && AppendDateTime(out, at, -daysTo1970From1960, true, false);
}
bool AppendPeriod(std::string& out, double value, int perYear) {
    if (value != std::floor(value) || std::fabs(value) > 1e6) return false;
    const auto period = static_cast<std::int64_t>(value);
    const std::int64_t year = 1960 + FloorDiv(period, perYear);
    const int index = static_cast<int>(period - FloorDiv(period, perYear) * perYear);
    if (year < 1 || year > 9999) return false;
    AppendDate(out, perYear == 52 ? DaysFromCivil(year, 1, 1) + 7 * index
                                  : DaysFromCivil(year, 1 + index * (12 / perYear), 1));
    return true;
}
// Days (from 1970-01-01) that end in a positive leap second: 1972-06-30 .. 2016-12-31.
constexpr std::array<std::int64_t, 27> leapDays = {911, 1095, 1460, 1825, 2190, 2556, 2921, 3286, 3651, 4198, 4563,
    4928, 5659, 6573, 7304, 7669, 8216, 8581, 8946, 9495, 10042, 10591, 13148, 14244, 15521, 16616, 17166};
bool AppendUtcMilliseconds(std::string& out, double value) {
    Instant at;
    if (!Split(value, 3, at)) return false;
    std::int64_t passed = 0;
    bool leap = false;
    for (const auto day : leapDays) {
        // Seconds since 1960-01-01, leap seconds included, at which this leap second begins.
        const std::int64_t begins = (day + 1 + daysTo1970From1960) * 86400 + passed;
        if (at.seconds < begins) break;
        ++passed;
        if (at.seconds == begins) { leap = true; break; }
    }
    at.seconds -= passed; // during the leap second this is 23:59:59, written as :60
    return AppendDateTime(out, at, -daysTo1970From1960, false, leap);
}
bool AppendTimeOfDay(std::string& out, double value) {
    Instant at;
    if (value < 0 || !Split(value, 0, at) || at.seconds >= 86400) return false;
    AppendTime(out, at.seconds, at.fraction, at.digits, false);
    return true;
}
}

Temporal ClassifySpss(std::string_view format) {
    const auto name = BaseName(format);
    if (name == "DATETIME" || name == "YMDHMS") return Temporal::spss_datetime;
    // MOYR, QYR and WKYR show a period of a full date; the date itself is what is stored.
    if (OneOf(name, std::array<std::string_view, 8>{"DATE", "ADATE", "EDATE", "SDATE", "JDATE", "MOYR", "QYR", "WKYR"}))
        return Temporal::spss_date;
    if (name == "TIME" || name == "DTIME" || name == "MTIME") return Temporal::seconds;
    return Temporal::none; // WKDAY and MONTH hold plain numbers 1..7 and 1..12
}
Temporal ClassifyStata(std::string_view format) {
    if (format.empty() || format.front() != '%') return Temporal::none;
    format.remove_prefix(1);
    if (!format.empty() && (format.front() == '-' || format.front() == '~')) format.remove_prefix(1);
    if (format.empty()) return Temporal::none;
    if (format.front() == 'd') return Temporal::stata_days;
    if (format.front() != 't' || format.size() < 2) return Temporal::none;
    switch (format[1]) {
        case 'd': return Temporal::stata_days;
        case 'c': return Temporal::stata_milliseconds;
        case 'C': return Temporal::stata_milliseconds_utc;
        case 'w': return Temporal::stata_weeks;
        case 'm': return Temporal::stata_months;
        case 'q': return Temporal::stata_quarters;
        case 'h': return Temporal::stata_halves;
        case 'b': return Temporal::stata_business;
        default: return Temporal::none; // %ty holds the year itself, %tg is a plain number
    }
}
Temporal ClassifySas(std::string_view format) {
    if (format.empty() || format.front() == '$') return Temporal::none;
    const auto name = BaseName(format);
    if (name.empty()) return Temporal::none;
    if (OneOf(name, std::array<std::string_view, 17>{"DATETIME", "DATEAMPM", "MDYAMPM", "DTDATE", "DTMONYY", "DTWKDATX",
            "DTYEAR", "DTYYQC", "E8601DT", "E8601DZ", "E8601DN", "E8601DX", "E8601LX", "B8601DT", "B8601DZ", "B8601DN", "B8601DX"})
        || StartsWith(name, "NLDATM") || StartsWith(name, "IS8601DT") || StartsWith(name, "IS8601DZ") || StartsWith(name, "IS8601DN"))
        return Temporal::sas_datetime;
    if (name == "TOD") return Temporal::sas_time_of_datetime;
    if (OneOf(name, std::array<std::string_view, 13>{"TIME", "HHMM", "HOUR", "MMSS", "TIMEAMPM", "E8601TM", "E8601TZ",
            "E8601LZ", "B8601TM", "B8601TZ", "B8601LZ", "IS8601TM", "IS8601TZ"}) || StartsWith(name, "NLTIM"))
        return Temporal::seconds;
    if (OneOf(name, std::array<std::string_view, 27>{"DATE", "DAY", "DOWNAME", "E8601DA", "B8601DA", "IS8601DA", "JULDAY",
            "JULIAN", "MONNAME", "MONTH", "MONYY", "NENGO", "MINGUO", "QTR", "QTRR", "WEEKDATE", "WEEKDATX", "WEEKDAY",
            "WEEKU", "WEEKV", "WEEKW", "WORDDATE", "WORDDATX", "YEAR", "YYMON", "PDJULG", "PDJULI"})
        || StartsWith(name, "NLDATE") || StartsWith(name, "EURDF"))
        return Temporal::sas_date;
    // Families with an optional separator letter: DDMMYYB/C/D/N/P/S, YYQRC, ...
    for (const std::string_view family : {"DDMMYY", "MMDDYY", "YYMMDD", "MMYY", "YYMM", "YYQR", "YYQ"}) {
        if (!StartsWith(name, family)) continue;
        const auto rest = std::string_view(name).substr(family.size());
        if (rest.empty() || (rest.size() == 1 && std::string_view("BCDNPSZ").find(rest.front()) != std::string_view::npos))
            return Temporal::sas_date;
    }
    return Temporal::none;
}
bool RenderTemporal(Temporal temporal, double value, std::string& out) {
    out.clear();
    if (!std::isfinite(value)) return false;
    Instant at;
    switch (temporal) {
        case Temporal::none: case Temporal::stata_business: return false;
        case Temporal::spss_date: return Split(value, 0, at) && AppendDateTime(out, at, -daysTo1970From1582, true, false);
        case Temporal::spss_datetime: return Split(value, 0, at) && AppendDateTime(out, at, -daysTo1970From1582, false, false);
        case Temporal::seconds: return AppendTimeOfDay(out, value);
        case Temporal::stata_days: case Temporal::sas_date: return AppendDays(out, value);
        case Temporal::stata_milliseconds: return Split(value, 3, at) && AppendDateTime(out, at, -daysTo1970From1960, false, false);
        case Temporal::stata_milliseconds_utc: return AppendUtcMilliseconds(out, value);
        case Temporal::stata_weeks: return AppendPeriod(out, value, 52);
        case Temporal::stata_months: return AppendPeriod(out, value, 12);
        case Temporal::stata_quarters: return AppendPeriod(out, value, 4);
        case Temporal::stata_halves: return AppendPeriod(out, value, 2);
        case Temporal::sas_time_of_datetime:
            if (AppendTimeOfDay(out, value)) return true;
            [[fallthrough]];
        case Temporal::sas_datetime: return Split(value, 0, at) && AppendDateTime(out, at, -daysTo1970From1960, false, false);
    }
    return false;
}
}
