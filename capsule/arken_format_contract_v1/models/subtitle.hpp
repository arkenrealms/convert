#pragma once
#include <cstdint>
#include <string>
#include <vector>

// "subtitle" model: timed text cues shared by subtitle and caption formats
// (SRT, WebVTT, ASS/SSA, SBV, TTML, LRC, MicroDVD, ...).
namespace arken::file_conversion::v1::models {
struct SubtitleCue {
    std::int64_t startMilliseconds = 0;
    std::int64_t endMilliseconds = 0;   // > start; readers of formats without end times derive it and report that
    // UTF-8, LF line breaks. Only <b>, <i> and <u> inline tags (properly nested) may appear;
    // '<' and '&' in literal text are written as &lt; and &amp;. Positioning, colours, fonts,
    // karaoke timing and drawing commands are dropped and counted in the report.
    std::string text;
    std::string speaker;                // optional (ASS Name, WebVTT <v>, TTML agent); empty when absent
};
struct SubtitleTrack {
    std::vector<SubtitleCue> cues;      // sorted by start time, stable
    std::string language;               // BCP 47 when the source declares one, else empty
};
} // namespace arken::file_conversion::v1::models
