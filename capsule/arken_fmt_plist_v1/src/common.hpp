#pragma once
#include "arken_fmt_plist_v1/plist.hpp"

namespace arken::fmt::plist::detail {
// Thrown inside the capsule only; Read and Write turn it into a result.
struct Stop {
    Error error;
    std::size_t at = 0;
};

// Accounts for the decoded model. Every method checks before the matching allocation.
class Budget {
public:
    explicit Budget(const Limits& limits)
        : bytes_(limits.maximumModelBytes), nodes_(limits.maximumNodes),
          depth_(limits.maximumDepth < models_maximum ? limits.maximumDepth : models_maximum) {}
    void charge(std::uint64_t bytes, std::size_t at) {
        if (bytes > bytes_) throw Stop{Error::model_limit, at};
        bytes_ -= bytes;
    }
    void release(std::uint64_t bytes) noexcept { bytes_ += bytes; }
    void node(std::size_t at) {
        if (!nodes_) throw Stop{Error::item_limit, at};
        --nodes_;
        ++used_;
    }
    void expectNodes(std::uint64_t count, std::size_t at) const {
        if (count > nodes_) throw Stop{Error::item_limit, at};
    }
    void enter(std::uint32_t depth, std::size_t at) {
        if (depth > depth_) throw Stop{Error::depth_limit, at};
        if (depth > deepest_) deepest_ = depth;
    }
    // Reserves room for one more element, charging the new block while the old one still exists.
    template <class T> void grow(std::vector<T>& items, std::size_t at) {
        if (items.size() < items.capacity()) return;
        const std::size_t before = items.capacity(), after = before ? before * 2 : 4;
        charge(std::uint64_t(after) * sizeof(T), at);
        items.reserve(after);
        release(std::uint64_t(before) * sizeof(T));
    }
    [[nodiscard]] std::uint64_t nodesUsed() const noexcept { return used_; }
    [[nodiscard]] std::uint32_t deepest() const noexcept { return deepest_; }

private:
    static constexpr std::uint32_t models_maximum = arken::file_conversion::v1::models::maximumValueDepth;
    std::uint64_t bytes_, nodes_, used_ = 0;
    std::uint32_t depth_, deepest_ = 0;
};

// Length of the well-formed UTF-8 sequence at text[at] (RFC 3629), or 0. at < text.size().
[[nodiscard]] std::size_t SequenceLength(std::string_view text, std::size_t at) noexcept;
[[nodiscard]] std::uint32_t CodePoint(std::string_view text, std::size_t at, std::size_t length) noexcept;
void AppendUtf8(std::string& out, std::uint32_t c);

// Indexes of the members ordered by name, then by position.
[[nodiscard]] std::vector<std::uint32_t> OrderByName(const std::vector<Member>& members);
// Applies the policy to a finished object; throws duplicate_name when it rejects.
void ResolveDuplicates(std::vector<Member>& members, DuplicateNames policy, std::uint64_t& dropped, std::size_t at);

// A point in time as seconds since 2001-01-01T00:00:00Z plus nanoseconds in [0, 1e9).
struct Instant {
    std::int64_t seconds = 0;
    std::uint32_t nanoseconds = 0;
};
inline constexpr std::int64_t minimumSeconds = -63'145'526'400; // 0000-01-01T00:00:00Z
inline constexpr std::int64_t maximumSeconds = 252'423'993'599; // 9999-12-31T23:59:59Z
enum class DateParse : std::uint8_t { ok, malformed, outOfRange };
struct DateTraits {
    bool completed = false; // smaller units were left out
    bool noOffset = false;  // neither Z nor a numeric offset
    bool rounded = false;   // digits beyond the nanosecond were cut
};
// YYYY[-MM[-DD[Thh[:mm[:ss[.f...]]]]]][Z|+hh:mm|-hh:mm]; also accepts t, z and a space separator.
[[nodiscard]] DateParse ParseDate(std::string_view text, Instant& out, DateTraits& traits) noexcept;
// "2026-01-31T12:00:00[.5]Z". The instant must be in range.
[[nodiscard]] std::string FormatDate(const Instant& instant);
[[nodiscard]] double ToDouble(const Instant& instant) noexcept; // correctly rounded
// The shortest fraction (at most nine digits) that gives the same double back; rounded when none does.
[[nodiscard]] DateParse FromDouble(double seconds, Instant& out, bool& rounded) noexcept;

inline constexpr std::string_view uidName = "CF$UID";

[[nodiscard]] Value ReadXml(std::string_view source, const ReadOptions&, Budget&, ReadStatistics&, std::string& storage,
                            std::string_view& text);
[[nodiscard]] Value ReadBinary(std::span<const std::byte> source, const ReadOptions&, Budget&, ReadStatistics&);
} // namespace arken::fmt::plist::detail
