# arken_fmt_icns_v1

Apple icon images (`.icns`), media type `image/icns`, model kind `image`.

## Read

One rendition per conversion. Every picture element of the family is a rendition; `Image::frameCount`
is their number. Preference order: largest pixel area, then PNG, JPEG 2000, ARGB, 24-bit, 8-bit, 4-bit,
1-bit, then file order. A PNG is ranked by its own IHDR size, everything else by the size its type means.

- Option `rendition` (`integer:0..1023`) selects an entry of that order. Without it the first entry that
  is not JPEG 2000 is used.
- PNG in `icp4`-`icp6`, `ic07`-`ic14`, `ic04`, `ic05`, `icsb`, `icsB`, `sb24`, `SB24`, decoded by
  `arken_image_codecs_v1` with its colour rules (iCCP, gAMA/cHRM and sRGB applied, 16-bit rounded to 8).
  Recent Apple tools add a `cICP` chunk that the image capsule rejects: full-range RGB with the sRGB curve
  and sRGB (1/13/0/1) or Display P3 (12/13/0/1) primaries is translated here (`png_cicp_applied`).
- ARGB run-length data in the same types (`ic04`, `ic05`, `icsb` in practice).
- 24-bit run-length `is32`, `il32`, `ih32`, `it32`, and `icp4`/`icp5` with a raw payload. The four zero
  bytes in front are expected for `it32` and optional everywhere. Uncompressed interleaved RGB of exactly
  the raw length is read too, but only when the data is not a run-length stream that uses every byte: a valid run-length
  stream can have that very length (it does in dosbox-staging's old icon; Pillow misreads that one).
  A run-length stream padded to exactly the raw length cannot be told apart and is read as raw.
- `ics8 icl8 ich8 icm8`, `ics4 icl4 ich4 icm4` with the Macintosh system palettes; `ICON`, `ICN#`, `ics#`,
  `ich#`, `icm#` (set bit = black, second bitmap = mask).
- Alpha: 24-bit elements use the 8-bit mask of their size, else the 1-bit mask; indexed elements the 1-bit
  mask, else the 8-bit one; without either the icon is opaque. A mask that is present but short is a failure.
  For repeated mask elements the first counts.

The Report lists every element (`element`: type, coding, size) and counts renditions, dropped renditions,
JPEG 2000 renditions (all, and those passed over), skipped metadata (`TOC `, `icnV`, `info`, `name`), nested
icon families (`slct`, `sbtp`, dark `0xfdd92fa8`), unknown types, PNG/type size mismatches, unused bytes in
the selected element and bytes after the declared end of the family.

## Write

One PNG element, exact RGBA, deterministic: 16 `icp4`, 32 `ic11`, 64 `ic12`, 128 `ic07`, 256 `ic08`,
512 `ic09`, 1024 `ic10`. No TOC. Any other size is `unsupported_size`, naming the allowed ones; no resizing.

## Rejections

`truncated` (family longer than the file), `wrong_magic`, `invalid_header`, `invalid_element` (bad length,
short or overshooting run-length data, short bitmap or mask), `element_limit`, `no_rendition` (only masks,
metadata, nested families or unknown types), `rendition_out_of_range`, `unsupported_variant` (JPEG 2000 only,
or a JPEG 2000 rendition selected), `unsupported_payload`, `invalid_png`, `unsupported_png` (animated,
other cICP, colour profiles the image capsule does not take), `dimension_limit`, `model_limit`,
`source_limit`, `output_limit`, `unsupported_size`, `invalid_image`. A damaged preferred rendition is a
failure; the converter does not fall back to a smaller one on its own.

## Limits

64 MiB source and output (PNG output 40 MiB), 1024 elements, PNG elements up to 8192 pixels a side and
8 Mi pixels, model bytes as configured. All sizes are checked before allocation; no recursion.

## Known gaps

1. JPEG 2000 renditions are not decoded (common in icons made on Mac OS X 10.5-10.7).
2. One element is written, not a full multi-size family.
3. Nested selected/template/dark families are reported, not selectable.
4. 32-bit uncompressed colour in the legacy types is rejected.

## Third-party code

None of its own; the PNG codec is the image capsule's pinned stb/skcms. The tests manifest selects the
smaller components of the image capsule's dependencies, whose full variants need a recipe this repository
does not have.

## Evidence

- `tests/icns_tests.cpp`: 8.6 thousand checks: every type, both run-length forms, palettes, masks, selection,
  structure at every prefix, limits at their boundaries, cICP, 20,000 seeded mutations, registry route of every
  sample. Also run under AddressSanitizer and UBSan.
- `tests/oracle.py` (Pillow 13, numpy, LittleCMS), also with the sanitizer build. Pillow reads all seven sizes the capsule
  writes and the capsule all 24 renditions of three Pillow files, exact pixels. Corpus: 224 `.icns` files from 25
  public repositories (macvim, textmate, Quicksilver, adium, cyberduck, audacity, Platypus, rust-icns,
  icnsutil, tauri, processing, kodi, emacs, obs-studio, ...). 219 decode; 5 are rejected: 4 hold JPEG 2000
  only, 1 is Pillow's deliberately damaged fuzz file. Of all their renditions 312 PNG, 454 24-bit, 59 ARGB, 47
  1-bit and 6 indexed are exact, 135 colour-managed PNG are within 2 levels of LittleCMS, 32 are JPEG 2000.
- rust-icns: its published PNGs of `icm4`, `icm8`, `icm#`, `ICON`, `icsb`, `is32`, `il32`, `it32` and the
  PNG types equal this decoder's pixels; its two palette tables equal ours.
- 1,500 mutated corpus files under the sanitizers: typed failure or valid image.
- The corpus led to: `cICP` support (kodi) and run-length before raw RGB (dosbox-staging).
