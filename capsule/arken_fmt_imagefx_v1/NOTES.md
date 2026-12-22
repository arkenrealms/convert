# arken_fmt_imagefx_v1

Image processing as a registry `Filter` on model kind `image` (straight-alpha RGBA8). It registers
no format and no sample; it works on every route whose encoder consumes an image. No third-party code.

## Options

| option | values | default |
| --- | --- | --- |
| `width`, `height` | 1..16384, size of the finished picture; one alone keeps the aspect ratio | none |
| `fit` | `contain`, `cover`, `stretch`; requires both sizes | `contain` |
| `resize_filter` | `lanczos3`, `bilinear`, `nearest`, `box`; requires a size | `lanczos3` |
| `rotate` | 0, 90, 180, 270 degrees clockwise | 0 |
| `flip` | `horizontal` (left-right), `vertical` (top-bottom) | none |
| `background` | `#rrggbb`, either letter case: flatten transparency onto it | none |
| `grayscale` | `true`, `false` | `false` |

Steps always run in this order: rotate, flip, resize, flatten, grayscale. So `width` and `height`
describe the finished picture, and a coloured background turns grey with `grayscale`.

- `contain`: the largest undistorted size inside `width` x `height`. The output may be smaller than
  asked on one side; nothing is padded. `cover`: exactly `width` x `height`, the excess cropped
  equally on both sides. `stretch`: exactly `width` x `height`, distorted if necessary. All enlarge.
- A derived side is rounded to the nearest pixel, halves up, at least 1.
- A resize to the current size is an exact copy. A `cover` crop that needs no scaling cuts whole
  pixels (an odd excess leaves the extra pixel at the end) instead of blurring by half a pixel.

## Arithmetic

- Resampling is separable, in linear light, premultiplied by alpha. When shrinking, the kernel
  widens with the scale; at the borders it is cut off and renormalized. Sample positions are exact
  integers (rationals), rounded once when the kernel is evaluated.
- sRGB decoding: a 256-entry table. Encoding: a table of 255 thresholds, that is the nearest code
  value with halves up (thresholds are lowered by 1 part in 10^12, so the last bits of a sum never
  decide a halfway case). Alpha: nearest, halves up. Overshoot is clamped, after
  colour is divided by the unclamped alpha, so a shape of one colour keeps it at its edges. Pixels whose alpha
  becomes 0 are written as 0,0,0,0.
- `nearest` copies whole source pixels: no colour conversion, and hidden colour is kept. The pixel
  containing the exact centre is taken; a centre on a boundary takes the right/lower pixel.
- `box` is the point-sampled box of Pillow (a source sample counts fully or not at all), exact for
  integer reductions; it is not an area-weighted average for fractional ones.
- Flattening is done on the encoded values, `(c*a + b*(255-a) + 127) / 255`, the same as
  `alpha_policy=flatten_white` of the JPEG encoder and as browsers; not in linear light.
- Grayscale: 0.2126 R + 0.7152 G + 0.0722 B in linear light, encoded again. Alpha is kept.
- Deterministic: IEEE double `+ - * /` in a fixed order with `-ffp-contract=off`; no libm (the sine
  of the Lanczos kernel is a fixed polynomial, the tables are committed), no threads.

## Limits (checked before any allocation)

- Output side 16384, given or derived: `dimension_limit`.
- Output pixels: 128 Mi, and the registry's `maximumModelBytes / 4`: `pixel_limit`. This also holds
  for output that is not resized. The standalone server's image family admits 1 Mi pixels, and its
  built-in encoders 4096 pixels a side.
- A picture to be resized has at most 262144 columns and rows: `source_dimension_limit`.
- Working memory beyond the pictures: at most about seven rows of doubles plus the weights. The
  cheaper pass order is chosen, so work is proportional to the larger of the two pictures.
- Other failures: `invalid_options` (malformed value, `fit` without both sizes, `resize_filter`
  without a size), `invalid_image` (pixels do not match the size, or an undecoded embedded JPEG),
  `invalid_model`, `allocation_failed`.

## Report

`rotated_clockwise`, `flipped`, `resized_from` and `resized_to` (`WxH`, after rotation),
`resize_filter`, `cropped_source_columns` / `cropped_source_rows` (both sides together, rounded up),
`background_flattened`, `colour_removed`, `sprite_offset_dropped`. `lossy_output` is `true` when
pixels were resampled or cropped, transparency was flattened or colour was removed. Rotation,
mirroring and a request for the present state are not lossy, so `Filter::lossy` is false.

## Proof

`tests/imagefx_tests.cpp` (1.47 million checks, also under AddressSanitizer and UBSan): pictures from
Pillow 13.0.0 in `tests/pillow_golden.hpp` (nearest, integer box, rotation and mirroring exact; the
rest within one code value, at most 0.1% of values off), every code value through every filter,
limits at their boundary, 4000 seeded random settings run twice, registry routes over a test-only
PAM format, every truncation and 1500 seeded mutations of its source.

`tests/oracle/corpus.py` compares the registry route with Pillow resizing 32-bit float channels in
linear light (`reference.py`). Run over 400 pictures (53 with transparency) from the test suites of
Pillow, image-rs/image and imageio:

- lanczos3, bilinear, box: 3494 resizes, 319 million pixels, none more than one step away, 25963
  pixels (0.008%) one step away. One step is at least 48 dB PSNR. Pixels with alpha below 8 in both
  results are not compared (Pillow's floats have 24 bits).
- nearest: 1161 resizes equal to an exact integer computation, and to Pillow outside ties.
- box by 2, 3 and 5: 514 reductions equal to exact averages, and to Pillow within its precision.
- 1600 rotations, 400 mirrorings, 400 combinations, 400 flattenings, 400 grayscale conversions exact.
- Against everyday 8-bit Pillow, which averages encoded values, the median is 33 dB (lanczos3) and
  35 dB (bilinear): the difference is the linear light.
- 37 files Pillow could not decode and 3 above 6 megapixels were skipped.

Ties: when a centre (nearest) or a box end falls exactly on a boundary, Pillow's floating-point
centre may land on either side; the exact rational answer is used here. Such pixels (0.9% of
nearest, 0.7% of box) are excluded from the comparison with Pillow, and `corpus.py` counts them.

What the corpus changed: halfway cases near black and in alpha now round up reliably.

Independent review: a second oracle written from the definitions in this file (NumPy, full weight
matrices, no Pillow resampling) agrees within one step on 53 pictures (libpng and lodepng test files, photographs,
FFmpeg and Pillow drawings; 18 with transparency). It exposed a rim of wrong colour (up to 20 code values) where
Lanczos overshoots an alpha edge; corrected in the filter and in `reference.py`.
The 400-picture figures above predate that correction; rerun afterwards on 40 libpng pictures (18 with
transparency), `corpus.py` reports no failure.

`tests/oracle/generate_tables.py` and `generate_golden.py` regenerate the two committed headers; the
build never runs Python.

## Known gaps

1. No arbitrary-angle rotation, explicit crop rectangle, crop position other than the centre, or
   padding (letterbox) for `contain`.
2. 8 bits per channel only, as the model; 16-bit sources are already rounded by their decoder.
3. No bicubic, Mitchell or Hamming kernel, and no gamma-space resampling for matching other tools.
4. `box` with a fractional scale is point-sampled, as in Pillow.
