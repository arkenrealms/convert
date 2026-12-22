#pragma once
#include <cstddef>
#include <string>
#include <vector>
namespace arken::fmt::stats::detail {
struct SampleFile { std::string format, name; std::vector<std::byte> bytes; };
[[nodiscard]] std::vector<SampleFile> Samples();
}
