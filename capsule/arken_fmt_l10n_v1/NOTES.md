# arken_fmt_l10n_v1

Localisation files over the `table` model, family `localisation`. No third-party code; own
bounded XML and JSON readers (no DTD, no external or custom entities, no recursion).

| id | extensions | media type | read | write |
| --- | --- | --- | --- | --- |
| `po` | po, pot | text/x-gettext-translation | yes | yes (`language`) |
| `mo` | mo | application/x-gettext-mo | yes | no |
| `xliff` | xlf, xliff | application/xliff+xml | 1.0-1.2, 2.0-2.2 | 1.2, 2.0 (`version`, `language`, `source_language`) |
| `resx` | resx | application/x-microsoft-resx | yes | yes |
| `strings` | strings | text/x-apple-strings | yes | yes (`utf16`) |
| `androidxml` | strings.xml | application/xml | yes | yes |
| `arb` | arb | application/arb+json | yes | yes (`language`) |

`androidxml` is meant to be selected explicitly, but the registry rejects a format without an
extension. It therefore declares the compound extension `strings.xml`, which matches only names
such as `app.strings.xml`; a file called `strings.xml` or `x.xml` still infers nothing from here.

## Columns

Readers always return the header row `key, source, target, context, comment, plural_index, flags`.
Writers find columns by name (ASCII case-insensitive, any order). `key` is always required;
`po`, `resx`, `strings`, `androidxml` and `arb` also require `target`, `xliff` requires `source`.
A missing one is `missing_column` and names the column; a repeated one is `duplicate_column`;
unknown columns and wholly empty rows are ignored and counted.

- **po, mo**: `key` msgid, `source` msgid (msgid_plural for plural rows), `target` msgstr, `context`
  msgctxt. One row per plural form with `plural_index` 0, 1, ...; comment and flags stand on the
  first form. The header entry is a row with an empty key and source. `comment` has one line per
  comment line: extracted comments are plain, translator comments keep `# `, references `#: `,
  previous strings `#| ` (an extracted comment that starts with such a marker is kept as `#. ...`).
- **xliff**: `key` resname (1.x) or name (2.x), else id; `comment` notes joined by a line feed; `flags`
  `approved`, `translate=no`, `state=...` and whatever was written there by this capsule. `context` is
  the original file name when there are several `file` elements. Context, plural index and other
  flags are written as context groups `x-gettext-msgctxt`, `x-plural-index`, `x-flags` (1.2) or notes
  with a category (2.0) and read back. `fuzzy` also writes `state="needs-review-translation"`.
- **resx, strings, androidxml, arb** hold one value per key: it is read into `target`, `source` stays
  empty. Writers take `target`, or `source` when the target is empty (`values_from_source`).
- **androidxml**: `plural_index` is the quantity; array items are `name[0]`, `name[1]`, ... with flag
  `array`. Flags: `translate=no`, `formatted=false`, `product=...`, `reference` (`@string/x`).
- **arb**: `comment` is the description, `context` the context of `@key`; `@@locale` and other string
  globals are rows whose key starts with `@@`.

## Read profile

- PO: multi-line strings, all C escapes (octal and hexadecimal bytes are in the file's encoding), CRLF,
  BOM, `#=` flags, several tokens per line. UTF-8, ASCII, ISO-8859-1, ISO-8859-15, Windows-1252 by
  the header's charset. Obsolete `#~` entries are dropped and counted. Duplicates are kept and counted.
- MO: little- and big-endian, revisions 0/1 (minor 0/1; system-dependent strings are counted, not read).
  Offsets, lengths and terminators are checked; shared strings are charged to the model limit per copy.
- XLIFF: nested groups; inline markup is reduced to its text (`equiv-text` for x/bx/ex; `equiv`, else
  `disp`, for ph/sc/ec); translate-toolkit's `x-gettext-plurals` groups become plural rows; 2.x segments of a unit
  are joined, except units of the plural/gender/select module (`pgs:switch`), which give one row per case.
  alt-trans, seg-source, headers, skeletons and foreign elements are dropped and counted.
- RESX: string entries (no type, or System.String). Typed/mimetype, metadata and assembly entries counted.
- .strings: UTF-8, UTF-16 LE/BE with or without BOM; block and line comments; unquoted tokens; `key;`.
- Android: aapt2 white-space collapsing, double-quote preservation, `\n \t \' \" \@ \? \\ \uXXXX`, CDATA.
  Styling tags and `xliff:g` are reduced to text (counted); other resource kinds and attributes counted.
- ARB: strict JSON; non-string values, `placeholders` and other metadata counted.
- XML: UTF-8, UTF-16, ISO-8859-1/15, Windows-1252; namespace-aware.

## Rejections

`unsupported_charset`, `invalid_encoding`, `po_malformed`, `no_entries`, `plural_limit`, `wrong_magic`, `truncated`,
`mo_malformed`, `xml_malformed`, `xml_doctype`, `xml_entity`, `xml_limit`, `not_xliff`, `xliff_malformed`, `not_resx`,
`resx_malformed`, `strings_malformed`, `unsupported_value` (nested .strings values), `unsupported_escape` (octal above
ASCII), `not_android_resources`, `android_malformed`, `invalid_escape`, `not_arb`, `arb_malformed`, `json_malformed`,
`json_limit`, `unsupported_variant` (gettext `domain`, unknown XLIFF/MO revision, binary, XML or braced property lists).
Writers: `missing_header`, `missing_column`, `duplicate_column`, `missing_key`, `duplicate_key`, `plural_invalid`,
`array_invalid`, `invalid_key`, `invalid_text`, `unrepresentable_text` (control characters in XML), `invalid_options`.
Everywhere: `source_limit`, `item_limit` (rows), `model_limit` (text plus 800 bytes a row), `output_limit`.

XML limits: depth 128, 64 attributes per element, 64 live and 1024 distinct namespaces. JSON depth 64.
64 plural forms per message. A PO or .strings file cut exactly between two entries is a valid
shorter file and cannot be detected as truncated.

## Writers

Deterministic, UTF-8 (UTF-16LE with BOM for `strings` with `utf16`). Zero counts are omitted from reports.

- PO: a header is synthesized when the table has none; its charset is always UTF-8. A plain row whose
  source differs from its key (XLIFF, symbolic keys) becomes msgid = source, msgctxt = key. CLDR plural
  names are numbered in the order zero, one, two, few, many, other. `state=needs-*` adds `fuzzy`.
- RESX, .strings, ARB have no plural forms: they become `key[index]` (counted). A context becomes
  `context|key` (ARB: metadata, unless needed to tell two messages apart).
- Android: a key that is not a resource name is rewritten and made unique (`names_rewritten`). Numbered plural
  forms are named by their count: 1 other; 2 one, other; 3 one, few, other; 4 one, two, few, other; 5 and 6 the
  CLDR order. This is right for most languages but not all (for example Latvian); check it.

