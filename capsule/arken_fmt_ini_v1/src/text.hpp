#pragma once
#include "arken_fmt_ini_v1/ini.hpp"
#include <map>

// Private helpers shared by the three readers and writers.
namespace arken::fmt::ini::detail {
using arken::file_conversion::v1::models::Member;
using arken::file_conversion::v1::models::ValueKind;

// Thrown inside the capsule and turned into a typed result at its public boundary.
struct Rejected {
    Error error;
    std::uint64_t line = 0;
};

// Source text as UTF-8. `text` points into the source or into `storage`.
struct Source {
    std::string storage;
    std::string_view text;
    std::string_view encoding;
};
void LoadSource(Bytes, Encoding, bool latin1Fallback, const Limits&, Source&);

// Decodes one code point at `at` and advances; false for malformed UTF-8.
[[nodiscard]] bool NextCodePoint(std::string_view text, std::size_t& at, std::uint32_t& code) noexcept;
[[nodiscard]] bool ValidUtf8(std::string_view text) noexcept;
void AppendUtf8(std::string& out, std::uint32_t code);
[[nodiscard]] int HexDigit(char c) noexcept; // -1 when not a hexadecimal digit

[[nodiscard]] constexpr bool Blank(char c) noexcept { return c == ' ' || c == '\t' || c == '\f' || c == '\v'; }
[[nodiscard]] std::string_view TrimLeft(std::string_view) noexcept;
[[nodiscard]] std::string_view TrimRight(std::string_view) noexcept;
[[nodiscard]] inline std::string_view Trim(std::string_view s) noexcept { return TrimRight(TrimLeft(s)); }

// Physical lines ended by LF, CRLF or CR.
class Lines {
public:
    explicit Lines(std::string_view text) noexcept : text_(text) {}
    [[nodiscard]] bool next(std::string_view& line) noexcept;
    [[nodiscard]] std::uint64_t number() const noexcept { return number_; }
private:
    std::string_view text_;
    std::uint64_t number_ = 0;
};

// INI section name in a trimmed line that starts with '['; false when the header is malformed.
[[nodiscard]] bool SectionName(std::string_view line, std::string_view& name, bool& comment) noexcept;

// Adds members to an object under the duplicate policy and the item and model budgets.
class Builder {
public:
    Builder(const Limits& limits, Duplicates duplicates) : limits_(limits), duplicates_(duplicates) {}
    struct Scope {
        std::map<std::string, std::size_t, std::less<>> names;
    };
    void add(Value& object, Scope& scope, std::string name, Value value, bool append, std::uint64_t line);
    void spend(std::uint64_t textBytes, std::uint64_t line);
    std::uint64_t replaced = 0; // earlier values dropped by the `last` policy
    std::uint64_t arrays = 0;   // arrays built from repeated keys
private:
    const Limits& limits_;
    Duplicates duplicates_;
    std::uint64_t items_ = 0, bytes_ = 0;
};

inline void Count(Report& report, std::string_view name, std::uint64_t count) {
    if (count) report.emplace_back(std::string(name), std::to_string(count));
}
template <class Work> [[nodiscard]] DecodeResult Reading(Work work) noexcept {
    DecodeResult result;
    try {
        work(result);
        return result;
    } catch (const Rejected& rejected) {
        result = {};
        result.error = rejected.error;
        result.line = rejected.line;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
} // namespace arken::fmt::ini::detail
