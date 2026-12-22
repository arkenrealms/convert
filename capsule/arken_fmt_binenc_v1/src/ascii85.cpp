// Ascii85 as Adobe defines it: "<~" ... "~>", 'z' for four zero bytes.
#include "common.hpp"
#include <array>

namespace arken::fmt::binenc {
using namespace detail;
namespace {
std::array<char, 5> Group(std::uint32_t value) {
    std::array<char, 5> out{};
    for (std::size_t i = 5; i-- > 0; value /= 85) out[i] = static_cast<char>('!' + value % 85);
    return out;
}
} // namespace

Result EncodeAscii85(Bytes source, const Ascii85Options& options, const Limits& limits) {
    if (source.empty()) return EmptySource();
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (options.wrap > maximumWrap) return Fail("invalid_options", "wrap must be 0 or at most 65536 characters.");
    if (!options.raw && options.wrap == 1) return Fail("invalid_options", "Framed Ascii85 needs a wrap of 0 or at least 2 characters.");
    const auto word = [&](std::size_t i) {
        std::uint32_t value = 0;
        for (std::size_t j = 0; j < 4; ++j) value = (value << 8) | (i + j < source.size() ? At(source, i + j) : 0u);
        return value;
    };
    std::uint64_t zeroGroups = 0;
    for (std::size_t i = 0; source.size() - i >= 4; i += 4) zeroGroups += word(i) == 0;
    const std::uint64_t tail = source.size() % 4;
    const std::uint64_t characters = std::uint64_t(source.size()) / 4 * 5 - zeroGroups * 4 + (tail ? tail + 1 : 0) + (options.raw ? 0 : 2);
    std::uint64_t size = characters + LineBreaks(characters, options.wrap);
    if (!options.raw) size += 2 + (options.wrap && (characters - 1) % options.wrap + 3 > options.wrap ? 1 : 0);
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    LineWriter writer(result.bytes, options.wrap);
    if (!options.raw) {
        writer.put('<');
        writer.put('~');
    }
    for (std::size_t i = 0; i < source.size(); i += 4) {
        const std::size_t count = std::min<std::size_t>(4, source.size() - i);
        const auto value = word(i);
        if (count == 4 && value == 0) {
            writer.put('z');
            continue;
        }
        const auto digits = Group(value);
        for (std::size_t j = 0; j <= count; ++j) writer.put(digits[j]);
    }
    if (!options.raw) {
        if (options.wrap && writer.column() + 2 > options.wrap) writer.newline(); // never split "~>"
        writer.put('~');
        writer.put('>');
    }
    writer.finish();
    Note(result.report, "encoded_bytes", source.size());
    Note(result.report, "zero_groups", zeroGroups);
    return result;
}

Result DecodeAscii85(Bytes source, bool raw, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    std::size_t i = 0;
    std::uint64_t whitespace = 0, zeroGroups = 0;
    while (i < source.size() && IsSpace(At(source, i))) {
        ++i;
        ++whitespace;
    }
    if (i == source.size()) return EmptyPayload();
    bool opened = false, closed = false;
    if (!raw && source.size() - i >= 2 && At(source, i) == '<' && At(source, i + 1) == '~') {
        opened = true;
        i += 2;
    }
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(source.size() / 5 * 4 + 4, limits.maximumOutputBytes)));
    const auto emit = [&](std::uint32_t value, std::size_t count) {
        if (limits.maximumOutputBytes - result.bytes.size() < count) return false;
        for (std::size_t j = 0; j < count; ++j) result.bytes.push_back(static_cast<std::byte>((value >> (24 - 8 * j)) & 0xff));
        return true;
    };
    std::uint64_t group = 0; // at most 85^5 - 1
    std::size_t digits = 0, groupStart = i;
    for (; i < source.size(); ++i) {
        const auto c = At(source, i);
        if (IsSpace(c)) {
            ++whitespace;
            continue;
        }
        if (c == '~' && !raw) {
            if (i + 1 >= source.size()) return FailAt("truncated", "The Ascii85 text ends inside its ~> terminator", i + 1);
            if (At(source, i + 1) != '>') return FailAt("invalid_character", "The Ascii85 ~ is not followed by >", i + 1);
            closed = true;
            i += 2;
            break;
        }
        if (c == 'z') {
            if (digits) return FailAt("invalid_character", "The Ascii85 z shortcut appears inside a group", i);
            if (!emit(0, 4)) return OutputLimit();
            ++zeroGroups;
            continue;
        }
        if (c < '!' || c > 'u') return FailAt("invalid_character", "The Ascii85 text has a character outside its alphabet", i);
        if (!digits) groupStart = i;
        group = group * 85 + static_cast<std::uint64_t>(c - '!');
        if (++digits == 5) {
            if (group > 0xffffffffull) return FailAt("group_overflow", "An Ascii85 group is larger than four bytes, beginning", groupStart);
            if (!emit(static_cast<std::uint32_t>(group), 4)) return OutputLimit();
            group = 0;
            digits = 0;
        }
    }
    if (!raw && !closed)
        return FailAt("truncated", opened ? "The Ascii85 text ends without its ~> terminator"
            : "The Ascii85 text has no ~> terminator (raw reads the unframed form) and ends", source.size());
    for (; i < source.size(); ++i) {
        if (!IsSpace(At(source, i))) return FailAt("trailing_data", "Something other than whitespace follows the Ascii85 terminator", i);
        ++whitespace;
    }
    if (digits == 1) return FailAt("truncated", "The Ascii85 text ends with a single leftover digit", groupStart);
    if (digits) {
        for (std::size_t j = digits; j < 5; ++j) group = group * 85 + 84;
        if (group > 0xffffffffull) return FailAt("group_overflow", "An Ascii85 group is larger than four bytes, beginning", groupStart);
        const auto value = static_cast<std::uint32_t>(group) & (0xffffffffu << (8 * (5 - digits)));
        if (!emit(value, digits - 1)) return OutputLimit();
        // Several digit strings decode to the same tail; the encoder's is the canonical one.
        std::uint64_t canonical = value;
        for (std::size_t j = digits; j < 5; ++j) { canonical /= 85; group /= 85; }
        Note(result.report, "canonical_tail", canonical == group ? "true" : "false");
    }
    if (result.bytes.empty()) return EmptyPayload();
    Note(result.report, "framing", raw ? "none" : opened ? "adobe" : "terminator_only");
    Note(result.report, "zero_groups", zeroGroups);
    Note(result.report, "whitespace_ignored", whitespace);
    return result;
}

bool SniffAscii85(Bytes source) noexcept {
    std::size_t i = 0;
    while (i < source.size() && IsSpace(At(source, i))) ++i;
    if (source.size() - i < 5 || At(source, i) != '<' || At(source, i + 1) != '~') return false;
    for (i += 2; i < source.size(); ++i) {
        const auto c = At(source, i);
        if (c == '~') return i + 1 < source.size() && At(source, i + 1) == '>';
        if (!IsSpace(c) && c != 'z' && (c < '!' || c > 'u')) return false;
    }
    return false;
}
} // namespace arken::fmt::binenc
