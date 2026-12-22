# arken_fmt_lz4_v1

LZ4 frame streams (`.lz4`, `.tar.lz4`, `application/x-lz4`), model kind `archive`.

Third-party: lz4 1.10.0 `lib/` (BSD-2-Clause), recipe `lz4-1.10.0-convert-v1`: `lz4.c`, `lz4hc.c`,
`lz4frame.c`, `xxhash.c` (symbols prefixed `LZ4_`). No CLI, file or dictionary builder code. The
capsule parses frames itself and uses the library for block decoding, XXH32 and frame encoding, so
every rejection is typed and a declared size of zero is checked (`LZ4F_decompress` treats it as
"unknown"). Tar payloads and the one-file convention come from `arken_fmt_tar_v1`.

## Read

- Frame format version 1: linked and independent blocks, compressed and raw blocks, maximum block
  sizes 64 KiB, 256 KiB, 1 MiB and 4 MiB. Header, block and content checksums and the declared
  content size are verified. A frame without a block or content checksum is read and counted.
- Any number of concatenated frames; skippable frames (`0x184D2A50`..`5F`) are dropped and counted.
- Legacy frames (`lz4 -l`, 8 MiB blocks), alone, concatenated or mixed. They have no end mark, so a
  file cut exactly between two legacy blocks cannot be told from a complete one.
- Linux kernel images: a legacy frame followed by its uncompressed size as four bytes. The value is
  verified; whatever follows it (the rest of the boot file) is ignored and counted. When the value is
  also the size of a valid block that follows, it is read as that block (writers that flush short blocks).
- A match offset of zero, which the library decodes to zero bytes, is `invalid_block` as the format says.
- Zero padding after the last frame, counted. After a legacy frame it must be at least four bytes.
- The payload: a tar stream is expanded under the tar capsule's rules (its failures apply),
  anything else becomes one file named `data` (LZ4 stores no name or time).

Option `expand_tar` (boolean, default `true`): `false` keeps the tar as one file.

Report: `payload`, `frames`, and when not zero `legacy_frames`, `frames_without_checksum`,
`skippable_frames_dropped`, `skippable_bytes_dropped`, `zero_padding_bytes`,
`legacy_size_trailers`, `trailing_bytes_ignored`; for tar payloads the tar capsule's counters.

## Rejected (code)

- `unsupported_dictionary`: the frame declares a dictionary ID. A frame compressed with `lz4 -D`
  usually declares none; its references outside the frame then fail as `invalid_block`, whose
  message says so. Data that never uses the dictionary decodes normally.
- `not_lz4`: anything else, including raw LZ4 blocks, Hadoop and `mozLz40` wrappers.
- `no_data_frame` (only skippable frames, a prefix LZ4 shares with zstd), `unsupported_version`,
  `reserved_flags`, `unsupported_block_size` (IDs 0 to 3), `header_checksum_mismatch`,
  `block_checksum_mismatch`, `content_checksum_mismatch`, `size_mismatch`, `invalid_block` (corrupt,
  or larger than the declared maximum), `truncated`, `trailing_data` (the `lz4` tool also fails here).
- Budgets: `source_limit`; `model_limit` (`maximumModelBytes`, total over all frames; a declared
  size is checked before any work, and at most one block, 8 MiB, is expanded past it);
  `entry_limit` (`maximumItems` frames, skippable ones included); `output_limit`.

## Write

One frame: content checksum always, content size when not empty. A one-file archive is written as
the bare compressed file (`entry_name_dropped`, `entry_metadata_dropped` in the report), anything
else as a compressed tar. The same input and options give the same bytes.

| option | values | default |
| --- | --- | --- |
| `level` | 1 fast, 2 medium, 3 to 9 high compression, 10 to 12 optimal | 1 |
| `block_size_kib` | 64, 256, 1024, 4096 | 4096 |
| `block_mode` | `independent`, `linked` | `independent` |
| `block_checksum` | boolean | `false` |
| `container` | `auto`, `tar` (always a `.tar.lz4`) | `auto` |

Legacy frames, skippable frames and dictionaries are never written.

## Proof

`tests/lz4_tests.cpp`: every level, block size and mode; fixtures written by lz4 1.9.4; hand-built
frames (with an independent XXH32) for every variant and rejection; truncation at every byte; 40,000
seeded mutations, some on an unchecked linked frame so they reach the block decoder; budgets at
their exact boundary; the registry route of every sample. Clean under AddressSanitizer and UBSan,
library included.

`tests/lz4_oracle.py` (manual) against the lz4 1.9.4 command line and python-lz4, over six inputs up to 9 MB:

- 966 files written by the CLI and 384 by python-lz4 with every combination of options: all equal.
- 288 capsule outputs (every level and block size) read by each of the two: all equal.
- Real files from lz4/lz4, lz4/lz4-java, pierrec/lz4, PSeitz/lz4_flex, libarchive, commons-compress,
  K4os.Compression.LZ4, 7-Zip-zstd, python-lz4 and others: 45 files. 38 give the CLI's bytes, among them a
  45 MB vmlinux whose trailer the CLI reports as an error. 7 are rejected: three commons-compress crash
  reproducers, a malformed block, garbage after the frame, a truncated skippable frame (the CLI misses
  it, libarchive's test requires failure) and a dictionary ID (the CLI ignores it).
- The corpus added the kernel size trailer rule.

## Known gaps

1. External dictionaries. 2. Raw LZ4 blocks and application wrappers (`mozLz40`, Hadoop). 3. Tar
payloads whose names start with `./` are refused by the tar capsule (use `expand_tar=false`).
4. Levels 11 and 12 are slow on adversarial data (random text over two letters: about 1.6 and 7.5
seconds per MB, against 0.5 at level 9); the work is bounded per byte, not by a time budget.
