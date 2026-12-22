# arken_fmt_tar_v1

tar archives (`.tar`, `application/x-tar`), model kind `archive`. No third-party code.

Other capsules link this one (`LINK arken_fmt_tar_v1`, plus `private_dependencies`) for:

- `tar.hpp` `TarRead` / `TarWrite`, and `LooksLikeTar`;
- `tar.hpp` `StreamToArchive` / `ArchiveToStream`: the archive model's convention for
  single-stream compressors (tar payload expanded, otherwise one file; one-file archive written
  bare, otherwise a tar), with `AppendReport`, `MakeFailure` and `LimitsFrom`;
- `archive_rules.hpp`: the model's path, link target, duplicate and tree-conflict rules.

The zlib recipe `zlib-1.3.1-v1` (target `arken::external_zlib_v1`, component `codec`) is owned
with this group; the tar capsule itself does not use it.

## Read

- v7, ustar (prefix), star (131-byte prefix with `tar\0` trailer), GNU and pax archives. Every
  header checksum is verified (unsigned sum, or the signed sum of historic writers).
- GNU long name (`L`) and long link (`K`) records; GNU/star base-256 numbers, positive and
  negative; octal numbers with space or NUL padding.
- pax extended headers (`x`, Solaris `X`): `path`, `linkpath`, `size`, `mtime` (floored to
  seconds; negative allowed); an empty value restores the header field. Global headers (`g`) are
  ignored and counted.
- Files (`0`, NUL, `7`), directories (`5`, GNU `D`, v7 trailing slash), symlinks (target kept as
  stored, never followed), hard links (materialised as copies of the earlier entry, within budget).
- The archive ends at the first zero block. A file that stops without one is `truncated`;
  a single zero block directly followed by another valid header is `invalid_header`, because entries would be lost.

## Counted in the report, not carried

`special_entries_skipped` (devices, FIFOs, hard links to them), `metadata_entries_skipped`
(volume labels, Solaris ACL records, GNU dump directory lists), `pax_records_dropped` (extended
attributes, ACLs, atime, owner names, comments), `ownership_dropped`, `subsecond_times_rounded`,
`global_headers_ignored`, `trailing_bytes_ignored` (anything non-zero after the end marker,
including a second concatenated tar).

## Rejected (code)

- `sparse_file` (GNU `S`, pax `GNU.sparse.*`), `multi_volume`, `unsupported_entry_type`,
  `unsupported_global_header` (a global path, link path, size or sparse map).
- `unsafe_path`: absolute, `..`, empty segment, backslash, control character, drive prefix.
- `dot_segment_path` rejects internal dot segments. The TAR reader strips leading `./`
  prefixes from members and hard-link targets and skips the root directory marker.
  Duplicate checks use normalized names. Symlink targets remain unchanged.
- `invalid_path_encoding` (names that are not UTF-8), `path_limit` (4096 bytes, 256 segments),
  `duplicate_path` (also produced by `tar -r` updates), `path_conflict` (an entry beneath a file or symlink).
- `broken_hard_link` (target missing, later in the archive, or a directory), `invalid_link_target`,
  `invalid_checksum`, `invalid_header`, `invalid_extended_header`, `truncated`, `not_tar`.
- Budgets: `source_limit`, `entry_limit` (`maximumItems`, every header counts), `model_limit`
  (`maximumModelBytes`: data, hard link copies, names and entry records), one metadata record at most 1 MiB.

Failures name the header number, never the path.

## Write

Deterministic ustar: magic `ustar\0` `00`, owner and group 0, prefix split where possible, two
zero blocks at the end. A pax header is added only for a non-ASCII or unsplittable path or link
target, a size above 8 GiB or a time outside 0..2^33-1. Unknown time is written as 0; unknown
mode (0) as 0644, 0755 or 0777. No options.

## Proof

`tests/tar_tests.cpp`: fixtures written by GNU tar 1.35 (v7, ustar, gnu, pax) and Python tarfile
(`tests/fixtures/make.sh`), hand-built headers for every variant and rejection, truncation at every
byte, 30,000 seeded mutations (mostly with resealed checksums), limits at their exact boundary,
stream helpers, registry route.

`tests/archive_oracle.py` (manual; shared with the zip and gzip capsules) compares listings and
rewritten archives with Python's standard library and the command-line tools.

Corpus: 52 files (the 38 tar files of Go's `archive/tar` testdata and 14 tars inside GitHub release
assets). 29 accepted and equal to Python tarfile, 9,269 entries, before and after rewriting, and accepted by
GNU tar and 7z. 23 rejected as documented: sparse 6, no end marker or cut data 8, malformed 4, duplicate path 1,
non-UTF-8 name 1, NUL in a path 1, global path record 1, above the 64 MiB source limit 1. GNU tar and Python read
some archives without an end marker; this reader does not, because they cannot be told from truncated ones.
The corpus added the Go 1.7 prefix under GNU magic and zero-padded pax sizes.
