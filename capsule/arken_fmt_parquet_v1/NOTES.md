# arken_fmt_parquet_v1

Apache Parquet (`.parquet`), media type `application/vnd.apache.parquet`, family and model kind
`table`. Read only, flat schemas. First-party code; the only third-party part is the already pinned
stb inflater (recipe `stb-image-2.30-v1`, public domain/MIT) under a first-party gzip wrapper.

## Read

- Footer: `PAR1`, Thrift compact protocol. The file, row-group and column-chunk row counts, chunk
  types, names and byte ranges must agree before the table is allocated.
- Schema: required and optional top-level columns, any number of row groups. The first row holds
  the column names; duplicate names are kept. A null is an empty cell.
- Pages: data page V1 and V2, dictionary pages, pages without values; index pages are skipped.
  Definition levels as RLE/bit-packed hybrid or legacy `BIT_PACKED`. A page CRC-32 is verified
  when present.
- Encodings: `PLAIN`, `PLAIN_DICTIONARY`, `RLE_DICTIONARY`, `RLE` (booleans),
  `DELTA_BINARY_PACKED`, `DELTA_LENGTH_BYTE_ARRAY`, `DELTA_BYTE_ARRAY`, `BYTE_STREAM_SPLIT`.
- Compression: `UNCOMPRESSED`, `SNAPPY` (first-party), `GZIP` (concatenated members, CRC-32 and
  size checked). A V2 page of nulls is read whatever its codec, since no value has to be expanded.

| stored as | cell |
| --- | --- |
| BOOLEAN | boolean `true`/`false` |
| INT32, INT64, INT(8-64) signed and unsigned | number; an 8/16-bit value outside its width is reduced to it and counted |
| FLOAT, DOUBLE, FLOAT16 | number, shortest text that reads back to the same value; NaN and infinities are text |
| DECIMAL in INT32, INT64, BYTE_ARRAY, FIXED_LEN_BYTE_ARRAY | number, exact, always `scale` fraction digits |
| DATE | date `YYYY-MM-DD` (years outside 0000..9999: `+10000-01-01`, `-0001-12-31`) |
| TIME millis/micros/nanos | date `hh:mm:ss[.fraction]`; `24:00:00` is kept |
| TIMESTAMP millis/micros/nanos (INT64, 12-byte fixed) | date `YYYY-MM-DDThh:mm:ss[.fraction]`, `Z` when adjusted to UTC |
| INT96 | as a nanosecond timestamp without a zone (the format does not record one) |
| STRING, ENUM, JSON | text, must be UTF-8 |
| UUID, INTERVAL | text `8-4-4-4-12`, ISO 8601 duration `P1M2DT3.004S` |
| BSON, GEOMETRY, GEOGRAPHY, plain FIXED_LEN_BYTE_ARRAY | hexadecimal |
| BYTE_ARRAY without a type | text when every value of the column is printable UTF-8, else hexadecimal |

The fraction has the width of its unit (3, 6 or 9 digits) and is omitted when it is zero.

Option `binary` (`auto`, `text`, `hex`, `base64`): how the binary rows of the table are written.
`text` fails on bytes that are not UTF-8.

Report: rows, columns, row groups, pages, null cells, codecs; and when not zero: verified
checksums, dropped key/value metadata entries, non-finite numbers, reduced integers, UTC times
wrapped at midnight, ignored logical types (unknown, or not valid for the storage type: the stored
value is shown), hexadecimal and base64 columns, TIME columns whose UTC flag is not shown, INT96
columns, and chunk bytes after the last value. Statistics, indexes, Bloom filters, field ids and
sort order are not content and are not reported.

## Rejected

`nested_schema` (lists, maps, structs, repeated columns, Variant; names the column),
`unsupported_compression` (names ZSTD, LZ4, LZ4_RAW, BROTLI, LZO), `unsupported_encoding` (names
ALP, unknown encodings and pairs the format does not define), `encrypted` (footer or column),
`external_column_data`, `no_columns`, `invalid_text`, `invalid_value` (a time outside its day, an
empty decimal, one over 512 bits or stored in over 512 bytes, a wide timestamp beyond about 317 million years),
`checksum_mismatch`, and `truncated`, `wrong_magic`, `malformed_metadata`, `invalid_schema`,
`malformed_page`, `corrupt_values`, `corrupt_compressed_data` for damage.

## Limits

Defaults in `parquet.hpp`; the registry's source, item and model budgets tighten them. 64 MiB source,
32 MiB footer, 16,384 columns, 2,000,000 cells including the header row, 1 MiB per cell, 64 MiB
of text, 64 MiB per uncompressed page, 512 MiB over all pages, 1,000,000 column chunks, Thrift
depth 24. All pages together cannot exceed the file, so overlapping chunks fail. Declared page
sizes that Snappy or deflate could not reach are refused before allocation.

## Evidence

- `parquet_tests`: a small writer in the test builds every structure by hand. Exact values,
  every rejection, each limit at its boundary, every prefix of five files, 48,000 seeded
  mutations, determinism, and the registry route for each sample. About 52,000 checks.
- `oracle_tests` with `tests/oracle.py`: pyarrow 27.0.0 writes 244 files at test time (all types,
  0 to 200,000 rows, both page versions, three codecs, every encoding, INT96, integer decimals,
  required columns, checksums) and reads the values back; 237 must be equal cell by cell and 7
  must fail with the named code. Prints `SKIPPED` and passes when python3 has no pyarrow or numpy.
- Both executables, and the corpus run below, are clean under AddressSanitizer and UBSan.
- Corpus (`oracle.py corpus SOURCE DIR`, then `oracle_tests --compare DIR`), shallow clones of
  2026-12-22: apache/parquet-testing, duckdb/duckdb `data/parquet-testing`, dask/fastparquet
  `test-data`. 921 files, no crash:
  - 316 equal to pyarrow cell by cell.
  - 14 differ, each examined, and this reader keeps its result: 8 INT96 columns beyond pyarrow's
    64-bit nanosecond range (it wraps; Spark's documented values match ours), 3 INTERVAL columns
    pyarrow returns as raw bytes, 1 legacy DECIMAL pyarrow reads as a plain integer, and 2 files with
    empty data pages where pyarrow stops early (their documentation gives our three rows).
  - 11 read here that pyarrow refuses (annotations that do not fit, 77-digit decimals, wide
    timestamps).
  - 580 rejected: 369 nested, 63 unsupported codecs, 52 not Parquet (Hadoop `.crc` files), 30
    encrypted, 4 over the row or cell limit, 2 without columns, 60 damaged on purpose or invalid.
    Four damaged files are rejected here although pyarrow reads them (a wrong total row count, a
    missing column metadata, a second dictionary page, contradictory page sizes), as are four with
    impossible times of day and two checksum mismatches, which pyarrow does not check by default.
- What the corpus changed: zero repetition levels in V2 pages of flat columns, V2 pages
  whose row count was left at zero (parquet-go), null pages in any
  codec, and UTC times that crossed midnight (a Redshift export) are accepted.

## Known gaps

1. ZSTD, the default of several writers, and LZ4_RAW and BROTLI need decoders.
2. Nested columns are refused as a whole; there is no option to convert only the flat ones.
3. No writer.
4. A file over 2,000,000 cells fails; there is no row or column selection.
5. ALP encoding (new) is not read.
