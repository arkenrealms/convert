# arken_fmt_xlsxw_v1

XLSX writer: the encoder `xlsx` <- `table`. The format id `xlsx`, its sniffer and its reader are
built in; this capsule registers no format. It reads the canonical `Table`
(`arken_document_extraction_v1/tabular.hpp`) and writes through that capsule's ZIP writer
(`kit.hpp`). No third-party code of its own. Test-only tools: openpyxl (MIT), LibreOffice.

## Package

`[Content_Types].xml`, `_rels/.rels`, `docProps/app.xml`, `docProps/core.xml` (creator only, no
created or modified time), `xl/workbook.xml` and its relationships, `xl/worksheets/sheet1.xml`,
`xl/styles.xml`, `xl/sharedStrings.xml`. Transitional SpreadsheetML, 1900 date system, one visible
worksheet. Deterministic: ZIP times are fixed at 1980-01-01.

## Cells

| table kind | written as |
| --- | --- |
| number | the source digits, unchanged (only a leading `+` is removed) |
| boolean | `t="b"`; `true`/`false` in any case, `1`, `0` |
| date | serial with one of `yyyy-mm-dd`, `yyyy-mm-dd hh:mm:ss[.000]`, `hh:mm:ss[.000]`, `[h]:mm:ss[.000]` |
| error | `t="e"` for the eight SpreadsheetML literals (`#N/A`, `#DIV/0!`, ...) |
| text | shared string; `xml:space="preserve"` with white space at either end; wrapped when it has several lines |
| empty | no cell |

- **Numbers.** Every xsd:double text a binary64 can represent is a number cell. When it has more
  digits than the binary64 keeps, the digits are still written, Excel rounds them on opening, and
  `numbers_beyond_precision` counts it; `long_numbers=text` writes those as text instead. Texts over
  255 characters are replaced by the nearest binary64 (`numbers_rewritten`). `NaN`, overflow, underflow and
  anything not decimal become text (`numbers_as_text`).
- **Dates.** `YYYY-MM-DD`, with `T` or a space and `hh:mm[:ss[.f...]]`, or a clock alone. Range
  1900-01-01 to 9999-12-31; the fictitious 1900-02-29 (serial 60) is never produced. Finer than a
  millisecond is rounded (`time_fractions_rounded`). Clocks of 24 hours or more are elapsed time.
  Earlier dates, time zones (`Z`, `+02:00`), negative times and impossible dates become text
  (`dates_as_text`): a zone is never dropped. When the source cell carries its own serial for the same
  millisecond (XLSX -> XLSX), that serial is written unchanged.
- **Text.** Characters XML cannot carry (C0 controls, U+FFFE, U+FFFF) become `_xHHHH_`; an underscore
  that would read as such an escape becomes `_x005F_` (`escaped_characters`, per distinct string). CR is
  written as `&#13;`, which every XML reader restores. Text starting with `=` stays text.
- Unknown error literals and boolean words become text (`errors_as_text`, `booleans_as_text`).
- `formatted` display texts are not written (`display_texts_dropped`); the serial an XLSX source keeps behind a date is not one, a bare year is. Empty rows and columns after
  the last cell leave no trace (`trailing_empty_rows`, `trailing_empty_columns`).
- `lossy_output` is reported only when one of those counts makes it true.

Column widths follow the longest line (East Asian and emoji characters count double), from Excel's default
up to 60 characters.

## Options

| option | default | |
| --- | --- | --- |
| `sheet_name` | `Sheet1` | 1 to 31 UTF-16 units, none of `: \ / ? * [ ]` or control characters, no apostrophe first or last, not `History` |
| `header_row` | `false` | bold first row, frozen |
| `long_numbers` | `number` | `number` or `text`, see above |

The built-in XLSX and ODS readers also declare `sheet_name`. Converting from them, one value selects
the sheet and names the output. An ODS sheet whose name Excel does not allow must be chosen with
`sheet_index`.

## Limits and failures

`row_limit` (1,048,576), `column_limit` (16,384), `cell_text_limit` (32,767 UTF-16 units; the message
names the cell), `cell_limit` (rows x columns; the registry's `maximumItems`), `expanded_limit`
(worksheet and strings XML; `maximumModelBytes`, at most 512 MiB), `output_limit`, `invalid_text` (not UTF-8),
`invalid_table` (not rectangular, unknown kind), `invalid_options`. Shared strings are found through an
ordered map keyed by length, so no input makes them quadratic.

## Evidence

- `Fmt.xlsxw.xlsxw_tests` (22,933 checks): exact values and serials, calendar sweeps, every fallback,
  grid and cell bounds at the limit and one past it, budgets at the byte, 4,000 seeded random
  tables (typed refusal, or equal on a second trip and identical bytes), truncation, the registry route. Read back
  by the built-in reader. Also passes under AddressSanitizer and UBSan.
- `Fmt.xlsxw.Oracle`: openpyxl 3.1.5 reads 32 cells with the expected Python value, type and cell type,
  plus sheet name, bold and freeze. Skipped when openpyxl is missing.
- By hand: `unzip -t` and `7z t` accept the file. LibreOffice shows the same values and dates, except
  that it shows serials below 61 one day early: it does not reproduce Excel's 1900 calendar.
- Corpus (`xlsxw_oracle.py EXECUTABLE DIRECTORY`, files outside the repository): read, written, read
  again, then the original and the copy compared by openpyxl.

| corpus | files | readable | equal by the built-in reader | openpyxl agrees |
| --- | --- | --- | --- | --- |
| jmcnamara/XlsxWriter comparison files | 1043 | 1043 | 1043 | 1039 |
| ClosedXML/ClosedXML test resources | 380 | 377 | 377 | 360 of 367 it opens |
| apache/poi spreadsheets | 353 | 323 | 323 | 310 of 315 |
| tafia/calamine tests | 94 | 83 | 82 | 66 of 78 |

  The one cell the built-in reader sees differently is `#FOO!`, an invented error literal, now text. All
  28 openpyxl differences come from the readers: the built-in one trims text without `xml:space` and turns
  elapsed times into dates, openpyxl does not decode `_x000D_`, and the two disagree on some
  formats (serial 0, negative serials, East Asian formats, dialog sheets).

## Known gaps

1. One worksheet: the table model holds one table. No formulas, merges, source formatting or number
   formats beyond the date styles.
2. Not opened in Microsoft Excel itself; none is available on the build host.
3. The built-in reader does not decode `_xHHHH_` for control characters and reads elapsed times as
   1900 dates, so those two do not come back equal through it. Excel and openpyxl/LibreOffice handle elapsed time.
4. The built-in reader admits 16 MiB per part, so a very large sheet written here can be too large to
   read back with this converter.
5. Cells hold at most 253 line breaks according to Excel's documentation; that is not enforced.
