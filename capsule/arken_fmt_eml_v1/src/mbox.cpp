#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::eml {
namespace detail {
namespace {
constexpr std::array<std::string_view, 12> months = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
int Number(std::string_view s) noexcept { // -1 unless 1..4 digits
    if (s.empty() || s.size() > 4) return -1;
    int value = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return -1;
        value = value * 10 + (c - '0');
    }
    return value;
}
int Clock(std::string_view s) noexcept { // "h:mm" or "h:mm:ss" -> seconds, -1 otherwise
    const auto colon = s.find(':');
    if (colon == std::string_view::npos || colon > 2) return -1;
    const auto second = s.find(':', colon + 1);
    const int h = Number(s.substr(0, colon)), m = Number(s.substr(colon + 1, second == std::string_view::npos ? second : second - colon - 1));
    const int sec = second == std::string_view::npos ? 0 : Number(s.substr(second + 1));
    return h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 60 ? -1 : h * 3600 + m * 60 + sec;
}
std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) noexcept {
    y -= m <= 2;
    const auto era = y / 400; // years are positive here
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const auto doy = (153 * (m + (m > 2 ? -3u : 9u)) + 2) / 5 + d - 1;
    return era * 146097 + static_cast<std::int64_t>(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}
bool Leap(int y) noexcept { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
}
// "From sender Www Mmm dd hh:mm[:ss] [zone] yyyy [zone]" or "From sender [Www,] dd Mmm yyyy hh:mm[:ss] [zone]".
FromLine ParseFromLine(std::string_view line) noexcept {
    FromLine result;
    if (!line.starts_with("From ")) return result;
    line = line.substr(5, 1000);
    std::array<std::string_view, 12> tokens; // the last ones of the line
    std::size_t count = 0;
    for (auto rest = Trim(line); !rest.empty() && count < tokens.size(); ++count) {
        const auto cut = rest.find_last_of(" \t");
        tokens[tokens.size() - 1 - count] = cut == std::string_view::npos ? rest : rest.substr(cut + 1);
        rest = cut == std::string_view::npos ? std::string_view() : Trim(rest.substr(0, cut));
    }
    const auto at = [&](std::size_t i) { return tokens[tokens.size() - count + i]; };
    std::size_t clock = count;
    for (std::size_t i = 0; i < count; ++i)
        if (Clock(at(i)) >= 0) clock = i;
    if (clock == count || clock < 2) return result;
    const auto month = [&](std::string_view s) {
        for (std::size_t m = 0; m < 12; ++m)
            if (EqualsNoCase(s, months[m])) return static_cast<int>(m) + 1;
        return 0;
    };
    // The month name stands two tokens before the time in both forms.
    const int m = month(at(clock - 2));
    int day = Number(at(clock - 1)), year = -1;
    if (day >= 1000) { // dd Mmm yyyy hh:mm
        year = day;
        day = clock >= 3 ? Number(at(clock - 3)) : -1;
    }
    std::string_view zone;
    for (std::size_t i = clock + 1; i < count; ++i) {
        const int n = Number(at(i));
        if (n >= 1000 && year < 0) year = n;
        else zone = at(i);
    }
    if (!m || year < 1000) return result;
    static constexpr std::array<int, 12> lengths = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day < 1 || day > lengths[static_cast<std::size_t>(m - 1)] + (m == 2 && Leap(year) ? 1 : 0)) return result;
    result.valid = true;
    std::int64_t offset = 0;
    if (!zone.empty()) {
        const int digits = zone.size() == 5 && (zone[0] == '+' || zone[0] == '-') ? Number(zone.substr(1)) : -1;
        if (digits >= 0 && digits <= 1459) offset = (digits / 100 * 3600 + digits % 100 * 60) * (zone[0] == '-' ? -1 : 1);
        else if (!EqualsNoCase(zone, "GMT") && !EqualsNoCase(zone, "UTC")) return result; // unknown zone: no time
    }
    result.hasTime = true;
    result.unixSeconds = DaysFromCivil(year, static_cast<unsigned>(m), static_cast<unsigned>(day)) * 86400 + Clock(at(clock)) - offset;
    return result;
}
} // namespace detail

ArchiveResult ReadMbox(Bytes source, bool unescapeFrom, const Limits& limits) {
    using namespace detail;
    namespace models = arken::file_conversion::v1::models;
    ArchiveResult result;
    const Options options;
    try {
        Context context{options, limits, {}, 0, false};
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The mailbox is larger than this conversion admits.");
        auto s = View(source);
        if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
        while (s.starts_with("\n") || s.starts_with("\r\n")) s.remove_prefix(s[0] == '\n' ? 1 : 2);
        if (!s.starts_with("From ")) Fail("not_mbox", "The file does not start with an mbox 'From ' line.");
        const auto content = [&](std::size_t at, std::size_t& next) {
            const auto end = std::min(s.find('\n', at), s.size());
            next = std::min(end + 1, s.size());
            auto line = s.substr(at, end - at);
            if (line.ends_with('\r')) line.remove_suffix(1);
            return line;
        };
        std::size_t next = 0;
        auto& entries = result.archive.entries;
        std::string message;
        bool open = false, blank = true;
        const auto close = [&] {
            if (!open) return;
            // The blank line before the next separator belongs to the mailbox.
            const std::size_t lineEnd = message.ends_with("\r\n") ? 2 : 1;
            if (message.ends_with("\n\n") || message.ends_with("\r\n\r\n") || message == "\n" || message == "\r\n") message.erase(message.size() - lineEnd);
            if (message.empty()) context.count("empty_messages");
            const auto bytes = std::as_bytes(std::span(message.data(), message.size()));
            entries.back().data.assign(bytes.begin(), bytes.end());
            message.clear();
        };
        context.charge(s.size());
        for (std::size_t at = 0; at < s.size(); at = next) {
            const auto line = content(at, next);
            if (line.starts_with("From ")) {
                const auto from = ParseFromLine(line);
                // Separators usually carry a date. One without it must precede a header field and,
                // unless it is Mozilla's "From - ", follow a blank line; any other "From " line is
                // text that some writer did not quote.
                std::size_t ignored = 0;
                const bool undated = (blank || Trim(line) == "From -") && IsFieldLine(content(next, ignored));
                if (!open && !from.valid && !undated)
                    Fail("not_mbox", "The first 'From ' line has no date and no message header follows it.");
                if (from.valid || undated) {
                    close();
                    if (!blank) context.count("separators_without_blank_line");
                    if (entries.size() >= limits.maximumMessages) Fail("message_limit", "The mailbox has more messages than this conversion admits.");
                    context.charge(sizeof(models::ArchiveEntry) + 16);
                    models::ArchiveEntry entry;
                    entry.hasModified = from.hasTime;
                    entry.modifiedUnixSeconds = from.unixSeconds;
                    entries.push_back(std::move(entry));
                    open = true;
                    blank = false;
                    continue;
                }
                context.count("unescaped_from_lines_kept");
            }
            auto from = at;
            if (unescapeFrom && line.starts_with(">")) {
                const auto text = line.find_first_not_of('>');
                if (text != std::string_view::npos && line.substr(text).starts_with("From ")) {
                    ++from;
                    context.count("from_lines_unescaped");
                }
            }
            message.append(s.substr(from, next - from));
            blank = line.empty();
        }
        close();
        const auto digits = std::max<std::size_t>(4, std::to_string(entries.size()).size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto number = std::to_string(i + 1);
            entries[i].path = std::string(digits - number.size(), '0') + number + ".eml";
        }
        result.report.emplace_back("messages", std::to_string(entries.size()));
        context.count("separator_lines_dropped", entries.size());
        context.append(result.report);
    } catch (const Stop& stop) {
        result = {};
        result.failure = stop.failure;
    }
    return result;
}
bool LooksLikeMbox(Bytes bytes) noexcept {
    auto s = detail::View(bytes.first(std::min<std::size_t>(bytes.size(), 4096)));
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    s = s.substr(0, s.find('\n'));
    return detail::ParseFromLine(s).valid;
}
} // namespace arken::fmt::eml
