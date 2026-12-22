# arken_fmt_tablemarkup_v1

One table out of an HTML page or a Markdown file, and a table written as HTML or Markdown.
Model kind `table`. The formats `html` and `markdown` belong to the built-ins, so this capsule
registers a decoder and an encoder for each and **no format**. No third-party code;
`src/entities.inc` is the WHATWG named character reference list, generated from Python's
`html.entities.html5`.

Routes are tried in registration order. A source without a table fails with `no_table` after one
linear pass, so a document reader of the same format can take over. The built-in `html` <->
`markdown` transcoders still come first for those pairs; an option only this capsule declares
(such as `table_index`) selects the single-table route.

With `arken_fmt_databridge_v1` these steps also open indirect routes (`docx` -> table -> `html`,
`html` -> table -> `txt`) that carry **one table only**. Same-model routes are planned first, so
document readers and writers of html replace them as soon as they are registered.

## Options

| Step | Options (default) |
| --- | --- |
| read html, markdown | `table_index` = 0..999999 (`0`); `line_breaks` = `newline` \| `space` (`newline`); `image_text` = `text` \| `drop` (`text`); `infer_cell_types` (`true`); `charset` = `auto` \| `utf-8` \| `windows-1252` (`auto`); `span_fill` = `repeat` \| `blank` (`repeat`); `hidden_content` (`false`) |
| read markdown | also `inline_markup` = `text` \| `keep` (`text`) |
| write html | `header_row` (`true`); `full_document` (`true`) |
| write markdown | `header_row` (`true`) |

## Reading HTML

- Tables are numbered in order of their start tags, nested tables included. A nested table inside
  the selected one becomes text: cells separated by a space, rows by a line feed.
- Own tokenizer: comments (also the abrupt forms), `<?...>` and `<!...>`, quoted and unquoted
  attributes, raw text elements, SVG with CDATA and self-closing tags. Table structure follows
  the HTML tree construction rules: implied `tbody` and `tr`, omitted end tags, mismatched
  `</td>`/`</th>` ignored, a `<table>` directly inside a table or row closes that table.
- Row order is the first `thead`, the bodies, the first `tfoot`.
- `colspan` is clamped to 1..1000 and `rowspan` to 0..65534 (0: to the end of the row group), as
  the HTML standard says. Row spans end at the row group (`row_spans_clipped`). Where a cell
  overlaps a span the later cell wins (`overlapping_cells`). A `tr` without cells is dropped.
- Text: white space, no-break spaces included, collapses to one space and is trimmed; `<br>` and
  block boundaries are line feeds; `pre` and cells with `white-space: pre`, `pre-wrap` or
  `break-spaces` keep it.
- Hidden content (`hidden`, inline `display:none`) is dropped and counted. Style sheets are not
  read, so content hidden by a class is kept.
  A hidden element whose end tag is omitted ends where HTML ends it (next item, block, or parent).
- Dropped and counted: captions, link targets, form controls (`select`, `input`, `textarea`),
  scripts and styles, embedded content (`svg`, `audio`, `video`, `object`, `canvas`, `iframe`,
  `embed`, MathML annotations), text between cells.
- Encoding: UTF-8, UTF-16 with a byte order mark, and Windows-1252 when the page declares it,
  Latin-1 or ASCII. A page declaring another encoding is read only when it is pure ASCII. Bytes
  that are not valid UTF-8 are rejected, never guessed.

## Reading Markdown

- GFM pipe tables under the CommonMark block rules: inside block quotes and list items, not in
  fenced or indented code, raw HTML blocks or comments. Outer pipes are optional; `\|` is a pipe
  inside a cell, in code spans too. As on GitHub, any backslash before a pipe escapes it and one
  delimiter row is tried per paragraph.
- Extra cells of a row are dropped (`excess_cells_dropped`, counted when not blank); short rows
  are padded. A blank header row is not data and is dropped (`blank_header_dropped`).
- Inline markup becomes text: escapes, entities, code spans, emphasis, strikethrough, links
  (inline, reference, autolink), images, `<br>`, other raw HTML tags dropped (`html_tags_dropped`).
  `inline_markup=keep` keeps the source of the cell.
- A file with no pipe table is searched for raw HTML tables, which are read as above
  (`table_syntax` = `html`); Markdown inside their cells is not interpreted.

## Types

Data cells that are JSON-grammar numbers or `true`/`false` become typed, the text unchanged;
`th` cells, `thead` rows and Markdown headers stay text. `1,234`, `01` and dates stay text.

## Writing

Canonical `value` of each cell; types are not carried (`lossy`). Text round-trips exactly:
in HTML, cells whose white space would collapse get `style="white-space: pre-wrap"`; in Markdown,
markup characters are escaped, interior line feeds are `<br>`, and edge white space and control
characters are character references. NUL becomes U+FFFD (counted). Markdown columns that hold only
numbers and blanks are right-aligned. `header_row=false` writes a blank Markdown header.

## Failures

`no_table`, `table_not_found` and `empty_table` (the message gives the number of tables),
`truncated_table` (the source ends inside the selected table, `</table>` missing included),
`invalid_encoding`, `unsupported_charset`, `depth_limit`, `row_limit`, `column_limit`, `cell_limit`,
`cell_size_limit`, `model_limit`, `source_limit`, `output_limit`, `invalid_model`, `invalid_text`,
`allocation_failed`; `invalid_options` from the registration. Markdown has no end marker, so a
truncated Markdown table is a shorter table and cannot be detected.

Limits: 1,048,576 rows (or `maximumItems`), 16,384 columns, 2,000,000 cells after expansion, 1 MiB
per cell, 64 nested tables, 64 Markdown containers; `maximumModelBytes` counts
cells x sizeof(TableCell) plus text and is checked before every copy of a spanned cell.

## Evidence

- Test executable: exact expected tables, 6,000 random tables written and read back
  through both formats, every limit at its boundary, hostile repetitive input (up to 1 MB) with a
  time bound, truncation at every byte, 6,000 seeded mutations per source, the registry routes. Clean
  under AddressSanitizer and UndefinedBehaviorSanitizer.
- Root build: `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass with this capsule linked;
  `docs/FORMATS.md` has to be regenerated when it is merged.
- HTML oracle **html5lib** (tree, then an independent span expansion in Python; text compared
  without white space). 273 pages with tables from 10 public repositories (pandas test data,
  mozilla/readability, DataTables, pandoc and others): 269 readable, 443 of 445 tables equal; the two
  differences are pages in undeclared UTF-8 that html5lib reads as Windows-1252. The other 4 pages
  are rejected: 3 declare another encoding, 1 is undeclared Latin-1 (`charset` reads it). 4,000 random tag soups: 3,133 of
  3,157 tables equal, the rest differ only in where text misplaced inside a *nested* table goes.
- HTML oracle **pandas 3.0 / lxml** (`read_html` parser): 415 of 442 tables equal. The differences
  were reviewed: pandas adds the rows of nested tables to the outer one, keeps script and `select`
  text, and libxml2 repairs broken nesting differently; html5lib agrees with this reader there.
- Independent review: 3,000 generated pages with hidden elements and omitted end tags equal to html5lib with
  the hidden elements removed; 68 HTML and 275 Markdown tables of other public repositories equal.
- Markdown oracle **cmark-gfm** (cmarkgfm): 2,205 Markdown files, 632 of 632 pipe tables equal and
  the table count equal in every file; 11 files used the HTML fallback. 10,000 random
  files: 11,123 of 11,142 tables equal. The rest: cmark-gfm quirks around `~`, its bare-URL
  autolinks swallowing markup, and reference definitions in a paragraph that turns into a table.

## Known gaps

1. One table per conversion; captions and surrounding text are not carried.
2. Legacy encodings other than Windows-1252 (Shift_JIS, GBK, windows-125x) are rejected.
3. Numbers with thousands separators, currency or percent signs stay text.
4. Visibility set by style sheets or classes is not evaluated; `<template>` content counts as content.
5. Pandoc grid, simple and multiline tables and header-less kramdown tables are not read.
6. Text misplaced between the cells of a nested table keeps its source position.
