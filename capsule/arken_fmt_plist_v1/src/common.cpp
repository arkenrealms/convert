#include "common.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace arken::fmt::plist {
namespace detail {
std::size_t SequenceLength(std::string_view text, std::size_t at) noexcept {
    const auto unit = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(text[i])); };
    const auto continuation = [&](std::size_t i) { return i < text.size() && (unit(i) & 0xc0u) == 0x80u; };
    const unsigned lead = unit(at);
    if (lead < 0x80) return 1;
    if (lead < 0xc2 || lead > 0xf4 || !continuation(at + 1)) return 0;
    if (lead < 0xe0) return 2;
    const unsigned second = unit(at + 1);
    if (!continuation(at + 2)) return 0;
    if (lead < 0xf0) return (lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ? 0 : 3;
    if (!continuation(at + 3)) return 0;
    return (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90) ? 0 : 4;
}
std::uint32_t CodePoint(std::string_view text, std::size_t at, std::size_t length) noexcept {
    const auto unit = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[at + i])); };
    if (length == 1) return unit(0);
    std::uint32_t value = unit(0) & (0x7fu >> length);
    for (std::size_t i = 1; i < length; ++i) value = (value << 6) | (unit(i) & 0x3fu);
    return value;
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
        return;
    }
    const int extra = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    const std::uint32_t lead = extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0;
    out.push_back(static_cast<char>(lead | (c >> (6 * extra))));
    for (int i = extra - 1; i >= 0; --i) out.push_back(static_cast<char>(0x80 | ((c >> (6 * i)) & 0x3f)));
}

std::vector<std::uint32_t> OrderByName(const std::vector<Member>& members) {
    if (members.size() > std::numeric_limits<std::uint32_t>::max()) throw Stop{Error::item_limit};
    std::vector<std::uint32_t> order(members.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::uint32_t>(i);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        const int compared = members[a].name.compare(members[b].name);
        return compared ? compared < 0 : a < b;
    });
    return order;
}
void ResolveDuplicates(std::vector<Member>& members, DuplicateNames policy, std::uint64_t& dropped, std::size_t at) {
    if (members.size() < 2) return;
    const auto order = OrderByName(members);
    std::vector<bool> remove;
    for (std::size_t first = 0; first < order.size();) {
        std::size_t end = first + 1;
        while (end < order.size() && members[order[end]].name == members[order[first]].name) ++end;
        if (end - first > 1) {
            if (policy == DuplicateNames::reject) throw Stop{Error::duplicate_name, at};
            if (remove.empty()) remove.resize(members.size());
            if (policy == DuplicateNames::keepLast) std::swap(members[order[first]].value, members[order[end - 1]].value);
            for (std::size_t i = first + 1; i < end; ++i) remove[order[i]] = true;
            dropped += end - first - 1;
        }
        first = end;
    }
    if (remove.empty()) return;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < members.size(); ++i) {
        if (remove[i]) continue;
        if (kept != i) members[kept] = std::move(members[i]);
        ++kept;
    }
    members.erase(members.begin() + static_cast<std::ptrdiff_t>(kept), members.end());
}

namespace {
// Days since 2001-01-01 in the proleptic Gregorian calendar.
std::int64_t DaysFromCivil(std::int64_t year, unsigned month, unsigned day) noexcept {
    year -= month <= 2;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yearOfEra = year - era * 400;
    const std::int64_t dayOfYear = (153 * (std::int64_t(month) + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const std::int64_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + dayOfEra - 719468 - 11323;
}
unsigned DaysInMonth(unsigned year, unsigned month) noexcept {
    if (month == 2) return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0 ? 29 : 28;
    return month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
}
}

DateParse ParseDate(std::string_view text, Instant& out, DateTraits& traits) noexcept {
    std::size_t at = 0;
    const auto digits = [&](std::size_t count, unsigned& value) {
        if (text.size() - at < count) return false;
        value = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const char c = text[at + i];
            if (c < '0' || c > '9') return false;
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        at += count;
        return true;
    };
    const auto take = [&](std::string_view any) {
        if (at >= text.size() || any.find(text[at]) == std::string_view::npos) return false;
        ++at;
        return true;
    };
    unsigned year = 0, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    std::uint32_t nanoseconds = 0;
    bool time = false;
    traits.completed = true;
    if (!digits(4, year)) return DateParse::malformed;
    if (take("-")) {
        if (!digits(2, month)) return DateParse::malformed;
        if (take("-")) {
            if (!digits(2, day)) return DateParse::malformed;
            if (take("Tt ")) {
                time = true;
                if (!digits(2, hour)) return DateParse::malformed;
                if (take(":")) {
                    if (!digits(2, minute)) return DateParse::malformed;
                    if (take(":")) {
                        if (!digits(2, second)) return DateParse::malformed;
                        traits.completed = false;
                        if (take(".")) {
                            std::size_t count = 0;
                            for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at, ++count) {
                                const auto digit = static_cast<std::uint32_t>(text[at] - '0');
                                if (count < 9) nanoseconds = nanoseconds * 10 + digit;
                                else if (digit) traits.rounded = true;
                            }
                            if (!count) return DateParse::malformed;
                            for (; count < 9; ++count) nanoseconds *= 10;
                        }
                    }
                }
            }
        }
    }
    std::int64_t offset = 0;
    if (at == text.size()) traits.noOffset = true;
    else if (!take("Zz")) {
        const bool negative = text[at] == '-';
        unsigned hours = 0, minutes = 0;
        if (!time || !take("+-") || !digits(2, hours) || !take(":") || !digits(2, minutes) || hours > 23 || minutes > 59)
            return DateParse::malformed;
        offset = (std::int64_t(hours) * 60 + minutes) * 60;
        if (negative) offset = -offset;
    }
    if (at != text.size()) return DateParse::malformed;
    if (month < 1 || month > 12 || day < 1 || day > DaysInMonth(year, month) || hour > 23 || minute > 59 || second > 59)
        return DateParse::malformed;
    out.seconds = DaysFromCivil(year, month, day) * 86400 + (std::int64_t(hour) * 60 + minute) * 60 + second - offset;
    out.nanoseconds = nanoseconds;
    return out.seconds < minimumSeconds || out.seconds > maximumSeconds ? DateParse::outOfRange : DateParse::ok;
}

std::string FormatDate(const Instant& instant) {
    // Shift to days since 0000-03-01 so that every quantity is non-negative inside the range
    // (January and February of year 0000 borrow one 400-year era).
    const std::int64_t shifted = instant.seconds - minimumSeconds; // since 0000-01-01
    const std::int64_t secondOfDay = shifted % 86400;
    const std::int64_t days = shifted / 86400 - 60 + 146097; // since -0400-03-01
    const std::int64_t era = days / 146097, dayOfEra = days % 146097;
    const std::int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const std::int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const std::int64_t shiftedMonth = (5 * dayOfYear + 2) / 153;
    const std::int64_t day = dayOfYear - (153 * shiftedMonth + 2) / 5 + 1;
    const std::int64_t month = shiftedMonth < 10 ? shiftedMonth + 3 : shiftedMonth - 9;
    const std::int64_t year = yearOfEra + era * 400 - 400 + (month <= 2 ? 1 : 0);
    std::string out;
    const auto put = [&](std::int64_t value, int width) {
        std::string text(static_cast<std::size_t>(width), '0');
        for (int i = width - 1; i >= 0; --i, value /= 10) text[static_cast<std::size_t>(i)] = static_cast<char>('0' + value % 10);
        out += text;
    };
    put(year, 4);
    out += '-';
    put(month, 2);
    out += '-';
    put(day, 2);
    out += 'T';
    put(secondOfDay / 3600, 2);
    out += ':';
    put(secondOfDay / 60 % 60, 2);
    out += ':';
    put(secondOfDay % 60, 2);
    if (instant.nanoseconds) {
        out += '.';
        put(instant.nanoseconds, 9);
        while (out.back() == '0') out.pop_back();
    }
    out += 'Z';
    return out;
}

double ToDouble(const Instant& instant) noexcept {
    // |seconds| < 2^38, so whole seconds are exact; a fraction goes through its decimal text.
    if (!instant.nanoseconds) return static_cast<double>(instant.seconds);
    const bool negative = instant.seconds < 0;
    const std::int64_t whole = negative ? -(instant.seconds + 1) : instant.seconds;
    const std::uint32_t fraction = negative ? 1'000'000'000u - instant.nanoseconds : instant.nanoseconds;
    char text[40];
    char* at = std::to_chars(text, text + 24, whole).ptr;
    *at++ = '.';
    std::uint32_t scale = 100'000'000;
    for (int i = 0; i < 9; ++i, scale /= 10) *at++ = static_cast<char>('0' + fraction / scale % 10);
    double value = 0;
    arken::number_text::FromChars(text, at, value);
    return negative ? -value : value;
}

DateParse FromDouble(double seconds, Instant& out, bool& rounded) noexcept {
    if (std::isnan(seconds)) return DateParse::malformed;
    if (!(seconds >= static_cast<double>(minimumSeconds) && seconds < static_cast<double>(maximumSeconds + 1)))
        return DateParse::outOfRange;
    const double floor = std::floor(seconds), fraction = seconds - floor;
    const auto whole = static_cast<std::int64_t>(floor);
    const auto candidate = [&](std::uint32_t scale) {
        auto parts = static_cast<std::uint32_t>(std::llround(fraction * scale));
        Instant instant{whole, 0};
        if (parts >= scale) {
            ++instant.seconds;
            parts = 0;
        }
        instant.nanoseconds = parts * (1'000'000'000u / scale);
        return instant;
    };
    for (std::uint32_t scale = 1;; scale *= 10) {
        out = candidate(scale);
        if (ToDouble(out) == seconds) break;
        if (scale == 1'000'000'000u) {
            rounded = true;
            break;
        }
    }
    return out.seconds > maximumSeconds ? DateParse::outOfRange : DateParse::ok;
}
} // namespace detail

namespace {
bool Blank(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
}

ReadResult Read(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    ReadResult result;
    std::string storage;
    std::string_view text;
    const auto fail = [&](Error error, std::size_t at) {
        result.error = error;
        result.value = Value{};
        if (result.statistics.flavour == Flavour::binary) result.offset = at;
        else if (!text.empty()) {
            result.line = result.column = 1;
            for (std::size_t i = 0; i < at && i < text.size(); ++i) {
                if (text[i] == '\n') {
                    ++result.line;
                    result.column = 1;
                } else if ((static_cast<unsigned char>(text[i]) & 0xc0u) != 0x80u) ++result.column;
            }
        }
    };
    try {
        if (source.size() > limits.maximumSourceBytes) throw detail::Stop{Error::source_limit};
        const std::string_view all(reinterpret_cast<const char*>(source.data()), source.size());
        detail::Budget budget(limits);
        if (all.starts_with("bplist")) {
            result.statistics.flavour = Flavour::binary;
            result.value = detail::ReadBinary(source, options, budget, result.statistics);
        } else {
            result.value = detail::ReadXml(all, options, budget, result.statistics, storage, text);
        }
        result.statistics.values = budget.nodesUsed();
        result.statistics.depth = budget.deepest();
    } catch (const detail::Stop& stop) {
        fail(stop.error, stop.at);
    } catch (...) {
        fail(Error::allocation_failed, 0);
    }
    return result;
}

bool Sniff(std::span<const std::byte> source) noexcept {
    try {
        const std::string_view all(reinterpret_cast<const char*>(source.data()), std::min<std::size_t>(source.size(), 8192));
        if (all.starts_with("bplist0")) return true;
        // Dropping NUL makes UTF-16 markup readable; byte order marks are skipped as noise.
        std::string head;
        for (const char c : all)
            if (c) head.push_back(c);
        std::size_t at = 0;
        while (at < head.size() && static_cast<unsigned char>(head[at]) >= 0x80 && at < 3) ++at;
        const auto rest = [&] { return std::string_view(head).substr(at); };
        const auto skip = [&](std::string_view end) {
            const auto found = head.find(end, at);
            if (found == std::string::npos) return false;
            at = found + end.size();
            return true;
        };
        for (;;) {
            while (at < head.size() && Blank(static_cast<unsigned char>(head[at]))) ++at;
            if (rest().starts_with("<?")) {
                if (!skip("?>")) return false;
            } else if (rest().starts_with("<!--")) {
                if (!skip("-->")) return false;
            } else break;
        }
        if (rest().starts_with("<!DOCTYPE")) {
            at += 9;
            while (at < head.size() && Blank(static_cast<unsigned char>(head[at]))) ++at;
        } else if (rest().starts_with("<")) ++at;
        else return false;
        if (!rest().starts_with("plist")) return false;
        at += 5;
        return at < head.size() && (Blank(static_cast<unsigned char>(head[at])) || head[at] == '>' || head[at] == '/' || head[at] == '[');
    } catch (...) { return false; }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
#define ARKEN_FMT_PLIST_CODE(id, message) case Error::id: return #id;
        ARKEN_FMT_PLIST_ERRORS(ARKEN_FMT_PLIST_CODE)
#undef ARKEN_FMT_PLIST_CODE
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The property list was converted.";
#define ARKEN_FMT_PLIST_MESSAGE(id, message) case Error::id: return message;
        ARKEN_FMT_PLIST_ERRORS(ARKEN_FMT_PLIST_MESSAGE)
#undef ARKEN_FMT_PLIST_MESSAGE
    }
    return "The property list conversion failed.";
}
} // namespace arken::fmt::plist
