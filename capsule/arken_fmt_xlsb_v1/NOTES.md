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
  end with its own begin and end records, so a part that merely stops is refused, as is a worksheet
  without its cell table (`BrtBeginSheetData`; an empty one is an empty sheet). Unknown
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
| `package_invalid`, `missing_part` | broken, duplicate or external relationships, two shared-string or style parts; an absent part |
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

## Verification

`tests/xlsb_tests.cpp` (no arguments, about 3 s) writes its own workbooks and checks every cell
record, number text, 33 date format cases in both date systems, 90 built-in format ids, sheet kinds and
selection, every rejection, each read record cut at every byte, every limit at its boundary, truncation of
the package and of each part at every byte, 40,000 seeded mutations, determinism and the registry
route of the sample (through a stand-in encoder over `WriteTable`). It also passes under
AddressSanitizer and UBSan.

`tests/xlsb_oracle.py` compares real files with pyxlsb 1.0.10 (raw values) and python-calamine 0.11.0
(dates, sheet names, merged ranges). It is not part of CTest. The corpus is 409 files, not committed:
every second `.xlsb` of SheetJS/SheetJS.github.io `test_files` (222), and those of ExcelDataReader,
Sylvan.Data.Excel, calamine, pandas, apache/poi, apache/tika and polars.

- 899 worksheets and 2,092,431 cells read, 1,553,860 of them formulas, with 1936 merged ranges.
- 2,092,411 cells equal pyxlsb. 18 differ: record kinds it does not read (short cells,
  `BrtCellRString`), text starting with U+FEFF or U+FFFE, and a part name in another case. The
  last 2 are in pre-release workbooks, which it cannot open.
- 1,520,021 dates and 569,992 other cells equal calamine. Differences: 1168 error cells, which its
  Python binding returns as empty; 1233 serials without a calendar date (negative, or day 0), which it
  shows as clock times; serial 60 twice (it says 1900-02-28); serials 0 and 0.5 of a 1904 workbook
  under a date format (it says a time, here 1904-01-01); 8 `BrtCellRString` cells.
- Refused: 16 password-protected; 11 chart, macro and dialog sheets; an empty ZIP; 7 files damaged on
  purpose by calamine's authors, which calamine refuses too; 2 files whose local and central ZIP names
  differ, which calamine reads and the document kit does not.
- The corpus found three things, now fixed: phonetic runs are 6 bytes followed by 4 bytes of font and
  alignment; the pre-release sheet record; durations of a day or more shown as dates.
- 55,650 mutations of parts inside 371 of these files (`--mutate`) under both sanitizers: no findings.
- The largest file (9.3 MB, 95,000 rows of 16 columns) takes about 1 s and 190 MB including the dump.

## Known gaps

1. The built-in XLSX sniffer matches any `xl/workbook*` member, so an `.xlsb` file without an
   extension is reported as ambiguous between `xlsx` and `xlsb`. The owner of `format_sniffers.cpp`
   can require `xl/workbook.xml`.
2. ZIP archives with ZIP64 or mismatched local names are refused by the document kit.
3. Macro sheets are refused although their cells use the same records.
4. One sheet per conversion, as for the other workbook formats.
5. The sheet's number formats are used for dates only: a percentage or currency stays a plain number.
