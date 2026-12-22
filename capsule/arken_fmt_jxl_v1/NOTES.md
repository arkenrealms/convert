# arken_fmt_jxl_v1

JPEG XL (ISO/IEC 18181, `.jxl`), media type `image/jxl`, family `image`, model kind `image`
(straight-alpha sRGB RGBA8). Built on the pinned reference library libjxl 0.11.2.

## Read

- Bare codestreams and the ISO BMFF container: one `jxlc` box, or `jxlp` parts, which are sorted
  by their index (files with parts out of order exist and decode). The capsule parses the
  container itself and hands libjxl one contiguous codestream.
- Lossy (VarDCT) and lossless (Modular), gray / RGB / CMYK, integer samples up to 32 bits and
  floating point, straight and associated alpha, layers with every blend mode, patches, splines,
  noise, upsampling, progressive files, JPEG transcodes.
- Colour: samples are decoded as floats in the image's own space and converted to sRGB by
  libjxl's colour management (`JxlGetDefaultCms`, skcms) whenever that space is not already sRGB:
  enumerated spaces, RGB and gray ICC profiles, CMYK ICC profiles with the K channel. The
  conversion is done here, per row, because libjxl's own output-profile request does nothing for
  images that are not XYB coded. Values outside 0..1 are clipped. Rounding is plain (no dithering).
- Associated alpha is divided out in the image's own space before colour conversion. Colour under
  zero alpha is kept as stored.
- The stored orientation is applied. Spot colours are rendered.
- Animations: the first frame; every frame is walked and counted (`Image::frameCount`), later
  frames are not decoded, so damage inside their pixel data is not detected.
- HDR (PQ, HLG): refused with `hdr_unsupported` by default. With `tone_map=true` libjxl's defined
  mapping to a 255 cd/m2 display is used (BT.2408 curve for PQ, BT.2100 OOTF for HLG) and
  reported as `tone_mapped`. The HLG OOTF is applied by the capsule's colour conversion, once, to the stored signal, because
  libjxl skips it for XYB-coded HLG that is delivered as HLG; lossy and lossless files therefore agree. HDR described only by an ICC profile is always refused.

Report: `width`, `height`, `source_frames`, `source_bits_per_channel`, `source_colour`
(`srgb`, `enumerated`, `icc`, `cmyk`), `container`, and when they apply `frames_dropped`,
`source_float_samples`, `rounded_to_8_bits`, `clamped_samples` (floating-point sources),
`orientation_applied`, `tone_mapped`, `spot_channels_rendered`, `extra_channels_dropped`,
`metadata_boxes_dropped` (Exif, XMP, JUMBF, gain maps, unknown boxes), `preview_dropped`,
`jpeg_reconstruction_dropped`, `trailing_bytes_ignored`.

## Write

One still, 8-bit sRGB, as a bare codestream. An opaque image is stored without an alpha channel.
Options:

- `distance`: `0` (default, lossless: exact RGBA, including colour under zero alpha) or `0.1` to `15`,
  at most four decimals. The option is text, so pass it as a string or a JSON number.
- `quality`: 1 to 100, libjxl's mapping to a distance (100 lossless, 90 is distance 1, 1 is about 24).
  Exclusive with `distance`.
- `effort`: 1 to 9, default 7.

`lossy_output` is `true` when the distance is above 0. Alpha is exact in every mode; to keep that
promise the encoder's automatic half-resolution mode at large distances is off for images with alpha.

## Rejected (typed)

`wrong_magic`, `truncated`, `invalid_container` (no or wrong file type box, two codestreams, duplicate parts,
impossible box sizes), `corrupt`, `hdr_unsupported`, `unsupported_color_space` (a colour space the file
leaves undefined, or a CMYK profile without a K channel), `color_transform_failed` (an ICC profile skcms cannot
use), and the limits. A container cut anywhere, including in a metadata box after the image, is `truncated`.

## Limits

64 M pixels (and the registry's model budget), 65535 per side, checked from the basic info before
any pixel memory is requested; 100 000 frames; source and output bytes from the registry. libjxl's
image memory comes from a budgeted allocator: 3 GiB live (`memory_limit`) and, over one decode,
4 GiB + 4096 bytes per pixel, at most 64 GiB, requested in total (`work_limit`). The second one bounds the
time a small file with many hidden full-size frames can take. Ordinary allocations inside libjxl
(entropy-coding tables and the like) are not counted by the budget.

Speed on one core of the qualification host, 11-megapixel photograph: decode about 3 s; encode
0.5 s (effort 1), 6 s (effort 4), 20 s (effort 7), lossy distance 1 effort 7 18 s, 0.5 GB peak.

## Third-party code

| recipe | licence | how |
| --- | --- | --- |
| `libjxl-0.11.2-v1` | BSD-3-Clause, plus the PATENTS grant | tracked source, commit `332feb17d17311c748445f7ee75c4fb55cc38530` (tag v0.11.2) |
| `highway-1.2.0-v1` | Apache-2.0 or BSD-3-Clause | GitHub release archive |
| `brotli-1.1.0-v1` | MIT | shared recipe |
| `skcms-f0bbebb-v1` | BSD-3-Clause | shared recipe |

- libjxl publishes no source archive as a release asset, so `third_party/libjxl` holds exactly the
  files upstream's `jxl_lists.cmake` names for the encoder, the decoder and the colour management,
  unchanged. `third_party/libjxl/arken/` is ours: the headers upstream generates with CMake
  (`version.h`, two empty export headers), an `skcms.h` that maps libjxl's colour management onto the
  repository's skcms under private symbol names (`arken_image_codecs_v1` compiles its own copy), and
  a function that returns libjxl's sRGB profile.
- No tools, tests, threads, JNI, plugins, JPEG reconstruction or metadata-box decompression are built.
- `HWY_COMPILE_ONLY_EMU128`: highway's portable 128-bit target with no CPU detection, and no
  `-ffp-contract`, so output does not depend on the CPU. It costs speed.
- libjxl is compiled with exceptions, unlike upstream, so running out of memory unwinds into a typed failure.
- Two exact-file replacements under `patches/generated/libjxl-0.11.2/` give `false` defaults to members that
  upstream copies before setting (undefined behaviour reported by UBSan, no change of output):
  `EntropyEncodingData::use_prefix_code` (`enc_ans.h`) and four flags of `OutputEncodingInfo` (`dec_xyb.h`).

## Results

Tests: `Fmt.jxl.jxl_tests`, 5568 checks: round trips at every effort, cjxl 0.7.0 fixtures, all
orientations, containers, every limit at its boundary, truncation at up to 400 points of each file, 250
seeded mutations of each file, the registry route.

- libjxl/conformance, all 40 cases decode. 37 compared with the reference float images of the
  conformance bucket (converted to 8-bit sRGB through their reference profile by numpy or LittleCMS): 30 differ by
  at most 1 of 255, the other 7 by at most 4 (rms at most 0.5). `cmyk_layers` equals its `ref.png` exactly,
  `spot` has rms 0.42 (maximum 15 at a few out-of-gamut pixels, LittleCMS against skcms), and
  `mul_no_extra_channels` is within 1 of its `ref.png`. `blendmodes/ref.png` disagrees with the reference
  float image; we match the latter exactly.
- Real files: 212 (libjxl/jxl-rs test files 154, web-platform-tests 52, libjxl/testdata 6): 181 decode, 31 are
  refused (11 HDR without `tone_map`, 11 truncated, 7 corrupt, 2 invalid container). Every refusal except HDR is also refused
  by Pillow's libjxl. All decoded files agree with independent decoders (Pillow/pillow-jxl 1.3.8, imagecodecs with libjxl
  0.13, djxl 0.7): within 1 where the space is sRGB or linear, within ICC rounding elsewhere.
- Tone mapping: neutral pixels of the web-platform-tests PQ and HLG charts (655 744 each) are within 1 of
  the BT.2408 and BT.2100 equations evaluated independently in numpy.
- Encoder: 72 files (18 images, 4 option sets) read back by FFmpeg and djxl 0.7: lossless exact,
  alpha exact in every lossy file.
- 11 400 random edits of the 190 corpus files under 200 kB: no crash; the slowest took 6.7 s.
- AddressSanitizer and UBSan: the tests and the corpus (plus 7 random edits of each file) found only the two uninitialised-flag copies replaced above;
  with the replacements both are clean (tests, and the jxl-rs and web-platform-tests files with 5 random edits of each).

- Independent review: about 40 cjxl 0.7 files and 8 files from pillow-jpegxl-plugin and jxl-oxide against imagecodecs, djxl and
  numpy colour equations; 25 encoder outputs read back by libjxl, djxl and FFmpeg; 6 700 mutations, 258 of them under ASan and UBSan.
  A 36 kB file with 30 full-size layers of 4 megapixels takes 12 s; the work limit stops such files after minutes at worst.

## Known gaps

1. Animations keep only the first frame, and Exif, XMP, ICC and JPEG reconstruction data are not carried.
2. Everything is reduced to 8-bit sRGB; wide-gamut colour is clipped, not gamut-mapped.
3. HDR needs `tone_map=true`; HDR described only by an ICC profile is refused.
4. The portable SIMD target decodes at about 3 to 4 megapixels per second; a 64-megapixel effort-7 encode takes minutes.
5. Later animation frames are counted and measured but not validated.
