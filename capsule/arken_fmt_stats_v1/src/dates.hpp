#pragma once
#include <string>
#include <string_view>

// Classification of variable display formats and ISO 8601 rendering of the numeric
// date, time and date-time values the three packages store.
namespace arken::fmt::stats::detail {
enum class Temporal : unsigned char {
    none,
    spss_datetime, // seconds since 1582-10-14, shown with a time
    spss_date,     // the same count, shown as a date
    seconds,       // time of day or elapsed seconds
    stata_days, stata_milliseconds, stata_milliseconds_utc, stata_weeks, stata_months,
    stata_quarters, stata_halves,
    stata_business, // needs an external calendar file: recognised, never rendered
    sas_date,      // days since 1960-01-01
    sas_datetime,  // seconds since 1960-01-01
    sas_time_of_datetime // TOD: seconds of a day or of a date-time
};
[[nodiscard]] Temporal ClassifySpss(std::string_view format);
[[nodiscard]] Temporal ClassifyStata(std::string_view format);
[[nodiscard]] Temporal ClassifySas(std::string_view format);
// False when the value has no ISO 8601 form here: not finite, outside years 0001-9999,
// or a duration that is negative or 24 hours and longer.
[[nodiscard]] bool RenderTemporal(Temporal, double value, std::string& out);
}
