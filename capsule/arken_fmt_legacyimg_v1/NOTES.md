# arken_fmt_legacyimg_v1

Six legacy raster formats over model kind `image` (straight-alpha RGBA8, top-left). No
third-party code. Every format reads and writes.

| id | extensions | media type |
| --- | --- | --- |
| `xbm` | xbm | image/x-xbitmap |
| `xpm` | xpm | image/x-xpixmap |
| `sgi` | sgi, rgb, rgba, bw | image/sgi |
| `ras` | ras, sun | image/x-sun-raster |
| `wbmp` | wbmp | image/vnd.wap.wbmp |
| `farbfeld` | ff | image/x-farbfeld |

## Profile

**XBM.** Read: `#define ..._width/_height` (or bare names; names that are not C identifiers
too), an array of `char`-like (X11) or `short`-like (X10, 16-bit rows) elements in hexadecimal,
decimal, octal or `'\xNN'`; comments, other preprocessor lines, qualifiers and attributes are
skipped. Set bits are opaque black, clear bits opaque white, as X11, FFmpeg and ImageMagick
draw them (Pillow inverts this). Write: X11 form. Hotspots, extra elements, other defines and
trailing bytes are reported. Rejected: 32-bit elements, an unterminated or short
array, two different widths or heights before the array.

**XPM.** Read: XPM3 (raw text between quotes as libXpm reads it, commas optional) and XPM2; 1 to
1024 characters per pixel; `#` with 3, 6, 9 or 12 digits (3 digits replicate: `#f80` is
`#ff8800`), `rgb:r/g/b`, 676 X11 names (case and spaces ignored; X11 values, so `gray` is
`#bebebe` and `green` `#00ff00`), `None`. Visuals are tried in the order c, g, g4, m. Values that
need more than 8 bits are rounded and set `sourceBitsPerChannel` to 16. Hotspots, symbolic
names, extensions, repeated keys (the last wins) and extra data are reported. Rejected: XPM1,
unknown colours, `%` HSV colours, short rows, pixels outside the palette. Write: exact palette,
92 pixel characters, one to three per pixel, at most **65536** colours including `None`
(`color_limit`); partial transparency is `alpha_unrepresentable`; colour hidden under full
transparency is dropped, counted and marks the output lossy.

**SGI.** Read: verbatim and RLE, 1 or 2 bytes per sample, dimension 1 to 3, 1 to 4 channels
(2 = gray and alpha). Row offsets and lengths are checked against the file; shared rows are
admitted. `pixmin`/`pixmax` are informative and not applied. Rejected: colormap 1, 2 and 3, more
than four channels, rows that are short, overlong or cut. Write: 8-bit, RLE (`sgi_rle=false`
for verbatim); 1 channel for opaque gray, 3 for opaque colour, 4 with transparency.

**Sun raster.** Read: types 0 to 3 at depths 1, 8, 24 and 32, and 4 with a colour map; RGB colour
maps; rows padded to 16 bits. 1-bit without a map: set is black. Types other than 3 store blue
first. The first byte of a 32-bit pixel is officially padding, but ImageMagick and others store
alpha there: `ras_alpha=auto` (default) uses it unless every one is zero, `ignore` and `use`
force the choice, and the report says what happened. A map on a true-colour image is ignored and
counted. Rejected: types 4, 5 and 0xffff, raw maps on indexed images, indices outside the map.
Write: type 1, 24-bit when opaque, else 32-bit with alpha in the pad byte. A completely
transparent image is marked lossy because its pad bytes are all zero.

**WBMP.** Read: type 0; multi-byte integers up to 32 bits; the bit-field extension header (type
00) is skipped and counted. Other types and extension headers are rejected. There is no magic
number, so the sniffer needs the data to fill the file exactly. Write: type 0.

**farbfeld.** Read: 16-bit RGBA rounded to nearest, `sourceBitsPerChannel` 16. Write: `v * 257`.

XBM and WBMP output needs only opaque black and white pixels (`not_bilevel`);
`bilevel=threshold` composites on white and splits Rec. 601 luminance at half, counts the
changed pixels and marks the output lossy.

## Limits

8192 pixels per side and 8 Mi pixels (the converter's image profile), lowered by
`Limits::maximumModelBytes / 4`; XPM colour lines read are bounded by `Limits::maximumItems`; source and output bytes from `Limits`. Dimensions are checked,
and the source is known to be long enough (or, for RLE, plausibly long enough), before the
canvas is allocated. Bytes after the image are ignored and counted (`trailing_bytes_ignored`).

## Evidence

`tests/legacyimg_tests.cpp`: exact values per variant, every rejection, round trips, limits at
their boundary, every truncation prefix, 12,000 seeded mutations and 500 noise files for each of
14 sources, and every sample through the registry to every format. Clean under GCC 13
AddressSanitizer and UndefinedBehaviorSanitizer.

`tests/oracle.py EXECUTABLE WORK_DIR [CORPUS_DIR]` (development tool: Pillow, numpy, FFmpeg 6.1,
ImageMagick 6). Generated images, both directions, 8 sizes and 6 kinds: 753 exact comparisons, 0
differences.

Corpus: 341 files from Pillow, image-rs/image, image-rs/image-extras, TwelveMonkeys, libgd,
php-src, ImageMagick, CPython 3.12, fvwm, icewm, wxWidgets, Window Maker, Emacs and Vim (shallow
clones, not committed). "Verified" is equal to every independent reader that accepts the file.

| format | files | read | verified | refused |
| --- | --- | --- | --- | --- |
| xbm | 22 | 20 | 19 | 2 |
| xpm | 245 | 243 | 242 | 2 |
| sgi | 47 | 36 | 36 | 11 |
| ras | 7 | 7 | 7 | 0 |
| wbmp | 8 | 7 | 7 | 1 |
| farbfeld | 12 | 12 | 0 (no other reader here) | 0 |

Read but not verified, because no reader here accepts them: one X10 XBM and one large fvwm XPM.

The refused files are nine Pillow fuzzer crash files, two headerless raw `.rgb`/`.rgba` dumps, four damaged libgd and
php-src regression files, and one WBMP that declares dimensions beyond the limit. No other
reader here accepted any of them.

Readers excluded from a comparison because they are wrong there, with the reason beside each
exclusion in `oracle.py`: Pillow for inverted XBM, 3- and 12-digit XPM colours, several `None`
keys, 32-bit Sun raster (it takes the pad byte last) and 16-bit SGI (it truncates); ImageMagick 6
for two-channel SGI and XBM opacity.

The corpus changed the reader in four places: XBM names with `-`, `'\xNN'` elements, negative XPM
hotspots, and `static char *x = {` declarations.

## Licences

First-party code only. `src/x11_colors.hpp` holds the colour values of the X Consortium
`rgb.txt` (MIT/X11).
