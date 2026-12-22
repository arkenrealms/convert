# arken_fmt_markupr_v1

Five lightweight markup **readers** into the document model (`arken_document_extraction_v1/api.hpp`):
reStructuredText, Org, MediaWiki, AsciiDoc and Textile. Decoders and samples only, model kind
`document`, no options, no third-party code.

**This capsule needs `arken_fmt_markupw_v1` in the server**: that capsule registers the format ids
`rst`, `org`, `mediawiki`, `asciidoc` and `textile`; this one adds the decoders. The tests link the
writers for round trips and also register the decoders over local stub formats.

## Rules shared by all readers

- UTF-8 (BOM allowed), LF, CRLF or CR. Other encodings and NUL are rejected (`invalid_text`);
  C0/C1 controls are removed and counted. UTF-16 is not decoded.
- A construct outside the profile is never an error: it stays as text. Everything flattened,
  resolved or dropped has a counter in the report (block counts always, others when not zero).
- White space collapses to single spaces outside code. Typographic replacements (`--`, `...`,
  `(C)`, straight quotes) are not applied.
- The model has no inline code, underline, strike or superscript: the text stays (counted).
- Later paragraphs of a list item are joined to it with a line break, so numbering survives; code,
  tables and quotes inside an item follow it as blocks. List levels beyond 9 and headings beyond 6
  are clamped (counted).
- A quote is a run of `block_quote` paragraphs; lists, code and tables inside keep their own kind.
- A table cell holds runs only: its paragraphs, items and code become lines (counted). Row and column
  spans are filled with empty cells (counted). The model has no header flag.
- Links keep the authored target, relative ones too; the writers decide which are safe. Links inside
  the document or wiki become text (counted). Images become their alternative text, else their address.
- Definition lists become paragraphs, term then definition. Admonitions become a bold label
  paragraph and the content. Footnotes stay in place as text, except MediaWiki `<ref>`.

## Profile per syntax

- **rst**: titles (under- or overline, levels in order of first use, only outside nested blocks),
  bullet, enumerated, definition, field and option lists, `::` (indented and quoted), doctest,
  line blocks, block quotes, grid and simple tables with spans, transitions, comments. Inline:
  emphasis, strong, literal, roles (`strong` and `emphasis` applied, `:pep:`/`:rfc:` prefixed, other
  roles as text), named, anonymous, embedded and aliased targets resolved from the whole file,
  addresses, footnote references, substitutions (`replace`, `image`, `unicode`). Directives:
  code/code-block/sourcecode/parsed-literal/math, image, figure, list-table, csv-table (inline
  data), table, admonitions, version notes, topic, sidebar, rubric, containers, tabs. Any other
  directive (`toctree`, `include`, `contents`, `raw`, `automodule`, ...) is kept as a code block.
- **org**: headlines (TODO words including `#+TODO:`, priorities and tags dropped), lists with
  checkboxes and terms as text, src/example/export/quote/verse/center/comment and custom blocks,
  comma escapes, `: ` lines, tables, 5 or more dashes, footnotes, `#+TITLE` as a level-1 heading,
  `#+CAPTION` as a paragraph. Drawers, planning lines, comments and other keywords dropped. Inline:
  emphasis, links, targets, export snippets (dropped), a few entities, `\\`, zero width escapes.
  `SELECT_TAGS`, `COMMENT` subtrees, macros, LaTeX and citations are not interpreted.
- **mediawiki**: headings, `* # ; :` lists, apostrophes by MediaWiki's own balancing rules, internal
  and external links, `File:` captions, tables (attributes, caption, spans, nested tables as lines),
  pre, nowiki, syntaxhighlight/source, blockquote, leading-space text, HTML formatting tags,
  character references, `----`. Dropped: templates and parameters (nested ones counted), `<ref>`,
  comments, categories, magic words, `<includeonly>`. Templates are not expanded, so text that
  only a template shows is absent from the result. HTML tables lose their structure (cells
  stay separate words).
- **asciidoc**: title and header (author and revision lines dropped), `==`, `##` and underlined
  sections, all list marks with `+` continuations, callouts, definition lists, listing, literal,
  fenced, quote, verse, example, sidebar, open, passthrough and comment blocks, admonitions, tables
  (cols, spans, copies, `a` and `l` cells, csv, dsv), block titles, literal paragraphs, attribute
  entries and references, `ifdef`/`ifndef` (`ifeval` is taken as true). Inline: constrained and
  unconstrained marks, roles, passthroughs, link/xref/image/footnote/kbd/btn/menu/stem macros,
  curved quotes, anchors, escapes, ` +`. `include::` and other block macros are dropped (counted).
  Callout marks inside code stay as written. Block titles without a block stay as paragraphs.
- **textile**: h1-h6, p, bq, bc, pre, notextile, fn, `###.`, each also extended (`..`), attributes
  dropped, lists, definition lists, tables with spans, phrase marks and their bracketed forms, links
  with aliases, images, `==`, simple HTML. Line breaks inside paragraphs are kept, as Textile does.

## Limits and rejections

`source_limit`, `text_limit` (model text, tab and attribute expansion), `item_limit` (blocks, runs, rows,
cells; 1,000,000), `line_limit` (4,000,000 source lines including the copies nested blocks hold),
`complexity_limit` (a step budget of ten million plus 100 per source byte; only pathological input
reaches it), `empty_document`, `invalid_text`, `allocation_failed`. Blocks and inline markup nest at
most 24 deep; deeper blocks stay as preformatted source. A colspan is at most 1000. Plain text has
no integrity data, so a truncated file reads as the shorter document it is.

## Evidence

`tests/markupr_tests.cpp`: 22 documents with the exact model and exact counts (`tests/cases.inc`,
regenerate with `--print` and review), the same with CRLF and BOM; what the writers write comes back
unchanged for a tour and 23 look-alike paragraphs in every syntax; 3000 hostile texts through every
reader twice; every prefix and 200 mutations of every case; about 100 pathological inputs of 200 kB
and more; limit boundaries; every sample to every registered format and back. Clean under
AddressSanitizer and UBSan.

Corpus: 1510 files from shallow clones of docutils 6370a04, flask 49943b5, requests 76dfda3, boto3
7be6b63, pip 4a58567, org-mode e8113d5, org-ql 4b8330a, bitcoin/bips 0920e60, asciidoctor ad60053,
asciidoctor-pdf 2183515, pandoc 23d5e61, redcloth 8253247, php-textile 0e81e48, python-textile b685a14
and others. Every file went through all five readers under both sanitizers without a crash.
In their own syntax 45 of the 1510 hold no visible text and 3 rst files are not UTF-8; the slowest took under
20 ms, and 1.3 to 3.2 MB of joined Org, MediaWiki or AsciiDoc files read in under 0.1 s.

Files compared with an independent reader; each column counts files that agree completely:

| syntax | reference | compared | text | headings | lists | code | tables |
| --- | --- | --- | --- | --- | --- | --- | --- |
| rst | docutils 0.23.2 | 834 | 678 | 823 | 830 | 779 | 830 |
| org | pandoc 3.1.3 | 62 | 32 | 41 | 51 | 53 | 61 |
| mediawiki | pandoc 3.1.3 | 214 | 130 | 207 | 198 | 147 | 206 |
| asciidoc | Asciidoctor 2.0.20 (DocBook, read by pandoc) | 283 | 140 | 213 | 257 | 246 | 273 |
| textile | pandoc 3.1.3 | 62 | 40 | 61 | 59 | 60 | 62 |

The remaining differences were sampled, not all traced. Those seen come from the profile (TODO words,
tags, footnotes, images, directives kept as source, joined item paragraphs), from what the reference
loses (block titles in DocBook) or from pandoc's own reading (`<pre>` with markup, `<img>`,
MediaWiki table headers). For rst the reference was adapted to the profile: unknown directives as
literal text, footnote labels ignored.

The corpus revealed and fixed: multi-line `__` targets, field bodies on the next line, lines of Unicode
white space, `*\*x*`, parsed literals, directives in table cells, `a|` cells, attribute entries over
several lines, footnotes attached to a word, list marks after an attached paragraph, `term :=` lists.

Independent review: 40 Django documentation files converted by pandoc 3.1.3 to each syntax and read
back keep on average 98.9 % (rst), 99.6 % (org), 98.5 % (mediawiki), 99.9 % (asciidoc) and 98.0 %
(textile) of the words of pandoc's plain text; the inspected differences are role targets, `<ref>`
content and `&quot;` in `<pre>`, which pandoc leaves undecoded.

Random documents written by `arken_fmt_markupw_v1` and read back (4000 each): writing the result again
gives the same bytes for 3928 rst, 3871 org, 3928 mediawiki, 3918 asciidoc and 3916 textile documents.
