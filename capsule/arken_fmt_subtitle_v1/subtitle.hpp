#pragma once
#include "arken_format_contract_v1/models/subtitle.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Subtitle and lyrics formats over the timed cue model: SubRip, WebVTT, ASS/SSA, YouTube SBV,
// TTML, LRC and MicroDVD (with SubViewer 1/2 and MPL2 as input variants). Memory-only, bounded.
// NOTES.md states the profile of every format.
namespace arken::fmt::subtitle {
inline constexpr std::string_view revision = "arken-fmt-subtitle-v1-r1";
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;

enum class Format : std::uint32_t { srt, vtt, ass, sbv, ttml, lrc, microdvd };

// Tighter than the registry's: one cue's source text, and any time (99999 hours).
inline constexpr std::size_t maximumCueBytes = 1024 * 1024;
inline constexpr std::int64_t maximumMilliseconds = 99'999ll * 3'600'000;
// Shown for a cue whose format gives no end and that no later cue follows.
inline constexpr std::int64_t derivedMilliseconds = 5'000;

struct ReadOptions {
    // auto: byte order mark, UTF-16 pattern, XML declaration, else UTF-8 (invalid UTF-8 is rejected).
    // windows-1250 .. windows-1258 and iso-8859-1 (read as windows-1252) are explicit choices.
    std::string encoding = "auto";
    std::string fps; // MicroDVD only; empty: the file's own rate, else 23.976
};
struct WriteOptions {
    std::string fps; // MicroDVD only; empty: 23.976
};
struct ReadResult {
    std::optional<registry::Failure> failure;
    models::SubtitleTrack track;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};

// At least one cue or a typed failure. Cues come back sorted with end > start.
[[nodiscard]] ReadResult Read(Format, registry::Bytes, const ReadOptions& = {}, const registry::Limits& = {}) noexcept;
// Rejects a track that breaks the model's rules ("invalid_model").
[[nodiscard]] registry::Encoded Write(Format, const models::SubtitleTrack&, const WriteOptions& = {},
                                      const registry::Limits& = {}) noexcept;
// Moves every cue. A cue that would end at or before zero is dropped, one that would start
// before zero starts at zero; both are counted.
[[nodiscard]] ReadResult Shift(const models::SubtitleTrack&, std::int64_t milliseconds) noexcept;
} // namespace arken::fmt::subtitle

// Registers ass, sbv, ttml, lrc and microdvd, the cue-level srt and vtt steps, the shift_ms
// filter and samples with the converter's registry.
void arken_fmt_subtitle_register(arken::file_conversion::v1::registry::Registry&);
