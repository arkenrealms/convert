# ReadStat, reader half

Upstream: https://github.com/WizardMac/ReadStat (MIT, Evan Miller and ReadStat authors), release
1.1.9, tag commit 104ba03a8da116eb8c094abc18bc2530b733eda9.

Why vendored: the 1.1.9 release archive carries no licence file (the repository's `LICENSE` is
kept here), and the files below carry upstream's own later fixes, which no release contains yet.

## Origin of the files

The selection is the reader side of `src/`, `src/spss/`, `src/stata/` and `src/sas/`: no writers, command line,
plain-text schema readers, catalogs, fuzzers, file-system io (`readstat_io_unistd`), zlib (`.zsav`) or
timestamp grammars. Every file is upstream's `master` at commit
dec82a9da87598ac05a3a137b1dfc7155fad82df (2026-12-08), that is 1.1.9 plus upstream's later fixes. The ones that
matter here, compared with 1.1.9 as released: heap and stack over-reads (unterminated strL, release field
and label names), an underflow with NUL-filled UTF-8 string segments, a missing-value overflow in the POR
reader, correctly rounded base-30 numbers, UTF-8 output of POR text without a locale, moved and deleted SAS
rows, strL references of format 119, value labels of formats 104-108, the SPSS encoding-name record, and
strings of omitted SPSS continuation records.

## Arken changes, on top of that

All are marked `arken:` in the source except plain removals.

- `readstat_parser.c`: no file-system default; the caller installs every io handler.
- `readstat.h`: multiple response set types removed; `readstat_metadata_t` gains `deleted_row_count`,
  `dropped_record_count` and `row_length` so that a caller can bound and account for the work.
- No `mktime`: it reads `TZ` and the zone files. Creation times are not reported.
- Writer functions removed from `readstat_sas.c`, `readstat_spss.c`, `readstat_sav_compress.c` and the headers.
- SPSS `.sav`: bounded variable records and name-matching work (both were quadratic in hostile files);
  multiple response sets counted instead of parsed; a file with an unknown row count that ends inside a row
  is an error; the encoding-name record is passed to `iconv_open` only when it is a plain charset name.
- SPSS `.por`: a text that does not fit its buffer is an error instead of a silent cut, with buffers for the
  longest admitted value; bounded expansion of short lines.
- Stata: descriptor size checked before the first allocation; negative counts rejected; strL text of formats
  before 118 converted from the code page; binary strLs marked for the caller; dangling strL references, unknown
  strL types, malformed or cut label tables and a missing closing tag are errors instead of silent stops.
- SAS datasets: column text bounded by the file size and column counts by 65,536 (subheader pointers may
  overlap); metadata after the columns were submitted is ignored; row counts and row length limited to 2^31-1;
  numeric width 2 admitted.
- SAS transport: own IBM hexadecimal floating-point conversion (unnormalized values and scaled zeros, rounding);
  numeric width 2 admitted, other widths an error; unknown header records, non-blank leftovers and a row
  count that is not met are errors.
- Allocation results checked where they were not.
