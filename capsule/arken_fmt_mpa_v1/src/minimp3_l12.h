#pragma once
// Private names for this capsule's own minimp3 instance. arken_audio_codecs_v1 compiles the
// same header for Layer III only; without the renames the two would collide at link time.
// Layer I and II are compiled in here, so the recipe's MINIMP3_ONLY_MP3 is withdrawn.
#undef MINIMP3_ONLY_MP3
#define mp3dec_init arken_fmt_mpa_mp3dec_init
#define mp3dec_decode_frame arken_fmt_mpa_mp3dec_decode_frame
#include <minimp3.h>
