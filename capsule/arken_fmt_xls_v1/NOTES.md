# arken_fmt_xls_v1

Reader for legacy binary Excel workbooks. Format id `xls` (`.xls`, `.xlt`), media type
`application/vnd.ms-excel`, family and model kind `table`. Decode only. The compound file comes from
`arken_fmt_cfb_v1`; no third-party code.

## Profile

- BIFF8 (Excel 97-2003, stream `Workbook`) and BIFF5/7 (Excel 5.0/95, stream `Book`; reported as
  version 5). A dual-format file is read as BIFF8. A bare record stream without a compound file is read too.
- One worksheet per conversion. Option `sheet`: an exact sheet name or, when no sheet has that name,
  a zero-based index (hidden sheets included). Default: the first visible worksheet, or the first worksheet
  when all are hidden.
- Cells: LABELSST, LABEL, RSTRING, NUMBER, RK, MULRK, BOOLERR, FORMULA (stored number, text through the
  STRING record, boolean, error, empty; also under the BIFF3/4 record ids some writers use). Formulas are
  never evaluated. BLANK and MULBLANK are empty cells and do not extend the table.
- Shared strings: compressed and UTF-16, split over CONTINUE records at any point; rich-text runs and
  phonetic guides are skipped and counted. BIFF5 text uses the CODEPAGE record: DOS 437, 737, 775, 850-869, 874, Windows
  1250-1258 and the single-byte Macintosh pages.
- Numbers: shortest text that round-trips, without an exponent from 1e-5 to 1e21; -0 is `0`.
- Dates: from the cell's format (custom FORMAT records first, then built-in ids, including the East
  Asian ones 27-36 and 50-58) and the workbook's 1900 or 1904 system; ISO 8601 with the same rules as the XLSX reader, the
  serial number stays in `formatted`. Negative serials, day 0 and the fictitious 1900-02-29 (1900 system) and dates past
  9999 stay numbers and are counted. Codes with digit placeholders (`0.0 kg/day`) are numbers, and format 0 is General whatever text it stores.
- Empty rows and columns before the first cell are kept, so positions match the sheet.

Report: BIFF version, date system, rows, columns, sheet count, names, states and types (first 64), hidden sheets,
selected sheet, merged ranges (counted here, listed in the C++ API; never expanded), formulas, formulas without a stored
value, dates, and what is not carried: comments, hyperlinks, drawing objects, embedded charts, rich text, phonetic guides, macros.
Repairs appear when there are any: replaced characters (unpaired surrogates, undefined bytes), NaN or infinity (`#NUM!`),
unknown error codes (`#ERR!`), cells stored twice (the last wins). Styles, column widths, defined names
and the formula text itself are not carried and not counted. Counts cover the selected sheet only.

## Rejections

`wrong_magic` (says when the file is a ZIP package or text), `not_a_workbook`, `unsupported_version` (names Excel 2, 3 or 4),
`encrypted` (FILEPASS, or an encrypted Office package; Excel's built-in default password is not tried),
`sheet_not_found`, `sheet_unsupported` (chart, macro, module, by the sheet list or by the sheet's own
BOF record), `unsupported_code_page` (BIFF5 text outside ASCII in a
double-byte page), `truncated`, `corrupt_record`, `corrupt_cell`, `corrupt_strings`, `source_limit`, `sheet_limit`,
`string_limit`, `cell_limit`, `text_limit`, `merge_limit`, `allocation_failed`, `invalid_options` and the codes of `arken_fmt_cfb_v1`.

## Limits

Defaults: 64 MiB source, 2,000,000 cells (rows x columns of the full rectangle), 64 MiB of text, 512 MiB model,
2,000,000 shared strings, 4096 sheets, 1,000,000 merged ranges. The registry maps source bytes, items and model bytes. Every
limit is checked before the allocation; nothing recurses.

## Evidence

- Tests: a separate record writer covers every record above, string splits, date boundaries, all rejections, every limit
  at its boundary, truncation at every prefix of the record stream, 60,000 seeded mutations and the registry
  route for both samples. Also green under AddressSanitizer and UBSan.
- Oracle: xlrd 2.0.2, comparing every worksheet: names, visibility, merged ranges, and value and type of each cell
  (dates through the serial and the calendar date). `xls_tests --dump FILE` prints our side.
- Corpus: 876 distinct files from apache/poi (419), LibreOffice (345), apache/tika, PHPOffice/PhpSpreadsheet,
  zdavatz/spreadsheet, python-excel/xlrd and openpreserve/format-corpus. 794 are identical to xlrd: 1.2 million cells, 16,905
  dates, 9 BIFF5 files. We read 9 more that xlrd cannot; 65 fail in both (encrypted, fuzzed or not XLS). The other 8:
  four Excel 3/4 files (rejected by profile), three with a stray cell far out (`51535.xls`, `SharedFormulaTest.xls`, one
  sheet of `vba_endFunction.xls`: `cell_limit`), and `49761.xls`, whose NaN cell becomes `#NUM!`.
- 6,488 mutations of corpus files under AddressSanitizer and UBSan: no finding.

## Known gaps

1. A sheet with a cell far from the data fails with `cell_limit`, because the table model is a full rectangle.
2. Excel 2, 3 and 4 files are rejected.
3. BIFF5 text in double-byte code pages (932, 936, 949, 950) is rejected. BIFF8 files are not affected.
4. No decryption, even for the default password.
5. Elapsed times of a day or more (`[h]:mm`) become a date and time, as in the XLSX reader; the serial number is kept.
6. The option is `sheet`; the built-in XLSX and ODS readers use `sheet_index` and `sheet_name`.
