#pragma once
#include "arken_fmt_tar_v1/archive_rules.hpp"
#include "arken_fmt_zip_v1/zip.hpp"
#include <zlib.h>

namespace arken::fmt::zip {
using Bytes = std::span<const std::byte>;
inline constexpr std::uint32_t localSignature = 0x04034b50, centralSignature = 0x02014b50, endSignature = 0x06054b50,
    end64Signature = 0x06064b50, locator64Signature = 0x07064b50, descriptorSignature = 0x08074b50, digitalSignature = 0x05054b50;
inline constexpr std::uint16_t extraZip64 = 0x0001, extraNtfs = 0x000a, extraTime = 0x5455, extraUnixOld = 0x5855,
    extraUnicodePath = 0x7075, extraUnixUid16 = 0x7855, extraUnixUid = 0x7875, extraAes = 0x9901;
inline constexpr std::int64_t fileTimeEpoch = 11644473600; // seconds from 1601 to 1970

inline const Bytef* Pointer(Bytes b) { return reinterpret_cast<const Bytef*>(b.data()); }
inline std::uint32_t Crc(Bytes b) { return static_cast<std::uint32_t>(crc32_z(0, Pointer(b), b.size())); }

inline Error FromPathError(archive_rules::PathError error) noexcept {
    using archive_rules::PathError;
    switch (error) {
        case PathError::none: return Error::none;
        case PathError::dot_segment: return Error::dot_segment_path;
        case PathError::invalid_utf8: return Error::invalid_path_encoding;
        case PathError::too_long: return Error::path_limit;
        case PathError::empty: case PathError::absolute: case PathError::parent_segment: case PathError::backslash:
        case PathError::control_character: case PathError::drive_prefix: break;
    }
    return Error::unsafe_path;
}
inline Error FromTreeError(archive_rules::TreeError error) noexcept {
    return error == archive_rules::TreeError::none ? Error::none
        : error == archive_rules::TreeError::duplicate ? Error::duplicate_path : Error::path_conflict;
}
// Days since 1970-01-01 of a proleptic Gregorian date, and back.
inline std::int64_t DaysFromCivil(std::int64_t year, unsigned month, unsigned day) noexcept {
    year -= month <= 2;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const auto yearOfEra = static_cast<unsigned>(year - era * 400);
    const unsigned dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    return era * 146097 + static_cast<std::int64_t>(yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear) - 719468;
}
inline void CivilFromDays(std::int64_t days, std::int64_t& year, unsigned& month, unsigned& day) noexcept {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto dayOfEra = static_cast<unsigned>(days - era * 146097);
    const unsigned yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const unsigned dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const unsigned shifted = (5 * dayOfYear + 2) / 153;
    day = dayOfYear - (153 * shifted + 2) / 5 + 1;
    month = shifted < 10 ? shifted + 3 : shifted - 9;
    year = static_cast<std::int64_t>(yearOfEra) + era * 400 + (month <= 2);
}
} // namespace arken::fmt::zip
