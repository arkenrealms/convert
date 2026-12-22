#pragma once
/* A private build of the vendored minimp3 with Layers I and II enabled. The recipe defines
   MINIMP3_ONLY_MP3 for arken_audio_codecs_v1; that build and this one live in the same
   program, so the external names are renamed here and every helper is static. */
#undef MINIMP3_ONLY_MP3
#define mp3dec_init arken_fmt_avcontainers_mp3dec_init
#define mp3dec_decode_frame arken_fmt_avcontainers_mp3dec_decode_frame
