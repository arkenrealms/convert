# arken_fmt_exr_v1

OpenEXR (`.exr`), media type `image/x-exr`, format id `exr`, model kind `image` (RGBA8). Decode only.

## Profile

- Version 2 files: scanline and tiled images, single part and multipart. Mipmap and ripmap
  files give their full-size level. In single-part files the version flags decide tiled/deep and
  a contradicting `type` attribute is ignored, as the OpenEXR library does.
- Compression: NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A (including `pLinear` channels).
- Pixel types half, float and uint, mixed freely. uint values are taken as numbers (1 is white).
- Colour: any of R, G, B (missing ones are 0, reported); Y alone as gray; Y with RY and BY at
  full or half resolution, using the OpenEXR library's reconstruction filter and saturation
  limiting; A optional. R/G/B win over Y when a layer has both.
- Layers: channels named `layer.R` and so on. Default: the first flat part with colour, and in it
  the unnamed layer or else the first with colour. In multipart files `layer` also matches a part name.
- The canvas is the display window. Data outside it is cropped, and canvas without data is
  transparent black; both are counted. `window=data` converts all stored pixels.

Rejected, typed: deep images (`deep_unsupported`; deep parts beside flat ones are skipped and
counted); DWAA, DWAB, HTJ2K and unknown methods (`unsupported_compression`, naming the method);
other subsampling (`unsupported_sampling`); no R/G/B/Y (`no_color_channels`, e.g. depth or
alpha only); `layer_not_found`; no pixel inside the display window (`empty_display_window`);
unknown version or flags; unsorted or repeated channels; missing chunks (`incomplete_file`);
`truncated`; `corrupt_data`; limits (`source_limit`, `header_limit`, `dimension_limit`, `expansion_limit`).

## Light to 8 bits

In this order: division of colour by alpha when 0 < alpha < 1 (`premultiplied=true`, the OpenEXR
convention; the model holds straight alpha); multiplication by 2^`exposure_stops`; `tonemap`
(`clamp`, or `reinhard` = x/(1+x) per channel); sRGB transfer; rounding. Alpha is clamped and
rounded linearly. NaN becomes 0 and infinity the extreme value.

| option | values | default |
| --- | --- | --- |
| `tonemap` | `clamp`, `reinhard` | `clamp` |
| `exposure_stops` | decimal, -32 to 32 | `0` |
| `layer` | layer or part name | first with colour |
| `premultiplied` | `true`, `false` | `true` |
| `window` | `display`, `data` | `display` |

Report: `clipped_pixels` (a colour value above 1 after exposure and tone curve, over visible
pixels, including invisible-alpha ones), `max_luminance` (largest finite stored luminance, before
exposure and alpha division, with the file's own primaries), `negative_pixels`,
`non_finite_pixels`, dropped parts, layers' channels, levels and metadata attributes, both
windows. A pixel aspect ratio other than 1 and chromaticities other than Rec.709 are reported,
not applied.

## Limits (defaults)

16384 per side, 64 Mi pixels for data window and canvas each, 512 MiB canvas plus working
planes, 2 GiB decompressed in total, 256 MiB per chunk, 131072 decoded chunks, 1024 parts,
1024 channels and 4096 attributes per part. All are checked before the allocation or loop they
guard. Offset tables must fit in the file; every chunk of every part and level must lie inside
the file, so a cut file is refused even when the cut misses the selected pixels.

## Third-party code

- `tinyexr-1.0.13-v1` (BSD-3-Clause, commit 4946b5d92e13bcc8102ac2c8efd129596a90bf75, vendored as
  tracked source: `tinyexr.h` and the two headers it includes; upstream has no release asset).
  Only chunk primitives are called: RLE expansion, the PIZ wavelet and range lookup,
  B44 block unpacking and half/float conversion. File structure, offsets, chunk sizes and pixel
  layout are handled here, and tinyexr's parser is never called. Reasons: its PIZ decoder ignores
  its own Huffman errors (damaged files would give pixels), searches long codes linearly and
  fills tables for all 65537 symbols per chunk (36 s for 8 MB of tiny tiles); its
  PXR24 decoder has no subsampling; its B44 log table truncates and is mutable global state.
  These three are first-party.
  Its unused public API stays in the object file because the header declares it `extern "C"`.
- `stb-image-2.30-v1` (MIT): raw inflate for ZIP, ZIPS and PXR24. The zlib header, exact output
  size and Adler-32 are checked here. miniz is not used.

## Oracle and corpus

Oracle: the OpenEXR library (Python module 3.5.5, C++ 3.1.5) for the linear values, with the tone
curve written independently in numpy; compared per pixel, with the clipped count.

- openexr-images, 97 files: 12 are deep and refused. The 85 others in two option sets, plus a
  second view for the 5 multi-view files, give 175 runs: 159 identical in every pixel and in the
  clipped count, 12 luminance-chroma runs within 2 codes (mean difference below 0.01; the library
  rounds intermediate rows to half), 4 refused because no pixel lies in the display window
  (DisplayWindow/t09 to t12; `window=data` converts them exactly).
- 1664 images written by 3.5.5 (every compression, half/float/uint/mixed, five sizes from 1x1,
  four kinds of content, scanlines and two tile sizes): all identical.
- 1044 images written by 3.1.5 (both line orders and random tile order, negative origins,
  luminance-chroma, `pLinear`, mipmaps and ripmaps with both roundings, flat parts behind deep
  and depth-only ones): 744 identical, 96 luminance-chroma within tolerance, 204 DWAA/DWAB refused.
- Test images of the openexr and tinyexr repositories, among them tinyexr's crash regressions: the
  intact flat ones identical, the damaged ones refused with a reason.
- Under AddressSanitizer and UBSan without a finding: the test program (truncation at every
  prefix, or every fifth byte above 6000; 22800 seeded mutations), the tinyexr crash files,
  8 damaged variants of each corpus file up to 4 MB and 25 of each of a subset of the generated files.

`tests/fixtures.hpp` holds small images written by the OpenEXR library and hashes of the oracle's pixels.

## Known gaps

1. DWAA and DWAB, common in film production, and HTJ2K are refused.
2. Deep images are refused rather than flattened.
3. Chromaticities, white point and pixel aspect ratio are reported, not applied.
4. One layer per conversion; no option lists or combines layers, and depth or other data
   channels cannot be shown.
5. A hostile file of many tiny PIZ tiles still costs about 256 KiB of table clearing per tile.
