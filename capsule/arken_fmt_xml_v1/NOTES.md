# arken_fmt_xml_v1

Generic XML 1.0 (`.xml`, `application/xml`, family `data`): a reader and a writer for the
`data` model, and a direct xml -> xml transcoder for pretty-print and minify. No third-party
code. Contract: `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`.

## Reader profile

- **Encodings:** UTF-8 and UTF-16 (byte-order mark, declaration, or the `<` pattern without
  either); also US-ASCII, ISO-8859-1 and windows-1252 when declared, because real feeds use
  them. Any other label, UTF-32 and EBCDIC are `unsupported_encoding`. A declaration that
  contradicts the bytes or the mark is `encoding_mismatch`. Invalid sequences are rejected,
  never replaced.
- **Well-formedness** is strict XML 1.0 (names: fifth edition): one document element, matching
  tags, unique attributes, allowed characters only, no `]]>` in text, no `--` in comments, the
  declaration only at the very start. `version="1.x"` is read by the 1.0 rules and reported.
- **No DTD processing.** An internal subset (even an empty one) is `dtd_internal_subset`, so
  there is no entity expansion and no external entity. `<!DOCTYPE name PUBLIC/SYSTEM ...>` is
  accepted and never fetched; defaults it might supply are therefore absent. Entities other
  than `amp lt gt quot apos` and character references are `undefined_entity` (XHTML's `&nbsp;`).
- **Namespaces** stay lexical: names keep their prefix, `xmlns` attributes are ordinary
  attributes. An unbound prefix is accepted and counted (`undeclared_prefixes`).
- Failures name the source line and never quote the source.

| Limit | Value |
| --- | --- |
| source, output, model bytes, items | the registry's `Limits`; a model of about 700,000 elements reaches the default 512 MiB; source never above 512 MiB; items = elements + attributes + text runs + comments + instructions |
| element depth; value-tree depth | 256; 256 (a repeated name adds an array level, mixed content two) |
| attributes per element; name | 1024; 1024 bytes |

## Mapping

| XML | value |
| --- | --- |
| document element | the single member of the top-level object |
| element | object; members in document order, attributes first |
| element with neither attributes nor children | its text as a string (`""` when empty) |
| attribute | member `attribute_prefix` + name (default `@`) |
| text beside attributes | member `text_key` (default `#text`), absent when empty |
| repeated child name | array at the position of the first one |
| text and elements mixed | `#mixed`: array of strings and single-member objects, in order |

- Every value is text: no type guessing.
- References and CDATA are resolved and joined to the text around them. Line ends and attribute
  whitespace are normalized as XML 1.0 requires.
- **Whitespace:** an element's text is formatting, and is dropped and counted, when all of it is
  literal whitespace and the element also holds a child element, comment or instruction.
  Whitespace written as a reference or CDATA, under `xml:space="preserve"`, or in an element with
  no markup at all is content. `preserve_whitespace=true` keeps everything.
- **Sibling order:** grouping `<a/><b/><a/>` by name loses the interleaving. Affected elements are
  counted (`reordered_elements`) with `lossy_output=true`; `preserve_order=true` uses `#mixed` there.
- A child or attribute whose member name would be ambiguous (possible only with a changed
  `attribute_prefix` or `text_key`) is `name_collision`.
- Reader options: `attribute_prefix`, `text_key`, `always_array` (comma-separated element names;
  ignored for the document element and inside `#mixed`), `preserve_whitespace`, `preserve_order`.
- Dropped and counted: comments, processing instructions, the DOCTYPE, formatting whitespace.

## Writer

- Deterministic UTF-8, LF, double-quoted attributes, `<a/>` for empty elements. Options `indent`
  (0-8, default 2; 0 is one line), `declaration`, `root`, `item_name`, `names`, `attribute_prefix`,
  `text_key`.
- A tree the reader produced reads back identically, at every indent, with the same options.
  Blank text beside elements starts with a character reference to survive that trip.
- The tree must be an object with one non-array member, otherwise `missing_root` unless `root`
  names a wrapper. `root` always wraps when given.
- Items of arrays with no name of their own become `item_name` elements (default `item`).
- No XML type exists for numbers, booleans, timestamps, null, binary (base64), empty arrays and
  empty objects: they become text or nothing, are counted, and set `lossy_output=true`. So is an
  array with one item (`single_item_arrays`): it reads back as an array only with `always_array`. NaN and
  infinities use the XML Schema forms `NaN`, `INF`, `-INF`.
- Names XML cannot hold are `unrepresentable_name`; `names=encode` writes `_xHHHH_` as .NET's
  `XmlConvert.EncodeName` does. The reader does not decode them.
- Control characters XML forbids are `unrepresentable_character`.

## Transcoder (xml -> xml)

Options `indent`, `declaration`, `drop_comments`. Keeps sibling order, comments, instructions,
CDATA, the DOCTYPE and `standalone`; changes only formatting whitespace, quoting, escaping and
the encoding (always UTF-8, declared as 1.0). Output is stable when formatted again. Giving a model option
(`root`, `attribute_prefix`, ...) selects the decode/encode route instead.

## Sniffing

Only files with an XML declaration, and not when the root belongs to a format with its own
identity (svg, html, rss, feed, plist, gpx, kml, ...), so content identification stays unambiguous.

## Evidence

- `Fmt.xml.xml_tests`: exact mappings, encodings, every failure code's text, limits at their
  boundaries, truncation at every byte (UTF-8 and UTF-16), 40,000 seeded mutations (each accepted
  one must round trip and reformat stably), registry route and options for every sample. Also
  run clean under AddressSanitizer and UBSan.
- `Fmt.xml.oracle` (`tests/xml_oracle.py`): expat events and `xml.etree` against the reader, the
  transcoder and the round trip, with a second implementation of the mapping in Python, over
  3,000 generated documents and 3,000 generated value trees. Corpus directories may be passed as
  further arguments.
- Corpus (shallow clones, not committed), every file compared with expat and the reference
  mapping: 13,922 `.xml`, `.svg`, `.rss`, `.atom` files, 12,932 accepted, 990 rejected,
  no unexplained difference.

  | source | files | accepted | rejected, by main reason |
  | --- | --- | --- | --- |
  | poms, Android manifests and resources (gson, retrofit, commons-lang, sunflower) | 100 | 100 | |
  | apache/maven | 4026 | 4021 | 3 not well-formed, 2 undefined entities |
  | simple-icons (SVG) | 3479 | 3479 | |
  | feedparser, feedvalidator (RSS/Atom) | 4620 | 4298 | 250 undefined entities, 16 legacy encodings, 10 internal subsets, 46 malformed or mis-encoded |
  | libxml2 tests | 997 | 748 | 171 internal subsets, 23 undefined entities, 11 legacy encodings, 9 names above 1024 bytes, 35 malformed |
  | xmltest (James Clark's suite and others) | 530 | 196 | 241 internal subsets, the rest not well-formed |
  | roxmltree, quick-xml, libexpat | 170 | 90 | 37 legacy encodings, 28 internal subsets, 15 malformed |

  Expat accepts some of the rejected files by policy only: internal subsets, entities an unread
  external DTD might define, legacy encodings, oversized names, contradictory declarations.
- Reference cost: under 2 s of CPU and under 500 MB of memory for adversarial documents at the default limits.

## Known gaps

1. Internal DTD subsets are rejected, which excludes some Illustrator SVGs, DocBook sources and
   XHTML using named entities.
2. Legacy encodings beyond ISO-8859-1 and windows-1252 (ISO-8859-2..16, KOI8, Shift_JIS, GBK,
   EUC) are rejected.
3. Namespace well-formedness is reported, not enforced.
4. XML 1.1 is read with the 1.0 rules: its extra control-character references are rejected and
   NEL is not a line end.
