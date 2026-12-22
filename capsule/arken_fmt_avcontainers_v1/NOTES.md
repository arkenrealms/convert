# arken_fmt_avcontainers_v1

Audio extraction from legacy video containers to the `audio` model. Formats (family `video`,
read only): `avi` (avi), `flv` (flv), `mpegts` (ts, m2ts, mts), `mpegps` (mpg, mpeg, vob).
Video is never decoded: every other stream is named in the report (`ignored_video`,
`ignored_audio`, `ignored_stream`, `video_streams_ignored`).

## Profile

| container | read |
| --- | --- |
| AVI | RIFF `AVI ` plus OpenDML `AVIX` segments, `rec ` groups, missing chunk padding, legacy `idx1`; PCM 8/16/24/32 (tag 1 and extensible, valid bits and mask kept), MPEG audio (0x50, 0x55, CBR and VBR), IMA (0x11) and Microsoft (0x02) ADPCM 4-bit, A-law, mu-law |
| FLV | version 1; sound formats 0 and 3 (PCM), 1 (Flash ADPCM 2-5 bit), 2 and 14 (MP3), 7 (A-law), 8 (mu-law) |
| MPEG-TS | 188, 192 and 204-byte packets, PAT/PMT with CRC anywhere in the file, PES reassembly with continuity checks and repeated packets; stream types 0x03/0x04 (MPEG audio), 0x80 with HDMV registration or 192-byte packets (Blu-ray LPCM 16/20/24-bit, all layouts, WAVE order and mask), 0x06 without descriptors when its PES stream id is 0xC0-0xDF |
| MPEG-PS | MPEG-1 and MPEG-2 packs; stream ids 0xC0-0xDF (MPEG audio), private substreams 0xA0-0xAF (DVD LPCM 16/20/24-bit) |

MPEG audio is MPEG-1/2 Layers I-III and MPEG-2.5 Layer III, output at 16 bits. ADPCM and G.711
are 16-bit. A leading Xing/Info/VBRI frame and ID3 tags are skipped and counted.

The AVI scan is always done; the index is accepted only if each of its entries for the track
names a real chunk of the same id and size in file order. A valid index bridges damage
(`avi_index=repaired`). A scan that finds chunks the index misses wins (`incomplete`), and damage it
met is then reported as damage.

## Options

- `track` (1..99, default 1): audio track, counted in declaration order (PS: first appearance).
- `tolerate_damage` (default false): by default a truncated or damaged container is a typed
  failure. `true` decodes what is readable and counts `damaged_places`, `continuity_breaks`,
  `skipped_container_bytes`, `skipped_audio_bytes`, `silenced_frames`. Captures of broadcast
  streams usually stop inside a PES packet, so they need it.

A partial MPEG frame at the start or end of an otherwise intact track is not damage; it is
dropped and counted (`leading_partial_bytes`, `trailing_partial_bytes`). A stream cut exactly
between TS packets or FLV tags with no unfinished PES or tag cannot be told from a shorter file.

## Rejections

`unsupported_codec` (names the tag, sound format, stream type or substream): AC-3, E-AC-3, DTS,
TrueHD, AAC, WMA, float PCM, Nellymoser, Speex, enhanced FLV audio, DV type 1, anything unknown.
`unsupported_variant`: free-format MPEG audio, audio parameters that change inside a track, CDXA
wrapped streams, reserved LPCM fields, FLV versions other than 1. `encrypted`: scrambled or
encrypted audio. Also `wrong_magic`, `truncated`, `corrupt_stream`, `invalid_header`,
`no_audio_stream`, `no_audio_data`, `no_program_map`, `track_not_found`, `invalid_options`.

## Limits

Source 256 MiB, 64 Mi samples, 1,000,000 audio pieces, 8 channels, 768 kHz, 256 streams (AVI 100),
1 MiB per search for the next valid structure. The registry supplies source, model and item
limits. Sizes are checked against the file before use and the output size before allocation.

## Known gaps

- Time stamps are not applied: gaps, start offsets and audio/video delays are not reproduced
  (`audio_start_delay_ignored` reports a declared AVI delay).
- MP3 encoder delay is not trimmed (`encoder_delay_trimmed=false`).
- The IMA ADPCM expansion is the reference shift-and-add form; FFmpeg multiplies instead, so the
  two drift apart inside a block (38-64 dB, more on noisy audio). MPEG CRC mismatches are counted, not rejected (Layer III only).
- DVD LPCM with more than two channels carries no channel mask; it and 20-bit LPCM are covered
  only by hand-built files or not by the oracle.

## Third-party code

minimp3 (CC0-1.0, recipe `minimp3-ea99364-v1`), compiled privately in `src/minimp3.c` with Layers
I and II enabled and its two external names renamed, beside the copy in `arken_audio_codecs_v1`.

## Evidence

- `avcontainers_tests`: hand-built files with exact values, all rejections, truncation at every
  prefix, 30,000 seeded mutations (strict and tolerant), limit boundaries, registry route.
- `oracle_tests`: 55 files muxed by FFmpeg 6.1 at test time (43 decoded, 12 rejected with the codec named,
  each decoded file also cut 39 ways and mutated 24 times). PCM, G.711, Microsoft and Flash ADPCM,
  DVD and Blu-ray LPCM (mono to 7.1) are bit-exact against FFmpeg; MPEG audio has equal length
  and 84-92 dB SNR; sample rate and channels match ffprobe. Skipped when FFmpeg is absent.
- Both pass under AddressSanitizer and UndefinedBehaviorSanitizer.
- Corpus: 137 real files from public repositories (tsduck-test, opencv_extra,
  metadata-extractor-images, xuggle-xuggler, exiftool, tika, DVD-Archaeology and others). 20 decode by
  default (4 AVI, 6 FLV, 8 PS, 2 TS), all with the same length as FFmpeg; 3 are bit-exact and the
  others agree to rounding. 28 with `tolerate_damage`, the additional 8 being cut broadcast captures,
  sample-aligned with FFmpeg away from the cuts. The rest are typed failures: 29 unsupported
  codecs, 39 without audio, 34 test streams without usable program tables, 1 scrambled, others cut
  or empty. No crash. Real AVI with MP3 or ADPCM was not found; FFmpeg fixtures cover those.
