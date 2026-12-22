# arken_fmt_matroska_v1

Matroska and WebM audio, read only. Registers `mkv` (`video/x-matroska`), `webm` (`video/webm`)
and `mka` (`audio/x-matroska`), all decoding one audio track to the `audio` model. The EBML
parser and demuxer are first-party.

## Profile

- Container: DocType `matroska` or `webm` (any of the three format ids accepts either), one
  segment. Known and unknown sizes for Segment, Cluster, Cues, Tags, SeekHead and Chapters;
  every size width; Void and CRC-32 skipped (CRC-32 is not verified); unknown elements skipped
  and counted; Tracks after the clusters. Nesting depth is fixed by the code, there is no
  recursion driven by the file. Filler bytes between the header elements of an unsized (live)
  segment are skipped and counted; any other structural damage is `invalid_element`.
- Blocks: SimpleBlock and BlockGroup; no, Xiph, EBML and fixed lacing.
- Content encodings: zlib (Adler-32 checked) and header stripping, on frames and CodecPrivate.
- Codecs:

| codec id | decoder | output |
| --- | --- | --- |
| `A_OPUS` | libopus 1.5.2, mapping families 0 and 1, output gain applied | 48 kHz, 16-bit |
| `A_VORBIS` | libvorbis 1.3.7 | 16-bit |
| `A_FLAC` | libFLAC 1.5.0, frame CRC and MD5 checked | source depth, exact |
| `A_MPEG/L3`, `A_MPEG/L2` | minimp3 (either id may hold either layer) | 16-bit |
| `A_PCM/INT/LIT`, `A_PCM/INT/BIG` | first-party, 8/16/24/32-bit | exact |
| `A_MS/ACM` | WAVEFORMATEX tag: PCM, extensible PCM, MP3, MP2 | as above |

- 3 to 8 channels of Opus and Vorbis are reordered to WAVE order with the standard mask, as in
  `arken_audio_codecs_v1`. FLAC keeps its `WAVEFORMATEXTENSIBLE_CHANNEL_MASK`.
- Option `track` (1..256, default 1): position among the audio tracks in file order.

## Trimming

CodecDelay (for Opus: the OpusHead pre-skip, which wins as in FFmpeg; a disagreement is
reported) is removed at the start, and DiscardPadding at the end of its block (negative: the
start). Timestamp gaps over 50 ms are counted, never filled with silence.

Vorbis uses the first half-window for decoder priming. When the muxer records that
priming in CodecDelay, only the remainder needs trimming from returned PCM.

Frame counts equal FFmpeg's, with two deliberate differences:

- FFmpeg 6.1 trims CodecDelay only for Opus. This capsule trims it for every codec, as RFC 9559
  defines it. FFmpeg output is longer by exactly that delay (1105 frames for its own MP3 files,
  481 for MP2); after trimming, its MP3 files return exactly the source length.
- When the first packet carries DiscardPadding (very short Opus files) FFmpeg forgets the
  pre-skip; this capsule applies both.

A Xing/Info frame that mkvmerge leaves in the stream is an ordinary frame: silence, as in
FFmpeg, and reported.

## Reported, not carried

The segment title and the name of the selected track, other audio, video, subtitle and other tracks and their blocks, attachments, chapters, tags,
unknown elements, further segments, trailing and filler bytes, codec comments and FLAC metadata
blocks, trimmed frames, MPEG frames silenced because their bit reservoir is missing, empty Opus
frames concealed by libopus, and a FLAC length that differs from STREAMINFO (a cut or joined
track; its MD5 cannot apply then, the frame CRCs still do).

## Rejected

`unsupported_codec` names the codec id: AAC, AC-3, E-AC-3, DTS, TrueHD, ALAC, WavPack, MPEG
Layer I, free-format MPEG and everything else. Also: float PCM (`unsupported_float`), Opus mapping
families 2, 3 and 255, PCM depths other than 8/16/24/32, fractional PCM rates, more than 8
channels, encrypted tracks (even when some frames are clear), bzip2, LZO or nested zlib
compression, a format change inside the track, damaged codec data, and any truncation: a file
whose declared content is cut is `truncated` even where a player would play the part that is
left. An unsized live file cut exactly between two blocks cannot be told from a complete one.

## Limits

Source 1 GiB at most (registry: its own budget), 64 Mi samples, 1,000,000 codec frames, 16 MiB
per frame, 256 MiB after content decoding, 256 tracks, 1,000,000 clusters, 1 MiB CodecPrivate, 8 channels, 768 kHz.
Vorbis setup headers are pre-parsed: codebooks above 2^16 entries each, or 2^20 entries or
2^22 values in total, are refused before libvorbis allocates them (its codebook sort takes 12
bytes of stack per entry, so a million-entry book would overflow an 8 MiB stack).

## Third-party code

Existing recipes only: `opus-1.5.2-v1`, `libogg-1.3.6-v1`, `libvorbis-1.3.7-v1`, `flac-1.5.0-v1`
(BSD-3-Clause), `minimp3-ea99364-v1` (CC0; instantiated privately with Layer II enabled and
renamed functions), `stb-image-2.30-v1` (public domain or MIT; zlib inflater only).

## Evidence

- `tests/matroska_tests.cpp`: synthetic files for every structure, lacing mode, PCM layout,
  encoding, trim rule, rejection and limit boundary; every prefix of a file; the registry route
  of each sample.
- `tests/interop_tests.cpp`: about 65 files written by FFmpeg 6.1 and, when installed, mkvmerge
  82 (Xiph and EBML lacing, zlib), decoded by FFmpeg too. Lossless codecs are exact; lossy ones
  reach 83 dB SNR or more (floors 45 to 60 dB). Frame counts, rates and channels are compared with
  FFmpeg and ffprobe. The fixtures then go through about 30,000 cuts and seeded mutations.
  Without ffmpeg on the host this executable only prints a notice.
- Real files (`tests/corpus_compare.py`, not part of the suite): 574 files from the Matroska test
  suite, Chromium, Firefox and web-platform-tests; many repeat between the three browsers.
  226 decoded, 221 of them equal to one of FFmpeg's decoders in length and signal. The other
  five: four 10 ms Opus files where FFmpeg mis-trims the only packet (see Trimming), and
  `test3.mkv`, whose first MP3 frame lacks its bit reservoir (silence here, concealment there).
  348 rejected: 268 have no audio track, 23 are encrypted, 29 are truncated (FFmpeg plays the rest
  of 12), 13 use AAC or AC-3, 3 use Opus mapping family 2, and 12 are damaged, empty or of a
  future EBML version (FFmpeg decodes 2 of those). No crash.
  The corpus led to two changes: filler in live headers (`test4.mkv`) and unsized Cues.
- AddressSanitizer and UBSan: no finding in first-party code. Two signed-arithmetic reports lie
  inside pinned libraries: libvorbis `sharedbook.c:425` (a shift, on every stream) and libFLAC
  `lpc.c:999` (overflow on damaged frames, accidental damage is stopped by
  checking each frame's CRC first; a crafted frame with a valid CRC can still reach the wrapping
  addition, whose out-of-range results are rejected).

## Known gaps

1. No AAC, AC-3, E-AC-3 or DTS, the usual audio of films in MKV.
2. No Matroska or WebM output; video, subtitles and attachments are not extracted.
3. Truncated downloads and recordings are rejected, not salvaged.
4. Only one track of the first segment; gaps in the timeline are not filled.
