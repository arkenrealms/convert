#pragma once
#include "common.hpp"

namespace arken::fmt::threemf::detail {
inline constexpr std::uint64_t maximumMemberBytes = 1024ull * 1024 * 1024; // stb counts in int

[[nodiscard]] std::uint32_t Crc32(std::string_view) noexcept;
// Expands exactly `expected` bytes, or throws Fail("corrupt_package").
[[nodiscard]] std::string Inflate(std::string_view compressed, std::size_t expected);
[[nodiscard]] std::string Deflate(std::string_view);

[[nodiscard]] inline bool LooksZip(std::string_view text) noexcept { return text.starts_with(std::string_view("PK\x03\x04", 4)); }

// Reads the central directory of one ZIP archive: stored and deflated members, ZIP64 fields, data
// descriptors. Encrypted members, other methods and split archives are typed failures.
class Zip {
public:
    static constexpr std::size_t maximumEntries = 65535;
    struct Entry {
        std::string name; // as stored, '\' turned into '/'
        std::uint64_t compressed = 0, size = 0, offset = 0;
        std::uint32_t crc = 0;
        std::uint16_t flags = 0, method = 0;
        [[nodiscard]] bool directory() const noexcept { return name.ends_with('/'); }
    };
    // `budget` bounds the sum of the sizes of all members that are read.
    Zip(std::string_view archive, std::uint64_t budget);
    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }
    // Case-insensitive (ASCII) lookup; nullptr when absent. Throws Fail when the name is ambiguous.
    [[nodiscard]] const Entry* find(std::string_view name) const;
    [[nodiscard]] std::string read(const Entry&);

private:
    std::string_view archive_;
    std::uint64_t budget_;
    std::uint64_t directory_ = 0; // offset of the central directory
    std::vector<Entry> entries_;
    std::vector<std::pair<std::string, std::size_t>> index_; // sorted lowercase names
};

struct Member { std::string_view name, data; };
// Deterministic archive: fixed timestamps, deflate only where it saves bytes.
[[nodiscard]] std::vector<std::byte> WriteZip(std::span<const Member>, std::uint64_t maximumOutputBytes);
} // namespace arken::fmt::threemf::detail
