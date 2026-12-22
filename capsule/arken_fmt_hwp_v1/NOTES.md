# arken_fmt_hwp_v1

Hancom Hangul word processor documents -> model kind `document`. Decode only.
API: `DecodeHwp`, `DecodeHwpx` in `hwp.hpp`. Formats: `hwp` (`application/x-hwp`), `hwpx`
(`application/hwp+zip`).

## Profile

| | HWP 5.x (`.hwp`) | HWPX (`.hwpx`) |
| --- | --- | --- |
| Container | compound file through `arken_fmt_cfb_v1` | own ZIP reader: stored and deflate, CRC-32 checked |
| Payload | raw deflate or uncompressed record streams; Hangul's 8-byte trailer (CRC-32, size) is verified when present | UTF-8 XML, no DTD, at most 256 elements deep |
| Parts read | `FileHeader`, `DocInfo`, `BodyText/Section0..N` | `Contents/content.hpf` (order), `header.xml`, `section*.xml`, `META-INF/manifest.xml` (encryption) |

Read, with the same result for both formats:

- Paragraphs with bold and italic; line breaks, tabs, hyphens, non-breaking and fixed-width spaces.
- Headings: outline paragraph shapes, or a style named `개요 N` / `Outline N`. Levels 7-10 become 6.
- Numbered and bulleted paragraphs as list items. The generated number text (`1.`, `가.`) is not stored in the
  file and not reproduced.
- Tables by cell address, row-major. Merged cells keep their text at the origin; covered positions are
  empty. A table splits the paragraph that anchors it. A table inside a cell is flattened into that cell
  (tab and line break), because model cells hold runs only.
- Captions next to their table; text boxes (also grouped), object captions and text art after the
  anchoring paragraph.
- Hyperlink targets, automatic table/figure/equation numbers, annotated (덧말, `base(note)`) and overlapping
  characters, equation source script as inline text.
- HWPX tracked changes: insertions kept, deletions left out. `hp:switch`: `hp:default`, else the first `hp:case`.

Left out and counted in the report: footnotes, endnotes, headers, footers, hidden comments, memos, master
pages, pictures, OLE objects, drawings, videos, charts, form controls, page numbers, layout controls, empty
paragraphs, reserved characters. Unpaired surrogates become U+FFFD (`characters_repaired`). Private-use
characters (Hancom symbols, old Hangul) pass through unchanged. Zero counters are omitted from the report.

## Rejections

- `password_protected`, `drm_protected` (DRM, certificate encryption, certificate DRM), `encrypted_package`.
- `distribution_document` (배포용 문서): the author locked copying and printing, and the text sits
  encrypted in `ViewText`. It is not decrypted.
- `unsupported_version`: HWP 3.x and earlier, or a major version other than 5.
- Damage: `invalid_container`, `missing_stream`, `corrupt_stream`, `corrupt_record`, `corrupt_text`,
  `corrupt_table`, `invalid_package`, `missing_part`, `xml_malformed`. `unsupported_package`: ZIP64, multi-volume or another method.
- `not_hwp`, `not_hwpx`, and the limits below.

Checks are strict: paragraph text length, control sequences and their definitions, record levels and cell
addresses must agree. A nested paragraph outside a list and a table without cells are damage.

## Option

`preview_fallback` (boolean, default `false`, `hwp` only): when the body is damaged, return the text of the
`PrvText` preview stream (about the first page). The report then says `text_from_preview_only`,
`body_failure` and `lossy_output`. It is off by default because the capsule contract forbids partial successes from
corrupt sources, and it never applies to protected documents. A preview without text is a failure, too.

## Limits

Defaults: 512 MB source, 256 MB expanded in total, 20 million records or XML nodes, 1 million blocks + rows +
cells (every grid position counts), 512 MB model, 32 nested lists (cells, text boxes). The registry lowers source, item and
model limits to its own (64 MB source by default). Each is checked before the matching allocation.

ZIP members or compound-file streams that share stored bytes are rejected once they claim more than the file holds (twice
that for compound files), so one compressed body cannot be read thousands of times. Reading an `hp:case` again costs one node per
32 bytes. Link targets are shared, not copied per field.

## Third-party code

`stb-image-2.30-v1` (MIT), inflate only, with a fixed output buffer. The buffer grows by retrying, up to
the limit and to deflate's maximum ratio.

## Evidence

- Tests: exact results for every construct in both formats, every rejection, limits at their smallest admitted
  value, a 40 MB expansion from a file under 400 KB, every prefix of both samples, 80,000 seeded mutations (half of them below
  the container and checksum layers), determinism, registry route.
- Oracle: `tests/oracle.py`. `.hwp` against pyhwp 0.1b15 (`hwp5proc xml`; AGPL, used only as an external tool); `.hwpx` against a
  reader on Python's `zipfile` and `ElementTree`, written for this capsule. It compares each block's kind, level, text, bold, italic
  and all table cells in order.
- Corpus: 1,548 files from public GitHub repositories (airmang/python-hwpx, neolord0/hwpxlib, neolord0/hwplib, mete0r/pyhwp,
  chrisryugj/kordoc, openhwp/openhwp, hahnlee/hwp.js, volexity/hwp-extract, iyulab/unhwp); 1,274 of the `.hwpx` files are one
  suite of small documents saved by Hangul.

  | | `.hwp` | `.hwpx` |
  | --- | --- | --- |
  | files | 110 | 1,438 |
  | identical to the reference | 94 | 1,428 |
  | read, reference incomplete: it lacks 덧말, overlapping characters or equations, or prints master pages as body text | 5 | |
  | read, reference fails or was not run (131,072-paragraph file) | 2 | 1 |
  | `distribution_document` / `password_protected` / `unsupported_version` (HWP 3) | 7 / 1 / 1 | |
  | `encrypted_package` / `missing_part` (no `header.xml`) | | 6 / 3 |

- Green under AddressSanitizer and UBSan, with 3,000 seeded mutations of corpus files (including the XML inside
  `.hwpx` and uncompressed `.hwp` streams): no finding.

## Known gaps

1. Distribution documents are not read. They are common for Korean government publications.
2. HWP 5 tracked changes: deleted text cannot be told apart and stays in the output; the report says
   `tracked_changes_not_resolved`.
3. Footnote and endnote text is not available in any form.
4. List and outline numbers are not regenerated; circled, roman and similar automatic numbers become digits
   (`numbers_as_digits`).
5. HWP 3.x, HWPML (`.hml`), and HWPX packages without `Contents/header.xml` (Hangul rejects those too) are not read.
