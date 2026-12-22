#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Text encodings: detection, decoding to UTF-8 and encoding from UTF-8. Mapping tables are
// those of CPython's codecs. Memory-only, bounded, deterministic, no global mutable state.
namespace arken::fmt::textenc {
inline constexpr std::string_view revision = "arken-fmt-textenc-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Encoding : std::uint8_t {
    utf_8, utf_16le, utf_16be, utf_32le, utf_32be, us_ascii,
    iso_8859_1, iso_8859_2, iso_8859_3, iso_8859_4, iso_8859_5, iso_8859_6, iso_8859_7, iso_8859_8,
    iso_8859_9, iso_8859_10, iso_8859_11, iso_8859_13, iso_8859_14, iso_8859_15, iso_8859_16,
    windows_1250, windows_1251, windows_1252, windows_1253, windows_1254, windows_1255, windows_1256,
    windows_1257, windows_1258, koi8_r, koi8_u, mac_roman, ibm437, ibm850, ibm852, ibm866, windows_874,
    mac_cyrillic,
    // Never chosen by Detect, except ibm855; available by name.
    ibm720, ibm737, ibm775, ibm855, ibm856, ibm857, ibm858, ibm860, ibm861, ibm862, ibm863, ibm864,
    ibm865, ibm869, ibm1125, mac_croatian, mac_greek, mac_iceland, mac_latin2, mac_romanian, mac_turkish,
    koi8_t, kz_1048, ptcp154, tis_620, hp_roman8,
    ibm037, ibm273, ibm424, ibm500, ibm875, ibm1026, ibm1140, // EBCDIC
    // Multi-byte.
    shift_jis, windows_31j, euc_jp, iso_2022_jp, gb2312, gbk, gb18030, big5, windows_950, euc_kr, windows_949
};
inline constexpr std::size_t encodingCount = static_cast<std::size_t>(Encoding::windows_949) + 1;

enum class Error : std::uint32_t {
    none, source_limit, output_limit, empty_source,
    invalid_sequence,      // the source is not valid in the stated encoding (offset: byte)
    unmappable_character,  // the target encoding cannot represent a character (offset: character)
    invalid_utf8,          // Encode was given text that is not UTF-8 (offset: byte)
    bom_mismatch,          // the byte order mark contradicts the stated encoding
    bom_unsupported,       // a byte order mark was requested for an encoding without one
    ambiguous_encoding,    // detection cannot tell the candidates apart
    unrecognized_encoding, // detection found no plausible candidate
    unsupported_encoding,  // a recognised encoding outside the profile (ISO-2022-KR, -CN, -JP-2, -JP-3)
    binary_data            // not text
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 192ull * 1024 * 1024;
};

[[nodiscard]] std::string_view Name(Encoding) noexcept; // lowercase IANA or WHATWG style name
// Canonical names and common aliases; case, '-', '_', '.', ':' and spaces are ignored.
[[nodiscard]] bool FindEncoding(std::string_view name, Encoding& out);
// The byte order mark of an encoding; empty when it has none.
[[nodiscard]] std::string_view ByteOrderMark(Encoding) noexcept;

struct Candidate {
    Encoding encoding = Encoding::utf_8;
    std::uint32_t cost = 0; // bits above the best candidate
};
struct Detection {
    Error error = Error::none;
    Encoding encoding = Encoding::utf_8;
    std::uint32_t confidence = 0;       // 0..100; 100 only for a byte order mark or pure ASCII
    std::uint32_t bomBytes = 0;         // length of the byte order mark found
    std::string_view method;            // "bom", "ascii", "utf8", "utf16", "utf32", "escape", "statistics"
    std::string_view language;          // best matching language model, for "statistics"
    std::vector<Encoding> equivalent;   // other candidates that decode this file to the same text
    std::vector<Candidate> alternatives; // the closest candidates that decode to different text, best first
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Detection Detect(Bytes, const Limits& = {});

struct DecodeOptions {
    bool lossy = false;    // replace invalid sequences by U+FFFD and count them
    bool stripBom = true;  // remove a leading byte order mark of the encoding
};
struct DecodeResult {
    Error error = Error::none;
    std::uint64_t offset = 0;
    std::string text; // UTF-8
    std::uint64_t characters = 0;
    std::uint64_t replaced = 0;
    std::uint32_t bomBytes = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(Bytes, Encoding, const DecodeOptions& = {}, const Limits& = {});

enum class Newline : std::uint8_t { keep, lf, crlf };
struct EncodeOptions {
    bool lossy = false; // replace unmappable characters by '?' (U+FFFD in Unicode encodings) and count them
    bool bom = false;   // Unicode encodings and GB18030 only
    Newline newline = Newline::keep; // lf and crlf rewrite CRLF, CR and LF
};
struct EncodeResult {
    Error error = Error::none;
    std::uint64_t offset = 0;
    char32_t character = 0; // the unmappable character
    std::vector<std::byte> bytes;
    std::uint64_t characters = 0;
    std::uint64_t replaced = 0;
    std::uint64_t bestFit = 0;    // written as a code that reads back as a look-alike (yen sign in Shift_JIS)
    std::uint64_t decomposed = 0; // Vietnamese letters written as base letter and tone mark (windows-1258)
    std::uint64_t newlinesChanged = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] EncodeResult Encode(std::string_view utf8, Encoding, const EncodeOptions& = {}, const Limits& = {});

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::textenc

// Registers the txt -> txt conversion. The txt format itself is registered by the converter.
void arken_fmt_textenc_register(arken::file_conversion::v1::registry::Registry&);
