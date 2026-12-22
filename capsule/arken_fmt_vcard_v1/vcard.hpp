#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// vCard (2.1, 3.0, 4.0) and iCalendar 2.0 over the "data" model: an array with one flat
// object per contact or calendar entry. Memory-only, bounded, deterministic. NOTES.md
// lists the columns, the profile and every report entry.
namespace arken::fmt::vcard {
namespace registry = arken::file_conversion::v1::registry;
using Value = arken::file_conversion::v1::models::Value;
inline constexpr std::string_view revision = "arken-fmt-vcard-v1-r1";

enum class Charset { automatic, utf8, latin1, windows1252 };
struct ReadOptions {
    bool arrays = false;       // repeated properties as arrays instead of numbered columns
    bool keepOther = false;    // unmapped text properties as columns named after the property
    bool lenient = false;      // skip and count malformed lines and values instead of failing
    Charset charset = Charset::automatic; // for bytes without a CHARSET parameter
};
struct ContactWriteOptions {
    bool version3 = false; // vCard 3.0 instead of 4.0
};
struct CalendarWriteOptions {
    std::string stamp;        // DTSTAMP for entries without one ("20260131T120000Z" or RFC 3339)
    std::string calendarName; // X-WR-CALNAME and NAME
};
struct ReadResult {
    std::optional<registry::Failure> failure;
    Value rows;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct WriteResult {
    std::optional<registry::Failure> failure;
    std::string text;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] ReadResult ReadContacts(registry::Bytes, const ReadOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] ReadResult ReadCalendar(registry::Bytes, const ReadOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] WriteResult WriteContacts(const Value&, const ContactWriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] WriteResult WriteCalendar(const Value&, const CalendarWriteOptions& = {}, const registry::Limits& = {}) noexcept;
} // namespace arken::fmt::vcard

// Registers the "vcard" and "ical" formats, their decoders, encoders and samples.
void arken_fmt_vcard_register(arken::file_conversion::v1::registry::Registry&);
