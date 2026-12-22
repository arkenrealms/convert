# arken_fmt_ppt_v1

Text extraction from PowerPoint 97-2003 binary presentations ([MS-PPT]) into the `document` model.
Format id `ppt` (`.ppt`, `.pps`, `.pot`), media type `application/vnd.ms-powerpoint`, decode only.
The compound file is read by `arken_fmt_cfb_v1`. No third-party code.

## Profile

- **Live version.** `Current User` names the newest `UserEditAtom`; its chain and persist directories
  resolve the document, slides, masters and notes, so text from earlier saves never leaks in. Slides
  follow the slide list (`SlideListWithText`), hidden ones included and counted. Files that hold both a
  PowerPoint 95 and a 97 version (`PP97_DUALSTORAGE`) give the 97 one.
- **Shape of the output**, as for PPTX: a level-1 heading `Slide N` per slide, the first title as a
  level-2 heading, then the shapes in drawing order (groups included, 64 levels). Further titles are
  level-2 headings in place. Empty paragraphs are left out.
- **Text** comes from the shape's own records or, through `OutlineTextRefAtom`, from the slide list.
  Outline text that no shape refers to is still emitted (`unplaced_outline_texts`). `TextBytesAtom`
  bytes 0x80-0x9F are read as Windows-1252. Vertical tabs become line breaks. Symbol-font
  characters keep their private-use code points.
- **Lists.** A paragraph is a list item when its bullet is on: explicitly, else in the slide's master
  for that text type (then the lower levels, then the body or title style), else by default for body
  text. The level is the paragraph's indent level. Automatic numbering (`StyleTextProp9Atom`, on shapes
  and for outline text) gives ordered items; the start number and number style are not kept.
- **Tables**: groups flagged as tables become a grid by cell position. A merged cell fills its
  top-left position and leaves the rest empty.
- **Runs**: bold and italic as set on the text itself (not inherited from the master); hyperlinks to
  URLs and files on text. WordArt text is a paragraph (`wordart_texts`).
- **Fields** in text: slide number (from the presentation's first number), header, footer and fixed
  dates are filled in. Automatic dates have no stored value and are dropped and counted.
- **Option** `include_notes` (default false): after each slide, one paragraph `**Notes:** ...`.

Counted in the report and left out: notes (when not requested), date/footer/header/slide-number
placeholders and slide footers, pictures, embedded objects (charts, OLE, media), comments, macros, links
inside the presentation and links on whole shapes, deleted shapes, control characters. Masters, layouts,
animations, themes and handouts are not read as content.

Tolerated and reported: a missing or wrong `Current User` pointer or a broken link in the edit chain
continues with the nearest earlier `UserEditAtom` (`edit_chain_repaired`; seen in a real file); a
damaged style keeps the text without the unreadable formatting (`damaged_styles_ignored`); unpaired
surrogates become U+FFFD.

## Rejections

`encrypted` (any encryption, including the default password, and OOXML in a compound file),
`unsupported_version` (PowerPoint 95 and earlier), `open_xml_package` (a ZIP under this extension),
`not_compound_file`, `truncated`, `invalid_container`, `not_presentation`, `corrupt_edit_chain`,
`corrupt_document` (also a slide listed twice), `corrupt_record` (a record longer than its container),
`missing_slide`, `no_slides`, and the limits below. No partial result is returned.

## Limits

| Limit | Default | Failure |
| --- | --- | --- |
| Source bytes | 512 MiB (registry: its own budget) | `source_limit` |
| Model bytes (blocks, runs, text, working tables) | 512 MiB | `model_limit` |
| Records visited | 8,000,000 | `record_limit` |
| Blocks plus table cells | 1,000,000 (registry: `maximumItems`) | `block_limit` |
| Slides | 65,536 | `slide_limit` |
| Nested groups | 64 | `nesting_limit` |

Leaf data interpreted is also bounded to 16 times the stream size (`record_limit`), which stops
overlapping persist offsets from multiplying work. Footer text repeated by fields and link targets repeated by
runs count against the model limit.

## Evidence

- Tests: decks built by separate record writers cover each rule above except dual storage (corpus only);
  every rejection; each limit at its boundary; every truncation of the sample file and of a document
  stream; 60,000 seeded mutations; registry route, options and determinism. Also green under
  AddressSanitizer and UBSan, as are 1,500 seeded mutations of corpus files.
- Corpus: 252 files (246 distinct) from apache/poi (147), apache/tika (23) and LibreOffice/core (82). 177
  extract. The other 75 are encrypted (11), PowerPoint 95 or earlier (5), not compound files (10: raw
  encrypted exploit samples, PowerPoint 2 and 3), one presentation without slides, and 48 fuzzer or
  deliberately damaged inputs.
- Oracles over the extracted files:
  - A reference record walk in Python (olefile) finds the same slide count in every file it can walk and
    the same words on every slide, except where this reader adds WordArt text or a slide number. It
    cannot follow the one broken edit chain.
  - Apache POI 5.3.0 (HSLF, 7,800 paragraphs) gives the same slides and paragraph text. Remaining
    differences: POI prints master and slide footers and empty table frames, omits WordArt, and does
    not inherit bullets from a lower level or report outline numbering.
  - `catppt` words missing from this output were listed and reviewed: theme names, footers, comments and
    text from earlier saves, none of it on a live slide by the reference walk. `catppt` in turn misses
    most text box content that this reader extracts.

- Independent review: 111 `poi` files opened by both this reader and LibreOffice (PPT to PPTX, read with
  python-pptx) agree on slide counts and slide words apart from footers, slide numbers and dates (LibreOffice reads no text from the broken edit chain); decks
  written by LibreOffice from python-pptx sources (tables, merged cells, groups, 300 slides) match their source.

## Known gaps

1. No decryption, not even with the default password.
2. Chart, OLE and SmartArt text is not extracted (counted as embedded objects or pictures).
3. Number styles and start values, master-level automatic numbering and inherited bold or italic are lost.
4. Comments are counted, not extracted; there is no option for footers.
5. Damaged files are not salvaged beyond the edit chain; one bad record length rejects the file.
