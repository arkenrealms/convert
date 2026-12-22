# arken_fmt_bzip2_v1

bzip2 (`.bz2`, `.tbz2`, `.tbz`, `.tar.bz2`; `application/x-bzip2`), model kind `archive`. The
payload side (tar expansion, one-file convention) is `arken_fmt_tar_v1` `StreamToArchive` /
`ArchiveToStream`, so tar rules, rejections and report entries are that capsule's.

## Read

- Any number of concatenated streams (pbzip2, `cat a.bz2 b.bz2`), empty streams included; block
  sizes 1 to 9; randomised blocks (bzip2 before 0.9.5); surplus selectors (as bzip2 1.0.8 does).
- Every block CRC and stream CRC is verified by the library; a mismatch is `corrupt_data`.
- A tar payload is expanded (`expand_tar=false` keeps it as one file). Anything else becomes one
  file named `data`: bzip2 stores no name, time or mode.
- Zero bytes after the last stream are accepted and counted (`zero_padding_bytes`).
- Other data after the last stream is rejected by default. The bzip2 tool ignores it with a warning;
  `ignore_trailing_data=true` does the same and counts it (`compressed_trailing_bytes_ignored`). A
  damaged later stream (`BZh1`..`BZh9` present) is always a failure, never "trailing data".

Report: `payload` (`tar`/`file`), `streams`, the tar capsule's counters, and the two counters above.

## Write

One stream, deterministic, byte-identical to the bzip2 1.0.8 command at the same level.

| option | values | default |
| --- | --- | --- |
| `level` | 1..9 (block size in 100,000 bytes) | 9 |
| `container` | `auto` (one-file archive bare, otherwise tar), `tar` | `auto` |

A bare file cannot carry its name, directory, mode or time: `file_name_dropped`,
`entry_metadata_dropped`. `container=tar` keeps them.

## Rejected (code)

`not_bzip2`, `unsupported_version` (the obsolete bzip 1 format, `BZ0`), `truncated`, `corrupt_data`,
`trailing_data`, `invalid_options`; budgets `source_limit`, `model_limit` (expanded bytes over all
streams, `maximumModelBytes`), `entry_limit` (streams, `maximumItems`), `output_limit`; plus the tar
capsule's codes for a tar payload. The library reports structural damage and CRC mismatch with one
code, so `corrupt_data` covers both. There is no recovery of undamaged blocks (`bzip2recover`).

## Bounds

Expansion runs in 64 KiB steps and the budget is checked after each, so a high-ratio stream (one
900 kB block can hold 45 MB) stops within one step of the limit. Decoder state is at most about
3.7 MB and encoder state 7.6 MB; memory blocks are reused between streams, so many tiny streams do
not allocate megabytes each.

## Third-party code

bzip2 1.0.8, recipe `bzip2-1.0.8-v1`: the seven library C files, unmodified, `BZ_NO_STDIO`, no
command-line sources. Licence: the bzip2 licence (BSD-like, SPDX `bzip2-1.0.6`). sourceware.org is
not reachable from the build host, so the recipe names Google's Bazel mirror of the upstream archive
first and sourceware.org second; the archive digest decides. The archive's source files were compared
with the `bzip2-1.0.8` tag of github.com/libarchive/bzip2 (commit
`6a8690fc8d26c815e798c588f796eabe9d684cf0`) and are identical.

`BZ_NO_STDIO` needs a `bz_internal_error` function; it aborts. The library calls it only for its own
internal assertions, which no input is known to reach (mutation sweep and corpus below).
`THIRD_PARTY_NOTICES.md` is shared and has no bzip2 entry yet: add one at integration.

## Proof

- `tests/bzip2_tests.cpp`: round trips around the run-length, buffer and block boundaries at all
  levels, command-line fixtures (`tests/fixtures/make.sh`), a constructed randomised block with its
  CRCs computed independently, every rejection, truncation at every byte, 40,000 seeded mutations
  (never different data), limits at their exact boundary, a 64 MiB bomb with a broken end that must
  hit a 10 MiB budget before the damage, 200,000 empty streams, and the registry route for each
  sample. Also clean under AddressSanitizer and UBSan (about 55 s).
- `tests/bzip2_oracle.py` (manual) against bzip2 1.0.8, Python `bz2`/`tarfile` and 7z.
  Corpus: 1163 files from the lbzip2 (torture and fuzz-derived suite), Go, commons-compress,
  libarchive, SharpCompress, libbzip2-rs and seek-bzip repositories and the bzip2 release.
  - 1143 accepted by default, data identical to both tools; 4 of them multi-stream, 3 tar payloads
    (15 entries) identical to `tarfile`.
  - 20 rejected: 16 that bzip2 also rejects (12 `corrupt_data`, 2 `truncated`, 2 zero-byte files)
    and 4 with trailing data, which `ignore_trailing_data=true` reads identically to bzip2.
  - 2634 compressions of corpus payloads up to 2 MiB (levels 1 and 9) and generated data (all
    levels) byte-identical to the bzip2 command and to Python.
  - The corpus revealed no defect in the capsule.
