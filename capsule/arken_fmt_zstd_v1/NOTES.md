# arken_fmt_zstd_v1

Zstandard (`.zst`, `.tzst`, `.tar.zst`, `application/zstd`), model kind `archive`. The codec is zstd 1.5.7
(recipe `zstd-1.5.7-convert-v1`, GitHub release archive; upstream offers BSD-3-Clause or GPLv2 and is used under
**BSD-3-Clause**): selected units of `lib/common`, `lib/compress` and `lib/decompress` with
`ZSTD_DISABLE_ASM`, `ZSTD_NO_INTRINSICS`, `DYNAMIC_BMI2=0`, `ZSTD_LEGACY_SUPPORT=0`, `ZSTD_TRACE=0`. The thread
pool, multi-threaded compressor, dictionary builder and legacy decoders are not compiled. Tar payloads use
`arken_fmt_tar_v1`.

## Read

- RFC 8878 data frames, any number, concatenated, with skippable frames anywhere between them (pzstd,
  seekable format). Every header form: content size of 0, 1, 2, 4 or 8 bytes, single segment, unused bit ignored,
  dictionary id field holding 0.
- Content checksums are verified; frames without one are counted (`frames_without_checksum`).
- What a header declares is judged before anything is allocated: a content size above the remaining budget is
  `model_limit`; history (the smaller of window and declared content size) above `maximumModelBytes` is
  `window_limit`. Windows above 2 GiB are always `window_limit` (libzstd's own bound). With the default
  512 MiB budget `--long=29` streams are read; `--long=30/31` only when the content size is stored and fits.
- Output grows in steps of at most 128 KiB and stops at the first step above `maximumModelBytes` (total over all frames).
- A payload that starts with a valid tar header is expanded under the tar capsule's rules; a malformed or
  inadmissible tar is a failure, never a raw file. `expand_tar=false` keeps the tar as one file.
- Any other payload is one file named `data` (the format stores no name, time or mode).

Counted: `frames`, `frames_without_checksum`, `skippable_frames_dropped`, `skippable_bytes_dropped`, and the tar
capsule's counters.

Rejected: `not_zstd`, `truncated`, `legacy_format` (0.1 to 0.7), `dictionary_file`, `dictionary_required` (the
frame names a dictionary), `reserved_flags`, `invalid_data`, `checksum_mismatch`, `no_data_frame` (only skippable
frames, which could equally be lz4), `trailing_data` (anything after the last frame, zero padding included, as the
zstd CLI does), budgets `source_limit`, `model_limit`, `window_limit`, `entry_limit` (`maximumItems`, all frames),
and every tar rejection. A frame made with a raw-content dictionary names none; it fails as `invalid_data`
when it refers to the dictionary. Magicless frames are `not_zstd`.

## Write

One frame, content size and checksum always present, single-threaded, deterministic. Options:

- `level` 1..19 (default 3);
- `container` `auto` (default: a one-file archive is written bare, anything else as tar) or `tar` (always a
  tar, needed for a one-file `.tar.zst`). A bare stream drops name (`file_name_dropped`), mode, time and directory
  (`entry_metadata_dropped`).

## Known gaps

1. No dictionaries, by assignment.
2. High levels are slow and single-threaded on large payloads; there is no progress or cancellation.
3. No long-distance matching, `--ultra` levels 20-22 or seekable output when writing.
4. Peak memory while reading is the payload (briefly up to twice it while the buffer grows) plus the window,
   plus the expanded tar copy. Path strictness (`tar -c .` paths, sparse files) is the tar capsule's.
5. No intrinsics or assembly: slower than the system `zstd`, same bytes on every host.
6. Upstream's development branch (after 1.5.7) refuses some malformed entropy tables that 1.5.7 reads: of the seven
   files now in `golden-decompression-errors`, four (`huf_weights_symbol12`, `huf_weights_symbol20`,
   `truncated_fse_huffman_weights`, `truncated_fse_sequence_table`) are read, with the same bytes as the 1.5.5 CLI and
   python-zstandard's 1.6.0, and without sanitizer findings. A later release of the library closes this.

## Proof

`tests/zstd_tests.cpp`: all 19 levels over sizes around every header and block boundary, with header fields and an
independently written XXH64 checked; hand-built frames for every header form, block type and rejection; fixtures from
the zstd 1.5.5 CLI, pzstd, python-zstandard and GNU tar (`tests/fixtures/make.sh`); bombs with and without a
declared size at their exact limit; window limits at their exact byte; truncation at every byte; 60,000 seeded mutations,
half of them on a frame without checksum; registry routes, options and reports. Also clean under AddressSanitizer
and UBSan (library included).

`tests/zstd_oracle.py` (manual; zstd 1.5.5 CLI and python-zstandard 0.26 over their own libzstd):

- Repository files (KillingSpark/zstd-rs, klauspost/compress, facebook/zstd golden files): 324. 113 read, 207
  rejected as `dictionary_required` (zstd-rs dictionary tests), 4 as `invalid_data`: the three upstream
  `golden-decompression-errors` files and one raw-dictionary delta. 112 agree with both oracles; `zeroSeq_2B.zst`, a file
  upstream says must decode, agrees with python-zstandard and is refused by the 1.5.5 CLI, which also wrongly
  accepts the three upstream error files.
- 3,000 random frames from upstream's `decodecorpus` generator: all equal to both oracles.
- 8 release archives (python-build-standalone x2, mise, microsoft/edit x2, zstd 1.3.8, 1.4.5, 1.5.7; up to 42 MiB):
  10,347 entries listed equally by Python tarfile before and after conversion to tar.
- Writing: 216 of 216 streams (55 inputs, levels 1, 3, 9, 19) read back equally by both oracles. Reading 14 writer
  settings per input (`--fast`, `--ultra -22`, `--long`, `-T4`, `--rsyncable`, small target blocks, pipe, pzstd,
  concatenation, python flushes): 770 of 770 equal. 32 raw-dictionary frames: 24 `invalid_data`, 8 that never used it.
