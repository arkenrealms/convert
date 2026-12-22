# arken_fmt_pdfx_v1

Structural page operations on PDF files: a registry `Transcoder` from `pdf` to `pdf`. Nothing is
rendered, decoded or re-encoded; page content is copied byte for byte behind its own filters.
Memory-only; no clock, files, threads or mutable global state. No third-party code of its own.

The format id `pdf` is registered by `arken_fmt_pdf_v1`. This capsule links that library and
includes its **internal** headers `src/object.hpp` and `src/crypto.hpp` by path (object reader,
cross-reference repair, decryption, MD5), because its public header exposes only text. A change to
those headers can break this capsule.

## Options

At least one operation is required (`operation_required` otherwise).

- `pages`: `1-3,7,10-`. Pages in output order, counted from 1; spaces around items, repeats and
  descending ranges (`5-2`) are accepted. A page that does not exist is `page_range`: ranges are
  never clipped (the text reader of `arken_fmt_pdf_v1` does clip).
- `rotate`: `90`, `180` or `270`, clockwise, added to the rotation of each written page.
- `remove_metadata`: the Info dictionary and every XMP stream, on the document, pages and objects,
  known by the key `Metadata` or by its type (a stream there without a `Type` counts too).
  Application data (`PieceInfo`) and annotation authors stay.
- Encryption is removed whenever an empty user password opens the file (`encryption_removed`);
  `pages=1-` does only that. The restrictions the owner set are therefore gone.

## Reading

Everything `arken_fmt_pdf_v1` reads: PDF 1.0-2.0, cross-reference tables, streams and hybrids,
incremental updates, object streams, damaged cross-references rebuilt (`cross_reference_rebuilt`),
Standard security handler V1, V2, V4, V5 (RC4 40-128, AES-128, AES-256), clear metadata streams,
`Crypt` filters naming Identity or the file's stream filter (removed from the output).

Refused, with a typed failure: `encrypted` (a user password is needed), `unsupported_encryption`
(other handlers, attachments under their own filter with or without a `Type`, named crypt filters other than the stream
filter), `truncated` (no `startxref`, an object after the last one, no trailer, a stream cut by the
end of the file), `damaged_structure`, `corrupt_stream`, `wrong_magic`, `nesting_limit` (values 63
deep, because the reader cuts at 64; page tree 128 deep), `unsupported_filter`. A missing
`startxref` is tolerated after a complete trailer dictionary. An unfinished incremental update is
`truncated`, never the older revision.

## Writing

PDF 1.7, one classic cross-reference table, one flat page tree, plain objects (object streams are
unpacked), objects numbered in the order they are met, an `ID` that is the MD5 of the body. The
same input and options give the same bytes; rewriting an output with `pages=1-` gives it back.
A 2.0 source is also labelled 1.7. Only objects reachable from the written pages and kept document
entries are copied, so unused objects and old revisions disappear.

- Resources, MediaBox, CropBox and Rotate are explicit on every page. A missing or unusable
  MediaBox becomes Letter; an unusable CropBox, Rotate or Resources is dropped
  (`unusable_page_values_replaced`). Inherited direct resources become one shared object.
- Each written copy of a page owns its annotations; content, fonts and images are shared.
- Numbers keep 12 significant digits; strings and names keep their bytes; a repeated dictionary
  key keeps its last value; null entries are omitted; stream lengths are corrected.
- Signature values, `SigFlags`, `Perms` and `DSS` are always removed: any rewrite invalidates them
  (`signatures_removed`). Signature fields and their appearance stay.

**Every page in source order** (no `pages`, or a list equal to it): all other document-level parts
are kept with their references.

**Any other selection.** Kept at document level: OCProperties (layers), OutputIntents, Lang,
ViewerPreferences (without PrintPageRange), PageLayout, page-independent PageMode, Metadata,
Extensions, URI base, Info. Dropped and counted: outline, named destinations, form, structure tree,
page labels, open action, attachments, document scripts, article beads, everything else
(`other_document_entries_dropped`).
Named destinations and page indexes in links are first turned into explicit page references. Links
to pages that are not kept are removed (`links_to_dropped_pages_removed`), as are links whose
target does not exist (`links_without_target_removed`); other go-to actions lose their target.
Widgets of dropped forms stay as annotations with the attributes of their field. Remaining
references to dropped pages, fields or structure become null and are counted once per object.
A result that lost anything not asked for carries `lossy_output`.

Source defects are counted: `missing_objects` (absent or null objects that are referred to),
`missing_pages` (page tree entries without an object, branches without their children, and cyclic or
repeated branches, which are read once), `damaged_encrypted_streams`.

## Limits

`pdfx::Limits`: 1 M objects read and 1 M written, 100 000 pages read and written, 512 MiB of
decoded cross-reference and object streams, 2 GiB of work (scanned bytes plus charges per visited
value), source and output bytes; page lists of 100 000 ranges. The registry's source, output, model
and item limits tighten these. All traversals use explicit stacks or a depth bound; cycles end in
the object map.

## Oracle and corpus

`mozilla/pdf.js` `test/pdfs`, 1133 files (a regression corpus of deliberately odd files; not
committed). Each file was rewritten with `pages=1-`, with `rotate=90`, and, with two or more pages,
with a reordering selection (`N,2,3,1` or `N,1`) plus `remove_metadata`. Checks: `qpdf --check`,
`qpdf --show-npages`, page sizes and rotations from `pdfinfo`, and `pdftotext -raw` of each written
page equal to the source page (the first 8 and last 4 pages of long results).

| | files |
| --- | --- |
| rewritten, all checks equal and clean | 1095 |
| rewritten; `qpdf` objects to stream data that is already bad in the source | 8 |
| rewritten; page count differs from poppler (`Pages-tree-refs`: a cyclic page tree) | 1 |
| `encrypted` | 10 |
| `damaged_structure` | 12 |
| `truncated` | 3 |
| `unsupported_encryption` | 3 |
| `wrong_magic` | 1 |

10 of the rewritten files are encrypted for an empty user password and 22 needed a rebuilt
cross-reference; two of the `unsupported_encryption` files (separately sealed attachments) are
rewritten when a selection drops the attachments. Another 48 files of the corpus were encrypted with qpdf (empty user password; RC4 40
and 128, AES-128 with clear metadata, AES-256, 12 each, with object streams) and passed the same
checks. The whole corpus was also run with `pages=1,1- remove_metadata=true` under AddressSanitizer
and UndefinedBehaviorSanitizer without a finding and with results identical to the release build;
the slowest file takes 0.5 s in a release build. The test program passes under both sanitizers.

Reproduce one file with `arken-fmt-pdfx-pdfx_tests --apply IN OUT pages=2,1 rotate=90`.

The corpus and the sweeps changed the capsule in two places: a cut linearized file could lose its
title without a report, which led to the `startxref` rule; that rule was then relaxed for real
files with a complete trailer and no `startxref`.

Independent review: 916 further files (py-pdf/sample-files, pypdf, qpdf's test suite, Apache PDFBox)
with the same three operations. `qpdf --check` objected only to outputs whose source it objects to as
well. The `pdftotext` differences examined were damaged or cyclic sources that poppler gives up on, a
deleted object that poppler brings back, and form values that poppler draws for `NeedAppearances`.
With `rotate=90 remove_metadata=true`, pypdf found equal contents and boxes, the right rotations and
no metadata in all 227 files of the sample and PDFBox sets that both sides read.

`tests/sealed.inc`: five two-page files written by qpdf 11.9 for this test.

## Known gaps

1. No non-empty passwords, and no crypt filters other than the stream filter: files with separately
   sealed attachments are refused unless the selection drops the attachments.
2. A selection drops the form, outline, page labels and structure tree instead of reducing them to
   the kept pages; accessibility tagging is lost. Without the form's `NeedAppearances`, a viewer shows
   the stored appearance of a field; a value that has none is kept in the widget but not displayed.
3. Damaged files are limited by the reader: a few that poppler or qpdf open are
   `damaged_structure` here, and `issue15893_reduced` (an unusual handler dictionary) is `encrypted`.
4. The output is not compressed into object streams, so it can be larger than the source.
5. Registry routing: when this step fails and a document-to-PDF writer is registered, the registry
   tries that route next. With no options, or only `pages`, such a route could return a text-only
   PDF in place of the typed failure.
