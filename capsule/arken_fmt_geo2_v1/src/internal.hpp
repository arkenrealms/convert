#pragma once
#include "arken_fmt_geo2_v1/geo2.hpp"
// The bounded JSON and XML readers, the model builders and the RFC 7946 validator of the geo
// capsule. That header is private to arken_fmt_geo_v1; this is the only place that includes it.
#include "arken_fmt_geo_v1/src/internal.hpp"

namespace arken::fmt::geo2::detail {
using namespace geo::detail;

inline constexpr std::size_t maximumColumns = 128; // distinct per-position names of one line

[[nodiscard]] std::string LowerAscii(std::string_view);
[[nodiscard]] std::string FormatTime(std::int64_t unixSeconds);                         // RFC 3339, UTC
[[nodiscard]] std::optional<double> ParseTime(std::string_view) noexcept;               // seconds since 1970
[[nodiscard]] std::optional<double> Numeric(const Value&) noexcept;                     // finite number or numeric text

struct Location {
    double lon = 0, lat = 0;
};

// Collects the positions of one activity and its per-position values. With `located` false no
// point has a position and the values become the property "samples" of a null geometry.
class TrackBuilder {
public:
    TrackBuilder(Budget& budget, Counts& counts, Shape& shape, bool located)
        : budget_(budget), counts_(counts), shape_(shape), located_(located) {}
    void row(std::optional<Location>, std::optional<double> elevation);
    void set(std::string_view name, Value); // for the row begun last; the first value of a name wins
    [[nodiscard]] std::size_t rows() const noexcept { return rows_; }
    // Adds the per-position values to the feature's properties and returns its geometry.
    [[nodiscard]] Value finish(Properties&);

private:
    Budget& budget_;
    Counts& counts_;
    Shape& shape_;
    bool located_;
    std::size_t rows_ = 0;
    Value positions_ = Value::Array();
    std::vector<std::string> names_;
    std::vector<std::vector<Value>> cells_;
};
// FeatureCollection of `features` (an array), with an optional "metadata" member.
[[nodiscard]] Value MakeCollection(Budget&, Value features, Value metadata = {});

enum class InflateStatus { ok, overflow, corrupt };
[[nodiscard]] InflateStatus InflateRaw(registry::Bytes input, std::size_t expected, std::vector<std::byte>& output);
struct ZipMember {
    std::string name;
    std::uint16_t flags = 0, method = 0;
    std::uint32_t crc = 0, compressed = 0, size = 0;
    std::size_t header = 0; // offset of the local header
};
[[nodiscard]] std::vector<ZipMember> ReadZipDirectory(registry::Bytes, std::uint64_t maximumMembers);
[[nodiscard]] std::vector<std::byte> ReadZipMember(registry::Bytes, const ZipMember&, std::uint64_t maximumBytes);
} // namespace arken::fmt::geo2::detail
