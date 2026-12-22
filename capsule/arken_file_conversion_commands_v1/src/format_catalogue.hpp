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
// true/false and canonical integers become JSON scalars; a repeated name becomes an array.
Json reportJson(const registry::Report&);
// Declared by the step, or by the step for the options actually used (WebP without lossless).
bool lossy(const registry::Registry::Conversion&);
}
