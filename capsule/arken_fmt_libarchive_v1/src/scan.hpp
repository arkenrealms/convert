#pragma once
#include "arken_fmt_libarchive_v1/libarchive.hpp"
#include <optional>
#include <string>
#include <vector>

// Structural pass over the container before libarchive reads it. libarchive ends quietly on
// some truncated files, ignores service records and does not verify cpio checksums; this pass
// finds those cases, so nothing is accepted or dropped without saying so.
namespace arken::fmt::libarchive::detail {
struct Redirection {
    std::uint64_t file = 0; // 0-based stored entry
    enum class Kind { junction, copy } kind = Kind::junction;
    std::string target;
};
struct Scan {
    Error error = Error::none;
    std::uint64_t entry = 0;
    std::optional<std::uint64_t> entries;  // exact number of entries libarchive must return
    std::vector<Redirection> redirections; // RAR 5 only, ascending
    std::vector<std::uint32_t> checksums;  // RAR 4 only: CRC-32 per entry; libarchive skips it for stored files
};
[[nodiscard]] Scan ScanContainer(Format, std::span<const std::byte>, const Limits&, ReadStatistics&);
[[nodiscard]] std::uint64_t TrailingBytes(std::span<const std::byte>, std::uint64_t from) noexcept;
} // namespace arken::fmt::libarchive::detail
