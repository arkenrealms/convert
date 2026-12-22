# arken_fmt_stats_v1

Statistical package data files read into the `table` model (decode only), through ReadStat
(MIT, recipe `readstat-1.1.9-v1`). Registered formats:

| id | format | media type | read |
| --- | --- | --- | --- |
| `sav` | SPSS system file | `application/x-spss-sav` | `$FL2`, either byte order, uncompressed and row-compressed, long names, very long strings, known or unknown row count |
| `por` | SPSS portable file | `application/x-spss-por` | any line ends, short lines, any translation table that spells `SPSSPORT` in ASCII |
| `dta` | Stata dataset | `application/x-stata-dta` | 104, 105, 108, 110, 111, 113, 114, 115, 117, 118, 119, either byte order, strL |
| `sas7bdat` | SAS dataset | `application/x-sas-data` | 32/64-bit, either byte order, no, CHAR (RLE) and BINARY (RDC) compression, deleted and moved rows |
| `xpt` | SAS transport | `application/x-sas-xport` | version 5 and version 8/9 with long names, labels and formats; libraries with several datasets |

Media types of `por` and `xpt` are not registered anywhere; they follow the pattern of the others.

## Mapping

- `rows[0]` is the header: variable names, or labels with `header=label` (the name where there is no label).
- Numbers: the shortest text that reads back as the same binary64 value, in plain digits from 0.0001 up to 1e15
  (`100000`, not `1e+05`) and in scientific notation outside. Stata `float` is widened
  exactly first (1.1 stored as float is `1.100000023841858`).
- Strings: UTF-8, converted by the C library's `iconv` from the declared encoding. Trailing blanks are padding in SPSS and
  SAS and are removed; Stata's are kept. An empty string is an empty cell.
- Dates, by display format, as ISO 8601 with the stored number in `formatted`. SPSS: DATE, ADATE, EDATE,
  SDATE, JDATE, MOYR, QYR, WKYR, DATETIME, YMDHMS, TIME, DTIME, MTIME. Stata: `%td %d %tc %tC %tw %tm %tq %th`
  (periods give their first day; `%tC` leap seconds are taken out, `:60` during one). SAS: the DATE, DATETIME, TIME and TOD
  families with their national and ISO variants. A date with a time part becomes a date-time, so nothing is lost.
- Left as numbers and counted (`dates_left_numeric`): years outside 1-9999, durations that are negative or 24 hours and
  longer, and Stata business calendars (`%tb`), which need a calendar file. SPSS WKDAY/MONTH and Stata `%ty` hold plain numbers.
- Missing: system-missing and tagged missing values (`.a`-`.z`, SAS `.A`-`.Z`, `._`) are blank and counted.
  So is 2^333, the missing double of Stata formats 104 and 105.
  SPSS user-missing values are real data: kept and counted (`user_missing_values_kept`).
- Value labels: applied with `value_labels=true` (the code stays in `formatted`), always counted. SAS keeps
  labels in a separate catalog, so `sas7bdat` and `xpt` do not declare the option.

Options: `header` name|label; `value_labels` (sav, por, dta); `encoding` auto or one of 31 names (not por);
`dataset` 1.. (xpt).

Without a declared encoding (xpt always, old sav) text that is not UTF-8 is read as windows-1252 and counted
(`strings_assumed_windows_1252`). A declared code page that the C library lacks is accepted when the file is pure ASCII
(`source_encoding` then says `US-ASCII`), otherwise `unsupported_encoding`.

Reported, not carried: notes and documents, multiple response sets, deleted SAS rows, binary strL cells, blank rows at
the end of an xpt file with rows under 80 bytes (they cannot be told from padding), labels of missing values. Not reported:
measurement level, alignment, column width, creation time, Stata characteristics other than notes. Labels longer than 1,023 bytes are cut.

## Rejections

`wrong_magic`; `unsupported_variant` (`.zsav` and any `$FL3`, `.sas7bcat`, CPORT); `unsupported_version` (Stata 102, 103, 120,
121 and numbers never released); `unsupported_compression`; `unsupported_encoding`; `encoding_invalid`; `truncated`; `malformed`;
`no_variables`; `dataset_not_found`; the limits below. Encrypted SAS files are not recognised as such and fail as `malformed`.

xpt states no row count (version 8 may) and old Stata files no end of their label section: a cut exactly between two
rows, or before the labels, cannot be detected. An xpt file whose length is not a multiple of 80 bytes, and a sas7bdat file
with fewer pages than its header states, are `truncated` even when every row is there. Every other cut of the samples is rejected.

## Limits

64 MiB source, 1,048,576 rows, 16,384 columns, 2,000,000 cells with the header (the table converter's profile), 1 MiB per cell, 64 MiB of cell text,
1,000,000 value labels in 64 MiB, 1 GiB declared rows x record size, and 64 source sizes + 64 MiB of bytes read. Declared counts are checked in the metadata handler,
before a row is read; rows are stored as they arrive. ReadStat's own allocations are bounded by 16 MiB each or by the source size.
Hostile files timed: 1.9 M shortest base-30 numbers 1.5 s; 100,000 SPSS variables with colliding names 0.8 s.

## Third-party code

`sdk/arken_sdk_dev/third_party/readstat`, vendored: the 1.1.9 release archive contains no licence file, which the recipe
validation requires, and upstream has since fixed memory errors and missing features that no release carries.
`ARKEN_CHANGES.md` there gives the origin of every file and each local change. No file-system, clock or
environment access in the C code itself. `iconv` is the C library's: glibc loads its converter modules from its own
directory (and honours `GCONV_PATH`), which is the one file access, and file bytes never name a path. A static or
minimal system without the gconv modules reads only UTF-8, ASCII and Latin-1 sources.

## Evidence

- Oracle at test time (skipped, and said so, without pyreadstat and pandas): 14 files written by pyreadstat 1.3.9, 58,500 cells and
  4,000 applied labels equal; 8 files written by pandas' own Stata writers (114, 117, 118, 119, both byte
  orders, strL), 6,400 cells equal. pyreadstat shares ReadStat's code; pandas does not. Dates are computed independently in Python.
- Corpus: 571 distinct files (sav, por, dta, sas7bdat, xpt) from 15 public repositories (ReadStat, pyreadstat, haven, pandas,
  parso, SASLib.jl, R foreign, readstata13, SASxport, Hmisc, CDISC and PHUSE pilot data, ...): 530 equal
  pyreadstat in 38.6 million cells. The other 41: 13 are read here and fail in pyreadstat (12 SAS code pages, one PNG held
  in a strL), 1 holds a binary strL that is blank here, 7 exceed the cell limit, 13 are Stata 102, 103, 120 or 121, 3 are
  damaged and fail in both, 1 is a format 118 file with windows-1252 text (reads with `encoding`), 1 has no variables, 1 is a
  zsav and 1 an HTML page named xpt.
  Found and fixed on the way: a third of the SAS code pages unknown to glibc by the name used, text in strL records marked binary,
  Stata headers with a non-zero fourth byte, second members of transport files read as rows (pyreadstat still does).
- Every prefix of the nine samples; 36,000 seeded mutations per run; `--mutations COUNT FILE...` repeats the sweep on any files.
- AddressSanitizer and UndefinedBehaviorSanitizer (all of the above, the corpus, and mutations of corpus files): clean; 31,950 mutations of 213 corpus files
  gave 11,504 typed failures and 20,446 tables.

- Independent review: files written by GNU PSPP (sav, por, long strings, labels, 3,000 rows against PSPP's own CSV) and the
  haven, pyreadstat and pandas test files against pandas' own Stata, SAS and transport readers (558,724 cells). The differences
  left are pandas': xpt zero read as 5.4e-79, deleted SAS rows returned, Stata 102 and 103 read.

## Known gaps

1. `.zsav` (needs a zlib inflate behind ReadStat's reader).
2. SAS value labels: catalogs (`.sas7bcat`) are not read, so labelled SAS codes stay codes.
3. More than 2,000,000 cells.
4. Stata 102, 103, 120 and 121.
5. Binary strL content and Stata characteristics are dropped.
