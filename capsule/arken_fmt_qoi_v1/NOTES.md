# arken_fmt_qoi_v1

Quite OK Image: format id and extension `qoi`, media type `image/qoi`, model kind `image`. Written from
the specification (https://qoiformat.org/qoi-specification.pdf). No third-party code. Lossless.

## Read

- 14-byte header, channels 3 or 4, colorspace 0 (sRGB) or 1 (linear), every chunk type: INDEX,
  DIFF, LUMA, RUN, RGB, RGBA. The 8-byte end marker is required and must end the file.
- Linear files are read as stored, not converted to sRGB; `source_colorspace` and
  `linear_values_not_converted` report it. The specification calls the field informative, and in
  practice it is unreliable: Pillow marks every file linear unless told otherwise.
- As in the reference decoder, the colour table starts as transparent black, and a run before any
  other chunk enters opaque black in it.
- As in the reference decoder, a 3-channel file is opaque even if its chunks carry alpha; such pixels
  are counted in `alpha_ignored_pixels`.
- Report: `width`, `height`, `source_channels`, `source_colorspace`, and the entries above when they apply.

## Write

3 channels when every pixel is opaque, 4 otherwise; colorspace 0. The chunk choices are the
reference encoder's, so the file is byte-identical to its output for the same pixels and channels.
Colour under fully transparent pixels is kept. Report: `output_channels`, and `sprite_offset_dropped`
when the model has an offset. There are no options.

## Limits and rejections

Source and output 256 MiB, 128 Mi pixels, 262144 a side; the registry narrows bytes and pixels
(`maximumModelBytes / 4`). All are checked before the pixel allocation, as is the size the chunks need
at least: one byte describes at most 62 pixels, so the pixels take at most 248 times the file size.

`wrong_magic`, `truncated` (also a missing end marker), `invalid_dimensions` (zero), `invalid_channels`,
`invalid_colorspace`, `dimension_limit`, `pixel_limit`, `run_overflow` (a run continues past the last pixel),
`invalid_end_marker` (also surplus chunks), `trailing_data`, `source_limit`, `output_limit`, `invalid_image`,
`allocation_failed`.

Stricter than the reference decoder, which ignores the end marker's value, trailing data and overlong
runs, and repeats the last pixel when chunks are missing.

## Evidence

`tests/qoi_tests.cpp` (78,413 checks, also run under AddressSanitizer and UBSan): hand-computed values
for every chunk and its extremes, 48 seeded pictures against digests of the reference encoder's output
(`tests/reference_golden.hpp`), every rejection, limits at their boundary, every truncation of
five files and of the samples, 60,000 seeded mutations, registry routes.

`tests/oracle/reference.cpp` (manual; needs `qoi.h` of phoboslab/qoi) runs both codecs in one process:

- 20,000 seeded pictures: identical files, and each codec reads the other's. 400,000 mutated streams:
  180,301 accepted here, all with the reference decoder's pixels.
- 53 `.qoi` files from 12 public repositories (sokol-samples, image-rs/image, Pillow, SDL_image, zigimg,
  ImageSharp and six QOI ports in Rust, Go, Nim, Java, JavaScript and Python). 44 read (18 distinct), all with
  the reference's pixels. 33 re-encode to the original bytes; of the other 11, nine are opaque but declare 4
  channels and two are marked linear, and all equal the reference's output for the same pixels. 9 rejected:
  8 Git LFS pointers, and Pillow's `op_index.qoi`, 15 bytes with no end marker (the reference rejects it too;
  Pillow reads it).

`tests/oracle/pillow.py` (manual), Pillow 13.0 and FFmpeg 6.1:

- the 44 files: same pixels in both.
- 383 pictures (89 with transparency) from public repositories, chosen at random (Pillow, image-rs, zigimg,
  SDL_image, Bevy, raylib): QOI written by Pillow and by FFmpeg reads exactly here, and the capsule's files
  read exactly in both. Where the channel count is the same (301) the bytes are too, apart from Pillow's
  colorspace byte.

The corpus required no change to the codec. The assembled server and its `ConvertFormats` tests were not
built for this capsule; `docs/FORMATS.md` needs regenerating when it is merged.

## Known gaps

1. Linear files are not converted to sRGB, and writing always marks sRGB, so `qoi` to `qoi` of a linear
   file keeps the samples but changes the mark.
2. An opaque 4-channel file is written back with 3 channels; there is no option to keep 4.
3. Files without the end marker, which a few readers tolerate, are rejected.
