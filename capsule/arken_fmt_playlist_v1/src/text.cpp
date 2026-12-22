#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::playlist::detail {
char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lowered(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
bool Begins(std::string_view text, std::string_view lowercase) noexcept {
    if (text.size() < lowercase.size()) return false;
    for (std::size_t i = 0; i < lowercase.size(); ++i)
        if (Lower(text[i]) != lowercase[i]) return false;
    return true;
}
bool Same(std::string_view text, std::string_view lowercase) noexcept {
    return text.size() == lowercase.size() && Begins(text, lowercase);
}
std::string_view Trim(std::string_view text) noexcept {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
bool Digits(std::string_view text) noexcept {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool ValidUtf8(std::string_view text) noexcept {
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    for (std::size_t i = 0; i < text.size();) {
        const unsigned lead = at(i);
        if (lead < 0x80) { ++i; continue; }
        const std::size_t length = lead >= 0xC2 && lead <= 0xDF ? 2 : lead >= 0xE0 && lead <= 0xEF ? 3 : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
        if (length == 0 || text.size() - i < length) return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((at(i + k) & 0xC0u) != 0x80) return false;
        const unsigned second = at(i + 1);
        if ((lead == 0xE0 && second < 0xA0) || (lead == 0xED && second > 0x9F) || (lead == 0xF0 && second < 0x90) || (lead == 0xF4 && second > 0x8F))
            return false;
        i += length;
    }
    return true;
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto put = [&](std::uint32_t byte) { out.push_back(static_cast<char>(static_cast<unsigned char>(byte))); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xC0 | c >> 6); put(0x80 | (c & 63));
    } else if (c < 0x10000) {
        put(0xE0 | c >> 12); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63));
    } else {
        put(0xF0 | c >> 18); put(0x80 | (c >> 12 & 63)); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63));
    }
}
bool NextLine(std::string_view& rest, std::string_view& line) noexcept {
    if (rest.empty()) return false;
    const auto end = rest.find_first_of("\r\n");
    if (end == rest.npos) {
        line = rest;
        rest = {};
        return true;
    }
    line = rest.substr(0, end);
    rest.remove_prefix(end + (rest[end] == '\r' && end + 1 < rest.size() && rest[end + 1] == '\n' ? 2 : 1));
    return true;
}

namespace {
// 0x80-0x9F of Windows-1252; zero marks the five undefined bytes.
constexpr std::array<std::uint16_t, 32> windows1252{0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,
    0x017E, 0x0178};
bool FromSingleByte(std::string_view source, bool windows, std::string& out) {
    out.reserve(source.size() + source.size() / 8);
    for (const char c : source) {
        std::uint32_t scalar = static_cast<unsigned char>(c);
        if (windows && scalar >= 0x80 && scalar < 0xA0) {
            scalar = windows1252[scalar - 0x80];
            if (scalar == 0) return false;
        }
        AppendUtf8(out, scalar);
    }
    return true;
}
bool FromUtf16(std::string_view source, bool big, std::string& out) {
    if (source.size() % 2) return false;
    const auto unit = [&](std::size_t i) {
        const std::uint32_t a = static_cast<unsigned char>(source[i]), b = static_cast<unsigned char>(source[i + 1]);
        return big ? a << 8 | b : b << 8 | a;
    };
    out.reserve(source.size() / 2);
    for (std::size_t i = 0; i < source.size(); i += 2) {
        std::uint32_t scalar = unit(i);
        if (scalar >= 0xDC00 && scalar < 0xE000) return false;
        if (scalar >= 0xD800 && scalar < 0xDC00) {
            if (i + 4 > source.size()) return false;
            const auto low = unit(i + 2);
            if (low < 0xDC00 || low >= 0xE000) return false;
            scalar = 0x10000 + ((scalar - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        AppendUtf8(out, scalar);
    }
    return true;
}
// Lowercase encoding name of an XML declaration at the very start, or empty.
std::string DeclaredEncoding(std::string_view text) {
    if (!text.starts_with("<?xml") || text.size() < 6 || std::string_view(" \t\r\n").find(text[5]) == std::string_view::npos) return {};
    const auto head = text.substr(0, std::min<std::size_t>(text.size(), 1024));
    const auto declaration = head.substr(0, head.find("?>"));
    auto at = declaration.find("encoding");
    if (at == declaration.npos) return {};
    at = declaration.find_first_of("\"'", at);
    if (at == declaration.npos) return {};
    const auto end = declaration.find(declaration[at], at + 1);
    return end == declaration.npos ? std::string() : Lowered(declaration.substr(at + 1, end - at - 1));
}
Problem CheckCharacters(std::string_view text) {
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 && c != '\t' && c != '\r' && c != '\n')
            return Fail("not_text", "The source holds NUL or control characters and is not a text playlist.");
    }
    return std::nullopt;
}
}

Problem ReadText(std::span<const std::byte> source, TextRule rule, Encoding wanted, SourceText& out) {
    std::string_view bytes(reinterpret_cast<const char*>(source.data()), source.size());
    const auto invalid = [](const char* what) { return Fail("invalid_encoding", std::string("The source is not valid ") + what + "."); };
    if (bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF")) {
        const bool big = bytes.starts_with("\xFE\xFF");
        if (wanted != Encoding::automatic) return Fail("invalid_encoding", "The source is UTF-16, not the encoding that was asked for.");
        if (!FromUtf16(bytes.substr(2), big, out.text)) return invalid("UTF-16");
        out.encoding = big ? "utf-16be" : "utf-16le";
        out.byteOrderMark = true;
        return CheckCharacters(out.text);
    }
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        bytes.remove_prefix(3);
        out.byteOrderMark = true;
        if (wanted == Encoding::windows1252) return Fail("invalid_encoding", "The source is UTF-8, not the encoding that was asked for.");
        wanted = Encoding::utf8;
    }
    // A trailing Ctrl-Z is the DOS end-of-file mark.
    if (rule != TextRule::markup && bytes.ends_with('\x1A')) bytes.remove_suffix(1);
    if (auto problem = CheckCharacters(bytes)) return problem;
    enum class Charset : std::uint32_t { utf8, windows, latin1 } charset = Charset::utf8;
    const auto declared = rule == TextRule::lines || wanted != Encoding::automatic ? std::string() : DeclaredEncoding(bytes);
    const bool valid = ValidUtf8(bytes);
    if (wanted == Encoding::windows1252) {
        charset = Charset::windows;
    } else if (wanted == Encoding::automatic && (rule == TextRule::markup || !valid)) {
        if (declared == "iso-8859-1" || declared == "latin1" || declared == "iso_8859-1") charset = Charset::latin1;
        else if (declared == "windows-1252" || declared == "cp1252") charset = Charset::windows;
        else if (declared.empty() && rule != TextRule::markup) charset = Charset::windows;
        else if (!declared.empty() && declared != "utf-8" && declared != "utf8" && declared != "us-ascii" && declared != "ascii")
            return Fail("unsupported_encoding", "The declared character encoding is not UTF-8, UTF-16, ISO-8859-1 or Windows-1252.");
    }
    if (charset == Charset::utf8) {
        if (!valid) return invalid("UTF-8");
        out.text.assign(bytes);
        out.encoding = "utf-8";
        return std::nullopt;
    }
    if (!FromSingleByte(bytes, charset == Charset::windows, out.text))
        return Fail("unsupported_encoding", "The text is neither UTF-8 nor Windows-1252.");
    out.encoding = charset == Charset::windows ? "windows-1252" : "iso-8859-1";
    return std::nullopt;
}

// ---- Durations ----
namespace {
// whole and fraction are digits; whole may be empty when the fraction is not.
Duration Canonical(std::string_view whole, std::string_view fraction) {
    Duration out;
    if ((whole.empty() && fraction.empty()) || (!whole.empty() && !Digits(whole)) || (!fraction.empty() && !Digits(fraction))) return out;
    while (whole.size() > 1 && whole.front() == '0') whole.remove_prefix(1);
    if (whole.size() > 9) return out;
    if (fraction.size() > 9) {
        fraction = fraction.substr(0, 9);
        out.shortened = true;
    }
    while (!fraction.empty() && fraction.back() == '0') fraction.remove_suffix(1);
    out.value = whole.empty() ? "0" : std::string(whole);
    if (!fraction.empty()) out.value.append(".").append(fraction);
    out.state = Duration::State::known;
    return out;
}
Duration Unknown() {
    Duration out;
    out.state = Duration::State::unknown;
    return out;
}
}
Duration Seconds(std::string_view text) {
    text = Trim(text);
    const bool negative = text.starts_with('-');
    if (negative) text.remove_prefix(1);
    const auto dot = text.find('.');
    auto out = Canonical(text.substr(0, dot), dot == text.npos ? std::string_view() : text.substr(dot + 1));
    if (negative && out.state == Duration::State::known && out.value != "0") return Unknown();
    return out;
}
Duration Clock(std::string_view text) {
    text = Trim(text);
    if (text.find(':') == text.npos) return Seconds(text);
    std::uint64_t total = 0;
    bool ignored = false;
    for (int part = 0;; ++part) {
        const auto colon = text.find(':');
        if (colon == text.npos) break;
        const auto field = text.substr(0, colon);
        if (part == 2 || !Digits(field) || field.size() > 6) return {};
        const auto number = Units(field, 1, ignored);
        if (part > 0 && number > 59) return {};
        total = (total + number) * 60;
        text.remove_prefix(colon + 1);
    }
    const auto dot = text.find('.');
    const auto whole = text.substr(0, dot);
    if (!Digits(whole) || whole.size() > 2) return {};
    const auto seconds = Units(whole, 1, ignored);
    if (seconds > 59) return {};
    return Canonical(std::to_string(total + seconds), dot == text.npos ? std::string_view() : text.substr(dot + 1));
}
Duration Milliseconds(std::string_view text) {
    text = Trim(text);
    if (text.size() > 1 && text.front() == '-' && Digits(text.substr(1))) return Unknown();
    if (!Digits(text)) return {};
    while (text.size() > 1 && text.front() == '0') text.remove_prefix(1);
    std::string padded(text.size() < 4 ? 4 - text.size() : 0, '0');
    padded += text;
    return Canonical(std::string_view(padded).substr(0, padded.size() - 3), std::string_view(padded).substr(padded.size() - 3));
}
std::uint64_t Units(std::string_view value, std::uint32_t perSecond, bool& rounded) noexcept {
    const auto dot = value.find('.');
    std::uint64_t whole = 0;
    for (const char c : value.substr(0, dot)) whole = whole * 10 + static_cast<unsigned>(c - '0');
    std::uint64_t nano = 0;
    const auto fraction = dot == value.npos ? std::string_view() : value.substr(dot + 1);
    for (std::size_t i = 0; i < 9; ++i) nano = nano * 10 + (i < fraction.size() ? static_cast<unsigned>(fraction[i] - '0') : 0u);
    const std::uint64_t step = 1'000'000'000u / perSecond;
    if (nano % step) rounded = true;
    return whole * perSecond + (nano + step / 2) / step;
}
bool CueFrames(std::string_view text, std::uint64_t& frames) noexcept {
    std::array<std::uint64_t, 3> part{};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto colon = text.find(':');
        if ((colon == text.npos) != (i == 2)) return false;
        const auto field = text.substr(0, colon);
        if (!Digits(field) || field.size() > (i == 0 ? 6u : 2u)) return false;
        for (const char c : field) part[i] = part[i] * 10 + static_cast<unsigned>(c - '0');
        if (i < 2) text.remove_prefix(colon + 1);
    }
    if (part[1] > 59 || part[2] > 74) return false;
    frames = (part[0] * 60 + part[1]) * 75 + part[2];
    return true;
}
std::string CueTime(std::uint64_t frames) {
    const auto two = [](std::uint64_t value) { return (value < 10 ? "0" : "") + std::to_string(value); };
    return two(frames / 4500) + ":" + two(frames / 75 % 60) + ":" + two(frames % 75);
}

Display SplitDisplay(std::string_view text) noexcept {
    text = Trim(text);
    const auto dash = text.find(" - ");
    if (dash == text.npos || dash == 0) return {{}, text};
    const auto artist = Trim(text.substr(0, dash)), title = Trim(text.substr(dash + 3));
    if (artist.empty() || title.empty()) return {{}, text};
    return {artist, title};
}
std::string JoinDisplay(std::string_view artist, std::string_view title) {
    std::string out(artist);
    if (!artist.empty() && !title.empty()) out += " - ";
    return out.append(title);
}

// ---- Entries and report ----
void Tally::add(std::string_view name, std::uint64_t count) {
    if (count == 0) return;
    for (auto& [key, value] : counts_)
        if (key == name) {
            value += count;
            return;
        }
    counts_.emplace_back(name, count);
}
void Tally::text(std::string_view name, std::string_view value) {
    value = Trim(value);
    if (value.empty()) return;
    if (value.size() > 256) {
        auto end = std::size_t(256);
        while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0u) == 0x80) --end;
        value = value.substr(0, end);
        add("report_texts_clipped");
    }
    for (const auto& [key, held] : texts_)
        if (key == name) {
            add("repeated_playlist_fields_dropped");
            return;
        }
    texts_.emplace_back(name, value);
}
void Tally::into(registry::Report& report) const {
    report.insert(report.end(), texts_.begin(), texts_.end());
    for (const auto& [name, count] : counts_) report.emplace_back(name, std::to_string(count));
}
Problem Collector::field(std::string& target, std::string_view value) const {
    value = Trim(value);
    if (value.size() > limits_.maximumFieldBytes) return Fail("field_limit", "A location, title or other field is longer than this conversion admits.");
    target.assign(value);
    return std::nullopt;
}
void Collector::duration(Entry& entry, const Duration& value) {
    if (value.state == Duration::State::invalid) tally.add("invalid_durations_dropped");
    if (value.state == Duration::State::unknown) tally.add("unknown_durations");
    if (value.shortened) tally.add("durations_shortened");
    entry.duration = value.value;
}
Problem Collector::charge(std::uint64_t bytes) {
    bytes_ += bytes;
    if (bytes_ > limits_.maximumModelBytes) return Fail("model_limit", "The playlist needs more memory than this conversion admits.");
    return std::nullopt;
}
Problem Collector::add(Entry&& entry) {
    if (entries.size() >= limits_.maximumEntries) return Fail("entry_limit", "The playlist holds more entries than this conversion admits.");
    using arken::document::v1::tabular::TableCell;
    const std::uint64_t columns = cue_ ? 8 : 5;
    std::uint64_t bytes = sizeof(Entry) + columns * sizeof(TableCell) + sizeof(std::vector<TableCell>);
    for (const auto* text : {&entry.location, &entry.title, &entry.artist, &entry.album, &entry.duration, &entry.track, &entry.index, &entry.file})
        bytes += text->size();
    if (auto problem = charge(bytes)) return problem;
    if (entry.location.empty()) tally.add("entries_without_location");
    entries.push_back(std::move(entry));
    return std::nullopt;
}
Decoded Collector::finish(const SourceText& source) {
    using arken::document::v1::tabular::CellKind;
    using arken::document::v1::tabular::TableCell;
    Table table;
    table.columns = cue_ ? 8 : 5;
    table.rows.reserve(entries.size() + 1);
    std::vector<TableCell> header;
    for (const char* name : {"location", "title", "artist", "album", "duration_seconds", "track", "index_time", "file"})
        if (header.size() < table.columns) header.push_back({CellKind::text, name, {}});
    table.rows.push_back(std::move(header));
    for (auto& entry : entries) {
        std::vector<TableCell> row;
        row.reserve(static_cast<std::size_t>(table.columns));
        const auto put = [&](std::string& value, CellKind kind) {
            if (row.size() < table.columns) row.push_back({value.empty() ? CellKind::empty : kind, std::move(value), {}});
        };
        put(entry.location, CellKind::text);
        put(entry.title, CellKind::text);
        put(entry.artist, CellKind::text);
        put(entry.album, CellKind::text);
        put(entry.duration, CellKind::number);
        put(entry.track, CellKind::number);
        put(entry.index, CellKind::text);
        put(entry.file, CellKind::text);
        table.rows.push_back(std::move(row));
    }
    Decoded result;
    result.report = {{"entries", std::to_string(entries.size())}, {"encoding", source.encoding},
        {"byte_order_mark", source.byteOrderMark ? "true" : "false"}};
    tally.into(result.report);
    result.model = registry::MakeModel(registry::kind::table, std::move(table));
    return result;
}
Decoded Refuse(Problem problem) {
    Decoded result;
    result.failure = std::move(problem);
    return result;
}
} // namespace arken::fmt::playlist::detail
