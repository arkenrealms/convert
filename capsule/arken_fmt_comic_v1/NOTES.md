# arken_fmt_comic_v1

Comic book archives (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`), family `ebook`:

| id | extension | media type | routes registered here |
| --- | --- | --- | --- |
| `cbz` | `.cbz` | `application/vnd.comicbook+zip` | Transcoder `cbz -> pdf`; Encoder `cbz <- archive` model |
| `cbt` | `.cbt` | `application/x-cbt` | Transcoder `cbt -> pdf` |

The format id `pdf` belongs to another capsule and is **not** registered here: an assembled
registry without a `pdf` owner fails validation. The tests register a local stub.

**CBR (RAR) and CB7 (7-Zip) are not read here**; other capsules own those containers. A `.cbz`
or `.cbt` that really holds RAR or 7z data gets the typed failure `rar_container` or
`sevenzip_container`; once such a container decodes to the archive model, `cbz <- archive` packs it.

## Pages

- A member is a page when its extension is jpg, jpeg, jpe, jfif, jif, png, gif, webp, bmp, dib,
  tif, tiff, avif, heic, heif, jxl, jp2, j2k, jpf, svg or svgz. The **content** decides how it is
  read, so a PNG named `.jpg` works. A page that cannot be used stops the conversion with a
  failure that names the member; it never disappears from the book.
- Natural order: path segments in turn (`/` or `\`), digit runs by value, ASCII letters without
  case. Names equal but for case or leading zeros fall back to byte order per segment, so folders
  stay contiguous. Non-ASCII letters are not case-folded.
- Skipped and counted: `ComicInfo.xml`, companion files (xml, txt, nfo, json, acbf, sfv, md5,
  url), system files (`__MACOSX/`, `._*`, `.DS_Store`, `Thumbs.db`, `desktop.ini`), other files,
  TAR symlinks and devices. Skipped members are not expanded, so their checksums are not checked.
- JPEG: baseline, extended and progressive, 8-bit, 1, 3 or 4 components; the member's bytes are
  the DCTDecode stream, unchanged. The marker structure is walked to the end marker; entropy data
  is not decoded, but quantisation and Huffman tables, scan parameters and the tables each scan
  uses are checked, so damage that leaves a page undecodable is rejected. Exif orientation becomes the page matrix; a complete ICC profile that matches
  the component count becomes an ICCBased colour space (shared between pages); CMYK with an Adobe
  marker gets an inverting Decode array; untagged `R`,`G`,`B` components get `ColorTransform 0`.
- PNG, GIF, WebP, BMP, TIFF: decoded by `arken_image_codecs_v1` (which applies ICC/gamma) and
  stored losslessly as Flate with PNG prediction, 8 bits, `DeviceRGB`, or `DeviceGray` when every
  pixel is gray (same pixels, a third of the data), plus a soft mask when any pixel is not opaque.
  First frame or TIFF page only (`dropped_frames`); 16-bit samples round to 8
  (`pages_reduced_to_8_bit`); both set `lossy_output`. Exif orientation inside PNG and WebP is not
  applied, as in the image capsule, and is counted (`pages_with_ignored_orientation`).
- AVIF and HEIF pages work only in builds where the image capsule compiles those decoders in
  (`ARKEN_IMAGE_CODECS_V1_HEIF`); this capsule's own tests cover only their rejection.
- `ComicInfo.xml` (nearest the root; UTF-8 or UTF-16, 1 MiB at most, no DTD): Title, Series, Number and
  Writer go to the PDF Info dictionary (`Title`, `Subject` = "Series #Number", `Author`, and
  the custom keys `Series` and `Number`) and to the report; `Manga` = YesAndRightToLeft sets the
  viewer direction. Values are cut at 1000 characters (`comic_info_shortened_values`);
  elements with content that are not carried are counted (`comic_info_unused_fields`), and a ZIP archive
  comment is reported as `dropped_archive_comment`. Damaged metadata never stops the pages: the
  report's `comic_info` says `used`, `absent`, `malformed`, `unreadable` or `too_large`.

## Options

- `dpi` (10..2400, default 96): page size = pixels / dpi. No effect with a4 or letter.
- `page_size` (`image` | `a4` | `letter`): a4 and letter fit and centre the picture, landscape when
  it is wider than tall.
- A page beyond the 14400-point PDF limit is scaled to it (`pages_scaled_to_pdf_limit`; pixels are
  untouched); a box is at least 3 points.

## Containers

- ZIP: central directory; stored and deflated members; data descriptors; comments. Rejected:
  encryption (ZipCrypto, AES), ZIP64, split archives, other methods, prefixed data, headers that
  disagree with the directory, overlapping or duplicate members, false sizes, CRC mismatches.
- TAR: v7, ustar, pax (path, linkpath, size) and GNU long names and base-256 numbers; hard links
  copy their target. Rejected: compressed TAR (`compressed_tar`), sparse members, unknown types,
  bad checksums, duplicate members, a missing end-of-archive block, data after it.
- CBZ output: stored members in page order, UTF-8 names, source times (UTC; 1980-01-01 when
  unknown). Every entry must be an image whose content is recognised, or `ComicInfo.xml`; folders and
  system files are left out and counted; anything else is `not_images`.

## Limits

Defaults: 256 MiB source and output, 65534 members, 10000 pages, 64 MiB per member, 1 GiB expanded
in total, 32 M pixels per decoded page, 512 M decoded pixels in total, 256 M pixels per JPEG page.
The image codec also caps a decoded page at 8192 pixels a side, and GIF, WebP and TIFF at 8 M pixels.
The registry's limits tighten these; the server's `ebook` row allows only 32 MiB of source and output.

## Third-party code

stb_image 2.30 inflate and stb_image_write deflate (MIT, recipe `stb-image-2.30-v1`), private
instantiations in `src/stb.cpp`.

## Evidence

- `tests/comic_tests.cpp`: fixtures from Pillow, zipfile, tarfile, zip and 7z (`make_fixtures.py`), a strict
  reader for the written PDFs, exact JPEG bytes and pixels, every rejection, truncation of JPEG data at
  every length and of containers in dense steps, 38000 seeded mutations plus 1500 of the metadata,
  each limit at its boundary, determinism, and the registry routes. Also run under ASan and UBSan.
- `tests/oracle.py` (manual): qpdf `--check`, pdfinfo page boxes, `pdfimages -all`, `pdftocairo` renders and Pillow.
  JPEG members byte-identical, other pages pixel-identical, renders of RGB and gray JPEGs (below 4 M pixels) without a
  profile equal to Pillow's (mean difference below 0.5), all eight Exif orientations included. CMYK
  renders are only checked not to be inverted.
- Real files: 30 comics from the public repositories of comictagger, Kavita, readest, SumatraPDF, Okular,
  kio-extras, Evince, PyMuPDF, EmbedComicMetadata and kthoom. 18 convert and pass the oracle; 12 are
  rejected for a stated reason: RAR or 7z data (4), no page images (2), empty or not a ZIP (3), ZIP64
  (1), unreadable pages (2: SumatraPDF's damaged page, kthoom's SVG pages).
- Synthetic books: 34 page variants, as one CBZ, one CBT and singly, all pass the oracle.

## Known gaps

1. One unusable page (truncated JPEG, SVG, JPEG XL, JPEG 2000) rejects the whole book.
2. The server's 32 MiB `ebook` limit is below the size of many real comics.
3. ZIP64 and compressed TAR comics are rejected.
4. Decoded pages are capped at 8192 pixels a side (long PNG or WebP strips); JPEG strips are not.
5. No `cbt` output, and no decoder from comics to the archive model (`cbz -> zip`).
6. ICC profiles inside JPEGs are passed on, not validated beyond their header.
