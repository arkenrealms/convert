#pragma once
#include "arken_fmt_ora_v1/ora.hpp"
#include <map>

namespace arken::fmt::ora::detail {
using Bytes = std::span<const std::byte>;
// Internal control flow only; the public functions convert it to DecodeResult::failure.
[[noreturn]] inline void Fail(std::string code, std::string message) { throw Failure{std::move(code), std::move(message)}; }

inline std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
inline std::uint32_t U16(Bytes b, std::size_t p) { return U8(b, p) | U8(b, p + 1) << 8; }
inline std::uint32_t U32(Bytes b, std::size_t p) { return U16(b, p) | U16(b, p + 2) << 16; }
inline std::uint32_t B16(Bytes b, std::size_t p) { return U8(b, p) << 8 | U8(b, p + 1); }
inline std::uint32_t B32(Bytes b, std::size_t p) { return B16(b, p) << 16 | B16(b, p + 2); }
inline bool Range(Bytes b, std::uint64_t at, std::uint64_t size) { return at <= b.size() && size <= b.size() - at; }

// inflate.cpp. Raw deflate that must produce exactly `expected` bytes and end in the last input byte.
[[nodiscard]] bool InflateExact(Bytes input, std::size_t expected, std::vector<std::byte>& output);
// Raw deflate of unknown size up to `maximum`; trailing input is ignored.
[[nodiscard]] bool InflateUpTo(Bytes input, std::size_t maximum, std::vector<std::byte>& output);

[[nodiscard]] std::uint32_t Crc32(Bytes) noexcept; // package.cpp

// package.cpp. Central-directory-driven ZIP reader. Members are located, never trusted: a member
// is validated against its local header, inflated within bounds and CRC-checked when it is read.
class Package {
public:
    Package(Bytes, const Limits&);
    [[nodiscard]] bool has(std::string_view name) const { return index_.find(name) != index_.end(); }
    [[nodiscard]] std::vector<std::byte> read(std::string_view name, std::uint64_t maximumBytes);
    [[nodiscard]] std::uint32_t members() const noexcept { return static_cast<std::uint32_t>(entries_.size()); }
    [[nodiscard]] std::uint32_t membersRead() const noexcept { return read_; }

private:
    struct Entry {
        std::string_view name;
        std::uint32_t flags = 0, method = 0, crc = 0, compressed = 0, expanded = 0, localOffset = 0;
        bool duplicate = false, wasRead = false;
    };
    Bytes bytes_;
    std::uint64_t centralOffset_ = 0, budget_;
    std::uint32_t read_ = 0;
    std::vector<Entry> entries_;
    std::map<std::string_view, std::size_t> index_; // ordered: names are hostile and std::hash is predictable
};

// xml.cpp. Bounded, iterative XML 1.0 event reader (UTF-8). A DOCTYPE is skipped only when it
// has no internal subset, so no entity can be declared; nothing external is ever fetched.
struct XmlAttribute {
    std::string_view name;
    std::string value;
};
struct XmlHandler {
    // depth: 1 for the root element. Return value unused; throw through Fail to reject.
    std::function<void(std::string_view name, const std::vector<XmlAttribute>&, std::uint32_t depth)> start;
    std::function<void(std::uint32_t depth)> end;
};
void ParseXml(std::string_view text, std::uint32_t maximumDepth, const XmlHandler&);

// gray_profile.cpp. The colour codec converts RGB profiles only. A gray PNG with an embedded
// gray ICC profile has that chunk removed and its tone curve applied by this capsule instead.
struct PreparedPng {
    std::vector<std::byte> bytes;
    std::optional<std::vector<std::uint8_t>> toneCurve; // 256 entries: stored gray to sRGB gray
};
[[nodiscard]] PreparedPng PreparePng(std::vector<std::byte> png);
// Inflated size of the embedded ICC profile (0 without one); above `maximum` when it does not fit.
[[nodiscard]] std::uint64_t ProfileBytes(Bytes png, std::uint64_t maximum);
} // namespace arken::fmt::ora::detail
