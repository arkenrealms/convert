# arken_fmt_alac_v1

Apple Lossless (ALAC) in MP4, M4A and QuickTime files, bit exact in both directions. The codec is
Apple's own (github.com/macosforge/alac, Apache-2.0), the container is `arken_fmt_mp4_v1`.

Registered: format `alac` with an encoder (media type `audio/mp4`), and a decoder for `m4a`, `mp4`,
`mov` and `alac`.

**Extension.** The assignment asked for a format without extensions, but the registry's validation
refuses one ("has no file extension") and the server would not start. The format therefore claims
`.alac`, which no other capsule uses, and has a reader so that such a file can be read back. `.m4a`
still means the `m4a` format; Apple Lossless in a `.m4a` file needs `output_format=alac`.

## Reading

- The first Apple Lossless track, or the audio track chosen with `audio_track` (1-based among audio
  tracks). Other codecs fail at once with `unsupported_codec`, which names the codec.
- 16, 20, 24 and 32 bits, 1 to 8 channels, packets up to 65,536 frames (every known encoder writes
  4096), sample rates up to 768 kHz. The rate, depth and channel count come from the codec
  configuration; a zero rate or channel count there falls back to the sample entry.
- Codec configuration: the bare 24 bytes, the older form inside `frma` and `alac` atoms, inside a
  QuickTime `wave` atom, and with the optional channel layout record.
- A Rice limit of 0 (FFmpeg at compression level 0) is accepted for uncompressed packets; a compressed
  packet is then `corrupt_stream`.
- Compressed and uncompressed packets, partial packets, fill and data elements, LFE elements, shifted
  low bytes at every depth, both prediction modes, and a closing packet without frames (CoreAudio).
- Channels above two leave the codec as C L R (Ls Rs) ... and are brought into WAVE order with a mask:
  3 `0x7`, 4 `0x107`, 5 `0x37`, 6 `0x3F`, 7 `0x13F`, 8 `0xFF` (front wide). Files without a layout record
  (FFmpeg's) get the same order, reported as `channel_layout_assumed`. A layout record outside
  Apple's set keeps the stream order without a mask, reported as `channel_layout_ignored`. A `chan`
  box of the container is not used: FFmpeg writes its source layout there, not the stream's.
- Edit lists and iTunSMPB are applied as the mp4 capsule describes. Several sample descriptions are
  accepted when they are identical.
- Several samples may share the same bytes, but packet bytes in total may not exceed the source size plus
  16 bytes per decoded sample (`sample_limit`): otherwise a small file could repeat a large packet
  without audio for hours.
- A packet must hold every channel, equal lengths and the end element; anything else is
  `corrupt_stream` with the packet number. ALAC has no checksum, so damage inside the entropy-coded
  bits of a packet can decode to wrong samples without an error.

Report: brand, codec, format, packets, ignored tracks, dropped tags, trims and the flags above.

## Writing

- One track, 4096 frames per packet, no encoder delay, `moov` before `mdat`. Deterministic.
- 16, 20, 24 and 32 bits are stored as they are. Other depths (4 to 31) are widened to the next of these by
  a power of two, which is exact (`bits_per_sample_widened_from`).
- Layouts Apple Lossless has are reordered and recorded. Side surrounds of 5.0, 5.1 and 6.1 are stored as
  its only surround pair and read back as rear surrounds (`side_channels_stored_as_rear`; for 6.1 this
  also moves the centre surround behind them in WAVE order). Without a mask, 3, 5, 6 and 7 channels are
  taken in WAVE default order (`channel_layout_assumed`).
- Any other layout (quadraphonic, 2.1, 7.1 with sides and backs, 4 or 8 channels without a mask) is stored as
  discrete channels in the source order (`channel_mask_dropped`). The samples round-trip here, but
  players that ignore the layout record, FFmpeg among them, will assign Apple's default speakers.
- 32-bit pairs are never stored uncompressed, because FFmpeg 6.1 refuses such packets. Full-scale 32-bit
  noise therefore grows by about 30% instead of staying at raw size.

## Rejections

`unsupported_codec`, `missing_codec_configuration`, `invalid_codec_configuration`, `unsupported_version`,
`unsupported_bit_depth`, `channel_limit`, `sample_rate_limit`, `frame_size_limit`, `corrupt_stream`,
`sample_limit`, `no_samples` (also for writing audio without frames), `unsupported_edit_list`,
`multiple_descriptions`, `invalid_audio`, `output_limit`, `invalid_options`, and the container's own
(`encrypted`, `external_data`, `truncated`, `no_audio_track`, ...).

## Codec sources

Vendored in `sdk/arken_sdk_dev/third_party/alac` (recipe `alac-c38887c-v1`, tracked source, upstream commit
`c38887c5c5e64a4b31108733bd79ca9b2496d987`). Upstream trusts its input: it reads and writes past its
buffers on damaged packets, so the sources carry bounds checks and other fixes, each listed in
`ARKEN_CHANGES.md` there and marked in the file. Compiled with `-fwrapv`, because the
predictors rely on wrap-around; UBSan therefore does not report signed overflow inside them.
`THIRD_PARTY_NOTICES.md` still needs an entry for it (existing files were out of scope here).

## Evidence

- `alac_tests`: round trips over 4 depths, 1 to 8 channels, lengths around the packet size and four signals;
  every layout rule; hand-made cookies and packets for each variant and rejection; limits at their
  boundary; truncation at every prefix of the first KiB and densely after it for 12 files; 21,600 seeded
  damaged files; the registry route of every sample.
- `alac_oracle_tests` (needs ffmpeg; prints SKIPPED without it): FFmpeg 6.1 decodes 128 of our files (all
  depths, channel counts, four signals, six rates) to the exact input, and we decode 198 of its files (16
  and 24 bits, M4A, MOV and MP4; FFmpeg cannot write 20 or 32) exactly, plus shifted packets, a
  fragmented file and one cut with an edit list.
- Built into the complete server: `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass. `docs/FORMATS.md`
  must be regenerated after the merge.
- Both pass under AddressSanitizer and UBSan, as does the corpus.
- Public corpus (not committed; `alac_oracle_tests --corpus <files...>`): 527 MP4-family files in about 50
  shallow clones, of which 19 contain ALAC (music-metadata, lofty-rs, atldotnet, androidx/media, beets,
  mutagen, go-taglib, taglib, tinytag). 16 equal FFmpeg bit for bit and survive re-encoding: 14 at 16 bits, one at
  20, one at 24. 3 are rejected, and FFmpeg decodes no audio from them either: 2 are cut off, 1 has
  no codec configuration. The corpus showed the empty closing packet. It holds no multichannel, 32-bit or
  QuickTime file; those rest on FFmpeg and hand-made files.

## Known gaps

1. Quadraphonic and 7.1 (sides and backs) have no Apple Lossless layout and lose their speaker positions.
2. Tags, cover art and chapters are counted, not carried.
3. ALAC in CAF is not read; nothing else in the converter reads CAF.
4. A layout record outside Apple's eight is not interpreted.
