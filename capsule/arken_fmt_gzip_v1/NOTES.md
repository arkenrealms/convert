# arken_fmt_gzip_v1

gzip (`.gz`, `.tgz`, `.tar.gz`, `application/gzip`), model kind `archive`. DEFLATE and CRC-32 come from
zlib 1.3.1 (zlib licence, recipe `zlib-1.3.1-v1`, library units only, no `gz*` file I/O). Tar payloads
use `arken_fmt_tar_v1`.

## Read

- RFC 1952 members, any number, concatenated. CRC-32, ISIZE and the optional header CRC are verified.
- Output grows in 64 KiB steps and stops at the first step above the budget
  (`maximumModelBytes`, a total over all members): a bomb costs no more than the budget.
- A payload that starts with a valid tar header is expanded under the tar capsule's rules; a
  malformed or inadmissible tar is a failure, never a raw file. Option `expand_tar=false` keeps the tar
  as one file. A tar with no entries (only zero blocks) is not recognised and stays a file.
- Any other payload is one file named from the first member's stored name (UTF-8, otherwise read as
  Latin-1), or `data` when there is none or it is not an admissible path (`stored_name_ignored`). MTIME 0 means unknown.
- Zero padding after the last member is accepted and counted.

Counted: `members`, `later_names_dropped`, `comments_dropped`, `extra_fields_dropped`, `zero_padding_bytes`, and
the tar capsule's counters.

Rejected: `not_gzip`, `unsupported_method`, `reserved_flags`, `header_crc_mismatch`, `invalid_deflate_data`,
`crc_mismatch`, `size_mismatch`, `truncated`, `trailing_data` (non-zero data after the last member;
`gzip` only warns), budgets `source_limit`, `model_limit`, `entry_limit` (members), and every tar rejection.

## Write

One member, MTIME 0, OS 255, deterministic. Options:

- `level` 0..9 (default 6);
- `store_name` (default true): the file's last path segment, as UTF-8, for a one-file archive;
- `container` `auto` (default: a one-file archive is written bare, anything else as tar) or `tar` (always a
  tar, needed for a one-file `.tar.gz`). A bare stream drops mode, time and directory (`entry_metadata_dropped`).

Peak memory is about twice the payload while a tar is expanded or written.

## Proof

`tests/gzip_tests.cpp`: all levels over sizes around the 64 KiB step, hand-built members for every header
field and rejection, a GNU gzip 1.12 fixture, a 1000:1 bomb at its exact limit, truncation at every byte,
40,000 seeded mutations, registry routes and options.

Oracle (`../arken_fmt_tar_v1/tests/archive_oracle.py`, Python gzip and tarfile, `gzip -t`, `7z t`): 14 of 14
GitHub release files (xz, zstd, jq, OpenSSL, libarchive, pcre2, expat, zlib, deno, ripgrep, fd,
bat, gh, fzf, ...; 15,923 entries) listed equally, and equally after rewriting.
