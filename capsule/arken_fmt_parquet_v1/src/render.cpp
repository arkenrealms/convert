#include "detail.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <cmath>

namespace arken::fmt::parquet::detail {
namespace {
constexpr std::int64_t secondsPerDay = 86'400;

std::int64_t FloorDiv(std::int64_t a, std::int64_t b) noexcept { return a / b - (a % b < 0 ? 1 : 0); }
std::int64_t FloorMod(std::int64_t a, std::int64_t b) noexcept { return a % b < 0 ? a % b + b : a % b; }

void Padded(std::string& out, std::uint64_t value, std::size_t width) {
    const auto text = std::to_string(value);
    if (text.size() < width) out.append(width - text.size(), '0');
    out += text;
}
// Proleptic Gregorian date of a day count from 1970-01-01; years outside 0000..9999 use the
// ISO 8601 expanded form with a sign. |days| stays far below 2^50.
void AppendDate(std::string& out, std::int64_t days) {
    const auto z = days + 719'468;
    const auto era = FloorDiv(z, 146'097);
    const auto dayOfEra = z - era * 146'097;
    const auto yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36'524 - dayOfEra / 146'096) / 365;
    const auto dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const auto shifted = (5 * dayOfYear + 2) / 153;
    const auto day = dayOfYear - (153 * shifted + 2) / 5 + 1;
    const auto month = shifted < 10 ? shifted + 3 : shifted - 9;
    const auto year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0);
    if (year < 0) out += '-';
    else if (year > 9999) out += '+';
    Padded(out, static_cast<std::uint64_t>(year < 0 ? -year : year), 4);
    out += '-';
    Padded(out, static_cast<std::uint64_t>(month), 2);
    out += '-';
    Padded(out, static_cast<std::uint64_t>(day), 2);
}
// hh:mm:ss, then the fraction at the unit's own width unless it is zero.
void AppendTime(std::string& out, std::int64_t secondOfDay, std::uint64_t fraction, unsigned digits) {
    Padded(out, static_cast<std::uint64_t>(secondOfDay / 3600), 2);
    out += ':';
    Padded(out, static_cast<std::uint64_t>(secondOfDay / 60 % 60), 2);
    out += ':';
    Padded(out, static_cast<std::uint64_t>(secondOfDay % 60), 2);
    if (fraction) {
        out += '.';
        Padded(out, fraction, digits);
    }
}
std::int64_t UnitsPerSecond(unsigned digits) noexcept { return digits == 3 ? 1000 : digits == 6 ? 1'000'000 : 1'000'000'000; }

void AppendTimestamp(std::string& out, std::int64_t seconds, std::int64_t fraction, const Annotation& kind) {
    AppendDate(out, FloorDiv(seconds, secondsPerDay));
    out += 'T';
    AppendTime(out, FloorMod(seconds, secondsPerDay), static_cast<std::uint64_t>(fraction), kind.fraction);
    if (kind.utc) out += 'Z';
}

template <class T> void Real(T value, TableCell& cell, ReadReport& report) {
    if (!std::isfinite(value)) {
        ++report.nonFiniteNumbers;
        cell.kind = CellKind::text;
        cell.value = std::isnan(value) ? "NaN" : value < 0 ? "-Infinity" : "Infinity";
        return;
    }
    // Shortest text that reads back to the same value; plain notation in the everyday range.
    std::array<char, 64> text;
    const auto size = std::abs(value);
    const T large = sizeof(T) == 8 ? T(1e16) : T(1e9);
    const auto plain = size == 0 || (size >= T(1e-5) && size < large);
    const auto end = arken::number_text::ToChars(text.data(), text.data() + text.size(), value,
        plain ? std::chars_format::fixed : std::chars_format::scientific).ptr;
    cell.kind = CellKind::number;
    cell.value.assign(text.data(), end);
}
float Half(std::uint16_t bits) noexcept {
    const auto exponent = (bits >> 10) & 31;
    const auto fraction = bits & 1023;
    float value = 0;
    if (exponent == 31) value = fraction ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    else if (exponent == 0) value = std::ldexp(static_cast<float>(fraction), -24);
    else value = std::ldexp(static_cast<float>(fraction + 1024), exponent - 25);
    return bits & 0x8000 ? -value : value;
}

// Decimal text of |unscaled| digits with `scale` fraction digits.
std::string Point(std::string digits, bool negative, std::int64_t scale) {
    const auto fraction = static_cast<std::size_t>(scale);
    if (digits.size() <= fraction) digits.insert(0, fraction + 1 - digits.size(), '0');
    if (fraction) digits.insert(digits.size() - fraction, 1, '.');
    if (negative) digits.insert(0, 1, '-');
    return digits;
}
std::string Decimal(std::int64_t value, std::int64_t scale) {
    const auto magnitude = value < 0 ? ~static_cast<std::uint64_t>(value) + 1 : static_cast<std::uint64_t>(value);
    return Point(std::to_string(magnitude), value < 0, scale);
}
// Big-endian two's complement; at most 64 significant bytes. The stored width is bounded as well: a
// dictionary lets every row refer to one long sign-extended value, and each reference scans it.
constexpr std::size_t maximumDecimalBytes = 512;
std::string Decimal(Bytes value, std::int64_t scale, const std::string& label) {
    if (value.empty()) Raise(Error::invalid_value, "Column '" + label + "' holds a decimal value without any bytes.");
    if (value.size() > maximumDecimalBytes) Raise(Error::invalid_value, "Column '" + label + "' holds a decimal value stored in more than 512 bytes.");
    const bool negative = value[0] & 0x80;
    const std::uint8_t sign = negative ? 0xff : 0;
    while (value.size() > 1 && value[0] == sign && ((value[1] & 0x80) != 0) == negative) value = value.subspan(1);
    if (value.size() <= 8) {
        std::uint64_t bits = negative ? ~0ull : 0;
        for (const auto b : value) bits = (bits << 8) | b;
        return Decimal(static_cast<std::int64_t>(bits), scale);
    }
    if (value.size() > 64) Raise(Error::invalid_value, "Column '" + label + "' holds a decimal value wider than 512 bits.");
    std::array<std::uint32_t, 16> limbs{}; // most significant first
    for (std::size_t i = 0; i < 64; ++i) {
        const auto b = i < 64 - value.size() ? sign : value[i - (64 - value.size())];
        limbs[i / 4] = (limbs[i / 4] << 8) | b;
    }
    if (negative) {
        std::uint64_t carry = 1;
        for (std::size_t i = limbs.size(); i-- > 0;) {
            carry += static_cast<std::uint32_t>(~limbs[i]);
            limbs[i] = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
    }
    std::string digits; // least significant first
    std::size_t first = 0;
    while (first < limbs.size()) {
        std::uint64_t remainder = 0;
        for (std::size_t i = first; i < limbs.size(); ++i) {
            remainder = (remainder << 32) | limbs[i];
            limbs[i] = static_cast<std::uint32_t>(remainder / 1'000'000'000);
            remainder %= 1'000'000'000;
        }
        for (int i = 0; i < 9; ++i, remainder /= 10) digits += static_cast<char>('0' + remainder % 10);
        while (first < limbs.size() && limbs[first] == 0) ++first;
    }
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    return Point(std::string(digits.rbegin(), digits.rend()), negative, scale);
}

std::string Uuid(Bytes v) {
    auto text = Hex(v);
    for (const std::size_t at : {20, 16, 12, 8}) text.insert(at, 1, '-');
    return text;
}
std::string Interval(Bytes v) {
    const auto milliseconds = Le32(v.data() + 8);
    std::string text = "P" + std::to_string(Le32(v.data())) + "M" + std::to_string(Le32(v.data() + 4)) + "DT" + std::to_string(milliseconds / 1000);
    if (milliseconds % 1000) {
        text += '.';
        Padded(text, milliseconds % 1000, 3);
    }
    return text + "S";
}
// A 96-bit little-endian two's-complement count of units, split into seconds and fraction.
bool WideTimestamp(Bytes v, std::int64_t units, std::int64_t& seconds, std::int64_t& fraction) {
    __extension__ using Wide = __int128;
    const auto high = static_cast<std::int32_t>(Le32(v.data() + 8));
    const Wide value = Wide(high) * (Wide(1) << 64) + Wide(Le64(v.data()));
    Wide whole = value / units, rest = value % units;
    if (rest < 0) {
        rest += units;
        --whole;
    }
    constexpr std::int64_t bound = 10'000'000'000'000'000; // about 317 million years
    if (whole > bound || whole < -bound) return false;
    seconds = static_cast<std::int64_t>(whole);
    fraction = static_cast<std::int64_t>(rest);
    return true;
}
std::size_t Utf8Length(Bytes data, std::size_t at) noexcept { // 0 when invalid
    const auto lead = data[at];
    if (lead < 0x80) return 1;
    const std::size_t size = lead >= 0xc2 && lead <= 0xdf ? 2 : (lead & 0xf0) == 0xe0 ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
    if (!size || data.size() - at < size) return 0;
    for (std::size_t i = 1; i < size; ++i)
        if ((data[at + i] & 0xc0) != 0x80) return 0;
    const auto second = data[at + 1];
    if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) || (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second > 0x8f)) return 0;
    return size;
}
void PutText(const Column& column, Bytes value, TableCell& cell) {
    if (!ValidUtf8(value)) Raise(Error::invalid_text, "Text column '" + column.label + "' holds bytes that are not UTF-8.");
    cell.kind = CellKind::text;
    cell.value.assign(reinterpret_cast<const char*>(value.data()), value.size());
}
void PutBinary(const Column& column, Bytes value, const Options& options, TableCell& cell) {
    cell.kind = CellKind::text;
    if (options.binary == Binary::text) PutText(column, value, cell);
    else if (options.binary == Binary::base64) cell.value = Base64(value);
    else if (column.deferredBinary) cell.value.assign(reinterpret_cast<const char*>(value.data()), value.size());
    else cell.value = Hex(value);
}
} // namespace

bool ValidUtf8(Bytes data) noexcept {
    for (std::size_t at = 0; at < data.size();) {
        const auto size = Utf8Length(data, at);
        if (!size) return false;
        at += size;
    }
    return true;
}
bool PrintableUtf8(Bytes data) noexcept {
    for (const auto b : data)
        if ((b < 0x20 && b != '\t' && b != '\n' && b != '\r') || b == 0x7f) return false;
    return ValidUtf8(data);
}
std::string Hex(Bytes data) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const auto b : data) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}
std::string Base64(Bytes data) {
    constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const auto left = data.size() - i;
        const std::uint32_t bits = (std::uint32_t(data[i]) << 16) | (left > 1 ? std::uint32_t(data[i + 1]) << 8 : 0) | (left > 2 ? data[i + 2] : 0u);
        out += digits[bits >> 18];
        out += digits[(bits >> 12) & 63];
        out += left > 1 ? digits[(bits >> 6) & 63] : '=';
        out += left > 2 ? digits[bits & 63] : '=';
    }
    return out;
}

void Render(const Column& column, Bytes value, const Options& options, std::uint64_t maximumCellBytes, TableCell& cell, ReadReport& report) {
    if (value.size() > maximumCellBytes) Raise(Error::cell_size_limit, "Column '" + column.label + "' holds a value larger than this conversion admits.");
    const auto& kind = column.annotation;
    const auto outside = [&](const char* what) {
        Raise(Error::invalid_value, "Column '" + column.label + "' holds a " + what + " outside its valid range.");
    };
    switch (column.type) {
        case Physical::boolean:
            cell.kind = CellKind::boolean;
            cell.value = value[0] ? "true" : "false";
            return;
        case Physical::float32: return Real(std::bit_cast<float>(Le32(value.data())), cell, report);
        case Physical::float64: return Real(std::bit_cast<double>(Le64(value.data())), cell, report);
        case Physical::int32: case Physical::int64: {
            const bool wide = column.type == Physical::int64;
            const auto stored = wide ? static_cast<std::int64_t>(Le64(value.data())) : static_cast<std::int32_t>(Le32(value.data()));
            cell.kind = CellKind::number;
            switch (kind.kind) {
                case Logical::decimal: cell.value = Decimal(stored, kind.scale); return;
                case Logical::date:
                    cell.kind = CellKind::date;
                    AppendDate(cell.value, stored);
                    return;
                case Logical::time: {
                    const auto units = UnitsPerSecond(kind.fraction);
                    const auto day = secondsPerDay * units;
                    auto time = stored;
                    // Moving a zoned time to UTC can cross midnight; some writers keep the offset.
                    // 24:00:00 itself is a valid end of day.
                    if (kind.utc && ((time < 0 && time >= -day) || (time > day && time < 2 * day))) {
                        time += time < 0 ? day : -day;
                        ++report.wrappedTimes;
                    }
                    if (time < 0 || time > day) outside("time of day");
                    cell.kind = CellKind::date;
                    AppendTime(cell.value, time / units, static_cast<std::uint64_t>(time % units), kind.fraction);
                    return;
                }
                case Logical::timestamp: {
                    const auto units = UnitsPerSecond(kind.fraction);
                    cell.kind = CellKind::date;
                    AppendTimestamp(cell.value, FloorDiv(stored, units), FloorMod(stored, units), kind);
                    return;
                }
                case Logical::integer: {
                    if (kind.bits == 64) {
                        cell.value = kind.isSigned ? std::to_string(stored) : std::to_string(static_cast<std::uint64_t>(stored));
                        return;
                    }
                    const auto mask = (std::uint64_t(1) << kind.bits) - 1;
                    auto narrow = static_cast<std::int64_t>(static_cast<std::uint64_t>(stored) & mask);
                    if (kind.isSigned && narrow >> (kind.bits - 1)) narrow -= std::int64_t(1) << kind.bits;
                    // An unsigned 32-bit value is always stored through its signed pattern.
                    if (kind.bits < 32 && narrow != stored) ++report.wrappedIntegers;
                    cell.value = std::to_string(narrow);
                    return;
                }
                default: cell.value = std::to_string(stored); return;
            }
        }
        case Physical::int96: {
            // Nanoseconds of the day, then the Julian day number.
            const auto nanoseconds = static_cast<std::int64_t>(Le64(value.data()));
            const auto days = std::int64_t(static_cast<std::int32_t>(Le32(value.data() + 8))) - 2'440'588;
            Annotation plain;
            plain.fraction = 9;
            cell.kind = CellKind::date;
            AppendTimestamp(cell.value, days * secondsPerDay + FloorDiv(nanoseconds, 1'000'000'000), FloorMod(nanoseconds, 1'000'000'000), plain);
            return;
        }
        case Physical::byte_array: case Physical::fixed:
            switch (kind.kind) {
                case Logical::string: case Logical::json: PutText(column, value, cell); return;
                case Logical::decimal:
                    cell.kind = CellKind::number;
                    cell.value = Decimal(value, kind.scale, column.label);
                    return;
                case Logical::uuid: cell.kind = CellKind::text; cell.value = Uuid(value); return;
                case Logical::float16: Real(Half(static_cast<std::uint16_t>(value[0] | (value[1] << 8))), cell, report); return;
                case Logical::interval: cell.kind = CellKind::text; cell.value = Interval(value); return;
                case Logical::timestamp: {
                    std::int64_t seconds = 0, fraction = 0;
                    if (!WideTimestamp(value, UnitsPerSecond(kind.fraction), seconds, fraction)) outside("timestamp");
                    cell.kind = CellKind::date;
                    AppendTimestamp(cell.value, seconds, fraction, kind);
                    return;
                }
                default: PutBinary(column, value, options, cell); return;
            }
    }
}
} // namespace arken::fmt::parquet::detail
