# arken_fmt_officealias_v1

Seventeen office formats that hold the content of a built-in format under their own extension.
Decode only: to `document` (text, slides) or `table` (workbooks). The built-in extractors of
`arken_document_extraction_v1` do the reading; this capsule adapts the container in memory where
they refuse it and reports what the variant holds besides its content.

| ids | container | how it is read |
| --- | --- | --- |
| `dotx` `xltx` `ppsx` `potx` | OOXML | accepted by the extractors as they are |
| `docm` `dotm` `xlsm` `xltm` `pptm` `ppsm` `potm` | OOXML, macro-enabled | refused as macro-enabled, then adapted (below) and read again |
| `ott` `ots` `otp` | OpenDocument package | accepted by the extractors as they are |
| `fodt` `fods` `fodp` | flat OpenDocument XML | wrapped into a stored-ZIP package (below) |

Options are those of the base format: `sheet_index` / `sheet_name` for workbooks, `include_notes`
for presentations.

## Macro-enabled packages

The extractor sees the original file first, so its complete ZIP validation, encryption check and
error codes apply. Only when it answers "macro-enabled" is the package adapted: the local members
are copied byte for byte, `[Content_Types].xml` is replaced by a copy whose macro-enabled main type
is the plain one, and the new ZIP directory leaves out `vbaProject.bin` and `vbaData.xml`. The VBA
project is never opened, inflated or executed. In workbooks, `sheet` entries with an empty
relationship id (Excel 95 module sheets kept by a conversion) are removed too, because the extractor
refuses the whole workbook for them; `module_sheets_dropped` counts them, and `sheet_index` counts
the remaining sheets.

A file whose content is another variant of the same application (a `.docm` that really is a
`.docx`) is read; `package_type` says what it is.

Report: `package_type`, `macros_present`, `macro_parts_dropped` (VBA parts and Excel 4 macro sheets),
`vba_project_bytes`, and counts of excluded parts: headers and footers, footnote/endnote parts,
comments, media, charts, embedded objects, Word building blocks, slide layouts and masters.

## Flat OpenDocument

One UTF-8 XML file. The root `office:document` is renamed `office:document-content`; the named
styles are repeated in a `styles.xml`, where the extractors look for them. Before that:

- `office:binary-data` (pictures, OLE objects) is emptied and counted, so a large picture does not
  exceed the extractor's 4 MiB text-node bound;
- the content of `office:scripts` is removed unread, and so is the source code inside `text:script` fields;
  `macros_present` is true when there was a module, an inline script or such a field;
- `loext:content-control` tags are removed around their text, which the extractor would skip;
- spreadsheet cells that LibreOffice writes and reads but the extractor refuses are repaired
  (`repaired_cells`): a number in `office:boolean-value` becomes a number, a typed cell without its
  value keeps its display text;
- when the file is refused as malformed, the conventional OpenDocument prefixes that the root leaves
  undeclared are declared and the file is tried once more (`namespace_prefixes_assumed`).

`office:mimetype` must be of the format's kind (templates, and for `fodt` master and web documents,
included); a missing one is accepted and reported as `source_media_type` `missing`.

## Limits

Source 32 MiB (or the registry's limit, if lower); 4 MiB for `[Content_Types].xml`; 16 MiB per package
member read, as for the built-in formats; a flat file is bounded by its own size; 4096 ZIP members;
256 levels and 256 attributes in XML; 16 MiB of document text, 64 MiB of table text, 2,000,000 cells,
4096 sheets, 4096 slides. `maximumModelBytes` and `maximumItems` lower the text, block and cell budgets.

## Rejections

Extractor failures keep their codes (`docx_encrypted`, `pptx_encrypted`, `package_encrypted`,
`odf_encrypted`, `ole_compound_file`, `zip_*`, `xml_*`, `sheet_not_found`, ...). Added here:

- `unsupported_variant`: Excel and PowerPoint add-ins, OpenOffice.org 1.x XML, a macro-enabled type
  declared in an escaped form;
- `xml_doctype`: any DOCTYPE or other markup declaration; `xml_entity`: any named entity except the
  five predefined ones; `xml_encoding`: UTF-16, UTF-32 or a declared encoding other than UTF-8;
- `not_flat_opendocument`: a ZIP package, or a root element other than `office:document`;
- `wrong_kind`: a flat file of another kind; `package_invalid`, `zip_malformed`, `zip_corrupt_data`:
  a package whose content types are missing or damaged; `source_limit`, `invalid_options`.

## Verification

- `tests/officealias_tests.cpp`: every variant, option, rejection and limit boundary; truncation at
  every byte; 3000 seeded mutants per format through the decoder, the adapters and the sniffers; the
  registry route of every sample. Also run clean under AddressSanitizer and UBSan, corpus included.
- Files written by python-docx, python-pptx, openpyxl (`keep_vba`), odfpy and CPython `zipfile`: all
  17 formats decode to the authored content.
- Real files (not committed): 526 of 531 from apache/poi, LibreOffice/core (every OOXML/ODF variant
  and `.fodp`, a random 110 of the `.fods` and of the `.fodt`) and the first 150 paths of
  dotnet/Open-XML-SDK. By format: docm 20, dotx 65, dotm 2, xlsm 29, xltx 43, xltm 2, pptm 5, ppsx 3,
  ppsm 2, potx 46, potm 1, ott 13, ots 1, otp 1, fodt 110, fods 110, fodp 73. The five
  refusals: four files that are not ZIP packages (three LibreOffice CVE samples, one an OLE
  file) and one Office 2007 beta template with pre-standard namespaces.
- Compared with python-docx, python-pptx, openpyxl and, for OpenDocument, an ElementTree walk: every
  word or cell the oracle found is in the output, for all but five of the files it could read. Those
  five hold formulas, a caption typed on a picture or an XForms instance, which the extractors
  exclude and count as graphics or images. The oracles could not open 18 files (python-docx: missing
  thumbnail parts; ElementTree: undeclared prefixes). All sheets of the 110 `.fods` files were
  compared cell by cell: 27,853 cells on 306 sheets, no difference.

## Known gaps

1. Without a file extension, a macro-enabled or template OOXML file is ambiguous to
   `identify_file`: the built-in `docx`/`xlsx`/`pptx` sniffers look at member names only and match too.
2. The extractors' own exclusions remain: headers, footers, notes, comments, text boxes, charts,
   formulas. In OpenDocument template packages (and built-in `odt`/`ods`) content-control text is
   skipped and numeric `office:boolean-value` cells are refused; only flat files are repaired.
   The source code of a `text:script` field in an `ott` appears as text there (as in the built-in `odt`).
3. Flat files in UTF-16 or a legacy encoding are rejected, not transcoded.
4. Office 2007 beta packages (2005/2006 Microsoft namespaces) are rejected as invalid packages.
5. Few real `ots`, `otp`, `xltm`, `dotm` and `potm` files were available (1-2 each).

## Third-party code

stb_image 2.30 (public domain/MIT, recipe `stb-image-2.30-v1`), inflate only, privately instantiated.
