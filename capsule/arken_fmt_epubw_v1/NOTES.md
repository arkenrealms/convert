# arken_fmt_epubw_v1

EPUB writer: the encoder `epub` <- `document`. The format id `epub`, its sniffer and its
reader are built in (`arken_document_extraction_v1`), so this capsule registers only the
encoder and one sample. No third-party code. The document kit (`kit.hpp`) supplies the ZIP
writer and XML escaping.

## What is written

EPUB 3.3 with an EPUB 2 NCX for older reading systems. Archive order: `mimetype` (first,
stored, no extra field), `META-INF/container.xml`, `EPUB/style.css`,
`EPUB/chapter-NNNN.xhtml`..., `EPUB/nav.xhtml`, `EPUB/toc.ncx`, `EPUB/package.opf`.

| model | XHTML |
| --- | --- |
| heading 1-6 | `h1`-`h6` with an id; levels up to `split_level` start a new file |
| paragraph | `p` |
| bold, italic, link | `strong`, `em`, `a` (one `a` across runs with the same target) |
| line feed in text | `br` |
| list item, level 0-8 | nested `ul`/`ol`; a depth jump adds an unmarked `li class="gap"` (`list_levels_bridged`), numbered 0 in an `ol` so that the next item is 1 |
| table | `table`/`tbody`/`tr`/`td`; ragged rows stay ragged |
| consecutive block quotes | one `blockquote`, one `p` each |
| code block | `pre` > `code class="language-x"`, text exact |
| thematic break | `hr` |

- Chapters: a content document that reaches 400 KiB continues in a new one at the next
  top-level block (`chapter_continuations`; one list, quotation or table is never cut). Above
  2000 chapters consecutive ones share a file (`sections_per_chapter`), which keeps a book
  within the built-in reader's 4096 items.
- Contents: `nav.xhtml` and `toc.ncx` hold the same nested outline of headings up to
  `toc_depth`. Labels are one line of at most 256 characters (`toc_labels_shortened`; the
  heading itself is complete). A heading with no visible character is listed as "Section N".
  Text before the first heading is listed under the book's title.
- A content document without a heading carries its title as `<h1 hidden="hidden">`: not
  displayed, but the document names itself, and a reader that gives untitled chapters
  their contents label as a heading (the built-in one does) adds nothing.
- White space that HTML collapses (tabs, repeated, leading and trailing spaces) stays in the
  text inside `<span class="ws">`, styled `pre-wrap` (`whitespace_runs_styled`).
- Identifier: `urn:uuid:` with a version 8 UUID from the SHA-256 of the content documents,
  title, language and authors. `modified` does not change it.
- Right-to-left languages (or an explicit Arab/Hebr/Syrc/Thaa/Nkoo/Adlm script subtag) set
  `dir="rtl"` and the page progression.
- Same model, options and limits, same bytes. No clock, no randomness, ZIP times 1980-01-01.

## Options

| option | default | |
| --- | --- | --- |
| `title` | first level-1 heading, else first heading, else "Untitled document" | at most 1024 bytes |
| `author` | none | several separated by `;` |
| `language` | `en` | BCP 47 shape, at most 35 characters |
| `modified` | `1980-01-01T00:00:00Z` | `CCYY-MM-DDThh:mm:ssZ`, checked against the calendar |
| `split_level` | 1 | 1-3 |
| `toc_depth` | 3 | 1-6 |
| `table_header` | false | first row of each table as `th` (the model does not say which tables have one) |

## Dropped or changed, always counted

- `links_dropped`: the text stays, the target does not. Kept are absolute http, https, ftp,
  mailto and tel URLs with a plausible host and port, up to 8 KiB. Relative references are
  dropped because nothing in the book could answer them.
- `links_normalized`: spaces and other characters a URL cannot hold are percent-encoded.
- `characters_replaced`: invalid UTF-8 and characters XML 1.0 cannot carry become U+FFFD.
- `code_languages_dropped`: labels outside `[A-Za-z0-9_+.#-]{1,32}`.
- `empty_blocks_skipped`, `empty_rows_skipped`: blocks holding only white space; rows without cells.
- `levels_clamped`: heading levels outside 1-6, list levels above 8.

Dropped links, languages and rows, replaced characters and clamped levels also set `lossy_output`.

## Failures

`empty_document`, `invalid_options`, `invalid_model` (unknown block kind), `block_limit`,
`cell_limit` (rows or cells), `content_limit` (uncompressed members, or more than ZIP can list), `output_limit`,
`allocation_failed`. Nothing is returned with a failure. There is no recursion; markup is
written against the content budget and text is escaped in 64 KiB pieces.

## Proof

- `epubw_tests`: exact markup for each block kind; the fixtures and 6000 seeded random
  models (a third with invalid text, kinds and levels) re-read with the built-in extractor. Every
  well-formed model must come back equal after HTML white-space collapsing. Also the link
  table, every option and rejection, each limit at its boundary, a failure of every single
  allocation, determinism, the registry route, sample truncation at every byte and 4000 mutations.
- `epubw_oracle.py` (Python `zipfile` and ElementTree only): mimetype bytes and storage,
  manifest = archive, spine = content documents, every `href`/`src` and fragment resolves,
  unique ids, element nesting, nav = NCX, play order, reading order, and the exact text of
  every block and cell, white space included.
- Corpus: 679 files from public repositories (pandoc, w3c/epub-tests, IDPF/epub3-samples,
  python-docx, epublib, mammoth.js; the unpacked EPUB trees were zipped first), each
  converted twice (defaults, and `split_level=3 toc_depth=6 table_header=true`).

  | source | files | written, re-read equal | rejected by the source reader | no text (`empty_document`) |
  | --- | --- | --- | --- | --- |
  | epub | 268 | 241 | 12 | 15 |
  | docx | 214 | 195 | 0 | 19 |
  | odt | 55 | 48 | 0 | 7 |
  | pptx | 122 | 121 | 0 | 1 |
  | rtf | 20 | 18 | 2 | 0 |

  All 623 books pass the Python oracle (`epubw_oracle.py --check`). No difference or crash was found.
- W3C EPUBCheck 5.2.1 (EPUB 3.3 rules, not part of the tests): no error or warning for all ten
  fixtures (one of 1050 chapter files), a book of 15 unusual link targets, and a sample of
  71 of the corpus books.
- AddressSanitizer and UBSan (GCC 13): both tests pass.

## Known gaps

1. The document model has no images, footnotes, metadata, table header flags or list start
   numbers, so none are written. An ordered list interrupted by a paragraph restarts at 1.
   There is no cover image.
2. The built-in reader keeps only http, https and mailto links, and collapses white space: ftp and
   tel targets and repeated spaces are in the book but do not survive a re-read by it.
3. A single list, quotation or table is never split, so a very large one gives one large
   content document. The built-in converter reads members up to 16 MiB.
4. Links between chapters: the model holds only raw targets, so fragments become text.
5. SHA-256 is a private copy (`src/sha256.hpp`): `arken_digest_v1` depends on schema capsules
   whose JSON recipe is not in this tree.
