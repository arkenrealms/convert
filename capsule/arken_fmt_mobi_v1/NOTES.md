# arken_fmt_mobi_v1

Kindle and Mobipocket e-books, decode only, model kind `document`.

| format id | extensions | media type |
| --- | --- | --- |
| `mobi` | mobi, prc | application/x-mobipocket-ebook |
| `azw3` | azw3, azw | application/vnd.amazon.ebook |

Both ids use the same reader, so a MOBI 6 book named `.azw` or a KF8 book named `.mobi` reads.
`sniff` separates them: `azw3` is a file whose first header is version 8.

## Profile

- Container: PalmDB with type `BOOKMOBI` or `TEXtREAd`. Record offsets must be bounded and
  non-descending, and start behind the record table.
- Headers: PalmDOC; MOBI (any version; 8 is KF8); EXTH title (503), author (100), publisher
  (101), date (106), ISBN (104), language (524) go to the Report. The title (EXTH 503, else the
  full name, else the PalmDB name) becomes a leading level 1 heading unless the book already
  starts with a heading of the same text. Other EXTH fields are not reported.
- Text records: stored, PalmDOC LZ77, HUFF/CDIC (nested phrases expanded once, cycles rejected);
  trailing entries for every extra-data flag, including the multibyte overlap.
- Encodings: CP1252 and UTF-8. Invalid bytes become U+FFFD and control characters are removed,
  both counted.
- KF8 (AZW3, and the KF8 part of joint files found through EXTH 121 or the `BOUNDARY` record):
  the XHTML files are put back together from the FDST, skeleton and fragment tables. A book
  without a skeleton table is read as one flow in stored order (`kf8_reassembled` = false). Text
  that no table names is still read, at its stored position, and counted (`kf8_unreferenced_bytes`).
  The MOBI 6 part of a joint file is a duplicate and is skipped (reported).
- Markup: a tolerant single-pass tag reader. Headings, paragraphs, nested lists, block
  quotations, tables (nested tables flattened into the cell), `pre`, line breaks, bold, italic,
  http/https/mailto links; `mbp:pagebreak` and `hr` become thematic breaks (leading, repeated
  and trailing ones collapse). Two `br` in a row end the paragraph. Paragraphs inside one list
  item are joined by a line break. An element left open never hides text.
- Two readings of presentation markup, both counted in the Report:
  `headings_from_font_size` - a short block entirely in font size 5 (level 2) or 6-7 (level 1),
  which is how converters wrote titles for the first Kindles; `layout_quotations_flattened` -
  in MOBI 6, when at least 8 quotations hold most of the running text, `blockquote` is
  indentation and becomes a paragraph.
- PalmDOC without a MOBI header: plain text (paragraph per line, or blank-line separated) or,
  when its first 4 KiB show HTML tags, markup.
- Dropped and counted: images (elements and records), fonts, media, scripts and styles, SVG,
  MathML, form controls, internal links (`filepos`, `kindle:`, fragments), further KF8 flows,
  merged cells. The dictionary index is reported when present; headwords and definitions in the
  text are read, inflection tables are not.

## Rejections

`drm` (any encryption type other than 0, in the first header or the KF8 header), `unsupported_variant` (Topaz, KFX, eReader and
other PalmDB books, Print Replica), `unsupported_compression`, `unsupported_encoding`,
`truncated`, `wrong_magic`, `invalid_container`, `invalid_header`, `corrupt_text` (also: less text
than the header declares), `invalid_index`, `no_text` (image-only books), and the limits
`source_limit`, `text_limit`, `item_limit`, `nesting_limit`.

A cut inside the last record is recognised through the four-byte end record that MOBI writers
append. A file without one is read and reported (`end_record_missing`); a cut inside its
last resource record cannot be seen.

## Limits

Decompressed text 64 MiB (and a quarter of the model budget), model 512 MiB, 1,000,000 blocks,
rows, cells and index entries, nesting 256, 1,000,000 phrases, phrase depth 32, phrases 1 MiB each and 64 MiB
together, 1 GiB of bytes moved or searched while inserting fragments, links 8192 bytes. All lookahead in
the tag reader is linear; the tests hold 2 MB pathological inputs.

## Verification

- `tests/mobi_tests.cpp` has its own writer (`builder.hpp`: LZ77, HUFF/CDIC, INDX/TAGX/IDXT,
  EXTH, joint files) and checks every compression with six flag sets and three record sizes,
  about 45 markup cases, every rejection except memory exhaustion, limits at their boundary,
  truncation at every prefix and 30,000 seeded mutations of five files, determinism and the
  registry route of every sample. Also run under AddressSanitizer and UndefinedBehaviorSanitizer,
  as were 150 mutations each of the 25 corpus files below 700 kB (3,750 inputs) and 60 each
  of twelve converted books: no finding.
- Oracle: Python `mobi` 0.4.1 (KindleUnpack; GPL, run as a separate tool only, never linked or
  copied) through `tests/oracle_compare.py`, comparing all characters without white space.
- Corpus (never committed): 27 files from public repositories (libmobi samples, Apache Tika,
  openpreserve format-corpus, SumatraPDF, iscc/mobi, mixu) written by kindlegen, Mobipocket
  Creator-era tools, calibre and others; and 42 files converted by calibre 7.6 from
  EPUB 3 samples (MOBI 6 compressed and stored, joint, AZW3).
  Result: 60 books equal the oracle character for character, none differs. Six are rejected as
  they should be (three DRM, one damaged HUFF table, one unknown compression, one with images
  only); three are read here but the oracle package fails on them (two synthetic KF8 files
  without index tables, one PalmDOC file without a MOBI header).
- Findings fixed from the corpus: joint files with a single flow keep the MOBI 6 meaning in the
  FDST field; `blockquote` and `font` used as layout.

- Independent review: book names that look like KFX or Topaz magic, text behind the last FDST
  flow, code windows without a length, memory of valueless index tags and quadratic blank lines
  were fixed, each with a regression test; 8 further calibre books and 9 corpus files equal the oracle.

## Known gaps

1. KF8 styling that exists only in CSS (bold, italic, headings, page breaks by class) is not read.
2. Images, covers and their alternative text are dropped (counted): the model has no images.
3. The NCX/navigation and dictionary inflection indexes are not read.
4. DRM, KFX, Topaz and Print Replica stay rejected.
5. Code pages other than CP1252 and UTF-8 (rare old .prc files) are rejected.

No third-party code. `src/samples.inc` is written by the test executable's `--dump-samples`.
