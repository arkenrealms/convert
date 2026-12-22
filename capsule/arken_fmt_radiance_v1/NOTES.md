# arken_fmt_radiance_v1

Radiance HDR pictures: format id `hdr`, extension `hdr`, media type `image/vnd.radiance`, model
kind `image`. No third-party code. **Lossy in both directions.** The model is 8-bit sRGB, so
reading renders a high dynamic range picture, and writing adds no range and shares one exponent
between three channels.

## Read

- Header: first line `#?RADIANCE` or `#?RGBE`; LF or CRLF. Files without that line (Radiance tools
  before the signature existed) are admitted when they have a Radiance `FORMAT` line or, failing
  that, a valid resolution string after the blank line; `signature_missing` reports it. Content
  detection (`sniff`) recognises only the two signatures.
- `FORMAT` `32-bit_rle_rgbe` or `32-bit_rle_xyze`; without a `FORMAT` line RGBE is assumed, as
  Radiance does (`pixel_format_assumed`).
- Resolution string: all eight orientations (`-Y +X` ... `-X +Y`), turned upright.
- Scanlines: new-style run-length (width 8..32767), old-style `1 1 1 n` runs including multi-byte
  counts, and flat pixels; they may be mixed. Counted per kind in the report.
- Stored values are `mantissa * 2^(exponent-136)`, like OpenCV, FFmpeg, stb and image-rs. Radiance's
  own library adds half a mantissa step.
- XYZE is converted with the D65 XYZ to linear sRGB matrix; negative channels become 0 and are
  counted in `out_of_gamut_pixels`.
- Options: `exposure_stops` (default `0`; decimal -32..32, at most three decimals; the values are
  multiplied by 2^stops first) and `tonemap`:
  - `clamp` (default): values above 1 are clipped;
  - `reinhard`: every channel is scaled by `1/(1+L)`, L being the exposed Rec. 709 luminance (Y for
    XYZE). It has no picture statistics or white point. Saturated colours can still clip.

  Then the sRGB transfer function, rounded to nearest. Alpha is 255.
- Report: `tonemap`, `exposure_stops`, `clipped_pixels` (a channel above 1 after tone mapping),
  `max_luminance` (stored linear value, before exposure), pixel format, orientation, scanline kinds.
- Reported but **not applied**: `EXPOSURE` (the product of its lines; `header_exposure`), `GAMMA`,
  `PIXASPECT`, `PRIMARIES`. Other variables, comment, command and nested header lines are counted,
  as are malformed values and bytes after the last scanline.

## Write

`#?RADIANCE`, `PRIMARIES` of sRGB/D65, `FORMAT=32-bit_rle_rgbe`, `-Y H +X W`, new-style run-length
scanlines (flat outside widths 8..32767). sRGB is decoded to linear light, 255 being 1.0. Mantissas
are rounded to nearest; every grey level returns exactly. A dark channel beside a bright one loses
precision (at most one mantissa step, 1/128 of the pixel's largest power of two). A pixel with alpha
below 255 is rejected (`alpha_requires_background`) unless `background` (`#rrggbb`) is given; then it is
composited on sRGB values and counted in `alpha_flattened_pixels`.

## Limits and rejections

Source and output 256 MiB, 64 Mi pixels, 65535 per side, header 1 MiB, resolution line 256 bytes;
the registry narrows bytes and pixels (`maximumModelBytes / 4`). All are checked before the pixel
allocation, together with the four bytes per scanline that any encoding needs.

`wrong_magic` (also ENVI `.hdr` headers, Softimage `.pic`), `invalid_header` (NUL byte,
contradictory `FORMAT` lines), `header_limit`, `unsupported_variant` (any other `FORMAT`, such as float
or hyperspectral pixels), `invalid_resolution`, `dimension_limit`, `pixel_limit`, `corrupt_scanline`,
`truncated`, `source_limit`, `output_limit`, `invalid_options`, `invalid_image`.

## Evidence

`tests/radiance_tests.cpp`: exact values, all orientations, every scanline kind, header variants,
limits at the boundary, truncation at every prefix of five sources, 30,000 seeded mutations, registry
routes; also run with AddressSanitizer and UBSan.

`tests/oracle.py` (manual) over 108 files from the public repositories opencv_extra, image-rs/image,
ImageMagick, OpenImageIO-images, stb, libvips, Radiance, KTX-Software, three.js, drei-assets and
glTF-Sample-Environments:

- 94 read; 14 rejected, none a Radiance picture (10 Git LFS pointers, 2 Softimage `.pic`, 1 ENVI and
  1 Analyze `.hdr` header).
- All 94 agree with a Python reader and tone curve written separately, for four combinations of
  tonemap and exposure, within 1 level.
- Read by OpenCV 86 and by FFmpeg 6.1 86, with the same curve: identical pixels. FFmpeg misreads
  old-style runs, so those are not compared with it; `old-rle.hdr` and the other four image-rs files
  match image-rs's own reference TIFFs exactly.
- 94 pictures written here and read by OpenCV and FFmpeg: within one mantissa step.

No corpus file uses an orientation other than `-Y +X`; the others rest on hand-computed cases.

In the assembled server `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass.
`ConvertFormats.Catalogue` needs `docs/FORMATS.md` regenerated when this capsule is merged.

## Known gaps

1. Header `PRIMARIES`, `GAMMA` and `PIXASPECT` are not applied; Radiance's own equal-energy white is
   shown as sRGB white for RGBE, and XYZE is taken as D65, which tints neutral greys in XYZE files
   whose white is equal-energy.
   ImageMagick 6 writes sRGB-encoded samples with `GAMMA=0.454545`; such files look too bright here, as in
   OpenCV and FFmpeg, which ignore the header too (`header_gamma_not_applied` reports it).
2. The standalone server admits 1 Mi pixels per image, so 2048x1024 panoramas are rejected there.
3. No local or white-point tone mapping, and no floating-point model: `hdr` to `hdr` is a re-render.
