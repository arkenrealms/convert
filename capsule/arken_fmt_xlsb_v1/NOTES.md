# arken_fmt_xlsb_v1

Excel binary workbooks (`.xlsb`), media type
`application/vnd.ms-excel.sheet.binary.macroEnabled.12`, model kind `table`, family `table`,
read only. The package is an OOXML ZIP with XML relationships; the workbook, shared strings,
styles, worksheets and comments are BIFF12 record streams ([MS-XLSB]). ZIP and XML go through
the document kit (`arken_document_extraction_v1/kit.hpp`). No third-party code of its own.

`src/biff12.*` holds record framing, bounded fields, UTF-16 and RK numbers; `src/dates.cpp` number
formats, dates and number text; `src/xlsb.cpp` the package, the parts and the table;
`src/register.cpp` the registry entry, options, report and sample.

## Profile

One worksheet becomes one rectangular table. Cached values only: a formula is never evaluated.

| source | cell |
| --- | --- |
| `BrtCellRk`, `BrtCellReal`, `BrtFmlaNum` | number: shortest text that reads back as the same binary64 |
| the same with a date or time format | date: ISO 8601, with the serial number as `formatted` |
| `BrtCellIsst`, `BrtCellSt`, `BrtCellRString`, `BrtFmlaString` | text; the empty string is an empty cell |
| `BrtCellBool`, `BrtFmlaBool` | boolean `TRUE`/`FALSE`, `1`/`0` as `formatted` |
| `BrtCellError`, `BrtFmlaError` | error literal, including the newer `#SPILL!` ... `#CALC!` |
| `BrtCellBlank` | empty |
| `BrtShortBlank` ... `BrtShortIsst` (12-18) | as above, in the column after the previous cell |

- **Text** is stored as written, including U+FEFF and control characters. An unpaired surrogate
  becomes U+FFFD (`replaced_characters`). Rich-text runs keep their text; phonetic guides are dropped.
- **Dates**: built-in ids 14-22 and 45-47, East Asian 27-36 and 50-58, Thai 71-81, and custom format
  codes (first section; quoted text, escapes, colours, conditions and locales are skipped).
  Output is `YYYY-MM-DD`, `YYYY-MM-DDThh:mm:ss[.fff]` or `hh:mm:ss[.fff]`, rounded to a millisecond.
  A duration format (`[h]:mm`) gives total hours: 1.5 is `36:00:00`. The built-in XLSX reader writes
  `1900-01-01T12:00:00` there. Ids 34, 35, 55 and 56 are times in Chinese and dates in Japanese;
  the value decides.
- Numbers that have no calendar date keep their number (`dates_not_representable`): negative
  serials, day 0 of a date format and serial 60 (1900-02-29) in the 1900 system, and years above 9999.
- **Size**: the table runs from A1 to the last cell with a value. `BrtWsDim` is not trusted or used.
  Merged ranges are reported, not expanded. Hidden rows and columns are included and counted.
- **Structure**: every record is bounded by its part, every field by its record. A part must start and
  end with its own begin and end records, so a part that merely stops is refused. Unknown
  records and future-record blocks (`BrtFRTBegin`) are skipped. The pre-release Excel 2007 sheet
  record (four extra bytes) is read.
- Transitional and strict relationship types; part names are matched without case.

Options (`sheet`, `sheet_index`, `sheet_name` are exclusive; default the first visible worksheet, or the first
worksheet when all are hidden):

- `sheet`: exact name, otherwise the zero-based index it spells;
- `sheet_index`: zero-based, hidden and chart sheets included; `sheet_name`: exact name. These two
  are the options of the XLSX and ODS readers.

Report: `rows`, `columns`, `sheet_count`, `hidden_sheets`, `selected_sheet`, `selected_sheet_name`,
`formulas`, `merged_ranges`, `dates`, `dates_not_representable`, `date_1904`, `hidden_rows_included`,
`hidden_columns_included`, `rich_text_flattened`, `phonetic_guides_dropped`, `hyperlinks_dropped`,
`comments_dropped`, `drawings_dropped`, `defined_names_dropped`, `macros_dropped`,
`replaced_characters`, and the first 64 `sheet_names` and `merged_range_names`.
Cell formatting, conditional formats, tables, pivot caches, charts, data validation and external
links are not carried and not counted one by one.

## Rejections

| code | reason |
| --- | --- |
| `package_encrypted` | password-protected workbook (OLE2 file with `EncryptedPackage`) |
| `ole_compound_file` | any other OLE2 file, such as `.xls` |
| `xml_workbook`, `not_workbook` | an `.xlsx`/`.xlsm` file; another kind of package |
| `sheet_not_found`, `sheet_unsupported` | no such sheet; a chart, dialog, macro or module sheet |
| `package_invalid`, `missing_part` | broken, duplicate or external relationships; an absent part |
| `malformed_record`, `malformed_workbook`, `malformed_strings`, `malformed_styles`, `malformed_worksheet` | by part |
| `string_index`, `duplicate_cell`, `invalid_number`, `invalid_error_code` | by cell |
| `zip_*`, `xml_*` | the kit's failures (ZIP64, name mismatches, checksums, DOCTYPE, ...) |
| `*_limit` | below |

## Limits

32 MiB source, 256 MiB for all parts read, 4096 sheets, 1,048,576 rows, 16,384 columns,
2,000,000 cells (rows x columns), 1 MiB per cell, 64 MiB of text, 512 MiB of table memory,
2,000,000 shared strings, 1,000,000 styles, 1,000,000 merged ranges. The registry's limits lower
them: `maximumItems` bounds cells, strings, styles and ranges, `maximumModelBytes` the expanded
parts and the table. With the server's table row (128 MiB) memory allows about 1.8 million cells.

The worksheet is scanned twice: the first pass checks every record and measures the table, so
nothing is allocated for a sheet that is refused. Shared strings are converted where used.
