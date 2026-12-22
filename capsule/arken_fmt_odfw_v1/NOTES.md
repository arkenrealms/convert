# arken_fmt_odfw_v1

OpenDocument writers (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`). Two encoders for
formats that are built in and were read-only: `odt` from the `document` model and `ods` from the
`table` model. The capsule registers no format id, decoder or sample. Packages are written with the
document kit (`arken_document_extraction_v1/kit.hpp`). No third-party code of its own; the kit
deflates through the pinned stb recipe.

## Package

ODF 1.3 in a ZIP container, members in this order: `mimetype` (first, stored, media type at byte
38), `META-INF/manifest.xml`, `content.xml`, `styles.xml`, `meta.xml`. `meta.xml` holds a fixed
generator name and the optional title; there is no date, no editing time and no random identifier,
and ZIP times are 1980-01-01, so equal input gives equal bytes. The parts validate against the
OASIS ODF 1.3 RELAX NG schemas; the one extension used is `calcext:value-type="error"` (below).

## ODT

| model | output |
| --- | --- |
| heading 1..6 | `text:h` with the outline level and style `Heading N` |
| paragraph | `text:p`, style `Text body` |
| bold, italic | `text:span` with an automatic style; one span per stretch of equal format |
| link | `text:a`, one element per stretch of runs with the same target |
| list items | nested `text:list`; bullet or decimal per level; another kind at the same level starts another list; numbering restarts after any other block |
| skipped list level | an item without a paragraph around the deeper list (no label appears) |
| table | `table:table`, one column width, thin borders; short rows are padded with cells |
| block quote | paragraph style `Quotations` |
| code block | one paragraph, style `Preformatted Text`, line breaks inside; one final line end (LF, CR LF or CR, also split across runs) is a terminator and starts no line |
| thematic break | empty paragraph with a bottom border (`Horizontal Line`), or a page break |
| empty document | one empty paragraph |

White space: a space a consumer would collapse becomes `text:s` (also across runs, at paragraph
ends and next to breaks and tabs), tabs `text:tab`, LF, CR LF and CR `text:line-break`.

No paragraph style is bold or italic, headings and header cells included: weight and slant belong
to the runs, so a reader that resolves styles gets the model back. Headings differ in size and face.

Links are active for http, https, mailto, ftp, ftps, sftp, tel, sms, news, nntp, irc, ircs, xmpp,
urn, doi and geo, and for references without a scheme (`#mark`, `../b.odt`), written as authored.
Everything else (file, javascript, data, office macro schemes, `//host`, `\\host`, control
characters) keeps the text and drops the target, counted in `links_dropped`.

Options: `thematic_breaks` = `line`|`page_break`; `page_size` = `a4`|`letter`;
`repeat_table_header` = `true`|`false` (first row of a table with several rows becomes
`table:table-header-rows`, shaded); `title`.

Report: `links`, `links_dropped`, `characters_replaced` (invalid UTF-8 or not XML: U+FFFD),
`levels_adjusted`, `table_rows_padded`, `empty_tables_dropped`, `code_languages_dropped`.

## ODS

One visible sheet, every cell written on its own (no repeat attributes on cells or rows), column
widths estimated from the longest line.

| cell | output |
| --- | --- |
| number | `float`, `office:value` in the source spelling (a leading `+` is removed); display text kept |
| boolean | `boolean`; true/false in any case, 1, 0; shown as TRUE/FALSE |
| date | `date` for `YYYY-MM-DD[Thh:mm:ss[.f]]` checked against the calendar (years also 5 digits or negative); `time` for `hh:mm:ss[.f]`, hours beyond 24 allowed; each with an ISO display format |
| text | `string`, one `text:p` per line; never a formula, whatever it starts with |
| error | inert text marked `calcext:value-type="error"`, as LibreOffice does; no formula is written |
| empty | empty cell; an empty table is a sheet with one empty cell |

A value outside its type is written as text and counted: `numbers_as_text` (not decimal, or beyond
binary64), `booleans_as_text`, `dates_as_text` (for example 1900-02-29 or a time zone).
`numbers_beyond_double` counts numbers with more than 17 significant digits: the file holds them
exactly, applications round them. `display_text_dropped` counts source text with no place in the
sheet, mainly the XLSX serial number behind a date or the 0/1 behind a boolean; an ODS date whose
display text is a bare number (a format that shows only the year) falls under the same rule.

Options: `sheet_name` (default `Sheet1`; `[ ] * ? : / \` and outer apostrophes become `_`, reported
as `sheet_name_adjusted`); `title`. The workbook readers own an option of the same name, so for
XLSX or ODS sources `sheet_name` selects the sheet and also names the result.

## Failures and limits

`invalid_options`, `invalid_model` (unknown block or cell kind), `item_limit` (blocks, 1 000 000),
`row_limit` (1 048 576), `column_limit` (16 384), `cell_limit` (2 000 000 including padding, over all
tables; the registry's item limit bounds ODS further), `content_limit` (content.xml, 512 MiB or the model limit),
`output_limit`, `allocation_failed`. Limits are checked before the matching work; there is no
recursion, and list nesting is at most nine.

## Proof

- `Fmt.odfw.odfw_tests`: exact markup, reading back with the built-in ODT and ODS readers to equal
  models, white space at every position, link policy, 300 random list structures, 55 single-cell
  cases, limits at their bounds, 2000 seeded rounds of hostile models (each output reads back and a
  second generation is stable), registry routes and options. There is no source to truncate: the
  capsule has no decoder.
- `Fmt.odfw.oracle` (`tests/odfw_oracle.py`): Python zipfile and ElementTree on five fixtures. With
  options also xmllint against the ODF 1.3 schemas, odfpy (git checkout; its pip package does not
  build on Python 3.13) and LibreOffice 24.2 (CSV values, list numbering, PDF page count and size).
- Corpus (`arken-fmt-odfw-odfw_tests --corpus SOURCE OUTPUT`): LibreOffice's `sc/qa/unit/data` and
  `sw/qa/extras` files, made by LibreOffice, Microsoft Office and others.

  | source | converted | rejected by its reader | note |
  | --- | --- | --- | --- |
  | odt | 184 | 3 | equal text, format and structure on re-reading |
  | docx | 183 | 3 | same |
  | rtf | 3 | 0 | same |
  | ods | 342 | 5 | 100 182 cells; 2 displays dropped (bare numbers behind dates or booleans) |
  | xlsx | 353 | 10 | 40 723 cells |

  No conversion failed, and no value had to become text. All 1065 outputs pass the package checks and
  load in odfpy with equal text; their 743 distinct XML parts below 200 kB validate against the
  schemas (16 larger ones were skipped: xmllint needs minutes for each). LibreOffice opened
  all 118 outputs of a one-in-nine sample. The run also passes under AddressSanitizer and UBSan.

## Known gaps

1. The built-in ODT reader has no rule for `Quotations`, `Preformatted Text` and `Horizontal Line`,
   so quotes and code read back as paragraphs and a thematic break disappears. The markup is there
   for a reader to use.
2. The table model carries no percentage, currency or number format, no merged ranges, formulas or
   column widths, and one sheet only; neither does the output.
3. The document model carries no images, notes, alignment, colours or list start numbers.
4. Code language labels are counted, not stored; relative links are written as authored although an
   ODF consumer resolves them from inside the package.
