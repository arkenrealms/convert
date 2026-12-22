# arken_fmt_dbf_v1

dBASE tables (`.dbf`), format id `dbf`, media type `application/x-dbf`, family and model kind
`table`. No third-party code; the code page tables in `src/code_pages.cpp` are the published
Unicode mappings.

## Read

| Version byte | Layout |
| --- | --- |
| `02` | dBASE II / FoxBASE: fixed 521-byte header, 16-byte descriptors |
| `03 05 43 63 7B 83 87 8B 8E CB E5 EB F5 FB` | dBASE III, IV, V, SQL, Clipper/SIx and FoxPro 2 with or without memo |
| `30 31 32` | Visual FoxPro: field flags, `_NullFlags`, 263-byte backlink |
| `04 8C` | dBASE 7: 68-byte header, 48-byte descriptors, names up to 32 bytes |

- The first row holds the field names (option `header`, default true).
- Header length, descriptors, record length and record count are checked against each other and
  the file size before anything is allocated. Bytes of a record that no field covers are
  counted (`record_padding_bytes`). A header whose list ends without `0D` is accepted when the
  descriptors fill it exactly, or end in one stray byte (old shapelib writes `0A`) or in NULs, and the
  record length matches (`header_terminator_missing`).
- Character fields over 255 bytes (high length byte in the decimal count) are recognised by the
  record length; noise in that byte is ignored. When the record is 256 or more bytes longer than the
  short reading and neither reading fits, the columns cannot be placed: `invalid_header`.
- Record flags: space, `*` (deleted: skipped and counted, or read with `include_deleted`), and
  NUL (read as active, counted). Anything else is `invalid_record`.
- The final `1A` is optional (`end_marker_missing`); other bytes after the declared records are
  not read and are counted (`trailing_bytes_ignored`), including records the header does not declare.

| Field | Cell |
| --- | --- |
| `C`, `V` | text without trailing blanks. Text ends at a NUL; non-blank bytes after it are counted (`bytes_after_nul_dropped`). FoxPro `V` uses its length bit and keeps trailing blanks. |
| `N`, `F` | number in JSON grammar, digits unchanged (`.5` becomes `0.5`, decimal comma becomes a point; the original stays in `formatted`). Asterisks (overflow) are blank and counted. |
| `L` | `TRUE`/`FALSE`; `?` and blank are empty |
| `D` | `YYYY-MM-DD`; blank and zeros are empty. Fields wider than 8 bytes (blank-padded) are accepted |
| `T` | `YYYY-MM-DDThh:mm:ss[.fff]` from a Julian day and milliseconds, or from 14 digits |
| `I`, `+` | whole number (big-endian with inverted sign in dBASE 7, where zero bytes are empty) |
| `Y` | number with four decimals |
| `B` (8 bytes), `O` | shortest decimal that reads back to the same double. `O` is big-endian; in older layouts (seen in one file) only its sign bit is inverted |
| `M`, `G`, `P`, `W`, `B` (4 or 10 bytes) | blank: the content is in a separate memo file. `memo_values_blank` counts the cells that had content |
| `Q`, `7` | hexadecimal text, counted (`binary_values_as_hex`) |
| `0` (`_NullFlags`) | not shown, counted; null values are empty and counted |

A value that does not fit its type (`2023-02-29`, letters in a number) stays as text and is counted
(`invalid_values_as_text`), so a damaged cell is visible instead of failing the file.

Encoding: option `encoding`, else the language driver id, else the dBASE 7 driver name, else
detection. Ids `00` and `57` ("ANSI", which GDAL and ArcGIS write whatever the text is) are detected:
UTF-8 when all text is valid UTF-8 (a character cut at the field width, or at the 10 bytes of a name, is allowed), otherwise cp1252.
A `.cpg` side file cannot be seen, so pass its value as the option. Tables: cp437, 737, 850,
852, 857, 860, 861, 863, 865, 866, 874, 1250-1257, four Macintosh pages, and by option only ISO
8859-1/2/5/15 and KOI8-R. Undecodable bytes become U+FFFD and are counted (`replaced_characters`).

Rejected: `unsupported_version` (including MiraMon `90`), `encrypted`, `no_fields`, `invalid_header`,
`unsupported_field_type` (dBASE 7 timestamp `@`, unknown letters, impossible lengths),
`invalid_record`, `truncated`, `unsupported_encoding` (cp932, 936, 949, 950, Kamenicky or Mazovia
declared and non-ASCII text present), and the source, cell and model limits.

## Write

dBASE III without memo (`03`). The first row names the fields (`header` false: `FIELD1`, ...).
Column types come from the non-empty cells:

- all ISO dates (date or text cells): `D`; all booleans: `L`;
- all numbers that fit 20 characters and 18 decimals: `N` with the exact width and decimals.
  Exponents are expanded exactly, shorter fractions are zero-padded;
- anything else: `C` with the longest value, up to 254 bytes. Longer text is cut between
  characters (`truncated_values`). Date-times, mixed columns (`mixed_columns_as_text`) and wider
  numbers (`numeric_columns_as_text`) are written as text.
- Names: letters, digits, `_` and non-ASCII characters, 10 bytes, unique ignoring case; changes are
  counted (`renamed_fields`).
- `code_page`: `auto` is cp1252 when it holds all text, else UTF-8 (driver id `F0`). A character
  outside an explicit page is `unrepresentable_text`.
- `last_update`: header date, default 1980-01-01, never the clock. Output is deterministic.
- At most 255 columns (`column_limit`).

## Evidence

- `tests/dbf_tests.cpp`: hand-built files of all four layouts, every type and rejection, limits at their
  boundaries, every truncation of five sources, and 100,000 seeded mutations.
- `tests/dbf_oracle.py` (manual; dbfread 2.0.7, dbf 0.99, pyogrio with GDAL):
  - Corpus: 363 `.dbf` files from 17 public repositories (GDAL, shapelib, mapnik, libpysal, sf,
    pyshp, fiona, pyogrio, go-shp, shapefile, shapefile-js, rgeo-shapefile, NetTopologySuite, javadbf,
    DbfDataReader, dbfread, infused/dbf). 347 are read, 16 rejected: 6 without fields, 4 GBK/Mazovia text,
    4 MiraMon or damaged version bytes, 2 damaged headers.
  - 673,599 cells compared with dbfread: 330 files equal. The rest were looked at: 6 dBASE II and dBASE 7
    files dbfread does not support, 3 it cannot open, 3 with duplicate names it merges, 3 with another
    record count (records beyond the declared count, NUL record flags, the noisy length byte that
    dbfread misreads), 2 with NUL inside values. No unexplained difference.
  - All 347 tables written as dBASE III and read back by dbfread (687,117 cells): equal.
  - 300 random tables in six code pages written by us and read by dbfread, dbf and GDAL; 486 files
    written by dbf (dBASE III and Visual FoxPro types) read by us: equal.
  - The corpus led to: record-length arbitration of the decimal byte, stray header terminators, NUL
    record flags, field flags honoured for Visual FoxPro only, and the `O` byte order.
- Independent review: 63 more files from 7 other repositories (php-xbase, go-dbf, go-dbase, node-dbf,
  DBFFile, dbase-rs, mapnik-test-data) against dbfread, pyshp 2 and 3 output, and 150 random tables read by dbfread.
  It led to wide `D` fields, UTF-8 detection with cut names, and the rejection of damaged long-field lengths.
- AddressSanitizer and UBSan: the test program and all corpus files, clean.
- Linked into the server: `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass.
  `ConvertFormats.Catalogue` needs `docs/FORMATS.md` regenerated when the capsule is merged.

## Known gaps

1. East Asian code pages (cp932, 936, 949, 950) with non-ASCII text. When such a file declares no
   code page, detection reads it as cp1252, usually with many `replaced_characters`.
2. Memo content: the converter receives one file.
3. dBASE 7 timestamps (`@`) are rejected. Real samples exist in hisamu/php-xbase (`dBaseVII_ts.dbf`): a
   big-endian double of milliseconds in which 0001-01-01 is day 1.
4. MiraMon extended tables.
5. Written fields may pass dBASE III's own limits (19-digit numbers, 15 decimals, 128 fields);
   dBASE IV, FoxPro, GDAL, dbfread and dbf read them.
