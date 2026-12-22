# arken_fmt_pdfw_v1

PDF writer: registers `Encoder pdf<-image` and `Encoder pdf<-document`. The format id `pdf`
belongs to the PDF text capsule `arken_fmt_pdf_v1`; without it these encoders are unreachable.
No `Sample` is registered, because a sample is a source file and this capsule reads nothing.

## Output

PDF 1.7, classic cross-reference table, every stream Flate-compressed (private stb_image_write
instantiation), two-level page tree. Deterministic: no clock or randomness, `/ID` is a hash of
the content, dates appear only through the `date` option.

- **Images**: one page per image (the C++ API takes a list; the registry passes one). Lossless
  8-bit samples with per-row PNG predictors; `DeviceGray` when every pixel is gray, otherwise
  `DeviceRGB`; alpha that is not fully opaque is a soft mask. The page takes the image's size at
  `dpi`, or the image is scaled to a paper size (landscape when wide). Pages stay between 3 and
  14400 pt; larger ones are scaled down and reported.
- **Documents**: greedy word wrapping with real metrics; headings (six sizes) kept with the text
  that follows and turned into nested bookmarks; bold and italic; nested bullet and numbered lists
  (numbering as in the TXT writer); block quotes with a bar; code blocks in Courier on a tint,
  tabs at four columns, wrapped by character; thematic breaks; tables with borders, content-based
  column widths and wrapped cells. A table that is too wide is set smaller (down to 60 %, at least
  5 pt), then split into column groups. A row taller than a page continues on the next.
- **Links**: http, https, mailto, ftp and tel targets become URI annotations, percent-encoded.
  Relative, script, file and other targets are dropped (the text stays) and counted.
- **Fonts**: Helvetica, Times or Courier (standard fonts, not embedded) for WinAnsi text. Any other
  character uses a subset of DejaVu Sans, DejaVu Sans Bold or DejaVu Sans Mono, whichever holds it (CIDFontType2,
  Identity-H, CIDToGIDMap, ToUnicode). A word that needs it for a letter is set in it throughout;
  a lone symbol switches only itself. Italic is a slant of the upright face.
- Every character keeps its Unicode value, including ones drawn as the replacement glyph, so
  text can be copied and searched.

## Options

Both: `title`, `author` (1024 bytes each), `date` (`YYYY-MM-DD` or `YYYY-MM-DDThh:mm:ssZ`),
`page_size` (`a3|a4|a5|letter|legal`; images also `image`, their default; documents default to
`a4`), `margin_mm` (0..100; images 0, documents 20). Images: `dpi` (10..2400, default 96).
Documents: `font_family` (`helvetica|times|courier`), `font_size` (6..72, default 11),
`orientation`, `page_numbers`.

## Limits and failures

`invalid_options` (also when margins leave less than 72 pt or four lines), `invalid_image`,
`image_limit` (128 Mi pixels, 1,000,000 per side), `text_limit` (16 MiB; a tab in
code counts four times), `item_limit` (1,000,000
blocks, runs, rows and cells), `column_limit` (1024), `page_limit` (50,000), `output_limit`,
`allocation_failed`, `font_invalid`. The registry's limits tighten these.

## Reported, not silent

Missing glyphs; right-to-left, complex-script and combining characters (set in logical order,
unshaped); dropped links, control and invisible format characters; replaced malformed UTF-8;
special spaces set as plain spaces; U+2010/U+2011 set as "-"; expanded f-ligatures; mathematical and
full-width letters drawn plain; broken words; wrapped code lines; code languages; empty blocks;
shrunk or split tables; other frames of an animation.

## Known gaps, most important first

1. Chinese, Japanese and Korean have no glyphs in DejaVu: they show as replacement marks.
2. No bidirectional layout or shaping (Arabic, Hebrew, Indic, Thai); combining marks rely on the
   font's default offsets.
3. The document model carries no images, alignment, colours, header rows or list start numbers.
4. No tagged structure, so not PDF/UA; standard fonts are not embedded, so not PDF/A.
5. No justification, hyphenation (except at soft hyphens) or kerning.
6. Images are always stored losslessly at 8 bits per channel; no JPEG pass-through or palettes.
   Colour is DeviceRGB, without an ICC profile.

## Third-party material

- DejaVu 2.37 (recipe `dejavu-fonts-2.37-v1`, GitHub release asset, Bitstream Vera licence): three
  faces compiled into the library as data at configure time (about 1.8 MB). Embedding is permitted.
- `src/afm_widths.inc`: advance widths from the Adobe Core 14 AFM files, re-indexed by WinAnsi
  code; the Adobe notice is kept in the file.
- stb (recipe `stb-image-2.30-v1`). Its compressor emits an invalid stream for empty input, which
  `src/deflate.cpp` handles separately.

## Verification

- `pdfw_tests`: a strict in-process reader checks every cross-reference entry and inflates every
  stream; pixels, geometry, list order, metadata, font checksums, counters, limits at their
  boundary, all page/font/margin combinations, 400 seeded random documents, registry routes.
- `oracle_tests`: `pdftotext -raw` returns exactly the document's text in order for five fixtures
  in nine font settings, word boxes stay inside the margins, `pdfinfo` agrees on pages and
  metadata, `qpdf --check` is clean, Python reads back identical pixels. Missing tools are skipped
  and named.
- Corpus (not committed): 472 DOCX, PPTX, ODT, EPUB and RTF files from python-docx, Apache POI
  and pandoc, read by `arken_document_extraction_v1`. 435 extracted (37 are encrypted, damaged or
  outside that reader's profile) and all 435 were written: 803 pages, no `qpdf` or poppler warning,
  and `pdftotext` returned every source character in the 434 without right-to-left text (the one
  with it was not compared). 252 characters had no glyph (CJK and private use). The corpus led to
  the f-ligature and mathematical-letter handling.
- 16 MiB single-paragraph documents take 3 to 8 s on a loaded 4-core host; a noisy 16-megapixel
  RGBA image took 31 s there.
