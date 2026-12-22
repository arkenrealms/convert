# arken_fmt_psd_v1

**The product's Paint surface has its own PSD importer in the monorepo.** This capsule exists so
that the standalone converter can read Photoshop documents; it may be replaced by that owner.

Adobe Photoshop documents (`psd`, version 1, `.psd`) and large documents (`psb`, version 2, `.psb`),
media type `image/vnd.adobe.photoshop`, model kind `image`, decode only. The **flattened composite**
is read, never the layers (they are counted in `layers_not_carried`). Either format id accepts
either header version.

## Profile

| mode | depths | result |
| --- | --- | --- |
| Bitmap | 1 | black and white |
| Grayscale | 8, 16, 32 | gray through the embedded gray profile, otherwise as sRGB |
| Duotone | 8, 16 | the gray plate; the inks are not applied (`duotone_read_as_gray`) |
| Indexed | 8 | 768-byte colour table, transparency index (resource 1047), RGB profile |
| RGB | 8, 16, 32 | embedded profile, otherwise sRGB |
| CMYK | 8, 16 | embedded profile with an A2B table, otherwise `stored * K / 255` (`cmyk_approximated`) |
| Lab | 8, 16 | CIE Lab D50 to sRGB (`lab_converted_to_srgb`) |

- Raw and PackBits composites; row byte counts of 2 bytes (PSD) or 4 (PSB). A row must expand to
  exactly its width; only no-op bytes may follow.
- 16-bit samples round to 8 bits (`(v + 128) / 257`). 32-bit samples are linear light and go through
  the sRGB transfer function; an RGB profile contributes its primaries only, because Photoshop's
  32-bit documents are linear whatever curves the profile has. Values outside 0..1 and NaN are
  clipped and counted (`samples_clipped`). Both depths report `bit_depth_reduced_to_8`.
- Lab: L* is the full range over 0..100; a* and b* are `v - 128` (8-bit) or `v / 256 - 128` (16-bit).
  The white point is the ICC D50 (0.9642, 1, 0.8249) and the matrix is sRGB's, Bradford-adapted from
  D65 to D50. No black point compensation.
- ICC (resource 1039) through skcms with no black point compensation (perceptual table first, then
  relative colorimetric). A profile that does not parse, is above 16 MiB or belongs to another colour
  space is not used: `icc_profile: unusable`, and the defaults above apply. Bitmap, duotone, Lab and
  32-bit gray documents have no use for it (`not_applicable`).
- Alpha: when the header has more channels than the mode, the first extra channel is the alpha. If
  the document marks it as the composite's transparency (negative layer count, or an `Mtrn`,
  `Mt16` or `Mt32` block) the colours were stored blended onto white; that white matte is removed
  and the pixels are counted (`white_matte_removed_pixels`). A first extra channel declared a spot colour
  (resource 1077/1007) is not alpha. Other extra channels are dropped and counted
  (`channels_dropped`, `spot_channels_dropped`).
- An indexed document's transparency index gives way to an alpha channel or `ignore`, and is then reported
  (`transparency_index_ignored`).
- Dropped and counted: IPTC, Exif and XMP resources (`metadata_blocks_dropped`) and vector paths
  (`paths_dropped`). Non-square pixels are not resampled (`pixel_aspect_ratio_ignored`).
- Option `alpha`: `first` (default, above); `transparency` (only the composite's own transparency,
  so a saved selection does not cut the picture); `ignore` (opaque, stored colours).
- Saved without a composite: resource 1057 says there is no merged image, the document has layers and
  the image is one flat colour, or the image data is missing. Rejected as `no_composite`, because
  converting it would give a blank picture. When the flag is off but the image has content it is
  read and `composite_declared: false` is reported.
- Image resources are followed strictly (a damaged section is `invalid_resources`). The layer section
  is skipped by its length and scanned only for the layer count and the transparency marks; if that
  scan cannot follow it, `layers_not_carried` is `unknown` and the pixels are still read.
- The six reserved header bytes are ignored (old writers fill them with spaces). Bytes after the
  composite are counted in `trailing_bytes_ignored`.

## Limits

1 to 56 channels; 30,000 pixels a side (PSD) or 300,000 (PSB); pixels at most the converter's model
budget / 4 (8M pixels for the image family); source bytes. All are checked before the image is
allocated, and the PackBits row table must account for every row first, which bounds the result
to 256 bytes per source byte (2048 for 1-bit documents). The result is the only image-sized allocation: rows are read as views
or expanded one at a time.

## Rejected

`unsupported_mode` (Multichannel and undefined modes), `unsupported_depth` (a depth the mode does not
have, including 32-bit CMYK, Lab and duotone), `unsupported_compression` (ZIP composites, codes 2 and 3:
in the specification, but no file or writer seen uses them), `unsupported_version`, `no_composite`,
`invalid_header`, `invalid_palette`, `invalid_resources`, `corrupt_data`, `truncated`, `wrong_magic`,
`dimension_limit`, `pixel_limit`, `source_limit`.

## Third-party code

skcms (BSD-3-Clause), recipe `skcms-f0bbebb-v1`, portable scalar build. The image codec capsule compiles
its own copy into the same server, so this private copy renames every external symbol
(`src/skcms_names.hpp`) and the two cannot collide.

## Evidence

`tests/psd_tests.cpp` (CTest, no arguments): exact values for every mode and depth, raw and RLE, PSD and
PSB, from a separate writer; synthetic ICC profiles; alpha, matte and spot rules; every rejection;
limits at their boundaries; truncation and 72,000 seeded mutations over 48 variants; the registry route
of each sample. Clean under AddressSanitizer and UBSan, and so is the corpus.

`tests/oracle_compare.py <test executable> <directory>` compares with Pillow 13.0 and psd-tools 1.28
(not part of CTest). Corpus: 903 files from psd-tools, ag-psd, Pillow, webtoon/psd, psd.js, psd.rb,
oov/psd, psd_sdk and ImageMagick (none committed).

- 833 decoded, 70 rejected: 49 saved without a composite, the rest damaged, hostile or deliberately
  invalid test files and two unsupported modes.
- Without a profile, exact against Pillow: 370 of 375 RGB, 14 of 14 gray and 14 of 16 CMYK files. In the
  other files Pillow reads the RLE row table without counting the extra channels; psd-tools agrees here.
- With an RGB profile: all 278 within 1 of LittleCMS. 8-bit gray: within 1, up to 3 where a matte was removed.
- psd-tools: 8-bit RGB 679 of 679 within 1 after matte removal; alpha 240 of 241 exact, one within 1; bitmap,
  indexed, duotone, gray and CMYK without a profile exact; 8-bit Lab within 1 (LittleCMS); 32-bit within 2.
- 16-bit RGB: within 1 against psd-tools, except 6 at low alpha in one file. 16-bit gray with a dot-gain profile: up to 3,
  and 7 at low alpha. psd-tools narrows to 8 bits before the matte and the profile, which magnifies its rounding.
- 16-bit Lab: the 4x4 mode sample gives the same red and blue as its 8-bit RGB sibling; the comparison is
  up to 10 off because psd-tools narrows the samples to 8 bits before LittleCMS.
- CMYK with a profile: mean difference from LittleCMS below 2, up to 20 at the edge of the sRGB gamut
  (skcms interpolates the table multilinearly). Transparent CMYK files are not comparable with
  psd-tools, which keeps the white matte; the result was checked against a file's own layer pixels.
- 80 files written by ImageMagick (8 and 16-bit RGB, RGBA, gray, CMYK, palette; PSD and PSB): colour
  within 1 and alpha within 1. Its gray+alpha files match the source image, not ImageMagick's own reader.
  Its RLE palette files are rejected (`corrupt_data`): it writes 16-bit rows under an 8-bit header.

What the corpus changed: the reserved header bytes are no longer required to be zero.

## Known gaps

1. Documents saved without a composite are rejected; their layers are not rendered.
2. Multichannel documents, and spot channels in any document, are not rendered.
3. ZIP composites are rejected.
4. Duotone inks are not applied.
5. CMYK colours near the gamut edge differ from LittleCMS and Photoshop; no black point compensation.
6. Vector, text, metadata (XMP, Exif), guides and layers are not carried.

