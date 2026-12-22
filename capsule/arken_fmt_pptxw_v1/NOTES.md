# arken_fmt_pptxw_v1

PowerPoint (`.pptx`) writer: `Encoder pptx <- document`. The format id `pptx`, its decoder and its
sample are built in (`arken_file_conversion_v1`), so this capsule registers only the encoder and no
sample. No third-party code of its own; ZIP, deflate and XML escaping come from the document kit
(`arken_document_extraction_v1/kit.hpp`). Memory-only, integer layout arithmetic, no clock:
the same document and options give the same bytes.

## Package

`[Content_Types].xml`, `_rels/.rels`, `docProps/core.xml` (title only, no dates or author),
`docProps/app.xml`, `ppt/presentation.xml`, `presProps.xml`, `tableStyles.xml`, one theme, one slide
master, two layouts ("Title Slide", "Title and Content") and one part per slide. Transitional
PresentationML. Fonts are named, not embedded: Calibri and Courier New.

## Options

| option | values | default |
| --- | --- | --- |
| `title` | one non-blank line, at most 300 characters | none |
| `split_level` | 1..6 | 2 |
| `aspect` | `16:9` (13.33 x 7.5 in), `4:3` (10 x 7.5 in) | `16:9` |

## Mapping

- **Title slide**: `title`, else the first level-1 heading (at its place in the document; earlier
  text stays before it). If the whole opening section is one paragraph of at most 200 characters it
  becomes the subtitle; otherwise the text after a title slide goes on a slide that repeats the title.
  With `title`, level-1 headings are ordinary headings.
- **Headings** up to `split_level` start a slide and are its title. Deeper ones are bold
  paragraphs that move on with the text or table below them, never left at the foot of a slide. Titles shrink to fit; one over 300 characters is cut
  at a word with an ellipsis and repeated in full in the body.
- **Lists**: paragraph levels 0..8 with master bullets or `arabicPeriod` numbering. Numbers follow the
  Markdown serializer's rules and go on across slides (`startAt`).
- **Quotes** are indented italics. **Code** is one 14 pt Courier New paragraph with line breaks; spaces
  and tabs are kept exactly. A line break in text is `a:br`.
- **Links**: `http`, `https`, `mailto`, percent-encoded, at most 2048 bytes, with a plausible host and
  no user information. Others keep their text and are counted. A link without text, or in a blank paragraph, shows its address.
- **Tables** are `a:tbl` graphic frames with the first row as header. Columns are sized by content;
  short rows are padded. More than 20 columns become several tables of 20. A table that does not fit
  continues with its header repeated; a row taller than a slide is cut between lines.
- Text before a table is in the content placeholder, text after it in a text box.
- **Thematic breaks** force a new, untitled slide; they never make an empty one.
- **Right-to-left** paragraphs, by their first strong character, are marked `rtl`.
- An empty document gives one empty slide.

**Line budget**: the body holds 388.8 pt less 7.2 pt insets: 15 lines of one 20 pt paragraph, 12
one-line paragraphs, 21 lines of code. Sizes are 20/18/16 pt for levels 1/2/3 and deeper, 1.22 em
per line, 6 pt before a paragraph. Text beyond it goes to slides titled "... (continued)". A
paragraph moves whole when it fits one slide, else it is cut between lines (the LF at a cut in code is
the slide boundary; nothing else is lost). Line breaks are estimated from a small advance-width table,
because fonts are not measured.

## Limits and failures

1 000 000 blocks and 8 000 000 runs and cells (`block_limit`), 64 MiB of text and link targets (`text_limit`),
1 000 000 table cells including padding (`table_limit`), 10 000 slides (`slide_limit`), 512 MiB of slide XML
and 64 MiB of output (`output_limit`). The registry's budgets lower these. Also `invalid_options`,
`invalid_document` (unknown block kind), `allocation_failed`, `package_failed`. Text needing more than 40 lines per
admitted slide is refused before its lines are stored. No recursion over the document.

The report always has `slides_written`; other counts appear when not zero, among them `links_dropped`,
`code_languages_dropped`, `empty_blocks_skipped`, `characters_replaced` (invalid UTF-8 or characters XML
cannot carry, written as U+FFFD), `titles_shortened`, `paragraphs_split`, `table_rows_split`,
`table_cells_padded`, `levels_clamped` and `numbering_clamped` (`startAt` ends at 32767).

## Verification

- `Fmt.pptxw.pptxw_tests`: exact text re-read through the built-in PPTX extractor; every part
  well-formed, typed and reachable, every relationship id resolved; options; links; limits at their
  boundary; 200 seeded random documents (valid package, text intact, identical on repetition); registry
  route. A writer has no source bytes to truncate; random models take the place of mutation.
- `Fmt.pptxw.oracle` (skipped without python-pptx): `zipfile` and ElementTree for the package;
  python-pptx 1.0.2 for titles, text, levels, runs, links, cells, slide size and continued numbering.
- With `--xsd DIR`, every part under `ppt/` is validated against the ISO/IEC 29500-4 transitional
  schemas; with `--office N`, every N-th deck is rendered by LibreOffice and its pages counted. The
  fixtures pass both, and their rendering was inspected by eye.
- Corpus (not committed): shallow clones of python-pptx, python-docx, pandoc and epub3-samples, read
  with the built-in readers and compared with python-pptx: 467 decks (198 docx, 189 pptx, 55 odt,
  18 rtf, 7 epub), 1214 slides, no differences, all schema-valid, 19 rendered with the expected page
  count. 5 more sources (2 rtf, 3 epub) were refused by their readers.

The tests and the oracle also pass under AddressSanitizer and UBSan (with 400 random documents).
The root server project was not built with this capsule here.

## Known gaps

1. Not opened in Microsoft PowerPoint. Line breaks are estimates, so text in another font can run past
   its box until PowerPoint refits it.
2. The document model has no images, notes, merged cells, alignment, colours or underline.
3. `pptx -> pptx`: the built-in reader makes "Slide N" a level-1 heading, so the first becomes a title
   slide and the others extra heading-only slides.
4. Block quotes and code become plain paragraphs when the file is read again.
5. One body text style and theme; no speaker notes, slide numbers or footers.
