# arken_fmt_docxw_v1

DOCX writer: `docx <- document` (`arken::document::v1::Document`). The format id `docx` and its
reader are built in; this capsule registers only the `Encoder` and one `Sample`. Memory-only,
deterministic, no third-party code. It links `arken_document_extraction_v1` for the document
kit (`kit.hpp`: ZIP writer, XML escaping).

## Output

ECMA-376 transitional WordprocessingML. Parts, in this order: `[Content_Types].xml`,
`_rels/.rels`, `word/document.xml`, `word/_rels/document.xml.rels`, `word/styles.xml`,
`word/numbering.xml`, `word/settings.xml`, `docProps/core.xml`. ZIP timestamps are fixed at
1980-01-01; no part holds a date, a revision id or a language.

| model | DOCX |
| --- | --- |
| heading 1..6 | styles `Heading1`..`Heading6` with outline levels |
| paragraph | `Normal` |
| bold, italic | direct run formatting (also for complex scripts) |
| LF, CR, CRLF; TAB | `w:br`; `w:tab` |
| list item, level 0..8 | `ListParagraph` with `w:numPr`; bullets or decimal `n.` |
| table | `TableGrid`, full text width; the first of several rows repeats as header |
| http, https, mailto link | `w:hyperlink` through one relationship per distinct target |
| block quote | `Quote` |
| code block | one `SourceCode` paragraph (Courier New, spaces kept, lines as `w:br`) |
| thematic break | empty `HorizontalRule` paragraph with a bottom border |

- List numbers equal those of the TXT and Markdown writers: numbering restarts after any other
  block, after a bullet of the same level, and below each shallower item.
- `Title` is defined as a style but unused: the `title` option sets the document property only.
- An empty paragraph is added only where Word needs one: between adjacent tables, after a table
  that ends the document, and in an empty document.
- `SourceCode` and its display name are the ones Pandoc uses, so Pandoc reads code blocks back.
- The built-in DOCX reader has no quote, code or break kinds: it returns quotes and code as
  paragraphs and omits breaks.

## Options

`page_size` (`a4`, `letter`; default `a4`), `font` (1..31 characters, no `,` or `;`; default
`Calibri`, not embedded), `font_size` (6..72 points, default 11), `title`, `author` (one line, at
most 1024 bytes each). Bad values are `invalid_options`.

## Losses, all counted in the report

- `links_as_text`: a target that is not http, https or mailto, has no valid host (IPv6 literals
  and the 63-character label limit included) or port, or is
  longer than 2083 bytes. The text stays. Word can refuse a whole file over one invalid target,
  so doubtful ones are not written.
- `links_normalized`: spaces, quotes, stray `%`, a second `#` and similar are percent-encoded
  (not a loss).
- `characters_replaced`: control characters, U+FFFE, U+FFFF and bytes that are not UTF-8 become
  U+FFFD.
- `carriage_returns_normalized` (not a loss). A CRLF split between two differently formatted
  runs gives two breaks.
- `levels_clamped`: headings outside 1..6, list items deeper than 8.
- `empty_rows_dropped`, `empty_tables_dropped`: rows and tables without cells.
- `tables_split`: more than 63 columns, Word's limit. Columns 64 and up continue in further tables.
- `code_languages_dropped`; `code_formatting_dropped` (code runs with emphasis or a link).

`lossy_output` is `true` when any of these occurred, except the two marked as not a loss.
A link without text shows its address.

## Limits and failures

`block_limit` (1,000,000 blocks; registry `maximumItems`), `link_limit` (65,536 distinct targets),
`part_limit` (128 MiB per uncompressed part, or registry `maximumModelBytes`; also bounds runs,
cells and split tables), `output_limit`, `invalid_document` (unknown block kind),
`allocation_failed`. A failure never carries bytes. No recursion.

## Evidence (2026-12-22)

- `tests/docxw_tests.cpp`: the output re-read by `ExtractDocx` equals the source model (apart from
  the kinds and losses above) for hand-written cases, 800 generated documents and the readable
  part of 800 damaged packages. Every package is checked for well-formed parts, content types,
  resolving relationships, defined styles and numbering ids. Truncated output is always refused
  by the reader. Also: exact limits, every option boundary, determinism, the registry route.
- AddressSanitizer and UBSan: clean (GCC 13).
- `tests/docxw_oracle.py` on 102 fixtures (2,420 body blocks): python-docx 1.2.0 returns the same
  styles, text, emphasis, links and tables; `document`, `styles`, `numbering` and `settings` validate
  against the ISO/IEC 29500-4 transitional schema; LibreOffice 24.2 shows the same 1,411 list
  markers as the TXT writer. That comparison exposed a wrong restart after skipped levels, now fixed.
- Pandoc reads headings, lists, tables, links, quotes and code of the main fixture as such.
- Corpus: 748 public files from python-docx, python-docx-template, mammoth.js, Pandoc, Apache Tika,
  docling, markitdown, docx (npm) and Open-Xml-PowerTools. The built-in readers accept 725
  (501 docx, 84 pptx, 72 odt, 52 rtf, 10 epub, 6 odp) and refuse 23. All 725 were rewritten with an
  equal re-read model, and pass python-docx and the schemas (36,209 body blocks). LibreOffice
  opened every one of the 181 sampled.
- Independent review: 999 further public files (Open-XML-SDK, docxtemplater, docx-templates,
  unioffice-examples; 767 docx, 231 pptx, 1 odt) rewritten with an equal re-read model, also under the
  sanitizers, and equal in python-docx. IPv6 link hosts agree with Python's `ipaddress` on 60,000 literals.
- Root build with this capsule linked: `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass.
  `ConvertFormats.Catalogue` fails until `docs/FORMATS.md` is regenerated at integration.

## Known gaps

1. Never opened in Microsoft Word itself: no copy is available on the build host.
2. No right-to-left paragraph direction: Arabic and Hebrew text is kept, but laid out in
   left-to-right paragraphs. The model has no direction.
3. No images, notes, headers, footers or merged cells: the model has none.
4. The built-in reader does not report quotes, code blocks and breaks, so docx to docx flattens
   those of a source file.
5. Code languages are dropped.

## Repeating the oracle run

```sh
T=$(find build-fmt -name arken-fmt-docxw-docxw_tests -type f)
$T --fixtures /tmp/docxw && python3 -I capsule/arken_fmt_docxw_v1/tests/docxw_oracle.py /tmp/docxw --xsd .../wml.xsd --libreoffice
$T --corpus CORPUS_DIR /tmp/docxw-corpus && python3 -I capsule/arken_fmt_docxw_v1/tests/docxw_oracle.py /tmp/docxw-corpus --xsd .../wml.xsd
```
