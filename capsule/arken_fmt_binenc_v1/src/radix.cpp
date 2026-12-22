// Base64, Base32 (RFC 4648) and hex.
#include "common.hpp"
#include <array>

namespace arken::fmt::binenc {
using namespace detail;
namespace {
constexpr std::string_view Standard64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr std::string_view Url64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr std::string_view Standard32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
constexpr std::string_view Hex32 = "0123456789ABCDEFGHIJKLMNOPQRSTUV";
constexpr std::uint8_t Invalid = 0xff;

using Table = std::array<std::uint8_t, 256>;
constexpr Table Reverse(std::string_view alphabet, bool foldCase) {
    Table table{};
    table.fill(Invalid);
    for (std::size_t i = 0; i < alphabet.size(); ++i) {
        const char c = alphabet[i];
        table[static_cast<std::uint8_t>(c)] = static_cast<std::uint8_t>(i);
        if (foldCase && c >= 'A' && c <= 'Z') table[static_cast<std::uint8_t>(c - 'A' + 'a')] = static_cast<std::uint8_t>(i);
    }
    return table;
}
constexpr Table Values64 = Reverse(Standard64, false);
constexpr Table Values32 = Reverse(Standard32, true);
constexpr Table ValuesHex32 = Reverse(Hex32, true);
constexpr Table ValuesHex = Reverse("0123456789ABCDEF", true);

std::string PaddingText(std::uint64_t padding, bool needed) {
    return padding ? "present" : needed ? "absent" : "not_needed";
}
Result InvalidOption(std::string message) { return Fail("invalid_options", std::move(message)); }
bool WrapValid(std::uint32_t wrap) { return wrap <= maximumWrap; }
constexpr std::string_view WrapMessage = "wrap must be 0 or at most 65536 characters.";
} // namespace

namespace detail {
void AppendBase64(LineWriter& writer, Bytes source, bool urlSafe, bool padding) {
    const auto alphabet = urlSafe ? Url64 : Standard64;
    for (std::size_t i = 0; i < source.size(); i += 3) {
        const std::size_t count = std::min<std::size_t>(3, source.size() - i);
        std::uint32_t group = std::uint32_t(At(source, i)) << 16;
        if (count > 1) group |= std::uint32_t(At(source, i + 1)) << 8;
        if (count > 2) group |= At(source, i + 2);
        for (std::size_t digit = 0; digit < 4; ++digit) {
            if (digit <= count) writer.put(alphabet[(group >> (18 - 6 * digit)) & 63]);
            else if (padding) writer.put('=');
        }
    }
}

void DecodeBase64Range(Result& result, Bytes source, std::size_t begin, std::size_t end, const Base64Profile& profile,
                       const Limits& limits) {
    const auto fail = [&](Result failure) { result = std::move(failure); };
    std::uint64_t digits = 0, padding = 0, whitespace = 0;
    std::uint32_t group = 0;
    std::size_t lastDigit = begin;
    bool standard = false, url = false;
    result.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>((end - begin) / 4 * 3 + 3, limits.maximumOutputBytes)));
    const auto emit = [&](std::uint32_t value) {
        if (result.bytes.size() >= limits.maximumOutputBytes) return false;
        result.bytes.push_back(static_cast<std::byte>(value & 0xff));
        return true;
    };
    for (std::size_t i = begin; i < end; ++i) {
        const auto c = At(source, i);
        if (IsSpace(c)) {
            ++whitespace;
            continue;
        }
        if (c == '=') {
            if (digits % 4 < 2 || digits % 4 + padding >= 4)
                return fail(FailAt("invalid_padding", "The Base64 text has a misplaced padding character", i));
            ++padding;
            continue;
        }
        auto value = Values64[c];
        if (c == '+' || c == '/') standard = true;
        if (profile.urlAlphabet && (c == '-' || c == '_')) {
            url = true;
            value = c == '-' ? 62 : 63;
        }
        if (value == Invalid) return fail(FailAt("invalid_character", "The Base64 text has a character outside its alphabet", i));
        if (padding) return fail(FailAt("trailing_data", "The Base64 text continues after its padding", i));
        group = (group << 6) | value;
        lastDigit = i;
        if (++digits % 4 == 0) {
            if (!emit(group >> 16) || !emit(group >> 8) || !emit(group)) return fail(OutputLimit());
            group = 0;
        }
    }
    if (!digits) return fail(EmptyPayload());
    const auto tail = digits % 4;
    if (tail == 1) return fail(FailAt("truncated", "The Base64 text ends inside a byte", end));
    if (tail) {
        if (padding ? padding != 4 - tail : profile.requirePadding)
            return fail(FailAt("truncated", "The Base64 text ends before its padding is complete", end));
        if (group & (tail == 2 ? 0xfu : 0x3u))
            return fail(FailAt("noncanonical_tail", "The last Base64 digit carries bits that belong to no byte", lastDigit));
        if (!emit(tail == 2 ? group >> 4 : group >> 10)) return fail(OutputLimit());
        if (tail == 3 && !emit(group >> 2)) return fail(OutputLimit());
    }
    Note(result.report, "alphabet", standard && url ? "mixed" : url ? "url_safe" : standard ? "standard" : "common_to_both");
    Note(result.report, "padding", PaddingText(padding, tail != 0));
    Note(result.report, "whitespace_ignored", whitespace);
}
} // namespace detail

Result EncodeBase64(Bytes source, const Base64Options& options, const Limits& limits) {
    if (source.empty()) return EmptySource();
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (!WrapValid(options.wrap)) return InvalidOption(std::string(WrapMessage));
    std::uint64_t characters = Base64Size(source.size());
    if (!options.padding && source.size() % 3) characters -= 3 - source.size() % 3;
    const auto size = characters + LineBreaks(characters, options.wrap);
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    LineWriter writer(result.bytes, options.wrap);
    AppendBase64(writer, source, options.urlSafe, options.padding);
    writer.finish();
    Note(result.report, "encoded_bytes", source.size());
    return result;
}
Result DecodeBase64(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    Result result;
    DecodeBase64Range(result, source, 0, source.size(), {}, limits);
    return result;
}

Result EncodeBase32(Bytes source, const Base32Options& options, const Limits& limits) {
    if (source.empty()) return EmptySource();
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (!WrapValid(options.wrap)) return InvalidOption(std::string(WrapMessage));
    const std::uint64_t tail = source.size() % 5, tailDigits = (tail * 8 + 4) / 5;
    const std::uint64_t characters = std::uint64_t(source.size()) / 5 * 8 + (tail ? (options.padding ? 8 : tailDigits) : 0);
    const auto size = characters + LineBreaks(characters, options.wrap);
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    LineWriter writer(result.bytes, options.wrap);
    const auto alphabet = options.hexAlphabet ? Hex32 : Standard32;
    for (std::size_t i = 0; i < source.size(); i += 5) {
        const std::size_t count = std::min<std::size_t>(5, source.size() - i);
        std::uint64_t group = 0;
        for (std::size_t j = 0; j < 5; ++j) group = (group << 8) | (j < count ? At(source, i + j) : 0u);
        const std::size_t digits = (count * 8 + 4) / 5;
        for (std::size_t digit = 0; digit < 8; ++digit) {
            if (digit < digits) writer.put(alphabet[static_cast<std::size_t>((group >> (35 - 5 * digit)) & 31)]);
            else if (options.padding) writer.put('=');
        }
    }
    writer.finish();
    Note(result.report, "encoded_bytes", source.size());
    return result;
}
Result DecodeBase32(Bytes source, bool hexAlphabet, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    const auto& values = hexAlphabet ? ValuesHex32 : Values32;
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(source.size() / 8 * 5 + 5, limits.maximumOutputBytes)));
    std::uint64_t digits = 0, padding = 0, whitespace = 0;
    std::uint32_t pending = 0, bits = 0; // fewer than 5 + 8 pending bits
    std::size_t lastDigit = 0;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const auto c = At(source, i);
        if (IsSpace(c)) {
            ++whitespace;
            continue;
        }
        if (c == '=') {
            if (digits % 8 < 2 || digits % 8 + padding >= 8)
                return FailAt("invalid_padding", "The Base32 text has a misplaced padding character", i);
            ++padding;
            continue;
        }
        const auto value = values[c];
        if (value == Invalid)
            return FailAt("invalid_character", hexAlphabet ? "The text has a character outside the Base32 extended hex alphabet"
                : "The text has a character outside the Base32 alphabet (hex_alphabet selects the other one)", i);
        if (padding) return FailAt("trailing_data", "The Base32 text continues after its padding", i);
        pending = (pending << 5) | value;
        bits += 5;
        ++digits;
        lastDigit = i;
        if (bits >= 8) {
            if (result.bytes.size() >= limits.maximumOutputBytes) return OutputLimit();
            bits -= 8;
            result.bytes.push_back(static_cast<std::byte>((pending >> bits) & 0xff));
            pending &= (1u << bits) - 1;
        }
    }
    if (!digits) return EmptyPayload();
    const auto tail = digits % 8;
    if (tail == 1 || tail == 3 || tail == 6) return FailAt("truncated", "The Base32 text ends inside a byte", source.size());
    if (padding && padding != 8 - tail) return FailAt("truncated", "The Base32 text ends before its padding is complete", source.size());
    if (pending) return FailAt("noncanonical_tail", "The last Base32 digit carries bits that belong to no byte", lastDigit);
    Note(result.report, "alphabet", hexAlphabet ? "extended_hex" : "standard");
    Note(result.report, "padding", PaddingText(padding, tail != 0));
    Note(result.report, "whitespace_ignored", whitespace);
    return result;
}

Result EncodeHex(Bytes source, const HexOptions& options, const Limits& limits) {
    if (source.empty()) return EmptySource();
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (!WrapValid(options.wrap)) return InvalidOption(std::string(WrapMessage));
    if (options.wrap % 2) return InvalidOption("wrap must be even so that no byte is split between lines.");
    const std::uint64_t characters = std::uint64_t(source.size()) * 2;
    const auto size = characters + LineBreaks(characters, options.wrap);
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    LineWriter writer(result.bytes, options.wrap);
    const std::string_view digits = options.uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    for (const auto byte : source) {
        const auto value = std::to_integer<std::uint8_t>(byte);
        writer.put(digits[value >> 4]);
        writer.put(digits[value & 15]);
    }
    writer.finish();
    Note(result.report, "encoded_bytes", source.size());
    return result;
}

namespace {
// xxd ("00000010: 6162 ...  ab") and openssl ("0010 - 61 62 ...   ab") dumps put an address
// before and text after the bytes, both of which can look like digits.
bool AddressedDump(Bytes source, std::size_t at) {
    std::size_t digits = 0;
    while (digits < 9 && at + digits < source.size() && ValuesHex[At(source, at + digits)] != Invalid) ++digits;
    const auto rest = View(source, at + digits, std::min(source.size(), at + digits + 3));
    return (digits == 8 && rest.starts_with(": ")) || (digits == 4 && rest.starts_with(" - "));
}
// Dumps whose addresses only show by their values, looked for once where the text begins: an
// all-zero address with a colon and a blank ("0x0000:  4500 ...", tcpdump), or a zero address
// whose next line starts with the number of bytes on the first one (od -Ax, Wireshark).
struct Address {
    std::size_t digits = 0, end = 0; // end: after the digits and a colon
    std::uint64_t value = 0;
    bool colon = false;
};
Address ReadAddress(Bytes source, std::size_t at, std::size_t end) {
    Address address;
    if (end - at >= 2 && At(source, at) == '0' && (At(source, at + 1) | 0x20) == 'x') at += 2;
    for (; at < end && address.digits < 17 && ValuesHex[At(source, at)] != Invalid; ++at, ++address.digits)
        address.value = address.value << 4 | ValuesHex[At(source, at)];
    address.colon = at < end && At(source, at) == ':';
    address.end = at + address.colon;
    if (address.digits < 4 || address.digits > 16 || (address.end < end && !IsSpace(At(source, address.end)))) return {};
    return address;
}
bool CountedDump(Bytes source, std::size_t at) {
    const auto line = ReadLine(source, at);
    const auto first = ReadAddress(source, at, line.end);
    if (!first.digits || first.value) return false;
    std::uint64_t digits = 0;
    for (auto i = first.end; i < line.end; ++i) digits += ValuesHex[At(source, i)] != Invalid;
    if (!digits) return false;
    if (first.colon) return true;
    auto next = line.next;
    while (next < source.size() && IsSpace(At(source, next))) ++next;
    const auto second = ReadAddress(source, next, ReadLine(source, next).end);
    return second.digits == first.digits && second.value == digits / 2;
}
} // namespace
Result DecodeHex(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(source.size() / 2, limits.maximumOutputBytes)));
    std::uint64_t whitespace = 0, separators = 0, prefixes = 0;
    bool tokenStart = true, lineStart = true, separatorPending = false;
    std::size_t lastSeparator = 0;
    std::size_t i = 0;
    while (i < source.size()) {
        const auto c = At(source, i);
        if (IsSpace(c)) {
            ++whitespace;
            tokenStart = true;
            if (c == '\n' || c == '\r') lineStart = true;
            ++i;
            continue;
        }
        if (c == ':' || c == '-') {
            if (c == ':' && result.bytes.empty() && i + 1 < source.size() && ValuesHex[At(source, i + 1)] != Invalid)
                return FailAt("unsupported_variant", "Intel HEX records are not plain hex: a record begins", i);
            if (result.bytes.empty() || separatorPending)
                return FailAt("invalid_character", "The hex text has a separator that does not follow a byte", i);
            ++separators;
            separatorPending = true;
            lastSeparator = i;
            tokenStart = true;
            ++i;
            continue;
        }
        if (lineStart && (AddressedDump(source, i) || (result.bytes.empty() && CountedDump(source, i))))
            return FailAt("unsupported_variant", "Hex dumps with addresses are not plain hex: an address begins", i);
        lineStart = false;
        if (tokenStart && c == '0' && i + 1 < source.size() && (At(source, i + 1) == 'x' || At(source, i + 1) == 'X')) {
            ++prefixes;
            i += 2;
            if (i >= source.size()) return FailAt("truncated", "The hex text ends after a 0x prefix", i);
        }
        tokenStart = false;
        const auto high = ValuesHex[At(source, i)];
        if (high == Invalid) return FailAt("invalid_character", "The hex text has a character that is not a hex digit", i);
        if (i + 1 >= source.size()) return FailAt("truncated", "The hex text ends inside a byte", i + 1);
        const auto low = ValuesHex[At(source, i + 1)];
        if (low == Invalid) {
            const auto next = At(source, i + 1);
            if (IsSpace(next) || next == ':' || next == '-')
                return FailAt("odd_digits", "The hex text has a group with an odd number of digits, ending", i + 1);
            return FailAt("invalid_character", "The hex text has a character that is not a hex digit", i + 1);
        }
        if (result.bytes.size() >= limits.maximumOutputBytes) return OutputLimit();
        result.bytes.push_back(static_cast<std::byte>(high << 4 | low));
        separatorPending = false;
        i += 2;
    }
    if (result.bytes.empty()) return EmptyPayload();
    if (separatorPending) return FailAt("truncated", "The hex text ends with a separator", lastSeparator);
    Note(result.report, "whitespace_ignored", whitespace);
    Note(result.report, "separators_ignored", separators);
    Note(result.report, "prefixes_ignored", prefixes);
    return result;
}
} // namespace arken::fmt::binenc
