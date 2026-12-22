# arken_fmt_pdf_v1

PDF text extraction (`pdf`, `.pdf`, `application/pdf`), decode only, model kind `document`.
Text only: pages are never rendered, images are never decoded, scripts and external references
are never followed. Memory-only; no clock, files, threads or mutable global state.

## Profile

**File structure.** PDF 1.0-2.0. Header within the first 1024 bytes (offsets may count from the
header or from the file start). Cross-reference tables, streams and hybrid files; incremental
updates (newest section wins; the `/Prev` chain is cycle-checked and at most 4096 long); object
streams; generations. When a section, the catalog or any object offset is wrong, the
cross-reference is rebuilt once by scanning for `N G obj` and object streams
(`cross_reference_rebuilt`). In a rebuilt file a page, or a page's content, that is referenced
but absent is a failure (`damaged_structure`). When a rebuilt file also lacks the closing `startxref`
after its last object, any absent part that is needed (font, form, map) is one too: a truncated file
never yields a shorter document.

**Filters.** FlateDecode (pinned stb inflater, growth bounded by a private allocator), LZWDecode
(both EarlyChange values), ASCII85, ASCIIHex, RunLength, chains up to 16; PNG and TIFF predictors
(1, 2, 4, 8, 16 bits). DCT, JPX, CCITT, JBIG2 and unknown filters on page content are
`unsupported_filter`. Content that decodes only in part is `corrupt_stream`. One tolerance:
deflate data that stops exactly at its last byte without an end marker, inside a complete stream
object, is accepted and counted (`unfinished_streams`); the check value is not verified.

**Encryption.** Standard security handler V1, V2, V4, V5 with R2-R6: RC4 40-128, AES-128, AES-256;
crypt filters including Identity. Only the empty user password is tried; otherwise `encrypted`.
Files whose string and stream filters are both Identity (only attachments sealed) open directly.
Public-key and other handlers, V3 and unknown crypt methods are `unsupported_encryption`.

**Content.** Page tree with inherited resources, boxes and rotation; content arrays; all text
operators, `q Q cm`, `gs` fonts, form XObjects (16 deep), inline images skipped, marked content
with `ActualText`, and optional content that is off by default (dropped, counted). Appearance
streams of visible annotations and form fields are read after the page content. URI link
annotations become run links. Invisible (OCR) text is kept and counted.

**Fonts.** Text comes from, in order: ToUnicode (bfchar, bfrange with arrays, codespaces); for
simple fonts the named encoding (WinAnsi, MacRoman, Standard, MacExpert, Symbol, ZapfDingbats) and
Differences through the whole Adobe Glyph List, `uniXXXX`, `uXXXXXX`, suffixes and `a_b` names; the
built-in encoding of embedded Type 1 and Type1C programs; for Type0 TrueType fonts without
ToUnicode the embedded program's own Unicode character table (`font_table_glyphs`). Where the file
states no encoding, WinAnsi (TrueType) or Standard is assumed, and bitmap-font names that repeat
the code (`a65`) are read as ASCII; both are counted as `assumed_encoding_glyphs`.
Composite fonts: Identity-H/V, embedded CMaps, and the code lengths of the predefined CJK CMaps.
Text under a predefined CMap without ToUnicode is never guessed, including the `Uni*` CMaps: it is
unmapped (`unmapped_predefined_cmap_glyphs`). Every unmapped glyph becomes U+FFFD and is counted;
when nothing at all is mapped the result is `text_unmapped`.

**Layout.** Words from gaps (character spacing is not a gap), fragments from baselines, columns by
recursive white-space cuts where both sides hold prose, rows, paragraphs from spacing, indentation
and size. A line break inside a paragraph is kept only where the next word would have fitted, after
a leader line and between table rows; line-end hyphens before a lowercase letter are joined
(counted). Rotated, slanted and vertical text is grouped by direction and follows the upright text.
Right-to-left text is put in logical order. Double-struck glyphs are dropped (counted), as are
glyphs outside the MediaBox (counted). Tables are tab-separated lines, not table blocks. Lists are
paragraphs. Bold and italic come from font names and descriptors.

## Options

- `page_breaks` (false): a thematic break between pages.
- `detect_headings` (true): a paragraph of at most 200 characters and 4 lines set at 1.8 / 1.4 /
  1.15 times the commonest size becomes a level 1 / 2 / 3 heading. Reported.
- `pages`: `7`, `1-5` or `3-`. An end beyond the last page is clipped; a start beyond it is `page_range`.

A file without text is `no_text`, never an empty document.

## Limits

`pdf::Limits`: 8 M cross-reference entries, 128 MiB per decoded stream and 512 MiB in all, 100 000
pages, page tree 128 deep, forms 16 deep, 512 graphics states, 100 M operators (also charged for
glyphs, lookups, long mappings and font loads), 2 GiB of parsed bytes including repeats (content run
again, failed decoding and font tables are charged here too), 2 M glyphs per page,
64 MiB of text, 1 M blocks. Fixed: objects 64 deep with 2 M values, 1 M CMap entries, 4096 links per
page. The registry's source, model and item limits tighten these.

## Report

Always: version, pages, pages read, glyphs, unmapped glyphs, paragraphs, headings, images skipped.
When not zero: every counter named above, plus `control_characters_dropped`, `font_problems`,
`missing_objects`, `content_issues`, `outline_dropped`, `attachments_dropped`, `xfa_form_dropped`,
`form_values_without_appearance_dropped`, `annotation_comments_dropped`. Not detected, so not
reported: text in tiling patterns, soft masks and Type 3 glyph procedures.

## Oracle and corpus

`pdftotext` (poppler 24.02, without its CJK data package) on all PDFs in `mozilla/pdf.js`
`test/pdfs` (1133 files, a regression corpus of deliberately odd files; not committed). Words are
runs of letters and digits after NFKC, CJK characters count one by one, compared as multisets, so
reading order is not measured. Reproduce with `arken-fmt-pdf-pdf_tests --extract FILE`.

All 1133 files finish without a crash or time-out; the slowest took under 2 s on a loaded machine.
691 yield text, 361 are `no_text`, 56 `text_unmapped`, 11 `damaged_structure`, 10 `encrypted`,
2 `unsupported_filter`, 1 `corrupt_stream`, 1 `wrong_magic`. poppler finds words in 706 files; 36 of
those fail here (25 `text_unmapped`, 8 `no_text`, 1 each `wrong_magic`, `corrupt_stream`,
`encrypted`) and are not in the table, which covers the 670 files both read:

| per-file score | files | mean | median | 10th pct | 5th pct | >= 0.99 | >= 0.95 | < 0.5 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| recall, all | 670 | 0.946 | 1.000 | 0.974 | 0.500 | 598 | 608 | 31 |
| precision, all | 670 | 0.951 | 1.000 | 0.990 | 0.591 | 602 | 616 | 29 |
| recall, 20 or more words | 185 | 0.936 | 1.000 | 0.772 | 0.440 | 151 | 161 | 11 |
| precision, 20 or more words | 185 | 0.954 | 1.000 | 0.899 | 0.688 | 151 | 165 | 7 |

Over all words of those files: recall 0.957, precision 0.978.

Causes of low scores, from reading the worst files: poppler prints raw codes for text without a mapping where this
capsule writes U+FFFD, fails, or uses the font's table (`TAMReview`, `ThuluthFeatures`,
`issue19802`); poppler breaks up slanted text that is kept whole here (`perf_text_transformed`,
`perf_structure_forms`); different joining of rotated chart labels. Real losses: form fields
without an appearance stream (poppler synthesises one), text inside tiling patterns and soft masks,
fonts whose only mapping is a predefined CJK CMap.

Under AddressSanitizer and UBSan: the test suite, the whole corpus, and about 8500 seeded mutations
and truncations of corpus files ran clean after one fix (a number starting with two signs looped
forever; found by this mutation run and now a test).

A second review ran 41 files of `py-pdf/sample-files`, files written by pypdf, qpdf, ReportLab and
Pillow, and hostile inputs of 1 kB to 5 MB. Repeated blank forms and pages, unclosed objects, long mappings
and damaged streams, which had run for minutes, now end in seconds with a typed failure or the text
(`Hostile` in the tests).

## Known gaps

1. Form field values without an appearance stream are not read; nor is text in tiling patterns,
   soft masks or Type 3 glyph procedures.
2. `UniXX-UCS2/UTF16` CMap codes are Unicode and could be decoded exactly; other predefined CMaps
   need the Adobe CID tables.
3. Tables, lists, footnotes, headers and footers are not recognised as such; column detection is
   heuristic.
4. Accents drawn as separate glyphs (old TeX fonts) stay separate characters.
5. Structure trees (tagged PDF) are ignored, including their reading order and headings.
6. No non-empty passwords; no public-key encryption.

## Third-party material

- stb_image 2.30 inflater (MIT / public domain), recipe `stb-image-2.30-v1`.
- `src/glyph_data.inc` is generated data: Adobe Glyph List and ZapfDingbats list (Adobe,
  BSD-3-Clause), encodings from ISO 32000-1 Annex D, and advances from the Adobe Core 14 AFM files
  (freely redistributable). The tables were read through fontTools (MIT), ReportLab (BSD) and
  pdf.js (Apache-2.0); none of their code is included.
- `tests/sealed.inc`: seven encrypted one-page files made for this test with pypdf.
