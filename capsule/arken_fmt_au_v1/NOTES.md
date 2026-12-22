# arken_fmt_au_v1

Reference format capsule (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`).

Sun/NeXT audio (`.au`, `.snd`), media type `audio/basic`, model kind `audio`.

- Read: linear PCM encodings 2 (8-bit), 3 (16-bit), 4 (24-bit), 5 (32-bit); G.711 mu-law (1)
  and A-law (27) expanded to 16-bit; IEEE float (6) and double (7); any sample rate; up to 8
  channels; data size `0xffffffff` (unknown) reads to the end of the file. The header annotation
  is skipped and its size reported. Bytes after the declared data are counted
  (`trailing_bytes_dropped`); a zero data size with audio after it is `unfinalized_header`.
- Float policy (shared with `arken_fmt_pcm_v1/samples.hpp`, header-only): option
  `float_bit_depth` 16|24|32, default 24; +-1.0 is full scale, nearest rounding, values beyond
  are clipped and counted (`clipped_samples`), NaN becomes 0 (`nan_samples`), and
  `float_source=true` is always reported.
- Write: 24-byte header, big-endian samples at the source bit depth (8/16/24/32). Channel
  masks are not carried (reported).
- Rejected: G.721/G.722/G.723 ADPCM (23-26), fixed point and DSP encodings and everything else
  (`unsupported_encoding`); zero channels; inconsistent sizes; truncation. The byte-swapped DEC
  variant (`dns.`) is not read.
- Oracle: FFmpeg 6.1.1 writes all eight encodings at 1, 2 and 6 channels; samples equal FFmpeg's
  exactly (float at 16 and 32 bits). Three real files (CPython, marsyas) also match.
- No third-party code.
