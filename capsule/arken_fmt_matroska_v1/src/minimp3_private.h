#pragma once
/* Private instantiation of the vendored minimp3: its two public functions get names of
   their own, so this copy (Layers I-III) never collides with the Layer III-only copy of
   arken_audio_codecs_v1 or of any other capsule in the same executable. */
#undef MINIMP3_ONLY_MP3
#define mp3dec_init arken_fmt_matroska_mp3dec_init
#define mp3dec_decode_frame arken_fmt_matroska_mp3dec_decode_frame
#include <minimp3.h>
