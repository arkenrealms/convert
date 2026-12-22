# Real-file validation: audio codecs

Measured 2026-12-22 on branch `fmt/mediacorpus` by driving the `Decode*` functions over 304
files with default limits, before and after the fixes below. Downloaded files are not in the
repository; every fix has a synthetic regression fixture in `tests/`.

Sources: 205 files generated with FFmpeg 6.1 (rates 8 to 384 kHz, 8 to 32 bits, 1 to 8 channels,
tags, piped output, stream copies, chained streams), quodlibet/mutagen `48b3463d` `tests/data` and
taglib/taglib `02cc1ee2` `tests/data`. The last two are tag-library fixtures: many are cut to a few
KiB in the middle of a frame on purpose, so they show tag handling more than audio coverage.

## Acceptance

| Format | FFmpeg files | before / after | mutagen | before / after | TagLib | before / after |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| WAV | 55 | 36 / 37 | 3 | 3 / 3 | 12 | 4 / 4 |
| FLAC | 30 | 28 / 28 | 9 | 2 / 2 | 10 | 6 / 6 |
| AIFF | 32 | 17 / 17 | 6 | 6 / 6 | 7 | 0 / 2 |
| MP3 | 34 | 32 / 32 | 21 | 10 / 12 | 22 | 3 / 3 |
| Vorbis | 24 | 23 / 23 | 3 | 3 / 3 | 4 | 3 / 3 |
| Opus | 30 | 28 / 28 | 1 | 1 / 1 | 1 | 1 / 1 |

Of the 304 files 211 decode (206 before).

## Samples against FFmpeg

- Lossless: all 105 decoded WAV, FLAC and AIFF files are identical to FFmpeg's PCM.
- Lossy, compared with FFmpeg's `libopus`, `libvorbis` and `mp3float` decoders: the largest
  difference is 1.5 LSB of 16 bits for MP3, 1 for Opus and 2 for Vorbis. The lowest SNR of
  a file with signal is 75.9 dB for MP3, 68.8 dB for Vorbis and 109.2 dB for Opus.
- Vorbis with 3 to 8 channels was compared with FFmpeg's native decoder, because the `libvorbis`
  wrapper does not reorder channels: 89.2 to 91.5 dB in WAVE order.
- FFmpeg's native Opus and Vorbis decoders differ from the reference libraries on a few files
  (down to 6.6 dB); this codec agrees with the reference libraries there.
- Length equals FFmpeg's except where a stream copy starts late (FFmpeg keeps the timestamp
  gap as extra output, 2 files), Vorbis streams that FFmpeg cuts 128 samples short (5), one
  MP3 with an APE tag whose end padding FFmpeg does not trim, and one single-frame MP3 that
  FFmpeg does not open.

## Fixes

1. MP3: Lyrics3 v1 and v2 and footed ID3v2.4 tags at the end, in any order with ID3v1 and APEv2,
   are skipped and counted. A Fraunhofer VBRI first frame is a header, not a frame of
   silence. Checked with real tags and with `vbri.mp3` cut at its last whole frame: same length as
   FFmpeg, 1.5 LSB.
2. WAV written to a pipe (RIFF and data sizes `0xFFFFFFFF`) is read to the end and flagged
   `DecodeReport::undeclaredLength`. WAV and AIFF accept a missing final pad byte, or one outside
   the RIFF/FORM size.

They are fixes 9 and 10 of the assignment; 1 to 8 are in
`arken_image_codecs_v1/CORPUS_REPORT.md`.

## Files still rejected (93)

- Outside the documented profile (45): float samples; A-law, mu-law and ADPCM; RF64 and Wave64; Ogg
  FLAC; MP2; chained Ogg; Opus mapping family 255.
- Damaged or cut (43): mostly MP3 and FLAC fixtures cut inside a frame, MP3 that starts with
  junk, FLAC whose stream MD5 does not match (a stream copy or a cut file), and fuzzing files.
- Valid or usable but rejected (5): `a_pipe.aiff` (defect 2), `m_concat.mp3` (two MP3 files joined),
  `duplicate_id3v2.aiff` and `empty.aiff` (COMM and SSND disagree by a few bytes) and
  `zero-size-chunk.wav` (RIFF size 8).

## Robustness

See the image report: no crash, hang or sanitizer report in first-party audio code over the
corpus and 1,500 seeded audio mutations. The codec libraries themselves were not
instrumented in that run. Up to 25 files per format converted through the real server matched the
direct result.

## Remaining defects, ranked

1. Float WAV and AIFF are rejected by design. This is the most common valid variant refused.
2. AIFF written to a pipe (FORM, COMM and SSND sizes 0) is rejected.
3. MP3 with junk before the first frame, between frames, or a final partial frame is rejected;
   players resynchronise. Common in old collections.
4. RF64 and Wave64, chained Ogg and Ogg FLAC, A-law and mu-law.
5. The server does not report `undeclaredLength`; a piped WAV cut at a frame boundary
   cannot be told from a complete one.
6. FLAC stream copies whose STREAMINFO MD5 is stale are rejected (`checksum_mismatch`).
