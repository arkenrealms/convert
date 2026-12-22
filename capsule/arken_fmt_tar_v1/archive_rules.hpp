#pragma once
#include "arken_file_conversion_v1/models/archive.hpp"
#include <cstdint>
#include <string_view>

// The archive model's path rules (arken_file_conversion_v1/models/archive.hpp) as code, shared
// by every archive capsule: link arken_fmt_tar_v1 and use these instead of re-deriving them.
namespace arken::fmt::archive_rules {
enum class PathError : std::uint32_t {
    none,
    empty,             // "" or an empty segment ("a//b", "a/")
    absolute,          // leading '/'
    dot_segment,       // "." segment, including the "./" prefix that `tar -c .` writes
    parent_segment,    // ".." segment
    backslash,
    control_character, // NUL, U+0001..U+001F, U+007F, U+0080..U+009F
    drive_prefix,      // "C:" at the start
    invalid_utf8,
    too_long           // above maximumPathBytes or maximumPathSegments
};
inline constexpr std::size_t maximumPathBytes = 4096;
inline constexpr std::size_t maximumPathSegments = 256;

[[nodiscard]] bool IsUtf8(std::string_view) noexcept; // strict: no surrogates, overlongs or values above U+10FFFF
[[nodiscard]] bool IsAscii(std::string_view) noexcept;
// Checks a complete model path. Strip the format's own directory marker (one trailing '/') first.
[[nodiscard]] PathError CheckPath(std::string_view path) noexcept;
// Symlink targets are kept exactly as stored: they must be non-empty UTF-8 without NUL, at most maximumPathBytes.
[[nodiscard]] bool CheckLinkTarget(std::string_view target) noexcept;

enum class TreeError : std::uint32_t {
    none,
    duplicate, // two entries with the same path
    conflict   // an entry lies beneath a file or a symlink
};
// Whole-archive check, O(n log n). May throw std::bad_alloc.
[[nodiscard]] TreeError CheckTree(const std::vector<arken::file_conversion::v1::models::ArchiveEntry>&);
} // namespace arken::fmt::archive_rules
