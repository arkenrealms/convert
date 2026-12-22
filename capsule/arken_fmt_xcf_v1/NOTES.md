# arken_fmt_xcf_v1

GIMP native images (`.xcf`), media type `image/x-xcf`, family and model kind `image`, decode only.
The visible layer stack is composited into one straight-alpha RGBA8 image.

No third-party code beyond the pinned `stb-image-2.30-v1` recipe (MIT), used only for its zlib
inflater. Format constants, defaults and blend formulas were checked against GIMP's published
sources and against GIMP itself; the implementation is original and copies none of that (GPL) code.

## Profile

- Container: `gimp xcf file` (version 0) and `v001` to `v027`; 32-bit offsets, 64-bit from v011.
- Base types: RGB, grayscale, indexed (8-bit, colormap up to 256 colours). Version 0 colormaps hold
  no colours: a grey ramp is used, as GIMP does, and reported.
- Precision: 8, 16, 32-bit integer and 16, 32, 64-bit float, each linear, non-linear or perceptual,
  with the separate numbering of v4 and of v5/v6. Samples wider than 8 bits are little-endian before
  v012 (GIMP wrote host order) and big-endian after. Output is `floor(v * 255 + 0.5)` after the sRGB
  curve; `sourceBitsPerChannel` is the stored width. Non-finite samples become 0 and are counted.
- Tiles: 64x64, uncompressed, RLE, zlib (Adler-32 verified). A level without tiles is zero.
- Layers: offsets, 8-bit and float opacity, visibility, masks with the apply flag, groups (item paths),
  clipping to the canvas. The lowest visible item of a stack is drawn as Normal, as GIMP does.
- Blend and composite space (linear, perceptual) and composite mode (union, clip to backdrop, clip to
  layer, intersection) properties are honoured; "auto" uses the value the writer recorded.
- Blend modes, current and GIMP 2.8 (legacy) variants: Normal, Multiply, Screen, Overlay, Difference,
  Addition, Subtract, Darken only, Lighten only, Divide, Dodge, Burn, Hard light, Soft light, Grain
  extract, Grain merge, HSV hue, HSV saturation, HSV value, HSL color. Current only: Vivid light, Pin
  light, Linear light, Hard mix, Exclusion, Linear burn, Luma darken only, Luma lighten only,
  Luminance. The legacy variants work on perceptual values, clamp, use min(backdrop, layer) alpha, and
  "legacy overlay" is the soft light formula, all as in GIMP.
- Pass-through groups are composited as Normal groups (`pass_through_groups_as_normal`). That is exact
  when their children are Normal; other modes inside do not see the backdrop outside the group.
- Fully transparent output pixels are written as zero.

Everything not drawn (hidden layers, disabled masks, channels) is still decoded, so damage there is a
failure and a truncated file is never accepted. Filter masks are decoded and stored paths measured too. Tile data stored for layer groups is GIMP's own cache;
its offset is checked and it is not read.

## Options

- `ignore_blend_modes` (default false): composite an unsupported or unknown mode as Normal, reported per mode.
- `ignore_effects` (default false): composite a layer without its visible GIMP 3 filters, counted.

## Rejections

`unsupported_blend_mode` (visible and not lowest: Dissolve, Behind, Color erase, Erase, Merge, Split,
LCh hue/chroma/color/lightness; Dissolve also when lowest), `unsupported_layer_effect`,
`unsupported_color_space` (CIE Lab), `unsupported_floating_selection`, `unsupported_link_layer`
(visible, no stored pixels), `unsupported_precision`, `unsupported_compression` (fractal), `unsupported_version`
(above 27), `invalid_dimensions`, `invalid_layout`, `invalid_colormap`, `invalid_layer_tree`,
`invalid_tile`, `truncated`, `wrong_magic`, and one code per limit.

## Reported

Layers, groups, hidden layers dropped, masks applied/disabled, "show mask" views ignored, text layers
(their stored raster is used), channels, paths and parasites dropped, `icc_profile_ignored`.

## Limits (defaults)

Source 256 MiB, canvas 64 Mi pixels and 32768 a side, 10000 layers (and channels, paths, filters),
group depth 32, 4 Mi tiles, 1 Mi properties, 2 GiB expanded tile bytes (a blended pixel counts
as at least four, so narrow pixels cannot buy extra work) plus whole-buffer passes,
1.5 GiB live compositing buffers (16 bytes a pixel). Checked before the allocation or the work. The
registry's source, model and item budgets tighten them. Recursion is only by group depth.

## Oracles

Pillow has no XCF reader. GIMP 2.10.36 was installed on the development host for comparison only.

- `tests/tools/xcf_fixtures.py` writes 117 small files (every mode, precision, composite region,
  space, groups, masks, offsets) and their expected composites from an independent float64 numpy
  compositor: all within 1 of 255 (`tests/fixtures.inc`, checked by every test run).
- The same 117 files in GIMP (premultiplied comparison): 104 within 2. GIMP 2.10 cannot open 11 (v20 and
  the perceptual precisions, new in GIMP 3). One differs by 3 (GIMP rounds its projection to 8-bit linear)
  and one because GIMP 2.10 compares luma in the perceptual space where GIMP 3 uses the linear one.
- Real files: 115 `.xcf` (kimageformats, GimpFormats, gimpFormats, ImageMagick, LayeredImage, Hedgewars,
  Freeciv, FLARE, Pingus, Unknown Horizons, Wesnoth, GIMP). 111 composite; 1 uses Dissolve
  (rejected by name) and 3 are empty or corrupt (GIMP rejects them too). 108 of the 110 that both
  readers open match GIMP within 2. The other two are 16/32-bit non-linear grayscale, up to 9 apart,
  probably from the oracle script's grey to RGB conversion: both match the reference PNGs shipped with
  kimageformats within 1.
- 6 damaged copies of each of the 97 real files up to 3 MB (truncated, bytes changed) under AddressSanitizer and UBSan: no
  crash, no accepted truncation. The test's own sweeps: every prefix of 9 files, 35100 seeded mutations.

## Known gaps

1. ICC profiles are not applied: samples are taken as sRGB (reported).
2. Pass-through groups with non-Normal children (see above).
3. GIMP 3 layer filters are not rendered.
4. Dissolve, Behind, erase and LCh modes.
5. Floating selections must be anchored first.
6. `.xcf.gz`, `.xcf.bz2` and `.xcf.xz` have to be decompressed first.
