#pragma once
#include "arken_fmt_pdf_v1/object.hpp"

namespace arken::fmt::pdf::detail {
enum class FilterStatus : std::uint8_t { ok, unfinished, corrupt, overflow, unsupported };
[[nodiscard]] FilterStatus Inflate(std::string_view input, std::size_t maximum, std::string& output, std::size_t& produced); // produced: bytes written, also on failure
// name: the PDF filter name without the slash. params: the DecodeParms dictionary or null.
[[nodiscard]] FilterStatus ApplyFilter(std::string_view name, const Object& params, Document& document,
                                       std::string& data, std::size_t maximum);
[[nodiscard]] bool IsImageFilter(std::string_view name);
} // namespace arken::fmt::pdf::detail
