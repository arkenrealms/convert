# Real-file validation: image codecs

Measured 2026-12-22 on branch `fmt/mediacorpus` by driving `DecodeImage` directly over
1,312 real files, before and after the fixes below. TIFF belongs to another owner and is not
covered. Downloaded files are not in the repository; every fix has a synthetic regression
fixture in `tests/raster_tests.cpp` (`*CorpusTests`).

Sources (shallow clones): python-pillow/Pillow `28099d3f` `Tests/images`; image-rs/image-png
`6f79aaac` `tests` (its `pngsuite` directory is the PngSuite mirror); image-rs/image `e70e9fe5`
`tests/images`; webmproject/libwebp-test-data `06ddd96e`; recurser/exif-orientation-examples
`219294e1`; ianare/exif-samples `5332a9cf`. Files are taken by extension
(png apng bmp dib rle jpg jpeg jpe mpo gif ico cur webp tga dds).

Oracles: Pillow 13.0.0 (LittleCMS relative colorimetric for ICC, the gAMA curve computed
separately, Exif orientation applied for JPEG only) and, for image-rs files, the project's own
reference PNGs. The colour of fully transparent pixels is not compared.

## Acceptance

"Tool" uses the standalone limits (1,048,576 pixels, 4096 per side, 8 MiB). "Limits only"
counts files the codec decodes with larger limits (32 Mi pixels for PNG, JPEG, BMP, TGA; 8 Mi
for the others) and the tool rejects for size alone.

| Format | Files | Tool, before | Tool, after | Limits only | Still rejected |
| --- | ---: | ---: | ---: | ---: | ---: |
| PNG | 674 | 567 | 630 | 9 | 35 |
| JPEG | 177 | 122 | 132 | 40 | 5 |
| WebP | 155 | 152 | 152 | 2 | 1 |
| BMP | 141 | 100 | 112 | 0 | 29 |
| TGA | 53 | 31 | 51 | 0 | 2 |
| GIF | 51 | 44 | 44 | 0 | 7 |
| DDS | 37 | 5 | 5 | 0 | 32 |
| ICO, CUR | 24 | 17 | 17 | 0 | 7 |
| Total | 1312 | 1038 | 1143 | 51 | 118 |

40 of 177 JPEG files (ordinary camera photographs) fail only the 1 Mi pixel tool limit. It is
by far the most frequent reason a valid photograph is refused.

## Pixels against the oracle

Decoded files with a Pillow result (29 decoded files have none, because Pillow cannot read them).

| Format | Compared | Exact | Within 2 levels | Larger difference |
| --- | ---: | ---: | ---: | ---: |
| PNG | 637 | 547 | 86 | 4 |
| WebP | 154 | 153 | 0 | 1 |
| BMP | 92 | 74 | 6 | 12 |
| TGA | 45 | 42 | 1 | 2 |
| GIF | 44 | 42 | 0 | 2 |
| ICO, CUR | 16 | 15 | 0 | 1 |
| DDS | 5 | 1 | 4 | 0 |

The differences within 2 levels are rounding: 16-bit samples, gAMA, 5- and 6-bit channels and
DXT interpolation. The larger ones, each examined:

- PNG `tbbn0g04` (3 copies): Pillow does not scale a 4-bit gray tRNS key; the image-rs reference
  agrees with this codec. `1_trns`: a malformed 1-bit tRNS key of 255.
- WebP `bad_palette_index`: undefined index, different alpha only.
- BMP: 3 RLE files with skipped pixels (transparent here by profile, colour 0 in Pillow); 5 with
  an alpha byte or mask Pillow ignores; 1 fake alpha byte (documented policy); 2 `pal8v4`
  (calibrated colour applied, at most 4 levels); `rgb24prof2` (embedded profile, within 1 level
  of LittleCMS when the profile is given to it).
- TGA: 2 files with 16-bit attribute bits, where Pillow inverts the bit; image-rs is opaque like
  this codec.
- GIF: 2 first frames smaller than the screen; Pillow paints the background, this codec leaves
  it transparent (the image-rs references agree).
- ICO: 1 file holds 48x48 at 8 and 32 bits; this codec picks 32, Pillow 8.

JPEG, 172 files (libjpeg-turbo against stb: different IDCT and chroma upsampling), PSNR in dB:

| Minimum | 5 % | 10 % | 25 % | Median | 75 % | 90 % |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 5.1 | 54.7 | 55.4 | 56.8 | 58.6 | 64.5 | 78.7 |

Four files are below 45 dB: `hopper_bad_exif` and `corrupted` have damaged entropy-coded data
(Pillow, FFmpeg and this codec all differ; see defect 1), `app13` is a 4x4 image with 2x2 chroma,
where upsampling dominates, and `icc_profile_big` is at 44.3 dB from ICC evaluation.

## Fixes

1. JPEG data after EOI (Ultra HDR gain maps, MPO images, trailers) is ignored; the end is now
   found by walking the markers. A stream without EOI is still truncated.
2. JPEG damaged Exif blocks and orientation 0 no longer reject the image; LONG and SLONG
   orientations and several Exif blocks are read; stray bytes between segments before the frame header are
   skipped. Orientation above 8 still rejects, which `arken_file_conversion_v1` tests require.
3. APNG decodes as its default image; `frameCount` reports the frames. 64 files.
4. GIF: when the background index was not 0, stb painted transparent and uncovered pixels of the
   first frame with the opaque background colour. This was silent wrong output.
5. TGA: colour-mapped, 15/16-bit and gray+alpha images; an extension area that declares no
   alpha is honoured (three files decoded as mostly transparent before).
6. BMP: OS/2 2.x headers, 2-bit pixels, and a `bfSize` that is too small (OS/2, GIMP).
7. BMP V4/V5 colour: "Win " and "sRGB" stored as text, stray endpoints without tone curves
   (GIMP), encoding exponents (1/2.2) and chromaticity endpoints. `pal8v4` was up to 157 levels off.
8. PNG: an index beyond PLTE was expanded from uninitialised stack memory, so output differed
   between runs. It is now `invalid_palette`.

Fixes 9 and 10 are in `arken_audio_codecs_v1/CORPUS_REPORT.md`.

## Files still rejected

- PNG 35: 28 that Pillow rejects too; 3 with a damaged ICC profile; 1 bad IDAT checksum
  (`xcsn0g01`); `x_interlaced_chck`, `tRNS_null_1x1` (damaged) and the PLTE index file.
- JPEG 5: 2 truncated, 1 lossless, 1 invalid ICC, 1 with FF 00 between segments.
- BMP 29: damaged or deliberately invalid files, linked profile, embedded JPEG/PNG, RLE24, a
  headerless DIB and the 300-colour palette.
- DDS 32: DX10 headers and BC4 to BC7 (18), luminance, 15-bit, palette and padded-mip layouts,
  and damaged files.
- GIF 7: 4 damaged or empty, 2 with a first frame outside the screen, `iss634` (defect 2).
- ICO 7: V5 bitmap header, missing or short AND masks, trailing bytes, and damaged files.
- TGA 2: 1 truncated, 1 with an invalid map depth. WebP 1: 24 Mi pixels, over the codec ceiling.

## Robustness

First-party code, stb and skcms were built with AddressSanitizer and UBSan (libwebp was not
instrumented). All 1,616 corpus files (image and audio) and 3,500 seeded mutations of real files
(250 per format) ran with no crash, no hang and no AddressSanitizer report. UBSan reported only
an overflow in stb's IDCT, since replaced (see Independent review). The slowest file (16 Mi pixel JPEG with ICC) took 8.5 s in that build.

A random sample of up to 25 files per format was also converted through the real server
(`convert_file` over stdio): each was accepted or rejected exactly as the direct call was.

## Remaining defects, ranked

1. Damaged JPEG entropy-coded data that keeps valid codes and the right number of restart
   intervals is still accepted: stb conceals it and returns garbage pixels, without a report.
   libjpeg warns. The structural cases are rejected (see Independent review).
2. GIF frames whose LZW stream goes more than 8,192 codes without a clear code are rejected by
   stb although valid (`iss634.gif`: 40,626 codes after its only clear). Needs a first-party LZW decoder.
   stb also rejects a stream without a leading clear code (`triangle-001.gif` of the Go test
   data) and accepts one that ends before the frame is full (the rest stays transparent).
3. `blp_jpeg.cpp` holds its own stb copy, without the JPEG checks and the defined IDCT below.
4. DDS: DX10 headers, BC4, BC5, BC6H, BC7 and the uncompressed variants.
5. An unusable ICC profile rejects the PNG or JPEG; browsers ignore the profile.
6. ICO bitmap entries with V4/V5 headers or 16-bit pixels, and 32-bit entries with a short mask.
7. `DecodeGifAnimation` (a separate API) still has the background fill of fix 4.
8. GIF first frames that extend past the logical screen; PNG cICP; BMP RLE24; TGA
   premultiplied alpha (attributes type 4) is read as straight alpha.
9. MPO and gain-map images after a JPEG's EOI are dropped without a count in the result.

## Independent review

The tables above were measured before these changes. 2,472 further PNG and JPEG files (Go
`src/image`, drewnoakes/metadata-extractor-images with its ImageTestSuite, scrimage,
libjpeg-turbo, SDL_image, Pillow, image-png) were decoded before and after. Only damaged files
changed from accepted to rejected: 1 PNG and 7 JPEG.

- JPEG: stb reports success when it meets a segment it cannot parse after the frame header, so
  samples were never written and heap memory reached the pixels (6 of those 7 files gave
  different pixels under different heap fill bytes; the acceptance of stray header bytes in fix 2
  had widened this). Now `invalid_layout`: such segments, stray bytes after the frame header, a
  component without a scan or a quantiser, an AC scan before its DC scan, and missing or
  undeclared restart markers. Decoder allocations are zeroed as well.
- JPEG: more than 500 scans is `resource_limit`; each scan of about 10 bytes costs a pass over the image.
- JPEG: `jpeg_load.hpp` supplies an inverse DCT that wraps instead of overflowing `int`.
- PNG: the Adler-32 of the image data is compared (`invalid-zlib.png` of the Go test data).

1,231 new mutations of real images and audio ran clean under AddressSanitizer and UBSan.
