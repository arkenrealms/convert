# arken_fmt_xz_v1

XZ and legacy LZMA streams, model kind `archive`. Registers two formats:

| id | extensions | media type |
| --- | --- | --- |
| `xz` | `xz`, `txz`, `tar.xz` | `application/x-xz` |
| `lzma` | `lzma` (LZMA_Alone) | `application/x-lzma` |

Tar payload detection, expansion and writing come from `arken_fmt_tar_v1` (`StreamToArchive`,
`ArchiveToStream`), so that capsule's path rules and rejections apply to compressed tars.

## Third-party code

liblzma from XZ Utils 5.8.3, licence 0BSD, recipe `xz-5.8.3-v1` (target
`arken::external_liblzma_v1`, component `codec`), selected sources only, no source changes. The
release archive also holds GPL and LGPL scripts and build files; none is compiled. Not built:
command-line tools, threads, NLS, assembly files, the inline-assembly range decoder
(`LZMA_RANGE_DECODER_CONFIG=0`), CLMUL/ARM CRC instructions, encoders for BCJ and delta, lzip.

## Read: xz

- Any number of streams, stream padding between and after them, any number of blocks, with or
  without sizes in the block headers, empty streams.
- Checks CRC32, CRC64 and SHA-256, all verified, as are the header, index and footer. A stream
  without a check is read and reported (`integrity_check` contains `none`).
- LZMA2 behind up to three filters: x86, PowerPC, IA-64, ARM, ARM-Thumb, SPARC, ARM64, RISC-V, delta.
- Rejected: `unsupported_check` (reserved ids), `unsupported_filter` (unknown filter or filter
  option, reserved block flag), `unsupported_stream_flags`, `memory_limit`, `checksum_mismatch`,
  `corrupt_data`, `truncated`, `invalid_padding` (not a multiple of 4), `trailing_data`, `not_xz`.

## Read: lzma

- Known or unknown size, with or without an end marker, any dictionary field. The field is
  lowered to the known size or the expansion budget before allocating (a match cannot reach
  further), so files that declare a 4 GiB dictionary are read.
- The container has no checksum. Only structural damage can be detected; the report always says
  `integrity_check: none`.
- Rejected: `unsupported_properties` (lc + lp above 4, which liblzma does not implement),
  `trailing_data` (anything after the end, zeros included), `corrupt_data`, `truncated`, `not_lzma`.

Both: option `expand_tar` (default true); false keeps a tar payload as one file. A payload that is
not a tar becomes one file named `data`, since neither container stores a name.

## Write

One stream, one thread, no clock: the same input, options and limits give the same bytes. `xz` has
one LZMA2 block and CRC64; `lzma` has an unknown size and an end marker (liblzma cannot write the
known-size form). Options: `preset` 0-9 (default 6), `container` `auto|tar`. The preset's dictionary
is lowered to the smallest 2^n or 2^n + 2^(n-1) that covers the input, which costs no compression
and saves memory in the reader; the bytes therefore differ from the xz command's. Reported:
`payload_written`, `dictionary_bytes`, `dictionary_reduced`, `entry_name_dropped`, `entry_metadata_dropped`.

## Limits

- Expansion stops one byte above `maximumModelBytes` (`model_limit`), in steps of at most 64 KiB. A
  known .lzma size above it is refused before decoding.
- Codec memory is `maximumModelBytes` (at least 16 MiB, so that preset 6 files stay readable under
  small budgets) plus 1 MiB of decoder state. It comes on top of the expanded bytes, so peak memory is
  about twice the model budget plus the source. Writing uses a smaller dictionary to stay below it:
  at the converter's 512 MiB archive budget, preset 9 on more than 32 MiB of data gets 32 MiB.
- The largest dictionary is kept across blocks and streams, so a file of empty blocks with changing
  dictionary sizes costs CPU time in proportion to its size (64 MiB: seconds, not a minute).
- `maximumItems` bounds the stream count (`entry_limit`) and the tar entries.

## Proof

`tests/xz_tests.cpp`, no arguments: round trips over presets, sizes and data kinds; fixtures by
xz 5.4.5 and LZMA SDK 9.22 (`tests/fixtures/make.sh`; `riscv.xz` alone was written with the pinned
liblzma sources plus their RISC-V encoder, because xz 5.4 lacks it); every branch filter shown to
matter by reading its file with another filter; every rejection; every byte of the three stored check
kinds; truncation at every byte; 30,000 seeded mutations, two thirds of the xz ones with resealed
header checksums; limits at their boundaries; the registry route of each sample. Also clean under AddressSanitizer and
UBSan (GCC 13, liblzma instrumented too).

`tests/xz_oracle.py` (manual). Results on 2026-12-22, no disagreement:

- Real files from public repositories (XZ Utils test files and copies in Go ports, lzma-rs,
  lzma-rust2, ulikunitz/xz, commons-compress, sharpcompress, CPython): 232 xz and 22 lzma. 107 give
  the same bytes as the xz command and 145 are rejected by both (mostly deliberate `bad-*` vectors).
  Two are read here but not by xz 5.4.5: `wget-riscv.xz` (a newer filter; Python's liblzma gives the
  same bytes) and `hugedict.txt.lzma` (a dictionary field the xz command does not accept).
- Seven release archives (curl, expat, harfbuzz, shellcheck, typst, xz, zlib): equal bytes, equal
  tar listings.
- One payload is refused by the tar rules: sharpcompress `Tar.tar.xz` holds a name that is not UTF-8.
- Seeded parameters (300 rounds: filter chains, checks, literal properties, dictionaries, match
  finders, block sizes, several streams): 300 xz, 300 lzma and 256 LZMA SDK files read equal.
- Files written here: 493 in each container read equal by xz and Python, 418 by 7z and by the
  LZMA SDK (which are not asked about empty input).

## Known gaps, most useful first

1. .lzma with lc + lp above 4 (possible with the LZMA SDK's `-lc`/`-lp`, very rare).
2. xz blocks with a dictionary above the memory budget are refused even when their content is small.
3. No lzip (`.lz`) or raw LZMA streams.
4. Writing never adds a BCJ or delta filter and never splits blocks.
5. Tars made with `tar -c .` (`./` prefix) are refused by the archive model; `expand_tar=false` reads them.
