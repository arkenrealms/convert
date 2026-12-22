# arken_fmt_epubw_v1

EPUB writer: an `Encoder` for the built-in `epub` format from model kind `document`
(`arken::document::v1::Document`). It registers no format of its own. No third-party code; it uses
the ZIP writer and XML escaping of `arken_document_extraction_v1/kit.hpp` and SHA-256 of
`arken_digest_v1`.

## What is written

EPUB 3.3 with an EPUB 2 NCX for older readers:

```
mimetype                       first, stored, at byte 38
META-INF/container.xml
EPUB/style.css                 one small style sheet
EPUB/text/chapter-0001.xhtml   one file per chapter
EPUB/nav.xhtml                 table of contents, nested by heading level
EPUB/toc.ncx                   the same entries for EPUB 2
EPUB/package.opf               metadata, manifest, spine
```

| model | XHTML |
| --- | --- |
| heading 1-6 | `h1`-`h6`, with an `id` when listed in the contents |
| paragraph | `p`; LF, CR LF and CR become `br` |
| bold, italic, link | `strong`, `em`, `a`; neighbouring runs with one target are one link |
| list_item | nested `ul`/`ol` inside the parent `li`; skipped levels get an unmarked `li class="gap"`; empty items stay, so numbering is right |
| table | `table`/`tbody`/`tr`/`td`; ragged rows stay ragged; `table_header` marks the first row with `thead`/`th` |
| block_quote | consecutive quotes are one `blockquote` |
| thematic_break | `hr` |
| code_block | `pre`/`code class="language-x"`, text exact |

- **Chapters** start at headings up to `split_level`. Text before the first heading is a file of its
  own, listed as the title when one is given, else as "Front matter". Its title is an
  `<h1 hidden="hidden">`: readers that take missing titles from the contents (the built-in one does)
  then add nothing to the text. A document without headings is one file.
- With more than 3072 split headings, neighbouring chapters share a file; all stay listed.
- A file past 1 MiB continues in a new file at the next block that is not inside a list or a
  quotation. Navigation does not list the continuation. One huge list or table is not divided.
- **White space**: tabs, repeated spaces and spaces at a line start are kept in the file inside
  `<span class="ws">` (`white-space: pre-wrap`). Readers that ignore the style sheet, among them the
  built-in extractor, collapse them.
- **Identifier**: `urn:uuid:` version 8 (RFC 9562) from a SHA-256 over the model, title, author and
  language. The clock is never read: `dcterms:modified` is `2000-01-01T00:00:00Z` unless given.
- Languages ar, arc, ckb, dv, fa, he, ps, sd, ug, ur and yi set right-to-left text and page progression.
- "Untitled" and "Front matter" are English whatever the language.

## Options

| option | type | default |
| --- | --- | --- |
| `title` | text, 1-1024 bytes | first heading, else "Untitled" |
| `author` | text, 1-1024 bytes | none |
| `language` | BCP 47 tag, well-formed by RFC 5646 | `en` |
| `identifier` | text, 1-256 bytes, no white space | from the content |
| `modified` | `CCYY-MM-DDThh:mm:ssZ` | `2000-01-01T00:00:00Z` |
| `split_level` | 1-3 | 1 |
| `toc_depth` | 1-6; headings that start a file are always listed | 3 |
| `table_header` | true/false | false |

## Counted, never silent

`links_dropped`: the text stays, the target does not. Only absolute http, https, ftp, mailto and tel
targets with a valid host are written, so relative targets, anchors, `javascript:`, `data:` and
`file:` are dropped, and so are links without text. Hosts that a URL parser refuses are not valid:
empty labels, malformed IPv6, a numeric last label unless the host is four decimal octets, and
non-ASCII punctuation, compatibility forms and (at a label start) combining marks. `links_escaped`: characters a URL may not contain were percent-encoded.
`replaced_characters`: invalid UTF-8 bytes and characters XML cannot carry became U+FFFD.
`code_languages_dropped`: labels with white space, over 256 bytes or not valid text. Any of these
four marks the result `lossy_output`. Also reported: `empty_blocks_dropped`, `list_level_gaps`,
`preserved_whitespace`, `carriage_returns_normalized`, `chapters_merged`, `chapter_continuations`,
`toc_entries_omitted`, `toc_labels_clipped` (contents labels over 1000 bytes; the heading itself is whole).

## Failures and limits

`invalid_options`, `invalid_document` (heading level outside 1-6, list level above 8, unknown block
kind), `empty_document`, `block_limit` (registry `maximumItems`), `expanded_limit` (256 MiB
uncompressed or `maximumModelBytes`, checked while writing), `output_limit`, `allocation_failed`.
At most 50000 headings, or 4 MiB of labels, are listed besides those that start a file. Work is
linear in the model; there is no recursion.

## Verification

- `epubw_tests`: exact markup, an independent structural validator (container, metadata, manifest and
  spine agreement, element nesting, every href and fragment, nav equal to NCX and in reading order),
  and a re-read with the built-in EPUB extractor to an equal model. Run over every pair of consecutive
  list shapes, every triple of block kinds, 3000 random documents with random options, and 3000
  documents with damaged strings and levels. Every limit at its boundary, a pinned identifier,
  determinism, the registry route with each option, truncation and 2000 mutations of the sample.
  "Equal" means equal after the collapsing described above, empty blocks and trailing line breaks
  removed; models without such text compare exactly.
- `Fmt.epubw.Oracle` (`tests/epub_oracle.py`): about 200 books through Python `zipfile`, expat and
  `html.parser` (the HTML reading must nest and read like the XML one), `unzip -t` and `7z t`.
- Both pass under AddressSanitizer and UBSan.
- EPUBCheck 5.4.0 (not run by the tests, it needs Java): no error or warning in the 196 books of
  `--emit`, 55 edge-case books (hosts, language tags, odd characters, tables, files past 1 MiB)
  and 54 books made from epub3-samples, mammoth.js, python-docx and ebooklib files.
- Corpus (shallow clones, not committed), read by the built-in extractors, written, validated, read
  back equal, then checked by the Python oracle (`--corpus`, `--check`):

| corpus | files | rejected by the reader | no text | written and equal | identical without normalizing |
| --- | --- | --- | --- | --- | --- |
| epubcheck, pandoc, python-docx (epub, docx, odt, rtf, pptx) | 428 | 14 | 21 | 393 | 349 |
| IDPF epub3-samples (packed with zip), Apache POI and Tika test files | 517 | 56 | 46 | 415 | 300 |

  4340 content documents; 988 links written, 37 dropped, 0 escaped, 0 characters replaced.

## Known gaps

1. Non-ASCII link hosts are filtered by character block, not by the full IDNA tables, so an unusual
   host that IDNA disallows can still be written.
2. The model has no images, footnotes, covers or cell spans, so books have none.
3. Chapters are not split at level 2 when a document has no level-1 heading; use `split_level`.
4. A single list or table larger than 1 MiB stays in one file, which some reading devices load slowly.
