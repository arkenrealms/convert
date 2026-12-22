// uuencode: "begin MODE NAME", length-prefixed lines, "end"; and the "begin-base64" form.
#include "common.hpp"

namespace arken::fmt::binenc {
using namespace detail;
namespace {
struct Header {
    bool base64 = false;
    std::string_view mode, name;
};
// "begin 644 name" or "begin-base64 644 name", mode of 3 to 6 octal digits, a nonempty name.
std::optional<Header> ParseHeader(std::string_view line) {
    Header header;
    if (line.starts_with("begin ")) line.remove_prefix(5);
    else if (line.starts_with("begin-base64 ")) {
        header.base64 = true;
        line.remove_prefix(12);
    } else return std::nullopt;
    const auto skip = [&] {
        while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    };
    skip();
    std::size_t digits = 0;
    while (digits < line.size() && line[digits] >= '0' && line[digits] <= '7') ++digits;
    if (digits < 3 || digits > 6 || digits == line.size() || line[digits] != ' ') return std::nullopt;
    header.mode = line.substr(0, digits);
    line.remove_prefix(digits);
    skip();
    header.name = TrimRight(line);
    if (header.name.empty()) return std::nullopt;
    return header;
}
constexpr bool IsDigit(std::uint8_t c) { return c >= ' ' && c <= '`'; }
constexpr std::uint32_t Value(std::uint8_t c) { return (c - 0x20u) & 63u; }
constexpr std::size_t Needed(std::size_t bytes) { return (bytes * 8 + 5) / 6; }

bool ModeValid(std::string_view mode) {
    return (mode.size() == 3 || mode.size() == 4) && std::all_of(mode.begin(), mode.end(), [](char c) { return c >= '0' && c <= '7'; });
}
bool NameValid(std::string_view name) {
    if (name.empty() || name.size() > 255 || name.front() == ' ' || name.back() == ' ') return false;
    return std::none_of(name.begin(), name.end(), [](char c) { const auto u = static_cast<std::uint8_t>(c); return u < 0x20 || u == 0x7f; });
}
} // namespace

Result EncodeUue(Bytes source, const UueOptions& options, const Limits& limits) {
    if (source.empty()) return EmptySource();
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (!ModeValid(options.mode)) return Fail("invalid_options", "mode must be three or four octal digits.");
    if (!NameValid(options.name))
        return Fail("invalid_options", "name must be 1 to 255 bytes without control characters or outer spaces.");
    const std::string header = "begin " + options.mode + ' ' + options.name + '\n';
    constexpr std::string_view footer = "`\nend\n";
    const std::uint64_t full = source.size() / 45, tail = source.size() % 45;
    const std::uint64_t size = header.size() + footer.size() + full * 62 + (tail ? 2 + (tail + 2) / 3 * 4 : 0);
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    const auto put = [&](char c) { result.bytes.push_back(static_cast<std::byte>(c)); };
    const auto digit = [&](std::uint32_t value) { put(value & 63 ? static_cast<char>(' ' + (value & 63)) : '`'); };
    for (const char c : header) put(c);
    for (std::size_t line = 0; line < source.size(); line += 45) {
        const std::size_t count = std::min<std::size_t>(45, source.size() - line);
        digit(static_cast<std::uint32_t>(count));
        for (std::size_t i = 0; i < count; i += 3) {
            const auto byte = [&](std::size_t j) { return i + j < count ? std::uint32_t(At(source, line + i + j)) : 0u; };
            const std::uint32_t group = byte(0) << 16 | byte(1) << 8 | byte(2);
            for (int shift = 18; shift >= 0; shift -= 6) digit(group >> shift);
        }
        put('\n');
    }
    for (const char c : footer) put(c);
    Note(result.report, "encoded_bytes", source.size());
    return result;
}

Result DecodeUue(Bytes source, bool restoreStrippedSpaces, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    std::optional<Header> header;
    std::size_t at = 0, begin = 0;
    while (at < source.size() && !header) {
        const auto line = ReadLine(source, at);
        header = ParseHeader(View(source, line.begin, line.end));
        begin = line.begin;
        at = line.next;
    }
    if (!header) return Fail("no_uue_block", "The file has no uuencode begin line (begin MODE NAME).");
    Result result;
    std::uint64_t restored = 0, residue = 0, lines = 0;
    if (header->base64) {
        const auto body = at;
        std::size_t end = at;
        bool closed = false;
        while (at < source.size() && !closed) {
            const auto line = ReadLine(source, at);
            closed = TrimRight(View(source, line.begin, line.end)) == "====";
            end = line.begin;
            at = line.next;
        }
        if (!closed) return FailAt("truncated", "The begin-base64 file has no ==== line before the end", source.size());
        DecodeBase64Range(result, source, body, end, {false, true}, limits);
        if (!result) return result;
        result.report.clear();
    } else {
        result.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>((source.size() - at) / 4 * 3 + 3, limits.maximumOutputBytes)));
        bool finished = false;
        while (!finished) {
            if (at >= source.size()) return FailAt("truncated", "The uuencoded file has no end line before the end", source.size());
            const auto line = ReadLine(source, at);
            const auto size = line.end - line.begin;
            if (TrimRight(View(source, line.begin, line.end)) == "end") { // no zero-length line before it
                at = line.next;
                break;
            }
            if (size && !IsDigit(At(source, line.begin)))
                return FailAt("invalid_character", "The uuencoded line has an invalid length character", line.begin);
            const std::size_t count = size ? Value(At(source, line.begin)) : 0;
            const std::size_t digits = (count + 2) / 3 * 4;
            const auto available = size ? size - 1 : 0;
            for (std::size_t i = 0; i < std::min(available, digits); ++i)
                if (!IsDigit(At(source, line.begin + 1 + i)))
                    return FailAt("invalid_character", "The uuencoded line has a character outside its alphabet", line.begin + 1 + i);
            for (std::size_t i = digits; i < available; ++i)
                if (const auto c = At(source, line.begin + 1 + i); c != ' ' && c != '`')
                    return FailAt("trailing_data", "The uuencoded line is longer than its length character says, from", line.begin + 1 + i);
            if (available < Needed(count)) {
                if (!restoreStrippedSpaces)
                    return FailAt("truncated_line", "The uuencoded line is shorter than its length character says "
                        "(restore_stripped_spaces reads files that lost trailing spaces), ending", line.end);
                ++restored;
            }
            at = line.next;
            if (!count) {
                const auto last = ReadLine(source, at);
                if (at >= source.size()) return FailAt("truncated", "The uuencoded file has no end line before the end", source.size());
                if (TrimRight(View(source, last.begin, last.end)) != "end")
                    return FailAt("missing_end_line", "The zero-length uuencoded line is not followed by an end line", last.begin);
                at = last.next;
                finished = true;
                continue;
            }
            if (limits.maximumOutputBytes - result.bytes.size() < count) return OutputLimit();
            ++lines;
            const auto value = [&](std::size_t i) { return i < available ? Value(At(source, line.begin + 1 + i)) : 0u; };
            bool nonzero = false;
            for (std::size_t i = 0, group = 0; i < count; i += 3, group += 4) {
                const std::uint32_t bits = value(group) << 18 | value(group + 1) << 12 | value(group + 2) << 6 | value(group + 3);
                for (std::size_t j = 0; j < 3; ++j) {
                    const auto byte = (bits >> (16 - 8 * j)) & 0xff;
                    if (i + j < count) result.bytes.push_back(static_cast<std::byte>(byte));
                    else nonzero = nonzero || byte;
                }
            }
            residue += nonzero;
        }
        if (result.bytes.empty()) return Fail("empty_payload", "The uuencoded file is empty.");
    }
    std::uint64_t further = 0;
    const auto trailing = at;
    while (at < source.size()) {
        const auto line = ReadLine(source, at);
        further += ParseHeader(View(source, line.begin, line.end)).has_value();
        at = line.next;
    }
    Note(result.report, "encoding", header->base64 ? "base64" : "uuencode");
    Note(result.report, "mode", std::string(header->mode));
    const bool plain = header->name.size() <= 255
        && std::all_of(header->name.begin(), header->name.end(), [](char c) { return c >= ' ' && c <= '~'; });
    Note(result.report, plain ? "name" : "name_omitted", plain ? std::string(header->name) : "true");
    if (!header->base64) {
        Note(result.report, "lines", lines);
        Note(result.report, "lines_with_nonzero_padding", residue);
        Note(result.report, "lines_restored", restored);
    }
    Note(result.report, "leading_text_bytes_dropped", begin);
    Note(result.report, "trailing_bytes_dropped", source.size() - trailing);
    Note(result.report, "further_files_dropped", further);
    if (begin || trailing != source.size() || restored) Note(result.report, "lossy_output", "true");
    return result;
}

bool SniffUue(Bytes source) noexcept {
    // The begin line is within the first 512 bytes or it is not a begin line worth trusting.
    const auto line = ReadLine(source.first(std::min<std::size_t>(source.size(), 512)), 0);
    if (line.next >= source.size() || !(line.next > line.end)) return false;
    const auto header = ParseHeader(View(source, line.begin, line.end));
    if (!header) return false;
    if (header->base64) return true;
    const auto first = ReadLine(source.first(std::min<std::size_t>(source.size(), line.next + 128)), line.next);
    const auto text = View(source, first.begin, first.end);
    if (text.empty() || !IsDigit(static_cast<std::uint8_t>(text.front()))) return false;
    return text.size() - 1 >= Needed(Value(static_cast<std::uint8_t>(text.front())))
        && std::all_of(text.begin(), text.end(), [](char c) { return IsDigit(static_cast<std::uint8_t>(c)); });
}
} // namespace arken::fmt::binenc
