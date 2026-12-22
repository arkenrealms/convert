# arken_fmt_pnm_v1

The Netpbm family, model kind `image`, family `image`. No third-party code.

| id, extension | media type | reads | writes |
| --- | --- | --- | --- |
| `pbm` | `image/x-portable-bitmap` | P1-P6 | P4 / P1 |
| `pgm` | `image/x-portable-graymap` | P1-P6 | P5 / P2 |
| `ppm` | `image/x-portable-pixmap` | P1-P6 | P6 / P3 |
| `pnm` | `image/x-portable-anymap` | P1-P6 | smallest of the three |
| `pam` | `image/x-portable-arbitrarymap` | P7 | P7 |
| `pfm` | `image/x-portable-floatmap` | Pf, PF | Pf, PF |

## Read

- **The magic number decides.** `pbm`, `pgm`, `ppm` and `pnm` have the same reader, so a `.pgm` that
  holds a P6 is read as what it is; `netpbm_variant` reports it. PAM and PFM under those names (and the
  reverse) are `wrong_magic`, and the message names the right id. Content detection reports `pbm`,
  `pgm`, `ppm`, `pam` or `pfm`, never `pnm`.
- **P1-P6**: plain and binary, any white space, maxval 1-65535, scaled to 8 bits rounding halves up.
  `sourceBitsPerChannel` is 16 above maxval 255. A sample above maxval is rejected (`invalid_sample`),
  as Netpbm does. P1 digits may be packed; P4 padding bits are ignored.
- **Comments** anywhere before the raster, also inside a number (the comment then does not end the
  number: the specification and Pillow; Netpbm's own code ends it), and inside a plain raster.
- **Header end.** The raster starts after exactly one white-space character. Three common deviations
  are recognised for the first picture: CRLF, a comment directly after the last digit whose line end
  delimits the raster, and a comment line after the last field. They apply when they alone fit the file
  size exactly (or, for the second, when no other delimiter follows); `header_end_inferred` reports it.
- **Several pictures** in a binary file or PAM: the first is converted; `frameCount`, `frames` and
  `frames_dropped` tell the rest. The extents of the later pictures are checked: a truncated one, or
  one beyond the limits below, fails the file. Other bytes after the last picture are `trailing_bytes_ignored`.
- **PAM**: header lines in any order, blank and comment lines, CRLF, spaces around values. Tuple types
  BLACKANDWHITE, GRAYSCALE, RGB and their `_ALPHA` forms; the depth must match. Without TUPLTYPE it is
  assumed from DEPTH 1-4 (`tuple_type_assumed`). Alpha is straight, as in the model.
- **PFM**: Pf and PF, byte order from the sign of the scale, bottom row first. Values are clamped to
  0..1 (`clamped_samples`, infinities included), NaN reads as 0 (`not_a_number_samples`), then
  `transfer`: `srgb` (default) takes linear light and applies the sRGB curve; `linear` multiplies by
  255. `sourceBitsPerChannel` is 32. The scale's magnitude is reported (`pfm_scale`,
  `pfm_scale_not_applied`) but not applied: Pillow ignores it, FFmpeg divides by it, others multiply.
- Samples of P2-P7 are taken as sRGB, as practically all software does, though the PGM and PPM
  specifications name BT.709.

Lossy: maxval above 255, PFM, and dropped pictures set `lossy_output`.

## Write

Exact, deterministic, maxval 255, no comments. Option `ascii` (`pbm`, `pgm`, `ppm`, `pnm`) writes the
plain form, lines of at most 70 characters.

- `pbm`: pure black and white only (`not_bilevel`); `pgm`: gray only (`not_grayscale`).
- Any alpha below 255 is `alpha_unsupported` everywhere except `pam`; the message names pam.
- `pam`: the smallest tuple type that holds the image. Black and white is written with maxval 1, as
  the specification demands. Colour under fully transparent pixels is kept and counts.
- `pfm`: little-endian, scale `-1.0`; option `transfer` as above, reversed. Every 8-bit level returns
  exactly with the same `transfer`.

## Limits and rejections

Source and output 256 MiB, 64 Mi pixels, 65535 per side, 1 MiB of header per picture, 1,000,000
pictures; the registry narrows bytes, pixels (`maximumModelBytes / 4`) and pictures (`maximumItems`). All
are checked, together with the bytes the raster needs, before the pixels are allocated.

`source_limit`, `truncated`, `wrong_magic`, `unsupported_variant` (XV thumbnails `P7 332`; `PF4`; half-float
PHM), `invalid_header` (also repeated or unknown PAM lines), `header_limit`, `invalid_dimensions`,
`dimension_limit`, `pixel_limit`, `invalid_maxval`, `invalid_scale`, `invalid_sample`,
`unsupported_tuple_type` (CMYK and others), `unsupported_depth`, `frame_limit`, `invalid_image`,
`alpha_unsupported`, `not_bilevel`, `not_grayscale`, `invalid_options`, `output_limit`.

A plain file cut inside its last number or its trailing white space is a valid file and cannot be recognised.

## Evidence

`tests/pnm_tests.cpp`: exact values and bytes, header variants, streams, every rejection, every
written variant round-tripped in six sizes, limits at the boundary, truncation at every prefix of 15
samples, 90,000 seeded mutations, all registry routes. Also passes with AddressSanitizer and UBSan, as
do the corpus files.

`tests/oracle.py` (manual), exact pixels in every comparison, 0 differences:

- generated pictures in both directions: Pillow 13.0 (P1-P6, PFM), FFmpeg 6.1 (P4-P6, PAM with 8 and
  16 bits, PFM), Netpbm 11.5 (all but PFM, maxval 1 to 4095);
- 213 files with these extensions from the public repositories Pillow, image-rs/image, ImageMagick,
  libjpeg-turbo, golang/image, opencv_extra, libjxl/testdata, libvips, OpenImageIO and
  OpenImageIO-images, TwelveMonkeys, openjpeg-data, stb and SDL_image: 198 read, 15 rejected. Equal to a
  separate numpy reader 177, Netpbm 191, Pillow 148, FFmpeg 110 (each where it applies).
- The 15: six are PNG files or an IFF file named `.pbm`, two are PAM files named `.pnm`, seven are
  deliberately broken test files. None of the broken ones is readable by Netpbm or Pillow.

FFmpeg 6.1 reads a PAM of type BLACKANDWHITE_ALPHA with maxval 1 without scaling it (nearly
transparent black); Netpbm reads it correctly. The other tuple types agree.

In the assembled server `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass. `ConvertFormats.Catalogue`
needs `docs/FORMATS.md` regenerated when this capsule is merged.

## Known gaps

1. No 16-bit or floating-point model: maxval above 255 and PFM are reduced to 8 bits, without tone mapping.
2. Only the first picture of a stream can be converted.
3. CMYK and other PAM tuple types, PF4 and PHM, and XV thumbnails are rejected.
4. A PAM named `.pnm` is rejected with a message that names `pam`, though some software uses that name.
5. FFmpeg misreads BLACKANDWHITE_ALPHA output (above).
