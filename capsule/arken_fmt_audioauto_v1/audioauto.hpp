#pragma once
#include "arken_format_contract_v1/registry.hpp"

// Fallback encoders for audio whose form a lossy codec cannot take: resample (for AMR also
// downmix and requantise) with arken_fmt_audiofx_v1, then encode with the codec's owner.
// The registry tries encoders in registration order, so these run only after the format's own
// encoder has refused; when that encoder could take the audio they fail at once and its error
// is the one reported. NOTES.md documents when each one applies.
namespace arken::fmt::audioauto {
inline constexpr std::string_view revision = "arken-fmt-audioauto-v1-r1";
}

// Registers second encoders for opus, mp3, vorbis and amr. This capsule registers no format.
void arken_fmt_audioauto_register(arken::file_conversion::v1::registry::Registry&);
