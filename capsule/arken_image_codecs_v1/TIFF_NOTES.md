# TIFF: CCITT, old-style JPEG and shared JPEG tables

The rest of the TIFF profile is described at the top of `src/tiff.cpp` and in `api.hpp`.

## CCITT bilevel (`src/tiff_ccitt.cpp`)

| Compression | Read |
| --- | --- |
| 2 Modified Huffman | byte-aligned one-dimensional rows without EOLs |
| 3 Group 3 | T4Options bit 0 (two-dimensional rows by EOL tag bit), byte-aligned EOLs, any zero fill; one-dimensional rows may omit EOLs |
| 4 Group 4 | pass, horizontal and all vertical modes; EOFB optional |

Both fill orders, PhotometricInterpretation 0 and 1 (0 when the tag is missing) and 3, strips and
tiles, classic and BigTIFF. One bit per sample, one sample (or separate planes), no predictor.

- A row must end exactly at the image width. Unknown codes, overlong or backward runs, a premature
  EOL and a pass beyond the reference row reject as `invalid_run`; missing rows (early RTC or EOFB,
  data that ends) as `truncated`. libtiff repairs such rows with a warning; this decoder does not.
- The uncompressed-mode extension is `unsupported_compression`. The T4Options/T6Options bit that
  merely allows it is ignored. Word-aligned Modified Huffman (32771) is `unsupported_compression`.
- Bytes after the last row carry no pixels and are ignored, as for LZW.
- Zero-length runs count as changing elements of the reference row. Files need this and libtiff does
  the same. A row holds at most 2 x width + 16 of them.

## Old-style JPEG (6)

Read when JPEGInterchangeFormat (513) locates one complete JPEG stream, SOI to EOI. Its length (514)
may be missing, or cover only the headers while the strips continue the stream directly. The frame
header decides the layout: 1 component is gray, 3 are colour, also when SamplesPerPixel is missing or
the page is labelled gray or RGB. The frame must have the page's exact size.

`unsupported_compression`: no 513, loose tables only (519-521), a header stream whose strips each
start their own scan (Wang), tiles, a strip before the stream, JPEGProc other than 1, lossless,
hierarchical and arithmetic JPEG. No EOI is `truncated`; 12-bit JPEG is `unsupported_content`.

LogLuv, floating point, signed and 12-bit samples stay rejected.

## Work bounds

- JPEGTables (347, up to 64 KiB) are reduced once per decode to the last definition of each of the
  12 table slots plus the JFIF, Adobe and restart segments (under 3 KiB). Before, the declared bytes
  were copied and parsed again for every strip or tile. The test shares 64 KiB between 4096 strips
  and must finish within 1 s of processor time (0.08 s here; the previous
  decoder took 13.8 s on the same 377 KB file).
- A JPEG stream may have at most 100 scans (`resource_limit`), for compressions 6 and 7: each scan
  costs a pass over the frame however few bytes it takes. Over all strips or tiles, pixels times
  scans may not exceed 2^28 plus 16 x the image (`resource_limit`): a 1 MB file of 512 padded tiles
  with 100 scans each took 58 s before this bound.
- Every JPEG strip or tile must end with EOI, else `truncated`: stb_image fills the missing part
  silently.
- CCITT work is linear in the encoded bits plus the output size.

## Evidence

Oracle: Pillow 13.0.0 with libtiff 4.7.2.

- Embedded libtiff strips cover every terminating and make-up run length in both colours, and all
  coding modes; decoded pixels are compared exactly. Each cut of a texture strip rejects or gives
  the whole image.
- 600 random bilevel images (widths 1 to 8000, all three compressions, T4Options 0, 1, 4 and 5,
  strips of 1, 3 or all rows): 600 exact.
- 510 real files from python-pillow/Pillow (120), haraldk/TwelveMonkeys, image-rs/image-tiff and
  imageio/test_images, up to six pages each, not committed; no crash. For this run the pixel limit
  was raised to 60 Mpixel.

| Compression | Pages | Equal to libtiff | Rejected |
| --- | --- | --- | --- |
| 2 | 2 | 2 | 0 |
| 3 | 23 | 22 | 1: broken rows (libtiff warns) |
| 4 | 39 | 32 | 7: 2 cut directories, 2 duplicate tags, 1 with too few rows, 1 with StripByteCounts 0, 1 of 65,537 rows |
| 6 | 33 | 25 decoded | 8: 3 loose tables in tiles, 3 Wang, 1 duplicate tag, 1 with a wrong stream offset |

  Old-style JPEG has no exact oracle: against libjpeg on the same stream the mean difference is at
  most 0.09 of 255. Compared with the previous decoder, every file it decoded gives the same bytes.

## Known gaps

1. The default limit of 8,388,608 pixels (`DecodeOptions::maximumPixels`) rejects A4 and Letter pages
   scanned at 300 dpi (8.4 to 8.7 Mpixel) as `invalid_dimensions`. Bilevel pages decode correctly
   when the caller allows more; the policy lives outside the TIFF codec.
2. Wang and loose-table old-style JPEG.
3. StripByteCounts of 0, which libtiff estimates from the file size.
4. New-style JPEG in CMYK. A JPEG strip whose entropy-coded data is short although EOI is present
   still decodes with the missing blocks filled in; stb_image does not report it.
