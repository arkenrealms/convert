# arken_fmt_svg_v1

SVG (`.svg`, `image/svg+xml`) and gzip-compressed SVG (`.svgz`) rasterised to the `image` model
(straight-alpha RGBA8, top-left origin). Decode only, always lossy (`rasterised`, `lossy` in the
report). An `.svg` file that is really gzip is accepted; `svgz` requires gzip.

## Pipeline

1. `src/gzip.cpp`: one gzip member, inflated with the pinned stb into a buffer sized from ISIZE after
   that size is checked; CRC-32, ISIZE and the exact deflate length are verified. Multi-member files are
   rejected (`corrupt_gzip`).
2. `src/sanitize.cpp`: iterative bounded XML tokenizer. Checks well-formedness, encodings (UTF-8, UTF-16
   with or without BOM, ISO-8859-1, Windows-1252; other declarations only when the bytes are ASCII),
   namespaces (any prefix), entities (five predefined and character references) and **writes a new
   document** holding only what the renderer implements. Text, scripts, unknown elements, other
   namespaces and every external reference are gone before the library sees a byte.
3. `src/css.cpp`: stylesheets and `style` attributes are tokenised and reduced to supported selectors and
   properties. This also stops one unsupported rule from discarding the rest of the stylesheet, which is
   what the library's own parser does.
4. Pinned lunasvg 3.5.0 / plutovg 1.3.3 lay out and rasterise under counted budgets.
5. Premultiplied ARGB to straight RGBA: `c = min(255, (p * 255 + a / 2) / a)`; alpha 0 is `0,0,0,0`.

## Profile

Rendered: basic shapes, paths, strokes (caps, joins, dashes), transforms, linear and radial gradients,
patterns, markers, clip paths, masks, opacity, `use`, `symbol`, nested `svg`, `switch`
(`systemLanguage` against English, `requiredExtensions` always false), CSS type/class/id/attribute/child/
sibling selectors, `:not()`, structural pseudo-classes, `@media all|screen`, `!important`, CSS Color 4
`rgb()`/`hsl()` syntax, the `marker` shorthand, and `<image>` with a base64 `data:` URI holding PNG, JPEG,
GIF (first frame) or BMP.

Not rendered, counted in the report (keys appear only when non-zero): `text_elements_unrendered` (no font
is ever loaded), `foreign_objects_unrendered`, `images_unrendered`, `filters_ignored` (drawn without the
filter), `scripts_ignored`, `animations_ignored`, `external_references_blocked`, `css_rules_ignored`,
`css_properties_ignored` (blend modes, `transform` and geometry in CSS, `var()`, `calc()`, `paint-order`,
`vector-effect`, `transform-origin`, `pathLength`, `fr`, `mask-mode`, `linearRGB` interpolation, ...),
`conditional_elements_skipped`, `unsupported_elements`, `foreign_elements_skipped`.

Known and not counted: cyclic masks, clips and patterns stop at the cycle; a gradient with no stops paints
nothing even when a fallback colour is given; invalid values fall back per property as the library does.

### Size and options

Intrinsic size: `width`/`height` (attributes, or absolute sizes in the root `style`) in px, in, cm, mm, Q,
pt, pc at 96 dpi, em/rem/ex at 16 px; percentages against the viewBox; a missing side from the viewBox
ratio; otherwise the viewBox. No usable size is `missing_size`; zero, negative or not finite is `invalid_size`.
Output pixels are the size rounded up (within 0.001).

| option | values |
| --- | --- |
| `width`, `height` | 1-8192 pixels; aspect preserved (rounded to nearest) with one, stretched with both |
| `scale` | 0.1-16, not together with width or height |
| `background` | `transparent` (default) or `#rrggbb` |

### Limits (all checked before the work)

Source 64 MiB; XML text 32 MiB; 250,000 start tags; nesting 256; 1,024 attributes per element;
256 namespace declarations in scope; output 8192
per side and 32 Mpixel (also `maximumModelBytes / 4`); 500,000 elements after `use` expansion; reference,
expansion and render nesting 512; 256 MiB of attribute values including copies; 512 MiB of live offscreen
layers and decoded images; 16 Mpixel per embedded image; 2e10 counted work units (about one per blended
solid pixel, 5 per gradient pixel and 16 per pattern or image pixel, plus selector conditions and image
decoding; counted from geometry and headers, never timed, so results are deterministic).

Rejected: any DOCTYPE with an internal subset (`dtd_internal_subset`; older Adobe Illustrator exports
have one), undefined entities, malformed or truncated XML, anything whose root is not an SVG `svg`.

## Third-party code

Neither project publishes release assets, so the sources are vendored under
`sdk/arken_sdk_dev/third_party/` with no examples.

| recipe | commit | licence |
| --- | --- | --- |
| `plutovg-1.3.3-v1` | `bbd91f0d06a71491691b36330f29dffa4af87ccf` | MIT; the scan converter, stroker and math files are FreeType code under the FreeType Project License (`source/FTL.TXT`, attribution required); embeds stb (MIT/public domain) |
| `lunasvg-3.5.0-v1` | `83c58df8103dc7dca423dfd824992af94d49bed6` | MIT |

The FTL is permissive but is **not** on the licence list of FORMAT_CAPSULES.md; it comes with every plutovg
release. `THIRD_PARTY_NOTICES.md` needs both entries when this capsule is merged.

Exact-file replacements are under `recipes/patches/generated/{plutovg-1.3.3,lunasvg-3.5.0}` (each marked
"Modified for arken_fmt_svg_v1"):

- Fail closed: no stdio in stb; `load_from_image_file`, font files, `Document::loadFromFile`, PNG/JPEG file
  output return failure; images only from `data:`; system fonts compiled out.
- Bounded: `ResourceBudget` for work, layers, attribute bytes, elements and depth; `use` expansion, clip
  and mask chains, dash counts, curve flattening; offscreen layers clipped to their target.
- Embedded images: decode work (pixels, progressive scans, inflate and LZW expansion) is counted before
  decoding, and no decoder allocation exceeds 288 MiB.
- Hangs fixed: `:first-of-type`/`:last-of-type` after another type, an unterminated `/*` at offset 1, infinite
  segments in the dasher, 2^31 curve subdivisions on non-finite input.
- Undefined behaviour fixed: float to integer casts, fixed-point overflow, a guard band of 32768 pixels
  around the canvas for huge geometry.
- Rendering fixed: holes in strokes wider than their shape, several stops at offset 1, gradients interpolate straight alpha, equal gradient offsets, strokes under non-uniform
  scale or skew, start points of circles and rounded rectangles, percentage and automatic radii, exact
  pattern periods, bilinear image sampling with box reduction, automatic image size, `color` before
  `currentColor`, invalid lengths ignored.

## Evidence (2026-12-22)

- Tests: 7,445 checks: exact pixels, every rejection, limits at their boundary, bombs and cycles, truncation
  at every byte (SVG and SVGZ), one flipped bit in every SVGZ byte, 4,000 seeded mutations, determinism,
  registry route, options and report for both samples.
- resvg test corpus (`linebender/resvg` d08bae0, 1,850 files, at its 500 px reference images): 1,842 render,
  8 typed rejections (4 internal subset, 2 invalid size, 1 missing size, 1 encoding), no crash or hang.
  Of the 814 files whose report shows nothing omitted, 788 reach 20 dB, 775 reach 30 dB, 728 reach 40 dB
  (median 57 dB, worse of white and black background). Over all 1,842 (mostly text and filters) the median
  is 29 dB.
- Real files (366: tabler-icons, gilbarbara/logos, openmoji, noto-emoji, flag-icons, breeze-icons, mermaid,
  oojs-ui) against librsvg 2.58: 363 render, all at 20 dB or better, 360 at 30 dB, median 48 dB; 3 rejected
  for an internal subset.
- AddressSanitizer with UBSan and `float-cast-overflow`, third-party code included: clean over the test
  suite, the resvg corpus and 6,500 mutated corpus files.
- Independent review: 800 files from matplotlib, simple-icons and SuperTinyIcons (sampled) and 400 random
  wide strokes against librsvg; adversarial selector, namespace, `url()` run, gradient and image bombs.
- `svg_tests --render in.svg out.rgba [width]` renders one file for such comparisons.
