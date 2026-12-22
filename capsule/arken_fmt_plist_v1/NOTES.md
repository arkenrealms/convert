# arken_fmt_plist_v1

Apple property lists (`plist`, extension `plist`, media type `application/x-plist`, family `data`)
over the ordered `data` model (`models/data.hpp`). XML and binary flavours, read and written.
First-party code only, no third-party library.

The reader detects the flavour from the content: `bplist` is binary, everything else is XML.

## Values

| property list | model | XML output | binary output |
| --- | --- | --- | --- |
| dict | object, order kept | `<dict>` | dict |
| array (binary: also set, ordered set) | array (`sets_as_arrays`) | `<array>` | array |
| string | text | `<string>` | ASCII, else UTF-16BE |
| integer | integer / unsignedInteger | `<integer>` | 1, 2, 4, 8 bytes; 16 above INT64_MAX |
| real (binary: 32 and 64 bits) | real | `<real>`, shortest exact digits | 64 bits |
| true, false | boolean | `<true/>`, `<false/>` | 0x09, 0x08 |
| date | timestamp, UTC | whole seconds | seconds since 2001-01-01 as a double |
| data | bytes | base64 | data |
| UID (binary) | `{"CF$UID": n}` | the same dict | UID |
| null (binary) | null | failure, see `null_values` | 0x00 |

`{"CF$UID": n}` with a non-negative integer and no other member becomes a UID in binary output, as
with Apple's tools.

## Reading XML

- Own bounded reader. UTF-8, UTF-16 and UTF-32 (with or without byte order mark), US-ASCII and
  ISO-8859-1 as declared. Other declarations are `unsupported_encoding`, also `UTF-16` on a file
  that is not UTF-16.
- The five predefined entities, character references, CDATA (also inside keys), comments,
  processing instructions, attributes. The last three are skipped and counted.
- The DOCTYPE, an internal subset included (`internal_dtd_ignored`), is skipped, never processed.
  Nothing is fetched or expanded; any other entity is `unsupported_entity`.
- A root value without `<plist>` is accepted. CR LF and CR become LF as XML demands.
- Integers: decimal or `0x`, signed, INT64_MIN to UINT64_MAX. Reals: decimal, `nan`, `inf`,
  `infinity` in any case; more than 17 digits (`numbers_rounded_to_double`) and underflow
  (`numbers_underflowed_to_zero`) are counted, overflow is `real_range`.
- Dates: `YYYY-MM-DDThh:mm:ssZ`; also fractions, numeric offsets (converted to UTC) and the shortened
  forms plistlib reads (`2004-01Z`, `dates_completed`). No offset at all is `invalid_date`.
- Data: strict base64 alphabet, white space anywhere. Missing or excess padding is accepted and
  counted (`base64_padding_repaired`): Apple's own published examples have it.
- Control characters other than NUL are not XML 1.0 but are kept and counted
  (`control_characters_read`): Apple's writer emits them and TextMate bundles contain them.
- More lenient than an XML parser: white space before the declaration, `--` in comments, `]]>` in
  text, the inside of the declaration and DOCTYPE, element attributes repeated.
- Rejected: unknown elements, text between elements, a dict without alternating key and value,
  several roots, trailing content, wrong nesting, invalid UTF-8.
- Failures name line and column.

## Reading binary

- `bplist00` and `bplist01`; offsets and references of 1 to 8 bytes. `bplist15`/`16`/`17` are different
  formats (`unsupported_version`).
- Every object must lie between the header and the offset table, as in Apple's reader; the offset
  table must fit before the trailer.
- 16-byte integers are read when the value fits 64 bits, else `integer_range`. UIDs up to 64 bits.
- UTF-8 stored behind the ASCII marker is read as UTF-8 and counted (`utf8_in_ascii_strings`); real
  files have it. UTF-8 strings (0x7n) are read. Half surrogate pairs: option `lone_surrogates`.
- Dates in the years 0000 to 9999, `NSDate.distantPast` and `distantFuture` included; the text has the
  fewest fraction digits that give the same double back, at most nine (`dates_rounded` otherwise).
- A container that contains itself is `cyclic_reference`. Shared objects are expanded at every use
  and charged to the limits each time.
- Objects never reached from the top are counted (`unreferenced_objects_dropped`).
- Rejected: URL, UUID, fill and unknown objects (`unsupported_object`), keys that are not strings.
- Failures name the byte offset.

## Writing

- XML: the layout of Apple's tools and plistlib (tabs, base64 lines of 76 columns less the indent).
  CR is written as `&#13;` so that it survives. Infinity is `+infinity`/`-infinity` as Apple writes it.
- Binary: `bplist00` with equal scalars and UIDs stored once, containers never shared; object order
  and integer widths of plistlib.
- Timestamps are converted to UTC. XML drops fractions of a second (`date_fractions_dropped`); a date
  or time without offset is taken as UTC (`dates_assumed_utc`); bare times, leap seconds and other text
  that is no point in time become strings (`timestamps_as_text`).
- NUL never goes into XML. Other control characters and U+FFFE/U+FFFF are `control_character` unless
  `control_characters=raw`; the binary flavour holds all of them.
- Repeated names, invalid UTF-8 and nesting beyond 256 in a model are typed failures.
- `lossy_output` is reported only when a null, fraction, offset or timestamp was changed.

## Options

| option | values | default | where |
| --- | --- | --- | --- |
| `duplicate_keys` | error, first, last | error | input; the survivor stays at the first position |
| `lone_surrogates` | error, replace | error | binary input |
| `format` | xml, binary | xml | output |
| `null_values` | keep, omit, empty_string | keep | output; `keep` fails for XML. Omitting shifts array indexes |
| `control_characters` | error, raw | error | XML output |
| `sort_keys` | boolean | false | output, code point order at every level |

## Limits

Source, output and model bytes and the value count come from the registry `Limits`; nesting is at most
256 containers and the recursion is bounded by it. Model bytes count value nodes at their allocated
capacity plus text and bytes and are checked before each allocation. Counts and offsets of binary
objects are checked against the object area before use. Repeated names are found by sorting.

## Proof

`tests/plist_tests.cpp` (CTest): 70,593 checks: every value form and rejection, all 64 offset and reference
width combinations, truncation at every byte of both flavours, 60,000 seeded mutations (typed failure or
a model that survives another round trip), each limit at its boundary, expansion bombs, registry routes
of both samples with every option. Also run with AddressSanitizer and UBSan, as was the corpus.

`tests/oracle.py` (manual, against Python 3.13 plistlib), run on 2026-12-22 with no unexplained
difference. Corpus: 2,801 files from shallow clones of libimobiledevice/libplist, 3breadt/dd-plist,
DHowett/go-plist, TooTallNate/node-plist, joeferner/node-bplist-parser, apple/swift-corelibs-foundation,
opensource-apple/CF, apple/device-management, ProfileCreator/ProfileManifests, munki/munki,
sparkle-project/Sparkle, tuist/XcodeProj, GitHawk, OpenCorePkg, SwiftDate, iTerm2-Color-Schemes,
three TextMate bundles and a few smaller ones.

- 2,478 files read by both with equal values (2,396 XML, 82 binary). Two of them (XML) need
  `duplicate_keys=last` and one `lone_surrogates=replace`.
- 12 files read here but not by plistlib: UTF-16 and UTF-32 without byte order mark or UTF-32 (6), control
  characters from TextMate (4), UTF-8 behind the ASCII marker (2, one written by iTunes).
- 3 files read by plistlib but not here, all malformed on purpose: a sharing bomb (`item_limit`),
  a non-string key, an offset table that overlaps the trailer.
- 308 rejected by both: 230 are OpenStep text (`.strings` files mostly), the rest crash inputs and
  broken test files.
- All 2,478 rewritten in both flavours and read back equal by plistlib (two hold control characters and
  are refused as XML). Byte-identical to plistlib's writer: 2,473 of 2,476 XML (the others hold infinities)
  and 2,468 of 2,478 binary (the others share containers in the source, or hold `{CF$UID: true}`).
  25 of the 82 binary files come back byte-identical to the original.
- 20,000 generated documents: read equal from both flavours, and 80,000 rewrites read back equal; all
  XML byte-identical to plistlib. Binary differs only where plistlib repeats equal UIDs.
- 20,000 mutated documents: equal wherever both accept (2,894). Verdict differences are the lenient and
  strict choices above.

plistlib stores -0.0 as 0.0 when both occur in one binary file; this capsule keeps them apart.

## Known gaps

- OpenStep/GNUstep text property lists (`{ key = value; }`, `.strings`, `project.pbxproj`) and JSON ones are
  `unsupported_variant`.
- Integers beyond 64 bits have no place in the model.
- XML encodings beyond those listed (Shift_JIS, Mac Roman, windows-1252).
- NSKeyedArchiver archives are converted as the property lists they are; the object graph is not decoded.
- An XML dict `{"CF$UID": n}` that is not meant as a UID becomes one in binary output (also with
  Apple's tools).
- Clang 18 with libstdc++ 13 does not compile the shared `models/data.hpp` in C++20 (`Member` is incomplete
  where `Value` is defined); GCC does. That header belongs to the converter, not to this capsule.
