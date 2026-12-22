#pragma once
#include "arken_file_conversion_v1/formats.hpp"
#include "arken_mcp_protocol_v1/api.hpp"

// Presentation of the assembled format registry: the list_formats JSON, the Markdown
// catalogue, and the JSON forms of registry options and reports.
namespace arken::file_conversion::commands::v1 {
namespace registry=arken::file_conversion::v1::registry;
using Json=arken::mcp::v1::Json;
// The one registry of this process: built-ins plus every capsule linked by the root.
const registry::Assembly& formatAssembly();
// `family` empty: everything. Otherwise that family's formats and the steps that touch them.
Json formatListing(const registry::Assembly&,std::string_view family);
std::string formatMarkdown(const registry::Assembly&);
// A JSON object of strings, numbers and booleans; nullopt for anything else.
std::optional<registry::Options> readOptions(std::string_view json);
// Valid UTF-8 of at most `maximum` bytes; text that was cut ends in "...".
std::string boundedText(std::string_view,std::size_t maximum);
// Report text comes from the source file (sheet names, titles), so its size is the sender's choice:
// each value holds at most 1024 bytes and all entries together 128 KiB. Entries that do not fit
// are left out and counted in report_truncated.
inline constexpr std::size_t maximumReportTextBytes=1024,maximumReportBytes=128*1024;
// The registry holds text only, so the name decides the type, never the look of the value: a
// canonical integer or true/false becomes a JSON scalar only under a count or flag name of the
// built-in formats, or a name ending in _dropped or _count. Everything else is a JSON string, so
// that a sheet named "42" stays text. A repeated name becomes an array.
Json reportJson(const registry::Report&);
// Declared by the step, or by the step for the options actually used (WebP without lossless).
bool lossy(const registry::Registry::Conversion&);
}
