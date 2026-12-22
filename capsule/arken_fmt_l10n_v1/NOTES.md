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
unknown columns, cells beyond the header row and wholly empty rows are ignored and counted.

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
  globals are rows whose key starts with `@@`. Of a repeated key the last value wins (`duplicate_keys_replaced`).

## Read profile

- PO: multi-line strings, all C escapes (octal and hexadecimal bytes are in the file's encoding), CRLF, CR,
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
- XML: UTF-8, UTF-16, ISO-8859-1/15, Windows-1252; namespace-aware. Comments that no column holds and text
  outside values are counted (`xml_comments_dropped`, `stray_text_dropped`).

## Rejections

`unsupported_charset`, `invalid_encoding`, `po_malformed`, `no_entries`, `plural_limit`, `wrong_magic`, `truncated`,
`mo_malformed`, `xml_malformed`, `xml_doctype`, `xml_entity`, `xml_limit`, `not_xliff`, `xliff_malformed`, `not_resx`,
`resx_malformed`, `strings_malformed`, `unsupported_value` (nested .strings values), `unsupported_escape` (octal above
ASCII), `not_android_resources`, `android_malformed`, `invalid_escape`, `not_arb`, `arb_malformed`, `json_malformed`,
`json_limit`, `duplicate_key` (an ARB key that is first a text, then another value), `unsupported_variant` (gettext `domain`, unknown XLIFF/MO revision, binary, XML or braced property lists).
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
  names are numbered in the order zero, one, two, few, many, other.
  A plain and a plural row with the same key (legal in Android) get the context `plural` or `single` (`contexts_added`). `state=needs-*` adds `fuzzy`.
- RESX, .strings, ARB have no plural forms: they become `key[index]` (counted). A context becomes
  `context|key` (ARB: metadata, unless needed to tell two messages apart).
- Android: a key that is not a resource name is rewritten and made unique (`names_rewritten`), never taking a
  name that another key has as it is. Numbered plural
  forms are named by their count: 1 other; 2 one, other; 3 one, few, other; 4 one, two, few, other; 5 and 6 the
  CLDR order. This is right for most languages but not all (for example Latvian); check it.

## Oracle and corpus

Independent readers: polib 1.2.0 (PO, MO), translate-toolkit 3.21.4 (XLIFF 1.2/2.0, RESX, .strings),
Python json (ARB), xml.etree plus a separate restatement of the aapt2 rules (Android). Corpus: 1399
files from Django, translate-toolkit, Git, Vim (PO, MO), Flutter (ARB), AntennaPod and Signal (Android),
Nextcloud iOS (.strings), ShareX and .NET SDK (RESX, XLIFF), Symfony and PrestaShop (XLIFF). The runs
used an AddressSanitizer/UBSan build and raised nothing.

- Read: PO 151 of 166 (14 declare Central European, Cyrillic or CJK encodings, 1 fixture has invalid bytes), MO 98 of 98,
  XLIFF 398 of 402 (2 empty files, 1 DOCTYPE, 1 not well formed, all test fixtures), RESX 325, .strings 263,
  Android 65, ARB 80, all accepted: about 675 000 rows.
- Values equal to the oracle: PO 150 and MO 98 (messages, contexts, plurals; PO translator comments and flags
  too; polib cannot parse one Vim file that is read here), .strings 263, ARB 80, Android 65, XLIFF 394 of 398,
  RESX 322 of 325. The rest are differences of definition: segments are joined here (1), placeholders keep
  their display text (2), the toolkit refuses one file without a namespace, and it lists the 10 typed RESX
  entries that are dropped and counted here. XLIFF comparison ignores white-space runs.
- Written files read back equal by the oracle: PO 249, PO compiled by polib to MO and read here 249, XLIFF 277
  for each version, .strings 146 for each encoding, RESX 146, Android 65.
- Same-format round trips give the same table for 1372 of 1380 files; the other 8 are Latin-1 PO files whose
  header charset becomes UTF-8. Through XLIFF 1.2 and 2.0 all 1380 tables return unchanged, whatever the
  source format. Every other conversion was read back successfully; one XLIFF fixture with nameless units
  is refused by the single-value formats (`missing_key`).
- 30 MB hostile inputs (comment, flag, group, namespace, token and shared-string floods) finish or are refused in
  under three seconds.

The corpus led to: rows per case for XLIFF 2.2 plural modules, display text for placeholders, and separate
contexts for Android names shared by a string and a plural.

## Known gaps

1. PO/MO encodings beyond UTF-8, ISO-8859-1/15 and Windows-1252 are rejected.
2. Inline markup (XLIFF, Android styling) is reduced to text and cannot be restored.
3. ARB placeholders and other `@key` attributes are dropped (counted), so Flutter code generation needs them re-added.
4. Numbered-to-named plural mapping for Android goes by the number of forms, not by language.
5. XLIFF alt-trans, notes' attributes, original file structure and groups are not rebuilt; output has one `file`.
6. No MO writer; no compiled (binary plist) .strings, .stringsdict or .xcstrings.
