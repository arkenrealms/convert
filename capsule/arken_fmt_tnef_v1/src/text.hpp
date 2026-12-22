#pragma once
#include "arken_fmt_tnef_v1/tnef.hpp"
#include <map>

namespace arken::fmt::tnef {
// Internal control flow: every reader rejects by throwing, the public functions return the failure.
struct Reject {
    registry::Failure failure;
};
[[noreturn]] void Fail(std::string code, std::string message);
template <class R, class F> R Guarded(F&& body) {
    R result;
    try {
        body(result);
        return result;
    } catch (Reject& reject) {
        R failed;
        failed.failure = std::move(reject.failure);
        return failed;
    } catch (const std::bad_alloc&) {
        R failed;
        failed.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."};
        return failed;
    }
}
// Counts of what was dropped, renamed or replaced; only nonzero counts reach the report.
using Counts = std::map<std::string, std::uint64_t>;

class Reader {
public:
    explicit Reader(Bytes bytes) noexcept : bytes_(bytes) {}
    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - at_; }
    [[nodiscard]] std::uint8_t peek() const noexcept { return std::to_integer<std::uint8_t>(bytes_[at_]); }
    [[nodiscard]] Bytes rest() const noexcept { return bytes_.subspan(at_); }
    // Each fails with "truncated" when fewer bytes remain.
    Bytes take(std::uint64_t count);
    std::uint8_t u8() { return static_cast<std::uint8_t>(little(1)); }
    std::uint16_t u16() { return static_cast<std::uint16_t>(little(2)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(little(4)); }
    std::uint64_t u64() { return little(8); }

private:
    std::uint64_t little(std::size_t count);
    Bytes bytes_;
    std::size_t at_ = 0;
};

[[nodiscard]] const std::uint16_t* UpperHalf(std::uint32_t codePage) noexcept; // code_pages.cpp
void AppendUtf8(std::string& out, char32_t codePoint);
// 8-bit text to UTF-8. Undecodable text fails, or becomes U+FFFD (counted) when lossy.
[[nodiscard]] std::string DecodeText(Bytes, std::uint32_t codePage, bool lossy, Counts&);
[[nodiscard]] std::string DecodeUtf16(Bytes, bool lossy, Counts&);
// Strict UTF-8 step: the length of the valid sequence at `at`, or 0.
[[nodiscard]] std::size_t Utf8Step(std::string_view, std::size_t at, char32_t* codePoint = nullptr) noexcept;
[[nodiscard]] inline std::string_view AsText(Bytes bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// Flattens an HTML body into headings, list items and paragraphs with links.
void AppendHtmlBlocks(std::string_view html, std::uint64_t maximumBlocks, std::uint64_t maximumBytes,
                      arken::document::v1::Document&, Counts&);
} // namespace arken::fmt::tnef
