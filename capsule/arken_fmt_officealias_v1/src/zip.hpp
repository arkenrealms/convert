#pragma once
#include "arken_fmt_officealias_v1/officealias.hpp"

// Minimal ZIP pieces: a bounds-checked directory reader, one-member reads and stored-member
// writing. The strict package validation stays with the built-in extractors.
namespace arken::fmt::officealias::detail {
struct Member {
    std::string_view name;
    std::uint16_t flags = 0, method = 0;
    std::uint32_t crc = 0;
    std::uint64_t compressed = 0, expanded = 0, localOffset = 0;
    std::uint64_t recordOffset = 0, recordSize = 0; // central directory record
};
struct Directory {
    std::vector<Member> members;
    std::uint64_t centralOffset = 0;
};
inline constexpr std::uint32_t maximumMembers = 4096;
inline constexpr std::uint64_t maximumContentTypesBytes = 4ull * 1024 * 1024;
inline constexpr std::uint64_t maximumWorkbookBytes = 16ull * 1024 * 1024; // xl/workbook.xml, the extractors' member bound

[[nodiscard]] bool ReadDirectory(Bytes, Directory&);
[[nodiscard]] const Member* Find(const Directory&, std::string_view name); // ASCII case-insensitive
// Stored or deflated member of at most `maximum` expanded bytes, CRC checked.
[[nodiscard]] bool ReadMember(Bytes, const Directory&, const Member&, std::uint64_t maximum, std::string& out);
[[nodiscard]] bool InflateRaw(Bytes input, std::size_t expected, std::string& out);
[[nodiscard]] std::uint32_t Crc32(std::string_view) noexcept;
[[nodiscard]] std::string AsciiLower(std::string_view);

class ZipWriter {
public:
    ZipWriter() = default;
    // Continues after `prefix`, the local members of an existing package.
    explicit ZipWriter(Bytes prefix) : out_(prefix.begin(), prefix.end()) {}
    void reserve(std::size_t bytes) { out_.reserve(bytes); }
    void copyRecord(Bytes record) { central_.insert(central_.end(), record.begin(), record.end()); ++count_; }
    void addStored(std::string_view name, std::string_view data);
    [[nodiscard]] std::vector<std::byte> finish();
private:
    std::vector<std::byte> out_, central_;
    std::uint32_t count_ = 0;
};
[[nodiscard]] inline registry::Failure Fail(std::string code, std::string message) { return {std::move(code), std::move(message)}; }
}
