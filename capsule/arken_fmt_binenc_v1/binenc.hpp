#pragma once
#include "arken_format_contract_v1/registry.hpp"

// Binary-to-text encodings: Base64 and Base32 (RFC 4648), hex, Adobe Ascii85, uuencode and
// PEM (RFC 7468, with RFC 1421 headers recognised). Memory-only and bounded: every function
// takes complete bytes and returns a complete result or a typed failure, in linear time and
// without recursion. Decoders are strict and name the zero-based offset of the first bad byte.
namespace arken::fmt::binenc {
inline constexpr std::string_view revision = "arken-fmt-binenc-v1-r1";
using Bytes = std::span<const std::byte>;
using Report = arken::file_conversion::v1::registry::Report;

inline constexpr std::uint32_t maximumWrap = 65536;     // widest output line
inline constexpr std::uint32_t maximumPemBlocks = 4096; // blocks listed from one PEM file
inline constexpr std::uint32_t maximumPemLabel = 128;   // characters of a PEM label
inline constexpr std::uint32_t maximumPemHeaders = 256; // header lines before one PEM body
inline constexpr std::uint32_t maximumBerDepth = 64;    // nested indefinite-length BER values

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
};
struct Failure {
    std::string code;                    // stable snake_case identifier
    std::string message;                 // one sentence, offset included when there is one
    std::optional<std::uint64_t> offset; // zero-based offset of the offending source byte
};
struct Result {
    std::optional<Failure> failure;
    std::vector<std::byte> bytes; // never empty on success
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};

// wrap: characters per line, 0 for a single line. Wrapped text ends with a newline, a single
// line does not.
struct Base64Options { bool urlSafe = false; bool padding = true; std::uint32_t wrap = 76; };
struct HexOptions { bool uppercase = false; std::uint32_t wrap = 64; }; // wrap must be even
struct Base32Options { bool hexAlphabet = false; bool padding = true; std::uint32_t wrap = 76; };
struct Ascii85Options { bool raw = false; std::uint32_t wrap = 76; }; // framed output needs wrap 0 or >= 2
struct UueOptions { std::string mode = "644"; std::string name = "data.bin"; };

[[nodiscard]] Result EncodeBase64(Bytes, const Base64Options& = {}, const Limits& = {});
[[nodiscard]] Result DecodeBase64(Bytes, const Limits& = {});
[[nodiscard]] Result EncodeHex(Bytes, const HexOptions& = {}, const Limits& = {});
[[nodiscard]] Result DecodeHex(Bytes, const Limits& = {});
[[nodiscard]] Result EncodeBase32(Bytes, const Base32Options& = {}, const Limits& = {});
[[nodiscard]] Result DecodeBase32(Bytes, bool hexAlphabet = false, const Limits& = {});
[[nodiscard]] Result EncodeAscii85(Bytes, const Ascii85Options& = {}, const Limits& = {});
// raw: the source has neither "<~" nor "~>"; otherwise "~>" is required and "<~" optional (PDF).
[[nodiscard]] Result DecodeAscii85(Bytes, bool raw = false, const Limits& = {});
[[nodiscard]] Result EncodeUue(Bytes, const UueOptions& = {}, const Limits& = {});
// restoreStrippedSpaces: lines shorter than their length character says are completed with
// spaces (zero bits), for files whose trailing spaces were stripped in transit.
[[nodiscard]] Result DecodeUue(Bytes, bool restoreStrippedSpaces = false, const Limits& = {});
// The payload of block `index`; requireDer also checks that it is complete BER/DER values.
[[nodiscard]] Result DecodePem(Bytes, std::uint32_t index = 0, bool requireDer = true, const Limits& = {});
[[nodiscard]] Result EncodePem(Bytes der, std::string_view label = "CERTIFICATE", const Limits& = {});

// Content signatures: cheap, linear, and only for text or structure nothing else has.
[[nodiscard]] bool SniffAscii85(Bytes) noexcept;
[[nodiscard]] bool SniffUue(Bytes) noexcept;
[[nodiscard]] bool SniffPem(Bytes) noexcept;
[[nodiscard]] bool SniffDer(Bytes) noexcept;
} // namespace arken::fmt::binenc

// Registers bin, base64, hex, base32, ascii85, uue, pem and der with the converter's registry.
void arken_fmt_binenc_register(arken::file_conversion::v1::registry::Registry&);
