# arken_fmt_rtfw_v1

RTF writer: the `document` encoder of the converter's built-in `rtf` format. The format, its
media type and its reader (`ExtractRtf`) stay with `arken_document_extraction_v1`; this capsule
registers only the `Encoder` and one sample. No third-party code.

## Output profile (RTF 1.9)

- 7-bit file, `\ansi\ansicpg1252\uc1`. Printable ASCII is literal with `\\ \{ \}`; every other
  character is `\uN` (UTF-16 units, surrogate pairs) plus one fallback: `\'hh` when
  Windows-1252 has the character, otherwise `?`. Tab is `\tab`; LF, CR and CRLF are `\line`.
- Fonts: `\f0` Arial, `\f1` Courier New. Colour table: automatic, heading, link, rule/border, code background.
- Style sheet: Normal, heading 1-6 (`\outlinelevel0-5`), List Paragraph, Hyperlink, Quote,
  HTML Preformatted, Horizontal Rule. Properties are repeated in each paragraph, as RTF requires.
  Headings are larger and coloured, not bold: bold runs in a heading stay distinguishable.
- Lists: `\listtable` / `\listoverridetable`, nine levels, `\ls` and `\ilvl`, plus a `{\pntext}` marker
  for readers without list tables. Decimal numbers and bullets mix freely by level. A sequence
  restarts at 1 when a list ends, a shallower item appears or a bullet interrupts its level
  (the rule of the TXT and Markdown serializers); a new `\list` is opened only when a reader would
  otherwise continue the old numbers. Empty items are kept so that numbers do not shift.
- Tables: bordered `\trowd ... \row`, column widths from content (natural width; shrunk towards the
  longest word; shared out). The last cell of a short row reaches the table's edge. A minimal empty
  paragraph separates adjacent tables and follows a final one.
- Links: `HYPERLINK` fields for http, https and mailto, consecutive runs with one target in one field.
- Block quotes: indented 720 twips on both sides. Code: `\f1` with `\line`, shaded; the line breaks that end
  the block are not written. Thematic break: an empty paragraph with a bottom border.

Option: `page_size` = `a4` (default) or `letter`; margins 2.54 cm.

## Reported, never silent

`links_dropped` (another scheme, control characters, no text, an instruction above 4096 bytes, or more than
65536 fields - the built-in reader's limits; the text is kept), `control_characters_dropped` (C0 other than
tab and line ends), `heading_levels_clamped`, `list_levels_clamped`, `code_languages_dropped`,
`code_runs_unformatted`, `empty_blocks_dropped`, `empty_rows_dropped`, `tables_over_63_columns` (written, but Word
supports 63), `numbered_lists_continued` (`\ls` ends at 2000; later sequences share the last list, so their live
numbers continue, while `\pntext` stays right). `lossy_output` is `true` when content, a link or a number was affected.

## Rejections

`invalid_text` (not UTF-8), `empty_document` (nothing to write; dropped control characters are not text), `item_limit` (blocks + rows + cells),
`output_limit` (checked before every append), `invalid_document`, `invalid_options`, `allocation_failed`. No recursion.

## Verification

- `rtfw_tests`: 335792 checks. Every output is re-read with `ExtractRtf` and compared with the model, over
  3000 seeded random documents; every scalar below U+3000 and a stride above; list numbers recomputed from the list
  tables by the restart rule; output limits over a sweep and at the boundary; output truncations; every truncation
  and 20000 mutations of the sample through the registry; caps on lists, links and link length.
  Passes under AddressSanitizer and UBSan.
- The built-in reader returns every list as bullets, quotes and code as paragraphs, and no rules. Those are
  checked by exact bytes and by LibreOffice below.
- Corpus (office files from the test suites of pandoc, Apache Tika, Apache POI, python-docx and
  striprtf; not committed): 914 DOCX, PPTX, ODT, ODP, EPUB and RTF files. 66 are not decodable and 63 have no text;
  the other 785 (24520 blocks, 849 links, 284 numbered sequences) all read back equal through `ExtractRtf`.
- striprtf 0.0.35 on those 785: equal text (white space ignored) in 784; the other differs only because the
  comparison script cannot remove a URL that contains parentheses.
- LibreOffice, RTF to DOCX, re-read with the built-in DOCX reader and compared as Markdown (headings, bold, italic,
  list kinds, levels and numbers, tables, links): 765 identical. The other 20 differ only in LibreOffice's own
  rewriting of URLs (`http://a.b` to `http://a.b/`, `#fragment` split off) and in soft hyphens. PDF rendering of the demo inspected.
- Independent review: 360 other DOCX files (mammoth.js, Open-XML-SDK tests) and pandoc-made DOCX, ODT and EPUB: striprtf
  returns the same text for all 363; LibreOffice RTF to DOCX gives the same Markdown for 54 of 60 tried, the rest differing
  in its URL rewriting, a soft hyphen, and (EPUB) quote and code styles that the DOCX reader does not report.
- unrtf 0.21.10 reads the demo (text, tables, list markers).
- The corpus and random tests can be repeated with `--corpus`, `--markdown` and `--demo` (see the test source).

## Known gaps

1. Not opened in Microsoft Word itself: none is available on this host.
2. Right-to-left paragraphs carry no `\rtlpar`/`\rtlch`, and no language tags are written: the model has neither.
3. Merged cells are not in the model; short rows are stretched, not spanned.
4. Lists beyond 1999 numbered definitions continue numbering in Word and LibreOffice (reported).
5. No document information group (title, author): the model has none.
