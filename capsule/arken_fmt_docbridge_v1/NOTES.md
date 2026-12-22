# arken_fmt_docbridge_v1

Bridges between text markup and the document model (`arken_document_extraction_v1/api.hpp`).
Through them HTML, Markdown and plain text can become any format that has a `document`
encoder (DOCX, ODT, EPUB, PDF, ...), and any format with a `document` decoder can become HTML.

The ids `html`, `markdown` and `txt` belong to the built-in owners: this capsule registers
**no format**, only

| Route | Options |
| --- | --- |
| decoder `html` -> document | `charset` (auto, utf-8, windows-1252), `drop_navigation` (false) |
| decoder `markdown` -> document | none |
| decoder `txt` -> document | `charset`, `join_lines` (false) |
| encoder document -> `html` | `title` (first heading, else "Document"), `header_row` (false) |

There is no third-party code. The capsule links `arken_markup_conversion_v1`: its tolerant
HTML tree builder (the internal header `src/html_tree.hpp`) and its public Markdown -> HTML
conversion.

## HTML -> document

- Headings, paragraphs and every other block element; nested `ul`/`ol`/`menu`/`dir`; `dl` (terms
  become bold paragraphs); `blockquote`; `pre` with the language from a `language-x`/`lang-x`
  class (or `<pre lang="x"><code>`, as GitHub writes); `hr`; `br`; bold (`b`, `strong`), italic
  (`i`, `em`, `cite`, `dfn`, `var`); `q` gets quotation marks; checkboxes become `[x]` / `[ ]`.
- Links only for `http`, `https` and `mailto` (at most 8 KiB); other targets leave their text
  (`links_as_text`). Relative links are not resolved.
- Images become their alternative text (`images_as_text`), or are dropped without one
  (`images_dropped`).
- Tables: rows in display order (head, bodies, foot), `colspan`/`rowspan` expanded with empty
  cells, short rows padded, caption as a paragraph before the table, blocks inside a cell joined
  with line breaks. A table is page **layout** and its cells become ordinary blocks when it has a
  single cell, `role="presentation"`/`none`, or a cell with a heading, rule or another table
  (`layout_tables_unwrapped`).
- Dropped and counted: `script`, `style`, `noscript`, `template`; `iframe`, `object`, `svg`, `math`,
  `canvas`, `audio`, `video`, ...; hidden content (`hidden`, `aria-hidden="true"`, inline
  `display:none` or `visibility:hidden`; stylesheets are not evaluated); `<title>`; form fields;
  comments; and the formatting the model cannot hold (`code`, `del`, `u`, `sub`, `sup`, ...: the
  text stays).
- Limits of the model: a list item is one block, so paragraphs, code and quotations inside an item
  become lines of its text (`code_blocks_as_item_text`), and text after a nested list becomes a
  paragraph (`item_continuations_as_paragraphs`); list start values are lost; levels stop at 9;
  quotations do not nest; header cells are not marked.
- Character sets: UTF-8; UTF-16 with a byte order mark; windows-1252 when the page declares
  Latin-1, ASCII or windows-1252. Any other declaration is `unsupported_charset`; undeclared bytes
  that are not UTF-8 are `invalid_utf8` (use `charset=windows-1252`).

## Markdown -> document

The capsule's Markdown -> HTML conversion plus the mapping above. That conversion leaves reference
links and raw HTML as literal text, so `src/markdown_reader.cpp` prepares the source: raw HTML
becomes marker words, reference links become inline links to marker addresses, and all markers are
restored in the converted HTML (as markup in text, as the original source inside code). On top
of CommonMark, GFM tables and strikethrough (kept as plain text) this adds:

- link reference definitions with full, collapsed and shortcut references for links and images;
- inline raw HTML and HTML blocks, including multi-line comments. Incomplete tags, and unclosed
  elements that would swallow the rest of the file, stay text;
- bare `http://`, `https://`, `www.` and mail addresses (GFM autolinks);
- YAML (`---`) and TOML (`+++`) front matter, dropped and counted (`front_matter_bytes_dropped`).

Not interpreted, kept as literal text: footnotes, definition lists, math, emoji codes, directives.

## Plain text -> document

UTF-8 (optional BOM), UTF-16 with a BOM, or `charset=windows-1252`. Blank lines separate
paragraphs; line breaks and indentation are kept (`join_lines=true` joins lines with a space);
every form feed is a thematic break. NUL bytes are `binary_content`.

Everywhere, C0 controls (except TAB and LF), DEL, U+FFFE and U+FFFF become U+FFFD and are counted,
so that XML-based writers accept the text. A source without any text is `empty_document`.

## Document -> HTML

One UTF-8 HTML5 page: doctype, charset, title, and only `h1`-`h6`, `p`, `br`, `strong`, `em`, `a`,
`ul`/`ol`/`li`, `blockquote`, `pre`/`code`, `hr` and table elements. No style, script, image or
event attribute is ever written; every text character is escaped; targets are percent-encoded
and limited to `http`, `https`, `mailto`. List items may deepen one level at a time
(`html_list_levels_adjusted`). The model does not mark header cells, so cells are `td` unless
`header_row=true`. Blocks without text are skipped and counted.

## Limits and failures

| Limit | Value | Failure |
| --- | --- | --- |
| HTML and Markdown source | 16 MiB (or the registry limit when lower) | `source_limit` |
| Plain text source | the registry limit | `source_limit` |
| Markup nodes; blocks + runs + cells | `maximumItems` each (at most 4,000,000) | `item_limit` |
| Text plus a fixed charge per run, cell and block | `maximumModelBytes` | `model_limit` |
| Intermediate HTML of a Markdown file | 256 MiB, or `maximumModelBytes` when lower | `model_limit` |
| Open HTML elements / Markdown containers | 256 / 64 | `depth_limit` |
| Markdown links and images | 100,000 | `link_limit` |
| Comment, bracket and emphasis scanning by the shared parsers (see below) | an estimated 8 s of lookahead (fixed formula) | `work_limit` |
| HTML output | `maximumOutputBytes` | `output_limit` |

`html_tree.cpp` looks for `--!>` from every comment to the end of the source, which is quadratic
for a file made of comments. This capsule may not change that file, so it computes the cost first
and refuses with `work_limit`. The Markdown preparation has its own lookahead budget; when a
hostile file uses it up, the remaining raw HTML stays literal text. The shared Markdown inline parser
is quadratic in open image brackets times links, and in emphasis runs, of one paragraph; that cost is
bounded by the same estimate and `work_limit` (about 180,000 emphasis runs in one paragraph).

## Qualification

`tests/docbridge_tests.cpp`: exact models for each construct above, exact HTML, limits at their
boundaries, 27 pathological sources with a time bound, truncation at every byte and 8,000 seeded
mutations (2,000 under AddressSanitizer) for both HTML and Markdown (each result is written and read back), round trips,
determinism, the registry route of every sample.

`tests/html_oracle.py` (run by the test when `python3` exists) parses the written pages with
Python's `html.parser`, requires strictly balanced markup and allowed nesting, attributes and link
schemes, rebuilds the document from the page and compares it with the model.

Corpus (17 public GitHub repositories, shallow clones, not committed; run with
`--corpus LIST OUT`): commonmark-spec, pandoc, pip, ripgrep, react,
tailwindcss, the Rust book, free-programming-books, awesome lists, html5-boilerplate, MDN
dom-examples and learning-area, mozilla/readability saved pages, html5lib-tests.

| Files (distinct) | Converted | Rejected |
| --- | --- | --- |
| 4,256 Markdown | 4,252 | 4 `empty_document` |
| 703 HTML | 635 | 67 `empty_document` (script-only shells), 1 `unsupported_charset` (GBK) |
| 304 plain text | 302 | 1 `binary_content`, 1 `invalid_utf8` (both intended by the source repository) |

- `html.parser` oracle: 5,189 pages, no failure.
- cmark-gfm (pip `cmarkgfm`) as an independent Markdown parser: its HTML and the Markdown source
  give the same document (kinds, levels, text, links, bold, italic, language) for 4,238 of 4,252
  files and 88,428 of 88,445 blocks. The rest is footnotes, `|` rows after an over-long table,
  and rare link edge cases.
- html5lib (pip) as an independent HTML parser: no visible letter or digit missing in 635 pages
  (2.2 million); the only extra characters are the `x` of checked boxes.
- Slowest file: 0.6 s (714 KB Markdown table).

## Known gaps

1. Footnotes, definition lists and math in Markdown stay literal. Link definitions inside block quotes
   stay literal as well, and their references remain text.
2. Relative links become text; there is no base address option.
3. Declared character sets other than UTF-8, UTF-16 and windows-1252 are rejected.
4. Code blocks inside list items lose their preformatted style, and list start values are lost
   (the model cannot hold them).
5. Stylesheets are not evaluated, so content hidden by CSS classes is kept.
