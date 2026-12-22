# arken_fmt_au_v1

Reference format capsule (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`).

Sun/NeXT audio (`.au`, `.snd`), media type `audio/basic`, model kind `audio`.

- Read: linear PCM encodings 2 (8-bit), 3 (16-bit), 4 (24-bit), 5 (32-bit); any sample rate;
  up to 8 channels; data size `0xffffffff` (unknown) reads to the end of the file. The header
  annotation is skipped and its size reported.
- Write: 24-byte header, big-endian samples at the source bit depth (8/16/24/32). Channel
  masks are not carried (reported).
- Rejected: mu-law (1), A-law (27), IEEE float (6, 7) and every other encoding
  (`unsupported_encoding`); zero channels; inconsistent sizes; truncation.
- No third-party code.
