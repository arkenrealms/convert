# arken_fmt_sevenzip_v1

Third-party code: the C sources of the LZMA SDK as shipped in the 7-Zip 26.00 source release
(`7z2600-src.tar.xz`, recipe `lzma-sdk-26.00-v1`, selected sources). **Only files under `C/` are
compiled, and each one carries Igor Pavlov's public-domain statement.** Nothing from `CPP/` (LGPL,
unRAR) is used, nor `C/ZstdDec.c` and `C/Xxh64.c`, the two BSD files in that directory. The recipe
lists `DOC/License.txt` and `C/7zVersion.h` (`MY_COPYRIGHT_PD`) as its licence evidence.
One replacement file, `C/CpuArch.h`, disables CPU detection: no SIMD, cpuid, run-time dispatch or
unaligned access through casts. `Z7_ST` removes threads.

7z archives (`.7z`, `application/x-7z-compressed`), format id `sevenzip`, model kind `archive`.
Path rules come from `arken_fmt_tar_v1` (`archive_rules.hpp`).

## Read

- Plain and encoded headers, solid and non-solid folders, empty files, directories, empty archives.
- Methods: Copy, LZMA, LZMA2, PPMd (var. H); filters BCJ (x86), BCJ2, Delta, ARM, ARMT, ARM64, PPC,
  SPARC, IA-64, RISC-V, Swap2, Swap4, under both their old and new ids.
- The SDK's reader (`7zArcIn`, `7zDec`) parses the header and expands the layouts that 7-Zip writes.
  Layouts it refuses (several filters, filter over stored data, filter-first order) run through
  `src/graph.cpp`, which executes any acyclic graph of the same SDK coders.
- `src/header.cpp` walks the header first. It bounds every count and size, names encrypted or
  unsupported methods, and finds what the SDK skips silently (anti-items, access times, comments).
- Names UTF-16 to UTF-8 (surrogates checked); mtime floored to seconds; mode, symlinks and file type from the
  Unix half of the attributes. A Windows-only entry has mode 0 (unknown).
- CRC-32 of the start header, header, folders and entries verified.
- No stored names at all: one entry is called `data`, several `data-1`, `data-2`, ... (counted).

Counted in the report: `special_entries_skipped` (devices, FIFOs, sockets), `reparse_points_as_files`,
`entries_without_checksum`, `windows_attributes_dropped`, `creation_times_dropped`,
`access_times_dropped`, `subsecond_times_rounded`, `header_properties_dropped`, `unnamed_entries`,
`trailing_bytes_ignored`.

## Rejected (code)

- `encrypted` (AES content or header).
- `unsupported_method`, naming it: Deflate, Deflate64, BZip2, Zstandard, Brotli, LZ4, LZ5, Lizard, or the hexadecimal id.
- `anti_item`; `unsupported_header` (additional streams, external data, nested encoded headers, multi-output coders,
  content that no entry owns); `unsupported_coder_graph` (cycles, more than 32 coders).
- `truncated` (also the first volume of a split archive), `not_sevenzip` (also later volumes and self-extracting
  executables), `unsupported_version`, `invalid_checksum`, `invalid_header`, `corrupt_data`.
- `unsafe_path`, `dot_segment_path`, `invalid_path_encoding`, `path_limit`, `missing_name`, `duplicate_path`,
  `path_conflict`, `invalid_link_target`. Paths are never rewritten.
- `source_limit`, `entry_limit`, `header_limit`, `model_limit`, `method_memory_limit`.

## Limits

All checked before the matching allocation. `maximumModelBytes` bounds the sum of all folder sizes, names and
entry records before anything is expanded; `maximumItems` bounds entries and folders, and four times it bounds packed
streams and coders. Two bounds cover work that sizes do not: the LZMA probability tables of all folders together are at
most 32 GiB (`method_memory_limit`; two million folders at 7-Zip's defaults, about 5,400 at lc = 8, lp = 4), and data that
one compression method hands to another as compressed input is at most `maximumSourceBytes` in all (`model_limit`). The decoded header is at most
256 MiB, and PPMd's model at most 1 GiB. Every SDK allocation goes through a budgeted arena (`Arena`).
One folder is held expanded while its entries are copied out, so peak memory is about twice the largest folder
plus the model; a folder with BCJ2 needs one more copy.

## Write

Deterministic: one solid LZMA2 folder holding every non-empty content in archive order, and a plain header with
kinds, names, mtimes (when known), attributes (Unix mode in the high half, `FILE_ATTRIBUTE_UNIX_EXTENSION`) and CRCs.
Symlinks are stored as 7-Zip stores them. Unknown mode: 0644, 0755, 0777. Times outside FILETIME are `time_range`.
Option `level` 0..9 (default 5). The dictionary is at most 32 MiB at every level, which keeps encoder memory below
400 MiB. No filter is applied, so executables compress less than with 7-Zip's BCJ.

## Proof

- `tests/sevenzip_tests.cpp`: 18 archives made by 7-Zip 23.01 (`tests/fixtures/make.sh`), hand-written headers for
  every variant and rejection, truncation at every byte of eight archives, 40,000 seeded mutations (most with resealed
  checksums), limits at their exact boundary, all levels, determinism, registry route. Clean under GCC's
  AddressSanitizer, LeakSanitizer and UBSan, SDK included.
- `tests/sevenzip_oracle.py generate` (manual): 87 archives from 29 method combinations, solid, non-solid and with
  plain headers. 72 read, rewritten, and identical to `7z l`, `7z t` and `7z x` in both directions; 15 refused as
  intended (Deflate, Deflate64, BZip2, AES). No mismatch.
- Independent review: 18 archives (3 refused: AES, Zstandard, a "." entry) from 7-Zip, py7zr 1.1.4 and bsdtar plus 188 files of other projects' test corpora,
  compared with `7z x` byte for byte. It found the seven-byte PPMd properties of current py7zr releases, now read.
- `tests/sevenzip_oracle.py corpus` (manual): 261 real files from py7zr, commons-compress, libarchive, sharpcompress,
  bodgit/sevenzip and mholt/archives. 150 read and agree with 7-Zip (4 of them in listing only: 7-Zip 23.01 lacks
  RISC-V; our CRC check covers those). 111 refused: 42 unsupported method, 21 encrypted, 26 volumes or non-7z files,
  17 corrupt or malformed, 3 above a limit, 2 with an absolute path. No mismatch.
- The corpus revealed one crash, now fixed and tested: a header with streams but no files record.

## Known gaps

1. Deflate, Deflate64, BZip2 and Zstandard inside 7z: the public-domain C sources have no decoder for them.
2. No decryption.
3. Split volumes (`.7z.001`) and self-extracting executables are not joined or searched.
4. 7-Zip can recover an archive whose start header was never written; this reader reports `invalid_checksum`.
5. Writing never filters, and stores at most a 32 MiB dictionary.
