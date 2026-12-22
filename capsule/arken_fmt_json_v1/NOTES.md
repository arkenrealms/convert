# arken_fmt_json_v1

The JSON family over the ordered `data` model (`models/data.hpp`). First-party code only, no
third-party library. `src/identifier_ranges.hpp` is generated from the Unicode 15.1 general
categories (Python `unicodedata`; Unicode License v3, permissive).

| format | extensions | read | write |
| --- | --- | --- | --- |
| `json` (registered by the built-in table owner; this capsule adds routes) | | json -> data | json <- data, and a direct json -> json formatter |
| `json5` | `json5` | JSON5 1.0.0 | plain JSON; `NaN`, `Infinity`, `-Infinity` where the data holds them |
| `jsonc` | `jsonc` | JSON, `//` and `/* */` comments, one trailing comma | plain JSON |
| `ndjson` | `ndjson`, `jsonl` | one strict JSON value per line -> array | array -> one minified line per element |

## Reading

- `json`: exactly RFC 8259. `jsonc` relaxes only comments and a single trailing comma. `json5` is
  the whole specification: Unicode white space, ES5.1 identifier names (with `\uXXXX`), both
  quotes, `\v \0 \xHH`, line continuations, hexadecimal, signs, `.5`, `5.`, `NaN`, infinities.
- `ndjson`: LF or CR LF; blank lines are skipped and counted; a value may not span lines.
  Lines are not JSONC: comments are rejected. The outer array counts as one nesting level.
- Encoding: UTF-8 (a byte order mark is dropped), or UTF-16/UTF-32 with a byte order mark.
  UTF-16/32 without one is `unsupported_encoding`; malformed text is `invalid_utf8`, also inside
  comments.
- Numbers: integers that fit int64 or uint64 are exact. Any other number is the nearest double:
  `large_integers_as_real`, `numbers_rounded_to_double` (more than 17 significant digits, or fewer when the double does
  not give the same digits back, as for `9007199254740993.0` or `3e-324`) and
  `numbers_underflowed_to_zero` are reported; overflow is `number_range`. `-0` is the double
  -0.0, so its sign survives. A literal with a fraction or an exponent is always a double.
- Repeated member names are `duplicate_name` unless `duplicate_keys` picks one; the survivor
  stays at the position of the first occurrence and the others are counted.
- Escaped half surrogate pairs are `lone_surrogate` unless `lone_surrogates=replace`.
- Failures name line and column (in characters), never source content.

## Writing

UTF-8, LF, insertion order, `"key": value` layout identical to Python's `json.dumps(indent=n)`
plus a final newline; `indent=0` is minified without one. Doubles use the shortest text that
reads back to the same bits; a whole double keeps `.0` or an exponent so that it stays a double.
Bytes become base64 text (`bytes_as_base64`) and timestamps become text (`timestamps_as_text`).
The encoders are not flagged `lossy` for that: the counts say when it happened.
NaN and infinities are `non_finite_number` outside `json5`. Invalid UTF-8, repeated names and
nesting beyond 256 in a model are typed failures.
An empty array has no NDJSON lines (`empty_output`; the registry cannot return an empty file);
a non-array becomes a single line.

## Direct json -> json

Pretty-print, minify or normalise without a table. By default every number literal is kept as
written (`1.50`, `1E400`, 30-digit integers); `numbers=normalize` applies the number policy
above. String escapes are rewritten in their shortest form.

## Options

| option | values | default | where |
| --- | --- | --- | --- |
| `indent` | 0-8 | 2 | json, json5, jsonc output |
| `sort_keys` | boolean | false | every output; code point order, every level |
| `ascii_only` | boolean | false | every output; also escapes U+007F |
| `duplicate_keys` | error, first, last | error | every input |
| `lone_surrogates` | error, replace | error | every input |
| `large_integers` | real, text, error | real | every input except the direct route |
| `numbers` | preserve, normalize | preserve | direct json -> json |

## Limits

Source, output and model bytes and the node count come from the registry `Limits`. Nesting is at
most 256 containers. Model bytes count value nodes at their allocated capacity, including the old
block while a vector grows, plus text, and are checked before each allocation. Repeated names are
found by sorting, so no choice of names makes the check quadratic. `ndjson` detection looks at
the first 1 MiB; `json5` and `jsonc` have no signature and are detected by a complete parse of
files up to 1 MiB that plain JSON (and, for json5, JSONC) does not accept.

## Proof

`tests/json_tests.cpp` (CTest): 3,161 checks plus 160,000 seeded mutations, truncation of each
dialect at every byte, every limit at its boundary, 20,000 random doubles bit for bit, and every
sample through every registry route. Also run with AddressSanitizer and UBSan.

`tests/oracle.py` (manual), run on 2026-12-22 with no unexplained difference:

- nst/JSONTestSuite `test_parsing`: all 95 `y_` accepted and equal to Python's parse, all 188
  `n_` rejected. Two `y_` files (`y_object_duplicated_key`, `..._key_and_value`) need
  `duplicate_keys=last`: by default repeated names are rejected, as the data model requires.
- The 35 `i_` files: accepted are the underflows (`double_huge_neg_exp`, `real_underflow`), the
  integers beyond 64 bits (`too_big_neg_int`, `too_big_pos_int`, `very_big_negative_int`),
  `UTF-16LE_with_BOM` and `UTF-8_BOM_empty_object`. `number_range`: 5 overflows. `lone_surrogate`:
  10 (all accepted with `lone_surrogates=replace`). `invalid_utf8`: 10. `unsupported_encoding`: 2
  (UTF-16 without BOM). `depth_limit`: `500_nested_arrays`.
- json5/json5-tests: 83 valid files accepted, 31 invalid files rejected (the two `todo` files
  with Unicode names included).
- 2,015 real and adversarial `.json` files (33 MB; simdjson-data, nativejson-benchmark,
  tsconfig/bases): same verdict as Python on every file; 235 equal, 1,772 rejected by both (nearly
  all are simdjson's deliberately broken files), 7 with doubles out of range, 1 beyond depth 256.
  4 NDJSON files, including 793 real records.
- 120,000 generated and mutated documents against Python `json`: same verdicts and values.
  23,928 layouts byte-identical to `json.dumps`.
- About 54,000 JSON5 documents against the `json5` reference package and 27,000 JSONC documents
  against VS Code's `jsonc-parser`: same verdicts and values, except that JavaScript turns
  overflowing literals into Infinity where this capsule reports `number_range` (3).

## Known gaps

- Comments are dropped and counted, never carried, also for jsonc -> jsonc and json5 -> json5.
- Outside the direct route, numbers beyond 64-bit integers and doubles lose digits (reported);
  the data model has no decimal type. `large_integers=text` keeps the digits of integers.
- The registry's default of 1,000,000 values rejects larger documents (`item_limit`).
- RFC 7464 JSON text sequences and concatenated JSON without line breaks are not read.
