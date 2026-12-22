# arken_fmt_yaml_v1

YAML (`.yaml`, `.yml`), media type `application/yaml`, family `data`, model kind `data`
(`models/data.hpp`). Contract: `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`.

## Reading

YAML 1.2 with the core schema. The pinned libyaml scanner and event parser produce events; this
capsule builds a node graph per document and then expands it into the value tree.

- UTF-8, UTF-16 and UTF-32, with or without a byte order mark (detection table of YAML 1.2).
  Invalid sequences are rejected.
- Block and flow collections, plain, quoted, literal and folded scalars, `%YAML` (any 1.x), `%TAG`,
  reserved directives (ignored), bare and explicit documents, omitted keys and values. JSON is
  read as YAML, tab-indented JSON and surrogate-pair escapes included.
- Plain scalars: `null ~` and empty, `true false`, decimal, `0o` and `0x` integers, floats, `.inf`,
  `.nan`. Integers outside int64/uint64 become the nearest real, and reals outside the double range
  become infinity or zero; both are counted (`numbers_approximated`).
- Tags `!!str !!int !!float !!bool !!null !!binary !!timestamp !!merge !!map !!seq !!set !!omap
  !!pairs`, and `!` for "string". Content that does not match its tag is a failure. `!!bool` accepts the
  1.1 words. `!!set` is a mapping of nulls, `!!omap`/`!!pairs` are lists. Timestamps are normalised to RFC 3339.
- Application tags (`!Ref`, `!!python/...`) are dropped and the content is kept, scalars as text;
  counted in `unknown_tags_dropped`.
- Anchors and aliases are copied into the tree. Merge keys: a mapping's own values win; in a list the
  first mapping wins; of several `<<` the later wins (as in PyYAML). Inherited keys take the place of `<<`.
- Keys are text. Other scalar keys keep their source spelling (null is `null`), counted in
  `non_string_keys_stringified`.

Options: `document` (zero-based index, or `all` for an array; default `0`), `yaml11_booleans`,
`merge_keys` (default true), `timestamps` (plain YAML timestamps; default text, as in the core schema),
`unknown_tags` = `ignore|reject`.

Report: `documents`, `document`, `documents_not_converted`, `comments_dropped`, `aliases_expanded`,
`merge_keys_expanded`, `non_string_keys_stringified`, `unknown_tags_dropped`, `numbers_approximated`.
Scalar and collection styles are not counted: they carry no data. Every document of a stream is checked
for syntax, aliases and tags; duplicate and merge keys are checked in converted documents only.

Rejected (typed): `syntax_error` (with the line and the parser's reason), `invalid_encoding`,
`duplicate_key`, `complex_key` (a collection as key), `recursive_alias`, `undefined_alias`, `invalid_merge`,
`invalid_tagged_value`, `unsupported_tag`, `document_missing`, `directive_limit` and the limits below.

## Limits

Registry limits for source, output, model bytes and items. Items bound three things separately: nodes
in the stream, nodes after alias expansion, and entries visited by merges; expansion is charged before
it allocates, so alias bombs stop at the budget. Depth 256 (syntax, alias chains, merge chains, writer).
64 `%TAG`/`%YAML` directives per block and 4096 bytes per directive (libyaml compares each `%TAG` with all
earlier ones and copies its prefix into every tag that uses it); text lines at column 0 that start with these
names count too. A key must end within 1024
characters of its start, also in flow mappings, where YAML 1.2 has no such limit.

## Writing

First-party deterministic emitter: block style, `indent` 2..8 (default 2), lists indented under their
key, `[]`/`{}` for empty collections. A string is plain unless a YAML 1.2 or 1.1 reader would type or parse the
plain form differently (`yes`, `0123`, `12:30:45`, `2001-01-01`, `=` ... are quoted); then single quotes, or
double quotes when it needs escapes. Multi-line text is a literal block (`|`, `|-`, `|+`, with an
indentation digit when needed) unless a block cannot hold it. Reals are the shortest round-trip digits
with a `.`; keys over 1000 bytes use `? key`. Bytes are `!!binary`, counted in `binary_values`. Timestamps are
plain; a time without a date has no YAML type and is written as quoted text (`times_written_as_text`).
`document_stream=true` writes a top-level list as one document per item. Rejected: invalid UTF-8,
malformed timestamps, duplicate names, depth above 256.

## Third-party code

libyaml 0.2.5, MIT, recipe `libyaml-0.2.5-v1`: `api.c`, `reader.c`, `scanner.c`, `parser.c` only (no loader,
dumper or emitter). Stock libyaml is a YAML 1.1 parser; against the YAML test suite it
rejected 50 valid cases, misread 3 and accepted 16 invalid ones. The recipe replaces four files (`yaml.h`, `yaml_private.h`,
`scanner.c`, `parser.c` under `patches/generated/libyaml-0.2.5/`) with these changes:

- Only CR and LF are line breaks (NEL, U+2028 and U+2029 are content).
- Tabs separate tokens anywhere and are an error only where they would act as indentation.
- `#` starts a comment only after white space; only a comment may follow `...`.
- Anchor names take every character except white space and flow indicators.
- Flow context: `? : -` start plain scalars when content follows; `"key":value`; `:` before an indicator
  ends a plain scalar; keys of a flow mapping may span lines.
- Omitted keys (`: value`) in block mappings, flow mappings and flow sequences.
- Block scalars: top-level content may start in column 0; indentation comes from the first non-empty line;
  a deeper leading blank line is an error; a leading tab after the indentation is content.
- Reserved directives are skipped; any `%YAML 1.x`; a directive after a document needs `...`; bare
  documents may follow `...`; a byte order mark has no width.
- `\uD83D\uDE00` escape pairs are joined.

## Evidence

`tests/yaml_tests.cpp` (exact values, failures, limit boundaries, 20,000 random round trips, truncation at
every byte, 25,000 seeded mutations, registry routes) also runs clean under AddressSanitizer and UBSan,
there with 60,000 mutations.
The mutation sweep found an endless token loop at the end of an unclosed flow mapping, introduced by the
multi-line key change and fixed there.

YAML test suite (`tests/suite.py`, yaml/yaml-test-suite data branch `6ad3d2c`), 402 cases: 277 of 279 with
JSON are equal; 89 of 94 error cases are rejected; of 29 valid cases without JSON 13 are read, 15 are rejected
as `complex_key` and 2JQS as `duplicate_key` (two omitted keys). Exceptions:

- JEF9/02 and L24T/01: a block scalar whose last line is only spaces without a final line break. The suite
  adds a line break that is not in the file.
- 9C9N, VJP3/00, Y79Y/003 (flow collection lines) and QB6E, DK95/01 (quoted scalar lines) indented no deeper
  than their parent are accepted on purpose: real files close `[`...`]` in column 0, other parsers read them,
  and the data is unambiguous.

PyYAML 6.0.3 (`tests/oracle.py`), both directions. 1,548 files from ansible/ansible-examples, docker/awesome-compose,
aws-cloudformation-templates, kubernetes/examples, kube-prometheus, OAI/learn.openapis.org,
actions/starter-workflows, jbeder/yaml-cpp and SchemaStore/schemastore, at most 40 per directory:

- 1,536 read equal; 11 are rejected by both (5 complex keys, 5 duplicate keys, 1 syntax error); 1 differs
  because PyYAML keeps a mid-file byte order mark in a key.
- All 1,535 files with documents, rewritten with indent 2 and 4, load equal in stock PyYAML and here.
- 5,294 seeded random values dumped by PyYAML or as JSON: 5,285 equal both ways, 9 rejected (7 hold a raw
  U+FFFF, which YAML does not allow; 2 have keys over 1024 characters). Skipped: 88 whose spelling differs
  between YAML 1.1 and 1.2 or that hold a raw DEL, 618 not expressible in JSON.

## Known gaps

1. Comments, styles and anchors are not carried (counted or expanded): the data model has no place for them.
2. Collections as mapping keys and recursive structures are rejected.
3. YAML 1.1 numbers (`0777` octal, `1_000`, `12:30:45`, `0b1`) follow the 1.2 core schema: 777, text, text, text.
4. `*name: value` without a space names the anchor `name:` as YAML 1.2 says; 1.1 parsers read `name`.
5. JSON with raw DEL, U+FFFE or U+FFFF characters or keys over 1024 characters is rejected.
6. A `%TAG` directive applies to its own document only, so multi-document Unity scenes that declare it once are rejected.
