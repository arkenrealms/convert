# arken_fmt_avro_v1

Apache Avro object container files (`.avro`), media type `application/avro`, family `data`.
Decode only, into the `data` model (an array of the file's values, records as objects) and the
`table` model (flat record schemas). Contract: `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`.

## Profile

**Container.** Magic `Obj\x01`; the metadata map (plain or sized item blocks); `avro.schema`
(required); `avro.codec` (absent or empty means `null`); other entries are counted
(`metadata_entries_dropped`), not carried. Every block's count and size are checked against the
file, its 16-byte sync marker is compared, and its records must use exactly the bytes it holds.
A file without blocks is an empty array. The format has no end marker: a file cut exactly
between two blocks is a valid shorter file and cannot be detected; every other cut is `truncated`.

**Codecs.** `null`; `deflate` (raw deflate through the pinned stb inflater); `snappy` (own decoder).
The four trailing bytes of a snappy block are the big-endian **CRC-32** (the zlib polynomial) of
the uncompressed data, as the Avro specification says and real files confirm; it is not CRC-32C.
Some Python writers leave the first three bytes of the zlib Adler-32 after the deflate stream;
that trailer (three or all four bytes) is accepted when it matches the output, other trailing bytes are
`corrupt_data`. `bzip2`, `xz`, `zstandard` and unknown codecs are `unsupported_codec`, naming the codec.

**Schema.** Own bounded JSON reader (RFC 8259, plus bare `NaN`/`Infinity` defaults; a repeated
attribute: the last wins). Primitives, `record`/`error`, `enum`, `array`, `map`, unions, `fixed`,
namespaces, references by short or full name, recursion, and `{"type": {"type": ...}}` wrappers.
An identical repeated `fixed`/`enum` definition (logical type included) is accepted (Iceberg writers emit it); any other
redefinition, undefined names, repeated fields and a union directly inside a union are
`invalid_schema`. Names outside the specification's grammar are accepted and counted
(`nonstandard_schema_names`). Docs, aliases, defaults and custom attributes do not affect decoding
the writer's data and are not carried into the model.

**Values.**

| Avro | data model | table cell |
| --- | --- | --- |
| null / boolean / int, long | null / boolean / integer | empty / boolean / number |
| float, double | real (exact widening; NaN and infinities kept) | number, shortest text that reads back; `NaN`, `Infinity`, `-Infinity` as text |
| string, enum | text (strict UTF-8) | text |
| bytes, fixed | bytes | base64 text (`binary_cells_base64`) |
| array / map, record | array / object (duplicate map keys are rejected) | not admitted, see below |
| union | the branch value; for several non-null branches the branch name is lost (`union_branch_names_dropped`) | same |
| decimal (bytes, fixed), big-decimal | exact decimal text | number |
| uuid (string, fixed 16) | text (string form not validated) | text |
| date, time-millis/-micros | timestamp `YYYY-MM-DD`, `hh:mm:ss[.fff[fff]]` | date |
| timestamp-millis/-micros/-nanos | timestamp, RFC 3339 UTC with `Z` | text (the table date grammar has no zone) |
| local-timestamp-millis/-micros/-nanos | timestamp without zone | date |
| duration (fixed 12) | ISO 8601 text, `P1M2DT3.004S` | text |

A fraction has the unit's full precision, or is left out when zero. A date outside years 1-9999 or
a time outside one day stays an integer and is counted (`dates_out_of_range_kept_as_integers`). A
decimal with more digits than its precision is kept and counted (`decimals_over_precision`).
Unknown or invalid logical types are ignored as the specification requires, and counted
(`logical_types_ignored`).

**Table.** The root must be a record (`not_records`). Fields are scalars or unions of scalars and
null; the first row holds the field names. Anything else is `nested_schema`, naming the field.
Option `flatten` (boolean, default false) expands record fields, also behind a union with null,
into `outer.inner` columns one level deep; a null record gives empty cells.

**Report.** `schema_name` (or the root type), `codec`, `blocks`, `records`, table `columns` and
`flattened_fields`, and the counters above when they are not zero.

## Limits

Source, model bytes and items come from the registry (data family: 64 MiB, 512 MiB, 1,000,000).
An item is a value node, or a table cell including the header, or one flattened record without fields in one row; blocks have the same bound. Model
bytes count nodes, repeated field names and text. Decompressed bytes are bounded separately, per block and in
total, by the model budget: `expansion_limit`. Schema: 4 MiB, 262,144 JSON values, JSON depth 256,
full type names of 1,024 bytes (each nested type repeats its inherited namespace).
Value depth 256. 4,096 metadata entries. 16,384 columns. A decimal has at most 512 significant bytes, a
big-decimal scale is within +-4096. Peak memory can reach about the model budget (twice that while an
array grows) plus one decompressed block. The deflate buffer grows fourfold until the block fits, because the
container does not store the decompressed size.

## Failures

`source_limit`, `truncated`, `wrong_magic`, `unsupported_version`, `invalid_metadata`,
`missing_schema`, `invalid_schema`, `schema_limit`, `depth_limit`, `unsupported_codec`,
`sync_mismatch`, `invalid_block`, `corrupt_data`, `checksum_mismatch`, `expansion_limit`,
`item_limit`, `model_limit`, `invalid_value`, `value_limit`, `invalid_utf8`, `duplicate_key`,
`not_records`, `nested_schema`, `duplicate_column`, `column_limit`, `allocation_failed`.

## Third party

stb_image 2.30 (recipe `stb-image-2.30-v1`, MIT or public domain), inflate only, private instantiation.

## Proof

- `avro_tests`: exact values for every type, logical type and codec element, every rejection,
  limits at their boundary, truncation at every prefix and 20,000 seeded mutations for each codec,
  determinism, and the registry route for every sample.
- `oracle_tests` runs `tests/oracle.py` (fastavro 1.14.0 with cramjam; test only, reported as skipped when
  absent): 384 fixtures written at test time (120 random nested schemas and nine more shapes, each with
  null, deflate and snappy) decode to the values that fastavro reads back; 54 of them also as
  tables, compared cell by cell. A 600 MiB deflate bomb, bzip2 and xz are refused.
- Corpus, not committed: shallow clones below `/tmp/arken-scratch/corpus/avro` (`--corpus DIR`
  selects another place) of apache/avro, arrow-testing, arrow-rs, spark, iceberg-python, iceberg-rust,
  iceberg-go, beam, drill, ClickHouse, trino, duckdb-avro, fastavro, goavro, hamba/avro, avsc, polars
  and kylo. 384 files:

| Files | Oracle | Capsule |
| --- | --- | --- |
| 344 | reads | same values (127 also as tables, equal to the data model) |
| 4 | reads | `unsupported_codec` (bzip2, xz) |
| 1 | reads | `item_limit` (a 17 MB file with more than 1,000,000 values) |
| 2 | refuses | reads: binary user metadata (apache/avro `syncInMeta.avro`), repeated identical decimal (iceberg-rust) |
| 33 | refuses | refuses, typed: 5 zstandard, 28 damaged, truncated, encrypted or not Avro |

The corpus led to the Adler-32 trailer rule and to accepting repeated identical definitions.

## Known gaps

1. bzip2, xz and zstandard blocks (zstandard is common in recent Iceberg manifests).
2. The data model keeps every value in memory and repeats field names per record, so large files
   reach `item_limit`.
3. No writer; no reader-schema resolution; single-object encoding and bare datums (no container)
   are not recognised.
4. Union branch names and the schema itself are not carried.

## Toolchains

Tests pass with GCC 13 in Release and under AddressSanitizer plus UndefinedBehaviorSanitizer. With
Clang and libstdc++ in C++20 mode the shared header `arken_file_conversion_v1/models/data.hpp` does
not compile (`std::vector<Member>` is used in-class while `Member` is incomplete), so this capsule
cannot be built with Clang until that header changes.
