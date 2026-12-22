# arken_fmt_gifw_v1

GIF writer: the `image` encoder for the format id `gif`. The id, its extension and its reader
belong to the built-in image formats, so this capsule registers an `Encoder` and samples only
and never calls `addFormat`. First-party code only; no third-party sources.

## Profile

- Writes GIF89a: one still frame, one global colour table of 2, 4, ... 256 entries (unused slots
  black), not interlaced, background index 0, no aspect ratio, no comment or application blocks.
- Input: straight-alpha RGBA8, 1x1 to 65535x65535, within the pixel and output budgets.
- Palette order is ascending RGB. When any pixel is transparent, index 0 is the transparent
  entry (stored as black) and a Graphic Control Extension names it; otherwise no extension is
  written. The transparent entry counts towards `colors`, so at most 255 opaque colours stay
  exact beside it.
- LZW: codes grow from the minimum size to 12 bits; the table is cleared as soon as code 4095
  is assigned, so no decoder has to handle a full table; 255-byte sub-blocks.

| option | values | default | effect |
| --- | --- | --- | --- |
| `colors` | 2..256 | 256 | largest palette, including the transparent entry |
| `alpha_threshold` | 0..255 | 128 | alpha below it becomes transparent, the rest opaque (0: everything opaque) |
| `dither` | true, false | false | serpentine Floyd-Steinberg, only when colours are reduced |

## Quantisation

Runs only when the distinct opaque colours do not fit. All matching uses the squared distance
`3*dR^2 + 4*dG^2 + 2*dB^2`; ties go to the lowest palette index.

1. Every distinct colour is a point weighted by its pixel count. Above 262144 distinct colours
   the points are the means of the occupied 4x4x4 cells of the RGB cube.
2. Median cut: the box with the largest weighted squared error along one axis is split at the
   pixel-weighted median of that axis, until `colors` boxes exist or no box can be split.
3. Box means, then three rounds of moving each entry to the mean of its nearest points.
4. Each pixel takes its nearest entry (or is dithered in integer sixteenths; transparent pixels
   neither receive nor pass on error). Unused entries are removed.

No randomness, no dependence on point order; floating point is limited to comparing box errors
(IEEE double, `-ffp-contract=off`).

## Report

`colors_before` and `colors_after` (opaque colours), `quantized`, `dithered`,
`alpha_thresholded` (pixels whose alpha changed), `transparent_pixels`, `lossy_output`
(true when quantised or thresholded). Only when they apply: `transparent_rgb_dropped` (hidden colours
under transparent pixels), `frames_not_written` (frames, pages or renditions of the source
beyond the decoded one, over all directions of a directional sprite), `sprite_offset_dropped`. Loss
depends on the image, so the static `Encoder::lossy` flag stays false and `lossy_output`, which
the catalogue layer honours, answers for each conversion. Hidden colours alone do not count as loss.

## Rejections

`invalid_image` (zero size, or pixel bytes inconsistent with the size), `unsupported_content`
(an undecoded embedded JPEG), `dimension_limit` (over 65535), `pixel_limit` (model budget / 4),
`output_limit` (checked while writing), `invalid_options`, `allocation_failed`.

Working memory beyond the model: one byte per pixel, 3 MiB for the colour set, up to about
8 MiB while quantising, plus the output.

## Proof

`gifw_tests`: every output is read by a strict second GIF reader (`tests/strict_gif.hpp`, no
dimension cap) and by the image capsule's decoder (capped there at 8192 pixels a side). Exact
palettes of 1 to 256 colours with and without holes, all sizes up to 18x18, run lengths across
every code width and table reset, 65535 and 65536 on both axes, alpha thresholds, PSNR bounds,
seeded images (output is a fixed point of the writer), every output limit below the real size,
registry route, sample truncation and mutation.

`oracle_tests` runs `tests/oracle.py`: Pillow and FFmpeg open every output and must agree on
every pixel; exact images compare exactly, reduced ones meet a PSNR bound. It is skipped, and
says so, when python3 with Pillow and numpy is missing. `--corpus DIRECTORY` does the same over
real files.

Corpus (2026-12-22): 384 PNG, JPEG, GIF, WebP, BMP, TGA and ICO files from the test suites of
python-pillow/Pillow and image-rs/image; Pillow could not open 27. The other 357 were each
encoded with the defaults, with `dither=true` and with `colors=16`: 1071 outputs, 723 exact and
348 reduced, all opened by Pillow and FFmpeg with identical pixels. On the 67 opaque images that
needed 256-colour reduction the mean PSNR was 43.7 dB plain (minimum 32.3), 41.7 dB dithered,
against 40.3 dB for Pillow's own median cut, which was never better.

Both test programs also pass with everything, the image capsule included, compiled under
AddressSanitizer and UBSan. A separate review compared 486 outputs (synthetic images and 238 files
from the libpng and libvips repositories) across Pillow, FFmpeg and ImageMagick, and checked
undithered reductions against a brute-force nearest-entry search. The assembled server's own
registry tests were not run on this branch.

## Known gaps

- The gif to gif route becomes available once the built-in reader is registered; it keeps only the
  first frame of an animation and reports `frames_not_written`.
- One frame: animation is owned elsewhere. No interlaced output.
- `colors_before` counts colours after the alpha rule, not hidden ones.
- Partial alpha is thresholded, never blended with a matte or dithered.
