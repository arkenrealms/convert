# arken_fmt_markupw_v1

Eight lightweight markup **writers** over the document model (`arken_document_extraction_v1/api.hpp`).
Encoders only: the capsule registers no decoder and therefore no `Sample`. Family `markup`,
model kind `document`. No third-party code.

| format id | extensions | media type |
| --- | --- | --- |
| `rst` | rst | text/x-rst |
| `asciidoc` | adoc, asciidoc | text/asciidoc |
| `org` | org | text/org |
| `mediawiki` | wiki, mediawiki | text/x-wiki |
| `textile` | textile | text/x-textile |
| `dokuwiki` | dokuwiki | text/x-dokuwiki |
| `jira` | jira | text/x-jira-wiki |
| `bbcode` | bbcode | text/x-bbcode |

DokuWiki, Jira and BBCode have no customary extension, but the registry assembly rejects a
format without one, so each uses its id.

## Profile

Output is UTF-8 with LF, one final LF, deterministic. Every writer covers headings, paragraphs,
hard line breaks, bold, italic, links, nested ordered/unordered lists, tables, block quotes,
code blocks with a language and thematic breaks. Shared rules (`src/model.cpp`):

- Inline content is canonical: link holds bold holds italic holds text. White space at the edge
  of an element moves outside it; equal neighbours merge; white space at line edges is dropped.
- Links: `http`, `https`, `ftp` and `mailto` only. Other targets keep their text
  (`links_dropped`). Unsafe characters are percent-encoded. A link without text shows its target.
- List levels deepen one step at a time. Blocks without visible text are dropped and counted.
- Leading, trailing and repeated thematic breaks are dropped and counted.
- Ragged table rows are completed with empty cells. The first of two or more rows is the header
  (option `table_header`, default true; the model has no header flag).
- Controls are removed; CR, VT, FF, NEL, U+2028 and U+2029 are line breaks. Blank first and last
  lines of code are removed. Language labels must match `[A-Za-z0-9_+.#-]{1,32}`.

Per syntax:

- **rst**: backslash escapes; `|` line blocks for hard breaks; `list-table`; `code-block`, or `::`
  without a language; anonymous links. Underline style follows the open nesting depth, because
  reStructuredText infers levels from order. There is no nested inline markup: a link wins over
  bold, bold over italic (`styles_dropped`). Tabs in code are expanded to 8 columns.
- **asciidoc**: Asciidoctor syntax; numeric character references. A single leading level-1
  heading is the document title, otherwise sections start at `==`. Verbatim fences outgrow the
  code. Preprocessor directives in code get their backslash, but a code line that already reads
  `\include::...` cannot be represented and loses its backslash (`code_layout_adjusted`).
- **org**: Org has no escape character; the manual's zero width space is used
  (`zero_width_spaces_inserted`), `\vert{}` and `\dollar{}` where they work. An `#+OPTIONS:` line
  is added only when needed (`^:{}`, `-:nil`, `H:n`). Table cells hold no line breaks.
- **mediawiki**: character references; `<nowiki/>` between adjoining apostrophe runs;
  `<syntaxhighlight>` with a language (the SyntaxHighlight extension), else `<pre>`.
- **textile**: character references; `bc.`/`bc..`; `p. <!-- -->` ends an extended code block before a
  list, table or rule. Each quoted paragraph is its own `bq.`. Labels with `+ . #` are dropped.
  Indentation of the first code line is lost. Processors still curl apostrophes.
- **dokuwiki**: `%%...%%`/`<nowiki>`. Headline text and link titles are literal in DokuWiki, so
  formatting there is dropped, except that emphasis covering a whole link moves outside it. Five
  heading levels. `mailto:` with a query has no syntax. Straight quotes may be curled.
- **jira**: backslash escapes, references for `^ ~ + | ( \`; `{code:lang}` or `{noformat}`;
  `{*}x{*}` inside words.
- **bbcode**: `b i url email list quote code table tr th td hr` and heading tags by option
  `bbcode_heading` (`h`, `heading`, `bold`). BBCode has no standard escape: option
  `bbcode_escape` selects U+200B after `[` (default, works everywhere), `[noparse]`, `[plain]`
  or `&#91;`. Boards may still link bare URLs and draw smileys.

AsciiDoc, Org and Textile cannot express a nested sibling list of the other kind directly after
one; the item keeps the list's kind (`list_kinds_adjusted`).

## Limits and rejections

`maximumItems` (blocks, runs, line breaks and padded table cells, each), `maximumTextBytes`,
`maximumOutputBytes`; all are checked before the work. Failures: `invalid_text` (malformed UTF-8),
`invalid_document` (unknown block kind), `empty_document` (no visible text), `item_limit`,
`text_limit`, `output_limit`, `allocation_failed`. The inline tree is at most four levels deep.

## Evidence

`tests/markupw_tests.cpp`: exact output of all writers for two documents (`tests/expected.inc`,
regenerate with `--print` and review), exact hazards per syntax, counts, every rejection, every
output limit below the exact size, 4000 seeded hostile documents through all writers twice,
quadratic-time guards, options and the registry route (through a test decoder). Also run clean
under AddressSanitizer and UBSan.

Oracles (host only, not part of the tests). Each output was rendered by a reader of its own
syntax, and text, block kinds, heading and list levels, code lines and bold/italic/link per
character were compared with the model.

Real documents: 463 DOCX, ODT, PPTX, RTF and EPUB files from jgm/pandoc 23d5e61,
python-openxml/python-docx e454546, mwilliamson/mammoth.js 1ab0bb5 and EPUBs zipped from
IDPF/epub3-samples; 421 yield a document (36 hold no text, 6 are rejected by the readers).

| syntax | reader | text equal | text, structure and style equal |
| --- | --- | --- | --- |
| rst | docutils 0.23.2 | 421 | 421 |
| rst | pandoc 3.1.3 | 418 | 416 |
| asciidoc | Asciidoctor 2.0.20 | 421 | 421 |
| org | Emacs 29.3 Org | 421 | 421 |
| org | pandoc | 417 | 415 |
| mediawiki | pandoc | 419 | 418 |
| textile | python-textile 4.0.6 | 416 | 415 |
| textile | RedCloth 4.3.3 | 414 | 413 |
| dokuwiki | pandoc | 417 | 407 |
| jira | pandoc | 421 | 419 |
| bbcode | scratch parser written for this check | 421 | 421 |

The corpus revealed and fixed: `!` pairs read as images (Textile, Jira), a heading "Footnotes"
that Org drops, `4X4` as a multiplication sign, `A&M` over-escaped. The differences that remain
were sampled, not all traced: pandoc skips an empty first table cell, does not decode references
in `<pre>`, expands tabs and joins DokuWiki quote lines; Textile readers miss some italics that
span long or punctuated text.

A second review (47 other DOCX/RTF files from python-docx, unoconv and richdocuments: all equal in
text for every syntax; 700 further synthetic documents) compared text only: docutils, Asciidoctor and
pandoc MediaWiki agree on all, Emacs on 698 (bold and italic text that starts with a lone `*`),
python-textile on about 97 %, pandoc Jira on 98 % (it shows the backslash of `\:)`).

Synthetic hostile documents (markup fragments in random runs): docutils, and the BBCode parser,
agree on all 149 compared; Asciidoctor on all but those with the `\include::` line above; Emacs
on about 95 %; RedCloth on about 70 %; pandoc on 40 to 60 % for MediaWiki, DokuWiki and Jira.
MediaWiki, DokuWiki and Jira themselves were not available; their rules come from their
documentation, with pandoc as the only reader.
