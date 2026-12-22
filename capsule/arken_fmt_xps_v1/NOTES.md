# arken_fmt_xps_v1

Text extraction from XPS (`.xps`, `application/vnd.ms-xpsdocument`) and OpenXPS (`.oxps`,
`application/oxps`, ECMA-388) into the document model. Decode only; nothing is rendered.
Registry formats `xps` and `oxps`; either decoder reads either variant and reports `variant`.

## Profile

- **ZIP**: own reader over the central directory; stored and deflate; ZIP64; data descriptors;
  interleaved parts (`name/[n].piece`, `name/[n].last.piece`) in any physical order; part names
  compared without ASCII case and with `%XX` decoded. Every size is checked before inflating
  and every member read is checked against its CRC-32. Members that are never needed (images,
  thumbnails, print tickets) are not read, so damage there does not matter.
- **XML**: own pull reader; UTF-8 and UTF-16 (with or without byte order mark); no DTD; only the
  predefined entities and character references. Markup compatibility: `AlternateContent`,
  `Ignorable`, `ProcessContent`, `MustUnderstand`.
- **Package**: `_rels/.rels` -> FixedDocumentSequence -> each FixedDocument -> each FixedPage.
  The start part comes from the relationship; content types are not consulted.
- **Page**: `Glyphs` with `UnicodeString` (and the `{}` escape), origin, em size, `Indices`
  advances and clusters, `BidiLevel`, `IsSideways`, style simulations; `RenderTransform` of the
  element and all `Canvas` ancestors as attribute, property element or `{StaticResource}` from
  inline or remote resource dictionaries.
- **Visual brushes** that fill a `Path` (inline or from a resource dictionary, `Visual` as an
  element or a resource) are read in place, because Office exports put whole pages in them. Only
  text inside the viewport counts; the rest is `brush_glyph_runs_clipped`.
- **Fonts**: only `head`, `hhea`, `hmtx` and `cmap` (4, 12) of the embedded font, de-obfuscated
  when needed, to know advance widths, bold and italic. A missing, damaged or oversized font only
  makes the width an estimate (`estimated_width_glyph_runs`).
- **Links**: `FixedPage.NavigateUri` on `Glyphs`, `Canvas`, and on a `Path` laid over the text (by
  bounding box). Targets are kept as authored.

## Reading order

`tests/xps_reference.py` implements the same rule independently.

1. Text is split by baseline angle in whole degrees: upright first, then others by appearance.
2. Runs share a line when their baselines differ by at most 0.6 of the smaller font size, or
   0.45 of the larger when the smaller is at least half of it (super- and subscripts).
3. In a line, runs go from left to right. A gap over 0.15 em is a space, over 2 em a tab.
   Lines that are mostly right-to-left are reordered to logical order; Latin letters stored
   backwards in a right-to-left run are turned round (`reversed_glyph_runs`).
4. Inside a run, an advance over 0.15 em wider than the glyph is a word gap, after taking off the
   run's median extra advance (letter-spacing). `spaces_inferred_in_runs` counts them.
5. A new paragraph starts when the baseline distance exceeds 1.8 em or 1.3 times the paragraph's
   first distance, when the font size changes by more than 1.25, at a bullet or item number, or at
   a first-line indent. Other lines are joined with a space (none between CJK characters), or with
   a line break next to a line that has tabs.
6. The same text printed again within 0.15 em is dropped (`duplicate_glyph_runs_dropped`).

## Options

- `pages`: `3`, `2-5`, `7-`, `-4` or a comma-separated list, 1-based over all documents.
- `page_breaks` (false): a thematic break between consecutive pages read, empty ones included.
- `detect_headings` (false): paragraphs of at most 3 lines and 200 characters whose size is at
  least 1.8 / 1.5 / 1.3 / 1.15 times the most common size become heading levels 1 / 2 / 3 / 4.

## Report

Always: variant, documents, pages, pages_read, glyph_runs, paragraphs. When not zero: headings,
links, pages_without_text, unrecoverable_glyph_runs (glyph indices without a UnicodeString),
empty_glyph_runs, duplicates, brush text read / clipped / dropped (masks, strokes, glyph fills),
rotated and right-to-left runs, estimated widths, links_without_text_dropped, paths_dropped,
images_dropped, alternate_texts_dropped, unknown_elements_dropped, non_finite_values_replaced
(an infinite matrix element is read as 0), extra_representations_dropped.

## Limits

64 MiB source, 65,536 ZIP members, 32 MiB per part, 256 MiB of markup in all, 32 MiB per font and
128 MiB of fonts, XML depth 256 and 128 attributes, 4,096 documents, 20,000 pages, 250,000 glyph
runs per page and 4 million in all, 64 MiB of text, 1 million blocks, and budgets for resource
lookups, link tests and recorded or replayed brush markup (brush nesting 16). Attributes of replayed
brush markup and copies of remote dictionaries are charged to the lookup budget, the copy of a link
target in every output run to the text budget. At most 32 `Ignorable` namespaces and 32
`ProcessContent` names are in force at once.

## Rejections

`not_xps` (also DWFx with only the Autodesk relationship), `encrypted` (OLE rights-managed files,
encrypted members), `zip_malformed`, `zip_unsupported`, `corrupt_data`, `crc_mismatch`,
`ambiguous_part`, `missing_part`, `invalid_package`, `xml_malformed`, `xml_encoding`, `xml_doctype`,
`xml_limit`, `unsupported_extension`, `invalid_document`, `invalid_page`, `no_text`,
`page_out_of_range`, `invalid_options` and the limit codes. One bad page fails the document.

## Third-party code

`stb-image-2.30-v1` (MIT / public domain): its inflater, privately instantiated, fixed buffer.

## Evidence

- `tests/xps_tests.cpp`: hand-written fixtures, every rejection, limits at their boundary,
  truncation, 12,000+ seeded mutations (raw, markup and fonts), both registry samples, and the
  Python reference on all fixtures (skipped, with a message, when python3 is absent).
- Corpus: 676 real files from about 35 public GitHub repositories, not committed: Microsoft's XPS sample
  set (MXDW, Office 2007, WPF, ZIP64 and interleaved variants), the WDK OpenXPS and QualityLogic
  sets, Aspose, Tika, GhostXPS, PdfSharp, winprint. 356 are deliberate conformance
  violations.
  - Reference: the text is identical, paragraph for paragraph, in all 498 files both read (408,574
    words); 156 rejected by both; 11 read only here and 11 only by the reference, all of
    them deliberate conformance violations (DTDs, broken packages).
  - MuPDF 1.23 (`mutool draw -F text`), which shares no rule or code: 437,801 of its 444,605 words
    (98.5 %) agree over 246 files; characters agree almost everywhere. The rest is over-printed
    copies, ligatures, spaced-out text and rotated or mirrored text, where MuPDF orders differently.
  - Of the non-conformance files, 60 are rejected as `no_text`: they hold only graphics.
- The tests, the whole corpus and 1,475 mutated real files run clean under AddressSanitizer and
  UndefinedBehaviorSanitizer.

## Known gaps

1. Columns are not detected: side-by-side columns are read line by line across the page, with a
   tab between them. DocumentStructure / StoryFragments parts are not used.
2. Tables become lines with tabs, not table blocks.
3. Runs that carry only glyph indices are counted, not recovered through the font.
4. Transparent, clipped or covered text is read like any other; clip geometry applies to brush
   viewports only.
5. A sheet cut between two pages by its brush viewport can lose a line whose middle is outside both
   (counted as clipped).
6. Hyphenated words at line ends are not rejoined; OPC conformance beyond what reading needs is
   not checked; digital signatures are not verified.
