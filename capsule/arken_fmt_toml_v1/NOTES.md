# arken_fmt_toml_v1

TOML (`toml`, media type `application/toml`) over the ordered `data` model (`models/data.hpp`).
First-party code only, no third-party library.

- Read: all of TOML 1.0.0; TOML 1.1.0 with `toml_version=1.1`.
- Write: TOML 1.0.0 (also valid TOML 1.1.0).

## Reading

- Encoding: UTF-8, checked everywhere, comments included. A byte order mark is dropped. UTF-16
  and UTF-32 with a byte order mark are `unsupported_encoding`. LF and CR LF line ends; a lone CR
  and control characters are `invalid_character`.
- Strings: basic, literal and both multi-line forms, every escape, line continuation. CR LF inside
  a multi-line string is held as LF (`line_endings_normalized`), as Python's `tomllib` does.
- Integers: decimal, `0x`, `0o`, `0b`, underscores; outside signed 64 bits is `integer_range`.
- Floats: nearest double, exponents, `inf`, `nan` and their signs. Overflow is `number_range`;
  `numbers_underflowed_to_zero` and `numbers_rounded_to_double` (more than 17 significant digits)
  are counted.
- Dates and times: the four TOML kinds become `timestamp` with RFC 3339 text: `T` between date and
  time, upper-case `Z`, seconds present. Fraction digits and offsets stay as written. Dates are
  checked against the calendar. Second 60 (leap second) and year 0000 are accepted.
- Tables: headers, arrays of tables, dotted keys, inline tables, in the order they first appear. Every
  redefinition TOML forbids is `duplicate_key`, `duplicate_table` or `key_conflict` (extending an
  inline table, a static array or a plain value). Dotted keys may add to a table that exists only
  because a longer header named it (`[a.b.c]`, then `b.x = 1` under `[a]`), as `tomllib` allows.
- 1.1.0 adds line breaks, comments and a trailing comma in inline tables, `\e`, `\xHH` and times
  without seconds. With the default these are errors.
- Failures name line and column (in characters), never source content. A cut inside a value, key or
  header is `truncated`. TOML has no end marker, so a file cut exactly between two lines is a valid
  shorter document and cannot be detected.

## Writing

- UTF-8, LF, insertion order, but plain values come before nested tables in every table, because a
  header ends the table above it (`tables_moved_after_values` counts the tables this changed).
- Nested objects are `[tables]`; arrays that hold only objects are `[[arrays of tables]]`; objects
  inside other arrays are inline tables. A header is omitted when the headers below imply it.
  Arrays wider than 100 bytes are written one element per line.
- Doubles use the shortest text that reads back to the same bits and always keep a point or an
  exponent. The sign of NaN is kept, a NaN payload is not (`nan_payloads_dropped`).
- What TOML cannot hold:

| data | result |
| --- | --- |
| null member | dropped, `nulls_dropped` (option `nulls`) |
| null in an array | `null_in_array`, because dropping it would shift the array (option `nulls`) |
| bytes | base64 text, `bytes_as_base64` |
| unsigned integer above INT64_MAX | `integer_range` (option `large_integers`) |
| timestamp TOML has no literal for | text, `timestamps_as_text` |
| root that is an array | wrapped in the key `items`, `root_wrapped_in_key` (option `root_key`) |
| root that is a single value | `unsupported_root`, or wrapped when `root_key` is given |

- Results that lose data (nulls, large integers as floats, NaN payloads) add `lossy_output`.
- An empty table is written as one line break: the registry rejects an empty file.
- `duplicate_name`, `invalid_text` (not UTF-8), `invalid_model` and `depth_limit` reject models
  that break the data contract.

## Options

| option | values | default | where |
| --- | --- | --- | --- |
| `toml_version` | 1.0, 1.1 | 1.0 | input |
| `nulls` | drop_members, drop, empty_text, error | drop_members | output |
| `large_integers` | error, real, text | error | output |
| `root_key` | text | (see above) | output; no effect when the root is an object |
| `sort_keys` | boolean | false | output; code point order, every level |
| `multiline_strings` | boolean | false | output; text of a key that holds line feeds becomes `"""` |

## Limits

Source, output and model bytes and the node count (`maximumItems`; the root and implicit tables
count) come from the registry `Limits`. Nesting is at most 256 containers, the root included; an
array of tables is two levels. Model bytes count the parse tree, its key index, the resulting
model nodes and text, and are checked as nodes are created. Keys are found through an ordered
index, so no choice of names makes parsing quadratic. TOML has no signature: detection is a
complete parse of files up to 1 MiB that yields at least one key, so an INI or dotenv file that
also is valid TOML is detected as TOML; the file extension decides better.

## Proof

`tests/toml_tests.cpp` (CTest): 161,171 checks: exact values for every literal form, every
redefinition rule, every rejection, every limit at its boundary, truncation at every byte, 100,000
seeded mutations (survivors must round-trip), 20,000 generated models written and read back, and
every sample and option through the registry. Under AddressSanitizer both sweeps run at a
tenth of that length, because a full unoptimised run outlasts the CTest timeout.

`tests/oracle.py` (manual), run on 2026-12-22 with no unexplained difference:

- toml-lang/toml-test, list for 1.0.0: all 208 valid cases give the suite's tagged JSON and all 509
  invalid cases are rejected. List for 1.1.0 (`toml_version=1.1`): all 218 and all 502. No exceptions.
- 399 real files (Cargo, Clippy, Ruff, pip, Poetry, Helix, Alacritty themes, BurntSushi/toml):
  all accepted, equal to `tomllib`, and what the writer makes of them reads back equal in `tomllib`,
  with and without `multiline_strings`.
- 120,000 mutated documents: same verdict and values as `tomllib` (1.0.0). The only differences are
  by design: Python integers are unbounded, it turns overflow into infinity, and it has no leap
  second or year 0.

## Known gaps

- Comments are dropped and counted, never carried, also for toml -> toml. Number spellings
  (hexadecimal, underscores) and string styles are not carried either.
- Floats are doubles: digits beyond that are lost (counted).
- The writer has no TOML 1.1 output and never uses dotted keys or literal strings.
