# arken_fmt_pcm_v1

PCM container coverage over the canonical integer audio model (`audio`). First-party code only.

| registry format | extensions | read | write |
| --- | --- | --- | --- |
| `w64` (new) | w64 | yes | integer LPCM |
| `rf64` (new; RF64 and BW64) | rf64 | yes | integer LPCM (always RF64 + ds64) |
| `caf` (new) | caf | yes | integer LPCM, little-endian |
| `raw` (new) | raw, pcm | yes, options required | integer LPCM |
| `wav` (extra decoder) | | variants the built-in decoder rejects | |
| `aiff` (extra decoder) | | variants the built-in decoder rejects | |

## Read profile

- WAVE family (WAV, RIFX, RF64/BW64, Wave64), 1 to 8 channels, 1 to 768000 Hz:
  integer PCM 1..32-bit; IEEE float 32/64 (tag 3 or extensible, including the ambisonic GUIDs);
  mu-law and A-law (tags 7, 6 or extensible); Microsoft ADPCM (tag 2, 1-2 channels, the seven
  standard coefficient pairs plus any appended ones); IMA ADPCM (tag 0x11, 4-bit, 1-8 channels).
- `wav` takes the non-integer variants, all of RIFX, RF64/BW64 content under a `.wav` name, and
  any sample type whose header still holds the writer's unknown-size placeholder (FFmpeg and SoX
  pipes). Finalised integer RIFF/WAVE returns `handled_by_builtin` at once.
- `aiff` takes AIFF-C fl32, fl64, ulaw, alaw (either letter case), ima4, in16, in24, in32, 42ni,
  23ni, and integer AIFF/AIFF-C whose 80-bit rate is not a whole number (rounded, reported as
  `sample_rate_rounded`). Other integer AIFF returns `handled_by_builtin`.
- `caf`: version 1, `desc` first; lpcm integer 1..32-bit and float 32/64 in either byte order,
  ulaw, alaw, ima4; data size -1. `chan` becomes a WAVE mask when it states the file order in WAVE
  order (bitmap, descriptions, or the common predefined tags), otherwise
  `channel_layout_dropped`.
- `raw`: `sample_rate`, `channels`, `bit_depth` (8|16|24|32), `endian`, `signed` are required.
  Optional `encoding` = float32|float64|mulaw|alaw replaces `bit_depth`/`signed` (and `endian`
  for the 8-bit codes). Never sniffed. Writer options are `output_endian` (little) and
  `output_signed` (true), named apart so raw to raw can change the layout.

## Policies (all reported)

- Float: `float_bit_depth` 16|24|32, default 24. value * 2^(bits-1), nearest (ties to even),
  saturated; +1.0 and -1.0 are full scale and do not count as clipped; values beyond are
  `clipped_samples`; NaN becomes 0 (`nan_samples`). `float_source=true` always.
- G.711 and ADPCM decode to 16-bit with `source_encoding` and `lossy_source=true`.
- ADPCM length: `fact` (WAVE) or `pakt` (CAF) trims padding inside the final block only
  (`padding_frames_trimmed`); any other value is `declared_frames_ignored`. FFmpeg does not trim.
  A short final block is decoded (`partial_final_block`). ima4 AIFF-C may count packets, sample
  frames, or (libsndfile, stereo) packets / channels.
- Integer samples are left-justified in their container. Nonzero bits below the declared
  significant bits keep the whole container (`declared_significant_bits_ignored`): no bit is lost.
- FFmpeg's Wave64 and RF64 writers count alignment bytes in the data size; zero bytes proven not
  to be audio are dropped (`alignment_bytes_dropped`).
- `chunks_dropped`, `trailing_bytes_dropped`, `container_size_corrected` (outer size smaller than a
  complete data chunk), `unknown_length_header`, `unused_sound_bytes_dropped`,
  `priming_frames_kept`.
- Writers keep 4..32-bit depth exactly; w64/rf64 use the extensible header when a mask or a
  partial-byte depth needs it. CAF and raw have no way to state partial-byte depths: samples are
  stored left-justified in whole bytes (`stored_bits_per_sample` / `raw_bit_depth`).

## Rejections

`unsupported_codec` (named: MP3, GSM, AAC, ALAC, MACE, ... ; ADPCM in RIFX or extensible),
`unsupported_bit_depth` (integers above 32-bit, 16/24-bit float, 2/3/5-bit IMA),
`unsupported_variant`, `channel_limit`, `sample_rate_limit`, `sample_limit`, `source_limit`,
`output_limit`, `metadata_limit` (4096 chunks), `truncated`, `unfinalized_header` (outer size, data
size or AIFF frame count still 0 with audio after it),
`partial_frame`, `invalid_header`, `invalid_layout`, `corrupt_stream`, `wrong_magic`,
`missing_options`, `invalid_options`, `invalid_audio`.
A file with an unknown-size header has no declared length, so a cut on a frame boundary cannot be
detected there; `unknown_length_header` says so.

## Evidence

- `pcm_tests`: exact values, embedded FFmpeg ADPCM vectors, every rejection, truncation at every
  prefix, 54,000 seeded mutations, limits at their boundaries, registry routes for each Sample.
  `raw` has no Sample because it cannot be read without options.
- `ffmpeg_oracle` (CTest, when python3 and ffmpeg are present; FFmpeg 6.1.1): FFmpeg writes
  every codec/container pair at 1, 2 and 6 channels and our samples must equal FFmpeg's exactly,
  apart from the trimmed padding above; float at 16/24/32 bits against the policy in Python and
  against FFmpeg at 16 and 32; piped headers; our w64/rf64/caf/raw output read back by FFmpeg.
- Corpus (never committed): 605 WAV/AIFF/CAF files from about 20 public repositories (rochars/wavefile,
  jstrait/wavefile, scipy, python-soundfile, go-audio, libbw64, ebu_adm_renderer, taglib, mutagen,
  CPython, flac, marsyas, AudioKit, AudioFile, Signal-iOS, WordPress-iOS and others).
  - 396 finalised integer files fail fast with `handled_by_builtin`.
  - 126 of the files decoded here equal FFmpeg sample for sample; 2 more equal it up to the
    `fact` length (float compared at 32 bits); 7 valid files hold zero frames.
  - 9 differ from FFmpeg or have no FFmpeg result: 6 RIFX integer files (FFmpeg 6.1 plays 16 and
    24-bit RIFX with swapped bytes; for one 8 kHz file the big-endian reading was confirmed as the
    smooth waveform), 2 RIFX files it refuses, and 1 float64 file differing only in 3 NaN/overflow
    samples, where the policy above applies.
  - The other 65 are typed rejections: deliberate defects of the fixture suites, codecs rejected by name (MP3 in WAV,
    AAC in CAF, a proprietary AIFF-C type), depths above 32-bit and more than 8 channels.
  - The corpus led to `container_size_corrected` (two encoder outputs with a short RIFF size);
    the FFmpeg oracle led to `alignment_bytes_dropped`.
  - Real CAF files: 3 LPCM decoded exactly. No Wave64 file was found, so it rests on the oracle.
- The unit suite is clean under AddressSanitizer and UndefinedBehaviorSanitizer (GCC 13).

## Known gaps

1. More than 8 channels (ADM/BW64 beds, ambisonics): the canonical model's ceiling is 8.
2. Float keeps no float path: the model is integer, so float in to float out is not possible.
3. ALAC, AAC and other compressed payloads in CAF; MP3 or GSM in WAV; MACE in AIFF-C.
4. Finalised integer WAV/AIFF that the built-in decoder refuses (trailing bytes, nonzero padding).
5. ADPCM in RIFX or extensible; IMA at 2, 3 or 5 bits; 64-bit integers; 16/24-bit float.
6. ADM (`axml`, `chna`), markers, loops and text chunks are counted, not carried.
