#include "internal.hpp"
#include <cmath>
#include <cstdio>

namespace arken::fmt::geo2::detail {
std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
std::optional<double> Numeric(const Value& v) noexcept {
    if (v.kind == ValueKind::text) return ParseReal(v.text);
    if (!IsNumber(v) || !std::isfinite(NumberOf(v))) return std::nullopt;
    return NumberOf(v);
}

namespace {
// Days since 1970-01-01 of a proleptic Gregorian date, and back (Howard Hinnant's algorithms).
std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) noexcept {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    return era * 146097 + static_cast<std::int64_t>(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}
} // namespace
std::string FormatTime(std::int64_t seconds) {
    std::int64_t days = seconds / 86400, rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = static_cast<unsigned>(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const unsigned day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9;
    const auto year = static_cast<long long>(yoe) + era * 400 + (month <= 2);
    char text[64];
    std::snprintf(text, sizeof text, "%04lld-%02u-%02uT%02d:%02d:%02dZ", year, month, day, static_cast<int>(rest / 3600),
        static_cast<int>(rest / 60 % 60), static_cast<int>(rest % 60));
    return text;
}
std::optional<double> ParseTime(std::string_view t) noexcept {
    t = Trim(t);
    if (!IsDateTime(t, true) || t.size() < 19 || t[4] != '-') return std::nullopt;
    const auto digits = [&](std::size_t at, std::size_t count) {
        unsigned value = 0;
        for (std::size_t i = at; i < at + count && i < t.size(); ++i) value = value * 10 + static_cast<unsigned>(t[i] - '0');
        return value;
    };
    double seconds = static_cast<double>(DaysFromCivil(digits(0, 4), digits(5, 2), digits(8, 2)) * 86400
        + digits(11, 2) * 3600 + digits(14, 2) * 60) + digits(17, 2);
    std::size_t at = 19;
    if (at < t.size() && t[at] == '.') {
        double unit = 0.1;
        for (++at; at < t.size() && t[at] >= '0' && t[at] <= '9'; ++at, unit /= 10) seconds += unit * (t[at] - '0');
    }
    if (at + 6 <= t.size() && (t[at] == '+' || t[at] == '-')) {
        const double offset = digits(at + 1, 2) * 3600.0 + digits(at + 4, 2) * 60.0;
        seconds += t[at] == '+' ? -offset : offset;
    }
    return seconds;
}

void TrackBuilder::row(std::optional<Location> at, std::optional<double> elevation) {
    ++rows_;
    if (located_ && at) {
        positions_.array.push_back(Position(budget_, at->lon, at->lat, elevation));
        ++shape_.positions;
    } else if (elevation) {
        budget_.take(1);
        set("ele", Value::Real(*elevation));
    }
}
void TrackBuilder::set(std::string_view name, Value value) {
    std::size_t column = 0;
    while (column < names_.size() && names_[column] != name) ++column; // at most maximumColumns names
    if (column == names_.size()) {
        if (column >= maximumColumns) Fail("limit_exceeded", "The points of a track carry more distinct values than this conversion admits.");
        budget_.take(1, name.size());
        names_.emplace_back(name);
        cells_.emplace_back();
    }
    auto& cells = cells_[column];
    if (cells.size() >= rows_) {
        counts_.add("repeated_point_values_dropped");
        return;
    }
    budget_.take(rows_ - 1 - cells.size());
    cells.resize(rows_ - 1);
    cells.push_back(std::move(value));
}
Value TrackBuilder::finish(Properties& properties) {
    if (located_ && rows_ == 1) {
        for (std::size_t i = 0; i < names_.size(); ++i) properties.add(names_[i] == "times" ? "time" : names_[i], std::move(cells_[i][0]));
        return Geometry(budget_, "Point", std::move(positions_.array[0]));
    }
    if (!names_.empty()) {
        budget_.take(1);
        auto columns = Value::Object();
        for (std::size_t i = 0; i < names_.size(); ++i) {
            budget_.take(rows_ - cells_[i].size());
            cells_[i].resize(rows_);
            auto list = Value::Array();
            list.array = std::move(cells_[i]);
            Put(columns, names_[i], std::move(list));
        }
        properties.add(located_ && rows_ ? "coordinateProperties" : "samples", std::move(columns));
    }
    if (!located_ || !rows_) return Value::Null();
    return Geometry(budget_, "LineString", std::move(positions_));
}

Value MakeCollection(Budget& budget, Value features, Value metadata) {
    budget.take(3);
    auto collection = Value::Object();
    Put(collection, "type", Value::Text("FeatureCollection"));
    if (metadata.kind == ValueKind::object && !metadata.object.empty()) Put(collection, "metadata", std::move(metadata));
    Put(collection, "features", std::move(features));
    return collection;
}
} // namespace arken::fmt::geo2::detail
