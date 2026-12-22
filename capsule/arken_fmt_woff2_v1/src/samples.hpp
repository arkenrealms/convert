#pragma once
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace arken::fmt::woff2::samples {
// Tiny fonts drawn for this capsule and compressed by fontTools.
[[nodiscard]] std::vector<std::pair<std::string_view, std::span<const unsigned char>>> All();
}
