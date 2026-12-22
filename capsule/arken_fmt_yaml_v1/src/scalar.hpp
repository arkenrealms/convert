#pragma once
#include "arken_fmt_yaml_v1/yaml.hpp"

// Scalar rules shared by the reader (resolution) and the writer (quoting decisions).
namespace arken::fmt::yaml::detail {
struct Scalar {
    arken::file_conversion::v1::models::ValueKind kind = arken::file_conversion::v1::models::ValueKind::text;
    bool boolean = false;
    bool approximated = false; // the number does not fit int64/uint64/double exactly in range
    std::int64_t integer = 0;
    std::uint64_t unsignedInteger = 0;
    double real = 0;
};
// YAML 1.2 core schema: null, booleans, integers (decimal, 0o, 0x) and floats. Kind text when nothing matches.
[[nodiscard]] Scalar ResolveCore(std::string_view) noexcept;
[[nodiscard]] bool ParseInteger(std::string_view, Scalar&) noexcept;
[[nodiscard]] bool ParseReal(std::string_view, Scalar&) noexcept;
// yes/no/on/off in the three YAML 1.1 capitalisations.
[[nodiscard]] bool ParseYaml11Boolean(std::string_view, bool&) noexcept;
// True when some YAML 1.1 reader would give the plain text a type other than string.
[[nodiscard]] bool LooksTypedInYaml11(std::string_view) noexcept;
// The YAML timestamp grammar. HasTimestampShape ignores field ranges; ParseTimestamp checks
// them and returns the RFC 3339 spelling.
[[nodiscard]] bool HasTimestampShape(std::string_view) noexcept;
[[nodiscard]] bool ParseTimestamp(std::string_view, std::string& normalized);
[[nodiscard]] bool IsBareTime(std::string_view) noexcept; // HH:MM:SS[.fraction]
[[nodiscard]] bool DecodeBase64(std::string_view, std::string&);
void AppendBase64(std::string_view, std::string&);
// Decodes one UTF-8 scalar value at `at`; returns its length or 0 when invalid.
[[nodiscard]] std::size_t DecodeUtf8(std::string_view, std::size_t at, char32_t&) noexcept;
} // namespace arken::fmt::yaml::detail
