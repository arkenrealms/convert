# arken_fmt_binser_v1

MessagePack (`msgpack`: `.msgpack`, `.mpk`), CBOR (`cbor`: `.cbor`) and BSON (`bson`: `.bson`), model kind
`data`, family `data`. First-party code only, no third-party dependency.

## Types the tree has no kind for

They become small carrier objects, and the writer of the same format turns them back
(`extended_types=false` writes them literally). A source object that happens to have exactly such a
shape is indistinguishable from a carrier and is written as the special type.

| Format | Carriers |
| --- | --- |
| MessagePack | `{$ext: type, data: bytes}` |
| CBOR | `{$tag: number, value: item}`, `{$simple: number}` |
| BSON | `{$oid: hex}`, `{$binary: bytes, subType: n}`, `{$regularExpression: {pattern, options}}`, `{$timestamp: {t, i}}`, `{$code[, $scope]}`, `{$symbol}`, `{$dbPointer: {$ref, $id}}`, `{$minKey: 1}`, `{$maxKey: 1}`, `{$date: ms}` outside years 0-9999, `{$numberDecimal: text}` with `decimal128=object` |

The BSON writer also accepts the MongoDB Extended JSON v2 spellings (`$numberInt`, `$numberLong`,
`$numberDouble`, `$numberDecimal`, `$date`, `$binary: {base64, subType}`, `$undefined`). An object whose
content is not valid for its name (for example a decimal that does not fit exactly) stays a document.

## Read

- All: one top-level value; `sequence=reject|auto|array` admits several (MessagePack streams, CBOR
  sequences, mongodump files). Default `reject`, for BSON `auto`: more than one document reads as an array.
  Repeated names are rejected unless `duplicate_keys=first|last` (dropped ones are counted).
  UTF-8 is strict.
- MessagePack: every type. Extension -1 becomes a timestamp; a malformed one, or one outside years
  0-9999, stays `{$ext: -1}` and is counted. `invalid_text=bytes` reads pre-2013 raw strings that are not UTF-8.
- CBOR: RFC 8949, definite and indefinite lengths, half/single/double. Tags 0 and 1 become timestamps,
  100 and 1004 dates, 2 and 3 integers. Beyond 64 bits: decimal text, or `{$tag: 2|3}` with `bignums=tag`
  (always above 512 bytes, because decimal conversion is quadratic). 21-23 (encoding hints) and 55799 are
  dropped and counted. Any other tag is kept (`unknown_tags=keep|drop|reject`), as is a known tag with
  content that does not fit it (`tags_with_unexpected_content`). Undefined becomes null (counted).
- BSON: every element type including deprecated ones. Decimal128 as text by default; NaN payloads and
  non-canonical coefficients are counted in `decimals_canonicalized`. Undefined becomes null (counted).
  Array index names are ignored (counted when they are not 0, 1, 2, ...).
- Map keys that are not text (MessagePack, CBOR) become text and are counted, or fail with
  `non_text_keys=reject`: integers in decimal, floats with a point or exponent, `true`/`false`/`null`, bytes as
  base64url, arrays and maps as compact JSON of at most 64 KiB. A collision is a duplicate key.

## Write

- MessagePack: shortest integers and lengths, str and bin kept apart, float 64 (`floats=smallest`: float 32
  when exact), timestamps as extension -1 in the shortest of its three forms.
- CBOR: core deterministic encoding (shortest integers and floats, definite lengths, keys in bytewise order
  of their encoding; `key_order=source` keeps the order). Timestamps as tag 0 with the text unchanged apart
  from upper-case T and Z, or `timestamps=epoch` as tag 1; bare dates as tag 1004. NaN is always `f97e00`; other
  NaN payloads are counted in `nan_payloads_dropped`.
- BSON: int32 when it fits, else int64 (`integers=int64`); integers above int64 fail unless
  `large_integers=decimal128`; datetimes hold milliseconds. The top level must be an object:
  `top_level=wrap` writes `{value: ...}`, `top_level=sequence` writes an array of objects as consecutive documents.
- Offsets are applied where only an instant is stored (`timestamp_offsets_normalized`), lost precision is
  counted (`timestamps_rounded`), and local date-times, dates and times become text (`timestamps_as_text`);
  the last two set `lossy_output`. So do the losses of a reader: sub-nanosecond CBOR timestamps, `duplicate_keys=first|last`
  that dropped a value, and `unknown_tags=drop` that dropped a tag.

## Limits and failures

256 nested levels (containers, tags and carriers; the model's own limit), item, model, source and output
budgets of the registry checked before allocation. Codes: `truncated`, `invalid_data`, `invalid_utf8`,
`trailing_data`, `duplicate_key`, `non_text_key`, `key_limit`, `unsupported_tag`, `depth_limit`, `item_limit`,
`model_limit`, `source_limit`, `output_limit`, `length_limit`, `root_not_document`, `integer_range`,
`invalid_name` (NUL in a BSON name), `invalid_options`, `allocation_failed`.

Known limits of the profile: 64-bit integers below 2^31 come back from BSON to BSON as int32; big integers
read as text are written as text unless `bignums=tag`; float width, over-long encodings and CBOR indefinite
lengths are not remembered; comparable tags such as 4 and 5 (decimal fractions) or 37 (UUID) are kept, not
interpreted. `deep_nested.bson` (mongo-tools) is deeper than 256 levels and is rejected.

The formats have no mandatory signature. The sniffers accept a file only when a container is at the top and
a structural walk ends exactly at the end of the file (or CBOR tag 55799 leads), so a tiny file can match
both MessagePack and CBOR.

## Proof

`tests/binser_tests.cpp`: vectors for every type and boundary, all 63,488 non-NaN half floats, malformed
input, options, limits at their boundary, every truncation of every sample, 360,000 seeded mutations
(92,357 accepted and carried through all three writers and back, 267,643 rejected with typed failures).
Also clean under AddressSanitizer and UndefinedBehaviorSanitizer.

`tests/oracle.py` (run by hand; msgpack 1.2.4, cbor2 6.3.0, pymongo 4.20.3), 0 problems:

- cbor/test-vectors appendix_a.json: 82 of 82 (59 byte-identical; the others are re-encodings with the same
  meaning; `f818` is RFC 7049 only and is rejected as RFC 8949 requires).
- cbor-wg/cbor-test-vectors: 1,165 spike vectors, 47 bad ones (two of them, dates with a map inside, are kept as
  tags and counted instead of rejected).
- kawanet/msgpack-test-suite: 233 encodings, 172 also compared as values through CBOR.
- mongodb/specifications bson-corpus: 735 documents, the 721 non-lossy ones also from canonical Extended
  JSON to the exact canonical bytes; all 75 decode errors and 131 decimal128 parse errors rejected.
- 2,000 random trees for each of the 9 directions, written by one library and read back by another;
  MessagePack output equals msgpack-python's bytes and CBOR output cbor2's canonical bytes.
- Real files (ipld/codec-fixtures, mongo-tools, mongo-c-driver, msgpack-tools, cbor-wg): BSON 113 equal and
  32 corrupt ones refused by both; CBOR 252 equal (236 byte-identical); MessagePack 8 equal, and 3 with
  negative extension types that only msgpack-python refuses. One CBOR file whose keys collide as text is
  rejected (`duplicate_key`).
