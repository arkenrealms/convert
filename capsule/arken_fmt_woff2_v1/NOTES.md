# arken_fmt_woff2_v1

WOFF2, the W3C Web Open Font Format 2.0 (`.woff2`), media type `font/woff2`, family `font`,
model kind `font` (`models::FontCollection`). Registers only the format id `woff2`.

**Converting TTF, OTF, TTC or WOFF to and from WOFF2 needs `arken_fmt_woff_v1` as well**: that capsule
registers `ttf`, `otf`, `ttc` and `woff` over the same model. With this capsule alone the only route is
woff2 -> woff2 (recompression). The tests use a local stand-in format for the sfnt side.

## Profile

Read:

- TrueType (`0x00010000`, `true`) and `OTTO` fonts: glyf, CFF, CFF2, bitmap-only (CBDT, EBDT, sbix, bdat),
  variable and colour fonts. All tables are kept, known and custom tags alike.
- glyf/loca transformed or plain; hmtx transformed or plain, including a transformed hmtx beside a plain glyf;
  the overlap bitmap of the glyf transform; tables listed in any order.
- Collections (header 1.0 and 2.0): every face is returned as a standalone sfnt, shared tables copied into each.
- Every returned face has its tables sorted by tag and 4-byte aligned, with fresh checksums and
  `head.checkSumAdjustment`.
- Extended metadata and private data cannot be held by the model: their sizes are reported
  (`metadata_bytes_dropped`, `private_bytes_dropped`). Metadata is not decompressed or validated; the
  specification tells readers to ignore bad metadata.

Write: one face gives a plain WOFF2, several give a collection that stores identical tables once (head never;
glyf and loca only as a pair). The glyf/loca transform is always on. hmtx is stored plain (the pinned encoder does
not use its transform), which costs a little size and no content. No metadata or private data is written.

- Outlines, hinting, bounding boxes, composites and every other table are preserved. glyf is re-encoded losslessly
  (canonical flags, 4-byte glyph alignment; a glyph with zero contours becomes empty); the overlap bit is kept from
  the first point of a glyph, which is where it has meaning.
- `head.flags` bit 11 is set, as the specification requires; `indexToLocFormat` becomes 1 when alignment pushes a
  short loca past its reach.
- `DSIG` is removed, as the specification requires, and counted (`signature_tables_dropped`). Loca entries beyond
  `maxp.numGlyphs` are cut and counted (`loca_entries_trimmed`).
- Before output is returned it is decoded again: all tables except glyf/loca are compared byte for byte with the source.

Option: `quality` 0..11 (default 11), the Brotli effort. Output is deterministic.

## Rejections

| code | reason |
| --- | --- |
| `wrong_magic`, `truncated`, `trailing_data` | not WOFF2; shorter or longer than its declared length |
| `invalid_header` | no tables; blocks that overlap, leave gaps, are unaligned or out of order |
| `unsupported_flavor` | flavor other than TrueType, `true`, `OTTO` or a collection of them (`typ1` for example) |
| `unsupported_transform` | a transform version the specification does not define |
| `invalid_directory`, `invalid_collection` | duplicate or non-ASCII tags, loca before glyf, only one of glyf/loca transformed, bad face lists |
| `corrupt_data` | Brotli or transform data that is damaged or breaks the rules |
| `implausible_compression` | expansion above 100 times: the reference decoder, and browsers with it, refuse such files. The encoder reports the same code instead of writing one |
| `missing_table` | head, maxp, hhea, hmtx or cmap absent; no outlines or bitmaps; one of glyf/loca absent |
| `invalid_sfnt`, `invalid_head`, `invalid_maxp`, `invalid_loca`, `invalid_hmtx` | inconsistent sfnt structure, on decoded faces and on faces to encode |
| `encode_failed` | glyph data that WOFF2 cannot represent (malformed outlines) |
| `*_limit` | see below |

A flavor that disagrees with the outline tables (`OTTO` with glyf) is accepted and kept, as other readers do.

## Limits

Source and output 64 MiB, model 512 MiB (hard ceiling 1 GiB) by default; the registry's limits replace them. The
model limit applies separately to uncompressed tables, rebuilt bytes and the sum over all faces. At most 1024 faces,
4096 tables, and 32 Mi simple-glyph points per face to encode. The capsule reads the header and directories itself and
checks every size before the library allocates; `ComputeWOFF2FinalSize` is checked too. Peak memory is a small
multiple of the font size (uncompressed tables, rebuilt font, transformed copy).

Quality 11 is slow on large fonts: a 24 MB colour emoji font took 59 CPU seconds.

## Third-party code

- google/woff2 1.0.2 (MIT), recipe `woff2-1.0.2-v1`: library sources only, vendored under
  `third_party/woff2` from commit `1bccf208bca986e53a647dfe4811322adb06ecf8`.
- google/brotli 1.1.0 (MIT) through the shared recipe `brotli-1.1.0-v1` (`fmt/brotli`).

The vendored tree is unmodified. `patches/generated/woff2-1.0.2/` replaces 13 files with those of upstream
master `116d85cea28f27754acda0d0469ff8c0cc92e593` (memory-safety fixes made after 1.0.2, among them a heap overflow in
glyf normalization, unaligned loads and a contour-size memory bomb; overlap bitmap support) plus these local
changes, marked `Arken` except the first:

1. checksum shifts are done on unsigned values;
2. room for 4 bytes of padding per glyph in normalization;
3. a short loca that cannot address its glyf table fails instead of wrapping;
4. contour counts above 32767 are refused;
5. tables of a single font are rebuilt in tag order, whatever the directory order;
6. faces that share glyf can rebuild their own transformed hmtx;
7. a transformed hmtx works beside a plain glyf;
8. a rebuilt hmtx has the length that was rebuilt, not the declared one.

## Evidence

ORACLE_PLACEHOLDER
