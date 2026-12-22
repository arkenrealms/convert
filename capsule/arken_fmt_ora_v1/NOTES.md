# arken_fmt_ora_v1

Layered raster packages that carry a flattened picture, read only, model kind `image`:

| id | extension | media type |
| --- | --- | --- |
| `ora` | `ora` (OpenRaster) | `image/openraster` |
| `kra` | `kra` (Krita) | `application/x-krita` |

The result is always one flattened RGBA8 image. Layers are not carried; their number is reported.

## Read

- **ZIP**: driven by the central directory; stored and deflate members, data descriptors,
  archive comments. Each member read is checked against its local header, bounded before it is
  inflated (also by deflate's 1032:1 ceiling) and CRC-checked. Members that are not needed are not
  read (`package_members`, `package_members_read`).
- **mimetype** may be compressed (many Krita files have it so) and may end in white space. For `kra` an empty
  or `application/zip` value is accepted when `maindoc.xml` is present: older Krita templates
  carry those (`legacy_mimetype`).
- **mergedimage.png** through the image capsule's PNG decoder: every PNG colour type and depth,
  16-bit rounded to 8 (`source_bits_per_channel`), sRGB/iCCP/cHRM/gAMA applied. Handled here because
  that decoder refuses them: gray PNG with a gray ICC profile (`curv` and `para` tone curves,
  `gray_profile_applied`) and a cICP chunk that merely says sRGB.
- **ORA stack.xml**: canvas size, layers, groups, hidden entries, unknown elements (counted).
  Without `mergedimage.png`, or when that image is not the size of the canvas
  (`merged_image_differs_from_canvas`), the layers are composited: PNG layers bottom to top, integer
  `x`/`y` offsets that add up through nested stacks (as MyPaint does), `opacity`, `visibility`,
  nested groups, blending `svg:src-over`. Compositing is done in the 8-bit sRGB-encoded component
  space in float and rounded once. `image_source` says which picture was used.
- **KRA maindoc.xml**: canvas size, layer/group/hidden counts and layers with key frames
  (`animated_layers`; only the stored frame is in the file's flattened image). When the flattened
  image is not the size of the canvas it is returned as stored and
  `merged_image_differs_from_canvas` is reported.

Choices where the specification is thin: attributes of the root stack are honoured like those of
any other stack; a decimal comma in `opacity` is accepted.

## Rejected (code)

- KRA saved without a flattened image (`no_flattened_image`). Krita's own tile data is not rendered,
  and `preview.png` is a thumbnail, so it is never substituted.
- ORA that needs compositing and uses any other blending mode (`unsupported_composite_op`, names it),
  an unknown unprefixed stack element (`unsupported_layer`), a layer that is not PNG (`invalid_png`)
  or is missing (`missing_member`). Hidden content is not examined.
- Encrypted members anywhere (`zip_encrypted`); ZIP64 sizes, offsets or directory
  (`zip_zip64_unsupported`); other compression methods, patch data, multi-volume (`zip_unsupported`);
  duplicate names of a needed member, inconsistent headers, prefixed data (`zip_malformed`).
  An *empty* ZIP64 record in a local header is harmless and accepted: some Krita builds write one
  for every member.
- A `mergedimage.png` that is not the size of the canvas in an ORA without layers (`invalid_stack`).
- `stack.xml` or `maindoc.xml` that is not well-formed XML (UTF-8 is assumed, not validated), is UTF-16, or has a DOCTYPE with an
  internal subset (`xml_*`); invalid sizes, offsets, opacity or visibility (`invalid_stack`).
- PNG with a cICP chunk other than sRGB (also when a gray ICC profile is present), or animated PNG (`unsupported_png`); gray ICC profiles
  without a readable tone curve (`unsupported_colour_profile`). A repeated colour chunk, or one with a
  bad checksum, is `invalid_png`.

## Limits

Defaults in `ora.hpp`: 64 MiB source, 32 Mi pixels and 8192 per side for the canvas and every image,
160 MiB per member, 1 GiB inflated in total, 8 MiB XML, XML depth 128, 4096 layers and groups,
512 MiB of compositor buffers (16 bytes per canvas pixel, one more canvas per nested translucent
group), 256 Mi composited pixels, 64 MiB of inflated ICC profiles over all layers. The registry lowers them with its own limits: the server's image
family admits 8 MiB sources and 1 Mi pixels, which many real Krita files exceed.

No options. No new third-party code: stb_image 2.30 (public domain/MIT, `stb-image-2.30-v1`) inflates.

## Evidence

- `tests/ora_tests.cpp`: compositor values, every rejection, limits at their boundary, truncation at
  every prefix, 36000 package mutations and 18000 XML/PNG mutations behind valid checksums, registry
  route for each sample.
- `tests/oracle_tests.cpp` with `tests/oracle.py` (Python zipfile, Pillow, numpy; skipped with a message
  where they are missing): 272 authored cases. 12 PNG layouts x 2 formats x 3 ZIP styles; 60 random
  layer trees against a float64 reference renderer (at most 1 apart); 20 four-layer stacks against
  `Image.alpha_composite` (premultiplied, at most 3 apart: Pillow rounds at every layer).
- Corpus, `arken-fmt-ora-oracle_tests --corpus DIR`: 77 files (71 kra, 6 ora) from 12 public
  repositories (KDE/krita, KDE/kimageformats, deevad/peppercarrot, naev-artwork, freeorion, mypaint,
  libkra, sprite_dress_up and others). 57 convert: 52 KRA, 3 ORA from the flattened image, 2 ORA from
  layers. Refused as intended: 17 KRA without a flattened image, 2 KRA over the size limits (6071x8598,
  11268x8598), 1 ORA (mypaint `fill_outlines.ora`: 64x64 flattened image for a 3456x3008 canvas, and
  a blending mode other than normal). All 82 comparisons agree: exact, or within 2 where an RGB ICC
  profile is applied (within 20 for one Rec. 2100 PQ lookup-table profile, where skcms and LittleCMS
  clip out-of-gamut colours at different stages).
- What the corpus changed: compressed `mimetype`, legacy `mimetype` values, empty ZIP64 records,
  flattened images of another size than the canvas.
- AddressSanitizer and UBSan: both test programs and the corpus run clean.

`tests/make_samples.py` writes `src/samples.inc`.

## Known gaps

1. Blending modes other than normal when an ORA has no usable flattened image.
2. KRA without a flattened image (needs a renderer for Krita's tiles and layer types).
3. Pictures over 32 Mi pixels or 8192 per side; HDR PNG described by cICP.
4. True ZIP64 packages.
5. ICC conversion of 16-bit pictures works on the samples already rounded to 8 bits.
