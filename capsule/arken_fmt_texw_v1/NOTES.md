# arken_fmt_texw_v1

Typesetting and structured-markup **writers** from the document model (kind `document`). No
readers, so the capsule contributes no `Sample`; no third-party code.

| id | extensions | media type | output |
| --- | --- | --- | --- |
| `latex` | tex, latex | application/x-latex | complete article, report or book; or the body only |
| `typst` | typ | text/x-typst | Typst markup |
| `docbook` | dbk, docbook | application/docbook+xml | DocBook 5.0 `article` |
| `man` | man, 1 | text/troff | man macros, tbl tables, ASCII only |

## Options

- latex: `document_class` article (default), report, book; `title`, `author`; `fragment`;
  `table_header`. In a fragment, title and author are not written (`title_omitted`).
- typst, docbook: `title`, `author`, `table_header`.
- man: `name` (default `document`), `section` (default `1`; a digit with an optional suffix, `n`
  or `l`), `table_header`.
- `table_header` (default true): the first of several table rows is the header row, as in the
  Markdown writer. The model itself does not say which row is one.
- Texts are one line of valid UTF-8 without controls: title and author up to 1024 bytes, name up
  to 128.

## Common profile

- Runs of spaces, tabs and line-edge whitespace collapse to one space; every kind of line break
  (LF, CRLF, CR, VT, FF, NEL, LS, PS) is one hard break. Breaks in headings become spaces
  (`line_breaks_flattened`). Code is kept exactly, without trailing line breaks.
- C0/C1 controls, noncharacters and U+FEFF are dropped (`control_characters_dropped`); each byte
  of malformed UTF-8 becomes U+FFFD (`invalid_bytes_replaced`).
- Blocks without visible text are skipped (`empty_blocks_skipped`). A document with nothing left
  is the typed failure `empty_document`.
- Links: http, https and mailto, percent-encoded. Other targets are dropped and their text stays
  (`links_dropped`). A link without text shows its address.
- Emphasis nests link > bold > italic; formatting in code is ignored (`code_formatting_dropped`).
- List depth grows one level at a time (`list_levels_adjusted` otherwise). Depth is at most 16;
  LaTeX allows four lists of one kind and six in all, deeper items stay at the deepest level.
  Ordered lists always start at 1: the model has no start number.
- Tables take short rows and complete them with empty cells (`ragged_table_rows`).
- Images do not exist in the model, so graphicx is never needed.

## LaTeX

- Compiles with pdfLaTeX, LuaLaTeX and XeLaTeX (iftex; T1, inputenc and textcomp, or fontspec).
  Loaded only when needed: hyperref (links), longtable, amssymb; lmodern and upquote only when
  installed. Sections are unnumbered (`secnumdepth`).
- Headings: article 1..5 = section..subparagraph, 6 merges into subparagraph
  (`heading_levels_merged`); report and book start at chapter and have all six. Headings with
  links carry a link-free short title.
- Tables: `tabular` up to 30 rows and 1500 characters, else `longtable`; natural columns up to 80
  characters, else equal `p` columns (3em each above 20 columns). A single row higher than a page
  still overflows.
- Code: `verbatim`; code that itself contains `\end{verbatim}`, or a line over 60000 bytes (TeX's
  input buffer is finite), becomes escaped typewriter lines.
  Tabs become spaces (`code_tabs_expanded`), the language is not carried
  (`code_languages_dropped`). Very long code lines run past the margin.
- Escapes: `\ { } $ & # % _ ^ ~`, and `< > | " ' `` ` ``, which depend on the font encoding. `\/`
  keeps `--`, `,,`, `<<`, `>>`, `''` and `` ?` `` from becoming ligatures. `[` and `*` are braced after
  `\\` and `\item`.
- Unicode: `src/latex_symbols.inc` is the table (201 characters): non-breaking and thin space,
  pound, section, copyright, pilcrow, soft hyphen, special Latin letters, dashes, quotes,
  ellipsis, lowercase and distinct uppercase Greek, arrows, operators, relations, delimiters.
  Characters marked `declare` (Greek letters that look Latin, wide spaces, some shapes) stay UTF-8
  and get a `\DeclareUnicodeCharacter` for pdfTeX in the preamble; so do table characters in code.
  Accented Latin and other characters that LaTeX's own utf8 tables define pass through.
  Nine Latin Extended-A letters are not among them (U+0126, 0127, 0138, 013F, 0140, 0149, 0166,
  0167, 017F) and belong to the next group.
- Everything else (Cyrillic, CJK, emoji, accented Greek, combining marks) passes through as UTF-8,
  is counted in `unicode_engine_characters`, and the file opens with `% !TEX program = lualatex`:
  pdfLaTeX stops at such characters, the other engines need a font that has them (the default
  font lacks CJK and, in code, Greek and most symbols). In a fragment, `declare` characters count too, and the host
  document needs T1, hyperref for links, longtable for long tables and amssymb for its symbols.

## Typst

`=` headings, `*`/`_` or `#strong[]`/`#emph[]` inside words, `-`/`+` lists, `#table` with
`table.header`, `#quote(block: true)`, `#line`, `#link`, raw blocks with a fence longer than any
backtick run. Quotes, dashes, `...`, comments, bare URLs, labels, references and line-start markers
are escaped so the text stays literal. Languages must be identifiers; `c++` and `c#` become
`cpp` and `cs`; others are dropped (`code_languages_dropped`).

## DocBook

Nested `section` by heading level (a skipped level nests one deeper, `heading_levels_merged`);
`title` option, else a single opening heading above all others becomes the article title, else the
title is empty. Paragraphs, items and cells with hard breaks are `literallayout`. Tables are CALS
`informaltable`. A thematic break has no element and becomes `<?thematic-break?>`
(`thematic_breaks_approximated`). Sections without content get `<para/>`.

## man

`.SH` for level 1, `.SS` for the rest (`heading_levels_merged`); `.PP`, `.IP`, `.RS`/`.RE`, `.nf`/`.fi`;
`.B`/`.I` for phrases between spaces, font escapes elsewhere. Tables use tbl and the page starts
with `'\" t`. Link targets follow the text in parentheses (`links_as_text`); a thematic break is a
centred `* * *` (`thematic_breaks_approximated`). Non-ASCII becomes `\[uXXXX]` or a
named glyph, so no preconv is needed. U+226A/U+226B use `\(<<` and `\(>>` because groff 1.23 swaps
them under their Unicode names.

## Limits and failures

Output bytes are checked on every append (`output_limit`, 64 MiB default); blocks, runs, rows and
cells together count against `maximumItems` before work (`item_limit`); 1024 table columns, in
LaTeX 256 because TeX itself stops at 257 (`table_limit`). Also `invalid_options`, `invalid_model`, `empty_document`, `allocation_failed`.
No recursion; work is linear in the model.

## Evidence

`tests/texw_tests.cpp` (no arguments): exact strings for every construct, the whole tour document
in all four formats, every table entry, every output budget from 0 to the exact size, item and
column boundaries, 4000 seeded random documents, the registry route through the RTF reader with
every source prefix. Also passes under AddressSanitizer and UBSan.

`tests/oracle.py` reads outputs back with other software. `--fixtures DIR` writes the tour, all
special characters in many positions, all symbols, structure limits and 1000 random documents;
`--corpus DIR files...` converts real files. Results on 2026-12-22:

| reader | fixtures (1005) | real documents (442) |
| --- | --- | --- |
| DocBook, xml.etree: identical text | 1005 | 442 |
| DocBook, pandoc 3.1.3: identical text | 1005 | 442 |
| DocBook 5.0 RELAX NG (jing) | valid | valid |
| LaTeX, pandoc: identical text | 1004 | 442 |
| LaTeX, pdfLaTeX (TeX Live 2023) without an error | 1005 | 428; the other 14 are exactly those reported by `unicode_engine_characters` |
| LaTeX, LuaLaTeX | 5 (hand-made) | those 14 |
| Typst 0.15.2, compiled, same characters in the PDF | 1004 | 442 |
| man, groff 1.23 `-t -man -Tutf8 -ww` without a warning, same words | 1005 | 442 |

- Real documents: the 489 nonempty DOCX, RTF, ODT, EPUB and PPTX files in shallow clones of
  jgm/pandoc, mwilliamson/python-mammoth, python-openxml/python-docx, scanny/python-pptx and
  w3c/epub-tests. 484 are readable by the document capsule and 442 of those have text; the other
  42 are `empty_document`.
- The two misses: pandoc lost a digit after `\newline` in one random table cell (since fixed by
  writing `\newline{}`), and one symbol in Typst's fallback code font is not extracted.
- pandoc's LaTeX reader ignores `\textbar` (which its writer uses), `\textquotedbl`, `\textquotesingle` and `\textasciigrave`, although its writer
  uses the latter two; the oracle substitutes the last three first.
- The symbol table was compared entry by entry with pandoc's Unicode rendering of each command.
- Found and fixed this way: `/` before a closing `*` opened a Typst comment; links in headings and
  links right after run-in headings corrupted the LaTeX contents file; dash ligatures in
  LuaLaTeX; dash and quote commands pandoc does not read; the swapped groff glyphs.

Independent review, 2026-12-22, with inputs of its own: 1600 random paragraphs compared character by
character for bold, italic and link through pandoc (LaTeX, DocBook), 4500 through `typst query`,
1200 random blocks through groff's overstruck output; every character passed to pdfLaTeX compiled
one by one, in text and in code; link targets read back from the PDF; 201 documents from shallow
clones of PHPOffice/PHPWord and apache/poi. Fixed: the nine letters above were not counted, tables
over 256 columns were a fatal TeX error, pandoc lost the digits or bracket after a soft hyphen
(`\-` is now `\-{}`) or at the start of a
line in a table cell (4 of the 201 documents; `\newline` is now `\newline{}`), `unicode_engine_characters` counted headings with links twice, and code lines
beyond TeX's buffer stopped it. Typst 0.15.2's PDF export fails with an internal error when a link's text
ends with a space and a soft hyphen; the markup is valid.
