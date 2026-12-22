# arken_fmt_woff_v1

Font containers over the `font` model (`models::FontCollection`, canonical sfnt faces).

| format | extensions | media type | read | write |
| --- | --- | --- | --- | --- |
| `ttf` | ttf | font/ttf | one sfnt face, any flavour | one TrueType or bitmap face |
| `otf` | otf | font/otf | one sfnt face, any flavour | one CFF or CFF2 face |
| `ttc` | ttc, otc | font/collection | TTC/OTC version 1 and 2 | version 1, one or more faces |
| `woff` | woff | font/woff | WOFF 1.0 | WOFF 1.0, one face |

Only the container changes. Every table keeps its bytes, including unknown tables; the one
exception is `head.checkSumAdjustment`, which depends on the file layout and is recomputed.
Outlines are never converted and no table contents are edited, so ttf to otf is a typed failure
(`flavour_mismatch`), in both directions.

## Read

- sfnt versions `0x00010000`, `true` (kept as is) and `OTTO`. `ttf` and `otf` share a decoder, since
  both extensions carry either flavour in practice. Variable fonts, CFF2, colour fonts, Graphite
  and bitmap-only fonts (CBDT/CBLC or EBDT/EBLC without outlines) pass.
- Checked: directory and table bounds, printable unique tags, no overlap (with the directory, other
  tables or, in a collection, a partial overlap between faces), table checksums, required tables
  (cmap, head, hhea, hmtx, maxp, name, OS/2, post, and glyf+loca or CFF/CFF2), and the few contents
  the container relies on: head magic, units per em, maxp version and glyph count, hhea/hmtx and
  loca/glyf sizes, monotone loca offsets. Other table contents are not parsed.
- Collections: all faces, or one with `face`. Shared tables are copied into every face; the expanded
  size is bounded before the first copy.
- WOFF: declared length, reserved field, `totalSfntSize`, block and table ranges, compLength,
  exact origLength, complete zlib stream with Adler-32 and no trailing bytes, original checksums.
  Metadata and private blocks are dropped and counted; the metadata is not unpacked or validated.

Accepted without an option, always counted in the report:

- unaligned sfnt tables (three of three system TTC files in the corpus have them): realigned;
- a `head` checksum that includes `checkSumAdjustment` (the same three files): the sum still proves
  the bytes, so it is rewritten to the standard form;
- unsorted directories, wrong search fields, a wrong `checkSumAdjustment`, bytes no table owns
  (nonzero padding, gaps, trailing data; sfnt only), collection signatures.

A `DSIG` table is copied but its signature covers the old layout: reported as `kept_unverified`.

## Options

- `repair` (decoders, default false): accept wrong checksums, an sfnt version that contradicts the
  outlines, and unaligned or unowned WOFF data. Everything is rewritten correctly and counted.
- `allow_incomplete` (all, default false): accept missing required tables except `head`; reported.
- `face` (ttc decoder, default `all`): a zero-based face number. ttf, otf and woff output of a
  collection with several faces needs it (`multiple_faces`).

## Write

Canonical sfnt: tables sorted by tag, 4-byte aligned, zero padded, recomputed checksums and search
fields; writing is idempotent. Collections store a table once when tag and contents are equal; each
`head` keeps its standalone adjustment, so splitting gives back the same files. WOFF compresses the
canonical file per table (stored when not smaller), so ttf to woff to ttf equals ttf to ttf.
Encoders validate the model again; checksums that do not match are recomputed and counted, and so are bytes
of the model that no table owns, which are dropped.

## Limits

Source, output and model bytes from the registry (512 MiB of expanded faces by default), 1024
tables per face, 256 faces, both also capped by `maximumItems`. A deflate stream claiming more than
1032:1 is refused before allocation. WOFF output of a font above 64 MiB uses the shortest match search, so a
small WOFF that expands to the model limit cannot buy minutes of compression.

## Rejected

Type 1 sfnts (`typ1`), WOFF2 (separate capsule), WOFF with a collection flavour, dfont, EOT, bare CFF
and PFB fonts, duplicate or non-printable tags, overlaps, more than the limits above.

## Third-party code

`stb-image-2.30-v1` (MIT or public domain), private static instantiations: stb_image inflate into a
fixed buffer, stb_image_write deflate.

## Evidence

- `tests/woff_tests.cpp`: 776216 checks; truncation at every byte of five fontTools-made samples,
  60000 seeded mutations each read strictly and leniently, limits at their boundaries, deflate
  shapes, every registry route. Also run clean under AddressSanitizer and UBSan, with 653 OTS and W3C files.
- Oracle fontTools (checksum checking on for our output). For every accepted corpus file the ttf/otf,
  woff and ttc outputs hold the same tables as the source (`--corpus <dir> <files>` writes them):

  | corpus | files | accepted by default | with repair and allow_incomplete |
  | --- | --- | --- | --- |
  | Debian WenQuanYi, AR PL UMing (TTC), Liberation, Font Awesome | 18 | 18 | 18 |
  | google/fonts, 30 families (variable, COLR, CBDT included) | 80 | 80 | 80 |
  | DejaVu 2.37 | 22 | 22 | 22 |
  | Source Code Pro (otf, ttf, woff) | 64 | 64 | 64 |
  | fontTools test fonts | 224 | 217 (7 lack name or OS/2) | 224 |
  | OpenType Sanitizer good fonts | 118 | 102 | 117 (1 has a binary tag) |
  | OpenType Sanitizer bad and fuzzing files | 273 | 116 | 146 |
  | W3C WOFF 1.0 tests (all suites) | 628 | 555 | 579 |

  1238 of the 1250 accepted files compare equal. Six more differ only in the sfnt version that
  `repair` corrected, and fontTools refuses the last six over their invalid WOFF metadata.

- 60 WOFF and 15 TTC files (five faces each, shared tables) written by fontTools from corpus fonts:
  75 of 75 decode to the same tables.
- W3C WOFF 1.0 format suite: broken signatures, sizes, overlaps, extraneous data, compression and
  flavours are all rejected. Accepted although not conforming, since no font data is lost:
  blocks in another order, unsorted directory, padding after the metadata, an unpadded last table, a
  zero `checkSumAdjustment`, and invalid metadata (user agents must ignore it).

## Known gaps

1. WOFF output is about 15 to 40 percent larger than zlib's (stb writes fixed Huffman codes only).
2. WOFF metadata and private data are dropped; the model has no place for them.
3. Table contents beyond the checks above are not validated: this is not a font sanitizer.
4. No outline conversion (TrueType to CFF or back), hence no ttf to otf.
