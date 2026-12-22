#pragma once
#include "arken_format_contract_v1/models/subtitle.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Broadcast and web caption formats over the subtitle model:
//   Scenarist SCC (CEA-608 line 21 captions)   read and write
//   SAMI                                        read and write
//   EBU STL (Tech 3264)                         read
//   YouTube json3                               read and write
//   YouTube timedtext XML (srv1, srv2, srv3)    read
//   SubViewer 2.0                               read and write
// Memory-only and bounded; see NOTES.md for the profile of each format.
namespace arken::fmt::subtitle2 {
inline constexpr std::string_view revision = "arken-fmt-subtitle2-v1-r1";
using Bytes = std::span<const std::byte>;
using Track = arken::file_conversion::v1::models::SubtitleTrack;
using Report = arken::file_conversion::v1::registry::Report;

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_variant, unsupported_encoding, invalid_encoding,
    invalid_syntax, invalid_timecode, invalid_options, nesting_limit, cue_limit, text_limit, language_not_found,
    no_cues, invalid_model, unsupported_character, too_many_rows, output_limit
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // cue records plus text
    std::uint64_t maximumCues = 1'000'000;
    std::uint32_t maximumCueCharacters = 65'536;
};
enum class TextEncoding { automatic, utf8, windows1252 };
struct DecodeOptions {
    std::int64_t shiftMilliseconds = 0;  // added to every time; cues that end at or before zero are dropped and counted
    std::uint32_t channel = 1;           // SCC: caption channel 1 or 2 of the field
    std::string language;                // SAMI: class name or language tag; empty selects the first class with text
    TextEncoding encoding = TextEncoding::automatic; // SAMI, SubViewer
    bool allowTruncated = false;         // SAMI: accept a file without </BODY> and </SAMI>
    bool relativeToProgrammeStart = true; // EBU STL: subtract the GSI "time code: start of programme"
};
struct EncodeOptions {
    bool lossy = false;                  // SCC: replace characters outside the CEA-608 sets
    bool dropFrame = true;               // SCC: drop-frame (;) or non-drop (:) time codes
};
struct DecodeResult {
    Error error = Error::none;
    std::uint64_t line = 0;              // 1-based source line of a text-format error, 0 when not applicable
    Track track;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::uint64_t cue = 0;               // 1-based cue of an error, 0 when not applicable
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] DecodeResult DecodeScc(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeSami(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeEbuStl(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeYouTubeJson(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeYouTubeXml(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeSubViewer(Bytes, const DecodeOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] EncodeResult EncodeScc(const Track&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeSami(const Track&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeYouTubeJson(const Track&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeSubViewer(const Track&, const EncodeOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] bool SniffScc(Bytes) noexcept;
[[nodiscard]] bool SniffSami(Bytes) noexcept;
[[nodiscard]] bool SniffEbuStl(Bytes) noexcept;
[[nodiscard]] bool SniffYouTubeJson(Bytes) noexcept;
[[nodiscard]] bool SniffYouTubeXml(Bytes) noexcept;
[[nodiscard]] bool SniffSubViewer(Bytes) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::subtitle2

// Registers scc, sami, ebustl, ytjson, ytxml and subviewer with the converter's registry.
void arken_fmt_subtitle2_register(arken::file_conversion::v1::registry::Registry&);
