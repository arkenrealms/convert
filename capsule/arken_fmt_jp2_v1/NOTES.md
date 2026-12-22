# arken_fmt_jp2_v1

JPEG 2000 (ISO/IEC 15444-1, with HTJ2K block decoding from Part 15 and single-image JPX files
from Part 2), family `image`, model kind `image` (straight RGBA8).

| id | extensions | media type | read | write |
| --- | --- | --- | --- | --- |
| `jp2` | jp2 | image/jp2 | yes | yes |
| `j2k` | j2k, j2c, jpc | image/x-jp2-codestream | yes | yes |
| `jpx` | jpx, jpf | image/jpx | yes | no |

Every id reads every member of the family (files are often misnamed); the report's `container`
says what the file was.

## How it works

The container boxes and the codestream's main and tile-part headers are parsed here
(`container.cpp`, `codestream.cpp`), so every limit is checked and truncation or missing tiles
are found before OpenJPEG runs. OpenJPEG only ever sees a bare codestream of known length
through bounded memory callbacks, in strict mode; palettes, channel definitions, colour and the
JP2 file on output are this capsule's own code.

## Read profile

- Channels: gray, RGB and sYCC, each with optional opacity; at most four components and four
  channels. Without a channel definition one channel beyond the colours is taken as opacity
  (`alpha=assumed`).
- Depth: 1 to 16 bits per component, mixed depths included, signed samples offset by half the
  range. Each sample is scaled as `round(v * 255 / (2^p - 1))`, once. The highest depth of the
  channels used goes into `Image::sourceBitsPerChannel`.
- Subsampling: any factors. The output has the size of the finest component; coarser ones are
  replicated from the sample at or before the pixel on the reference grid, origin offsets
  included (4:4:4, 4:2:2, 4:2:0, 4:4:0, 4:1:1 and irregular conformance cases).
- Colour: enumerated sRGB (16), grayscale (17), sYCC (18: full range, BT.601 coefficients
  1.402, 0.344136, 0.714136, 1.772); ICC profiles with RGB or gray data, matrix or table based,
  through skcms (relative colorimetric, no black point compensation; 16-bit input above 8 bits).
  A profile that is sRGB leaves the samples untouched. The first usable `colr` box wins, others
  are counted. Without one, and for bare codestreams, the component count decides, and coarser
  second and third components (by up to 4, alike) mean sYCC (`colour=assumed_*`).
- Palettes (`pclr`/`cmap`), including reordered columns and direct channels. Two repairs for
  known broken writers, both reported: a palette nobody maps over a single component, and a
  column whose entries exceed its declared depth, which is read at its stored width. Indices
  beyond the palette use the last entry and are counted.
- Channel definitions (`cdef`): any order; premultiplied opacity is removed from the encoded
  colour as `min(255, round(c * 255 / a))` at full precision (after the sYCC matrix, before an
  ICC profile), 0 where opacity is 0; channels of unspecified meaning are dropped and counted.
- Codestream: every progression order, tiles, tile-parts, layers, both wavelets, all code-block
  styles, POC, PPM/PPT, HTJ2K. Tolerated and reported: a missing EOC marker when every tile-part
  is complete by its own length and the tile-part counts or the length of the `jp2c`
  box are stated (otherwise a cut between tile-parts looks like the whole file), bytes after EOC, a tile-part count written one too low, tiles
  left out because they cover no sample, an `ihdr` that disagrees with the codestream.
- JPX: one codestream, at most one compositing layer, colour in `jp2h` or in `jplh`/`cgrp`.
- Option `ignore_icc_profile` (boolean, default false): samples are read as sRGB or gray. It is
  the way to read a file whose profile is broken.

Report-only losses: metadata boxes (XML, UUID including EXIF/XMP/GeoJP2, resolution, ...),
further codestreams of a JP2 file, precision above 8 bits.

## Typed rejections

CMYK/CMY/YCCK (`unsupported_cmyk`), CIELab (`unsupported_lab`), any other enumerated space such
as e-sRGB, e-sYCC, ROMM RGB or bi-level (`unsupported_colour_space`), more than four components
(`component_limit`), more than 16 bits (`unsupported_bit_depth`), opacity per colour or several
opacity channels (`unsupported_channels`), a colour space that does not fit the channels
(`colour_channel_mismatch`), malformed or degenerate ICC profiles (`invalid_icc_profile`), ICC
kinds skcms cannot evaluate (`unsupported_icc_profile`), JPX with several codestreams, layers,
composition or fragments, inconsistent boxes or headers, missing tiles, truncation, damaged data
(`codec_failure`). JPEG 2000 has no checksums, so damage inside entropy-coded data that still
decodes is undetectable; libraries' remarks are counted as `codec_warnings`.

## Limits (checked from the headers, before decoding)

64 MiB source and output, 16384 pixels per side, 16 Mi pixels (or the registry's model limit),
4 MiB ICC profile, 1 Mi precincts plus code-blocks per tile, 16 Mi packets per image, 128 Mi positions visited by the packet
progressions (every POC entry starts over), 16384 tiles (the codec keeps about 12 KiB for each).
The last four stop headers that ask for gigabytes of bookkeeping or minutes of work with a few bytes.

## Write profile

One tile, one layer, up to six resolutions, 64x64 code-blocks, 8 bits. Lossless by default
(reversible 5/3 and colour transform). `quality` (20..100, target PSNR in dB) or `rate` (2..1000,
target compression ratio), never both, select the irreversible 9/7 path, opacity included.
Gray images use one colour component and opaque ones no opacity component. JP2 output carries
`ihdr`, `colr` (sRGB or grayscale) and, with opacity, `cdef`. Output is deterministic; the
comment marker is fixed.

## Third-party code

- OpenJPEG 2.5.4 (BSD-2-Clause), recipe `openjpeg-2.5.4-v1`: the library sources of
  `src/lib/openjp2` at commit 6c4a29b00211eb0430fa0e5e890f1ce5c80f409f, unmodified, vendored as
  a tracked source because the release publishes only prebuilt binaries and the generated tag
  archive is served from a host this environment cannot reach. `config/` holds the two headers
  that CMake would generate. No applications, JPIP, bundled libraries, threads (`MUTEX_stub`) or
  SIMD (the compiler's SSE/AVX macros are undefined). The library asks for the environment
  variable `OPJ_NUM_THREADS`; without thread support the answer is discarded.
- skcms (BSD-3-Clause), recipe `skcms-f0bbebb-v1`, compiled privately in `colour.cpp` with its
  symbols renamed (`skcms_names.hpp`) so that it cannot clash with the image codecs' copy.

## Proof

`ctest` runs 75,496 checks: exact expected values for every variant above computed in the test,
every rejection, limits at and one past the boundary, every prefix of six files, 9,000 seeded
mutations, determinism, and each registry route and option.

`tests/oracle/compare.py` (FFmpeg 6.1 native decoder, Pillow 13.0 over OpenJPEG, LittleCMS;
not part of ctest) over uclouvain/openjpeg-data (235 files):

- ISO/IEC 15444-4 references and OpenJPEG's reference decodings: every lossless conformance
  file identical; the JP2 colour files `file1`..`file9` within 1; 9/7 files within 2 at 8 bits.
  `p0_06`, `p1_04` and `p1_05` are up to 23, inside the tolerances the standard sets for them
  (`p1_04` is within 1 of FFmpeg); the reference for `p0_08` is a reduced resolution, and
  FFmpeg is identical there. `p0_13` has 257 components and is rejected.
- 142 files decode. FFmpeg can be compared on 118: 80 identical, 27 within 2. The remaining 11
  are explained: FFmpeg ignores `cdef` over a palette (`issue412`), mishandles 4-bit palette
  indices (`mem-b2b86b74`), widens 5-bit samples by shifting (`issue458`, `issue979`), stores
  `p0_05`/`p1_03` as YUV planes (the ISO reference agrees with this capsule within 1), decodes
  `p0_10` differently from the ISO reference (identical here), and its HTJ2K decoder deviates
  on files that are identical to their lossless originals here; `zoo1` is 3 after the matrix.
- Pillow: 78 identical, 15 within 2; the others are its missing chroma upsampling, `cdef`
  handling for sYCC and depth scaling.
- 93 files are rejected, nearly all deliberately broken; none crashes or hangs.
- 336 encoded images (seven sizes, gray/RGB with and without opacity, both containers, lossless,
  quality, rate) read back identically by FFmpeg and Pillow when lossless and within 2 otherwise.
- AddressSanitizer and UndefinedBehaviorSanitizer: the test suite, the whole corpus and a
  mutation run over the corpus' small files (15,367 decodes, at most 0.54 s each) are clean.

## Known gaps

1. Output is 8 bits per channel: the image model holds no more.
2. CMYK, CIELab, e-sYCC and other Part 2 colour spaces are rejected.
3. JPX files with several codestreams or composition, and JPX output.
4. EXIF orientation and other metadata are dropped (counted).
5. A corrupt ICC profile rejects the file unless `ignore_icc_profile` is given.
6. No partial decoding of truncated files.
7. HTJ2K output (OpenJPEG only decodes it).
8. A tile whose declared length was rewritten to end exactly between two packets decodes
   without its missing packets: OpenJPEG reads absent packets as empty and says nothing. Files
   that were merely cut are always found by the declared lengths.
