# arken_fmt_mp4_v1

ISO base media file format (ISO/IEC 14496-12) and QuickTime container: a demuxer that codec
capsules link (`mp4.hpp`, namespace `arken::fmt::mp4`), an M4A muxer, and a decoder for
uncompressed audio tracks. No third-party code.

Registered formats: `m4a` (m4a, m4b), `mp4` (mp4, m4v), `mov` (mov, qt), `threegp` (3gp, 3g2).
All four use one decoder to model `audio`; no encoder is registered here (the AAC and ALAC
capsules register theirs through `MuxM4a`).

## Demuxer

- Boxes: 32-bit, 64-bit and to-end-of-file sizes, `uuid`, `wide`, files without `ftyp`
  (classic QuickTime), a 32-bit zero terminator after the last box. A second `moov` is ignored.
- Tracks: handler, enabled flag, media timescale, duration, ISO language, sample entries.
- Sound descriptions version 0, 1 and 2, ISO AudioSampleEntryV1 (`stsd` version 1, `srat`),
  `wave` atoms (children flattened), `esds` (short and long sizes, optional fields, or a bare
  DecoderConfigDescriptor), `alac`, `dOps`, `dfLa`, `chan`, `chnl`, `pcmC`, `enda`, `sinf`.
  Every child box is available raw in `SampleEntry::boxes`; `codecConfig` is the normalized
  codec configuration.
- Sample tables: `stts`, `ctts` (signed), `stsc`, `stsz`, `stz2` (4/8/16), `stco`, `co64`, `stss`.
  Classic QuickTime sound tables that count audio frames are normalized: PCM frame sizes come from
  the sound description, constant-bit-rate packets (`samplesPerPacket`, `ima4`) become one sample each.
- Fragments: `mvex`/`trex`, `moof`/`traf`/`tfhd`/`tfdt`/`trun` with all base-offset rules.
- Edit lists version 0 and 1, `iTunSMPB`. `AudioTrimming` combines them into start and length.
- `Track::runs` stores consecutive equal samples as one record, so an hour of PCM is a few records.
- A damaged sample table fails only its own track (`Track::tableError`); damaged metadata never
  fails the movie. Damaged structure, and a top-level box past the end of the file, fail the parse.

Codec capsules that register decoders for these ids should also declare the `audio_track` option
(1-based among audio tracks), because the registry rejects options a route does not declare.

## Audio decoding

- `sowt`, `twos` (8/16/24/32), `raw ` and `NONE` (8 unsigned, 16), `in24`, `in32` with `enda`,
  `42ni`, `23ni`, `lpcm` version 2 (4..32 significant bits, signed or unsigned, either byte order,
  packed or aligned high/low), `ipcm` with `pcmC`; `ulaw` and `alaw` expanded to 16 bits.
- Edit lists are applied, including several edits. Empty edits are a start delay; they are
  reported (`start_delay_frames_not_inserted`), not written as silence.
- `chan` layouts (bitmap, descriptions, 26 common tags) and `chnl` explicit speaker positions
  become a WAVE mask, with channels reordered to WAVE order when needed. Other declared layouts keep
  source order and are reported (`channel_layout_ignored`); numbered ISO layouts (`definedLayout`) are
  among them because writers disagree about their channel order.
- FFmpeg 6.1 writes 24-bit `ipcm` with a `pcmC` that says 32 bits. When the table has one frame per
  sample, the stored size wins (`declared_sample_size_corrected`).
- Holes between fragments (`tfdt` jumps) are not filled with silence; they are reported
  (`timeline_gap_frames_not_inserted`), as are fragments of unknown tracks (`orphan_fragments_ignored`).
- Option `audio_track` (default 1).
- Report: brand, codec, counts of tracks, ignored video, audio and other tracks, dropped tags, trims.

## Rejections

`unsupported_codec` (names the fourcc), `unsupported_float` (fl32, fl64, fpcm, float lpcm),
`unsupported_pcm` (planar, odd widths), `encrypted`, `external_data`, `multiple_descriptions`,
`unsupported_edit_list` (rate other than 1, repeats beyond the limit), `unsupported_compressed_movie`
(`cmov`), `no_movie` (a media segment without its initialization segment), `no_audio_track`,
`no_samples`, `truncated`, `wrong_magic`, `invalid_box`, `invalid_sample_table`, and the limits.

A fragmented file cut exactly between two fragments is a valid shorter file and cannot be detected.

## Limits

Tree levels are separate functions, so nesting never recurses with the input. Defaults: 256 MiB
source, 1,000,000 boxes, 256 tracks, 2,000,000 sample runs over all tracks, 2^32 samples per track, 1 MiB
copied configuration, 64 descriptions, 4096 edits, 8 PCM channels, 768 kHz, 64 Mi PCM samples.
Every sample range is checked against the file size before it is recorded.

## Muxer

`MuxM4a`: `ftyp` M4A, `moov`, `mdat`; half-second chunks, 32-bit offsets (output below 4 GiB), version 1
time boxes when needed, movie timescale equal to the media timescale so the edit list is exact, `iTunSMPB`
when the timescale is the sample rate. Creation times are zero and the output is deterministic.
`MakeEsds` builds the MPEG-4 configuration box.

## Evidence

- `mp4_tests`: hand-built files for every variant and rejection, limits at their boundary, truncation at
  every prefix of 7 files, 105,000 seeded mutations, registry route and sniffing of each sample.
- `mp4_oracle_tests` (needs ffmpeg/ffprobe; prints SKIPPED without them): 20 container and codec
  combinations compared packet by packet (offset, size, decode time, sync flag) with ffprobe; PCM in MOV and
  MP4, version 2 entries, fragments, cuts and six channel layouts compared sample by sample with ffmpeg;
  AAC, ALAC, FLAC and Opus streams remuxed with `MuxM4a` decode identically in ffmpeg.
- Public corpus (not committed; `mp4_oracle_tests --corpus <files...>`): go-mp4, mp4parse-rust, Bento4,
  mp4parser, mp4-rust, mp4ff, mutagen, androidx/media, music-metadata, tinytag, web-platform-tests, webcodecs.
  440 files, about 263,000 packets: 369 equal to ffprobe in every listed track. 19 rejected with a typed failure
  (cut files, lone media segments, deliberately malformed boxes). 52 have a difference, all
  explained: 19 have media bytes cut off (we fail the track, ffprobe lists what is left), 16 have
  empty text or metadata samples and 3 have c608 caption samples that ffmpeg drops or splits, 10 have
  codecs or streams ffprobe does not list, 2 miss a mandatory table (`stsd` or a full `stsz`), 1 refers to external data and 1 is AMR that
  ffmpeg groups into larger packets. All 7 decodable PCM files equal ffmpeg sample for sample.

## Known gaps

1. Compressed movie headers (`cmov`, 1990s QuickTime) are rejected.
2. Numbered ISO channel layouts are not turned into a speaker mask.
3. Tracks whose samples alternate between several descriptions are not decoded.
4. Classic constant-bit-rate tables are normalized only when `bytesPerFrame` is declared (or for `ima4`).
5. Metadata (tags, cover art, chapters) is counted, not carried.
