# arken_fmt_zip_v1

ZIP (`.zip`, `application/zip`), model kind `archive`. DEFLATE and CRC-32 come from zlib 1.3.1 (zlib licence,
recipe `zlib-1.3.1-v1`). Path rules come from `arken_fmt_tar_v1/archive_rules.hpp`. Other capsules may link
`ZipRead` / `ZipWrite` (`zip.hpp`).

## Read

- Driven by the central directory; every local header must agree with it (name, method, and sizes and CRC, or a
  matching data descriptor: with or without signature, 32 or 64-bit).
- Methods 0 (stored) and 8 (deflate). ZIP64 records and extra fields. Archive prefix (self-extractor stub) with
  adjusted or unadjusted offsets. Up to 64 KiB of data after the archive.
- Names: UTF-8 flag, then the Info-ZIP Unicode path field (when its CRC matches the name), then CP437. Option
  `name_encoding=utf8` reads unflagged names as UTF-8 for tools that omit the flag (macOS Archive Utility, some
  Info-ZIP builds); the default follows the specification and reports `cp437_names`.
- Times: extended timestamp, old Info-ZIP field, NTFS (floored to seconds), otherwise the DOS time read as UTC
  (`local_times_assumed_utc`, because ZIP stores no time zone).
- Unix and macOS hosts: permission bits, symlinks, directories; other hosts: trailing slash or DOS directory bit.
- Before anything is inflated: entry count, sum of declared sizes, a 1032:1 ratio bound per entry, unique paths,
  no path beneath a file or symlink, no overlapping byte ranges. Each entry must then expand to exactly its
  declared size, use all its compressed bytes and match its CRC-32. A deflate entry with no bytes at all is empty.

Counted in the report, not carried: `special_entries_skipped` (devices, FIFOs, sockets
without data; with data they are files, as Info-ZIP writes piped input), `ownership_dropped`,
`entry_comments_dropped`, `extra_fields_dropped`, `subsecond_times_rounded` (NTFS),
`archive_comment_bytes_dropped`, `invalid_times_dropped`, `prefix_bytes_ignored`,
`trailing_bytes_ignored`, `unreferenced_bytes_ignored` (deleted entries, APK signing blocks).

## Rejected (code)

- `encrypted` (traditional, AES, strong encryption, masked directory), `multi_volume`, `unsupported_feature`
  (patch data), `unsupported_method` (the message names it: Deflate64, BZIP2, LZMA, Zstandard, XZ, PPMd, Shrink,
  Reduce, Implode, ...).
- `overlapping_entries`, `duplicate_path`, `path_conflict`, `unsafe_path` (including names with backslashes from
  old Windows tools), `dot_segment_path`, `invalid_path_encoding`, `path_limit`, `invalid_link_target`.
- `header_mismatch`, `malformed_entry`, `malformed_directory`, `size_mismatch`, `crc_mismatch`,
  `invalid_deflate_data`, `implausible_ratio`, `truncated`, `not_zip`.
- Budgets `source_limit`, `entry_limit` (`maximumItems`), `model_limit` (`maximumModelBytes`), `output_limit`.

## Write

Deterministic. Option `level` 0..9 (default 6); a file is stored when deflate is not smaller. Sizes are known, so no
data descriptors. UTF-8 flag for non-ASCII names; host Unix with mode; extended timestamp for 32-bit times, NTFS
field for later or earlier ones, plus a clamped DOS time in UTC. ZIP64 records only when a size, offset or count needs
them. Unknown mode is written as 0644/0755, unknown time as 1980-01-01 (and so reads back as that time).

Not exercised end to end: single entries or offsets above 4 GiB (the ZIP64 fields themselves are covered by a forced
mode and by 70,000 entries).

## Proof

`tests/zip_tests.cpp`: fixtures from Info-ZIP 3.0, 7-Zip and Python zipfile (`tests/fixtures/make.sh`: ZIP64, data
descriptors, both encryptions), hand-built archives for every variant and rejection, all levels, truncation at every byte,
80,000 seeded mutations (half on a ZIP64 archive), every limit at its boundary, registry routes and options.

Corpus (`../arken_fmt_tar_v1/tests/archive_oracle.py`: Python zipfile, `unzip -t`, `7z t`): 86 files, being 17 GitHub
release assets (Windows, macOS and Java tools, fonts, a yt-dlp zipapp with a stub) and the test archives of Go, CPython
and zip-rs. 59 accepted and equal to zipfile, 3,901 entries, before and after rewriting. 1 accepted that zipfile refuses
(a stray ZIP64 locator signature with no ZIP64 record; the plain end record is complete). 26 rejected: other methods 9,
unsafe names 6 (one a backslash archive that zipfile reads), malformed directory 4, encrypted 2, truncated 2, duplicate
path 1, malformed extra field 1, split 1. The corpus added trailing-byte tolerance, the rule that a cut comment is a
truncation even when it embeds an older end record, and tolerance of the locator signature inside names.
