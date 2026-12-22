# arken_fmt_databridge_v1

Model bridges, not a format: five registry `Transform`s that join the `table`, `data` and
`document` models, so a spreadsheet can be written as JSON or YAML, or as Markdown or DOCX, and
structured data can be written as CSV or XLSX. Registers no format, decoder, encoder or sample.
No third-party code. The model headers are used without linking another capsule.

## Transforms and options

| from -> to | options (default) |
| --- | --- |
| table -> data | `table_shape` = `objects` \| `arrays` (`objects`); `empty_cells` = `null` \| `text` \| `omit` (`null`) |
| data -> table | `data_path` = JSON Pointer to the rows (empty: the whole value) |
| table -> document | `header_row` (`true`) |
| document -> table | `table_index` = 0..999999 (`0`); `infer_cell_types` (`false`) |
| data -> document | none |

**table -> data.** `objects`: the first row names the members; an empty name becomes `column_N`,
a repeated one gains `_2`, `_3`, ... (the same rule as the converter's CSV to JSON writer).
`arrays`: every row, the first included, is an array. Cell typing:

- number: a 64-bit integer (signed, then unsigned) or a binary64 real. When neither holds the
  number at the precision written (a 25-digit identifier, a 21-digit decimal, overflow,
  underflow) the cell stays text, counted as `numbers_kept_as_text`. Spellings such as `1.50`
  become the number 1.5, counted as `number_spellings_normalized`.
- boolean: true/false in any letter case. date: a timestamp when it is a calendar-valid RFC 3339
  date, time or date-time (local or with an offset); otherwise text (`dates_kept_as_text`: for
  example an ODS duration of 25 hours). error: its literal as text (`error_cells_as_text`).
- empty: null, empty text, or no member at all. `omit` exists for formats without null (TOML)
  and is refused with `arrays`, where it would shift columns.
- `TableCell::formatted` (display text or serial number) is not carried: `cell_source_text_dropped`.

**data -> table.** By shape: a list of objects (header row = union of names in first-seen order;
missing members are empty cells); a list of lists (rows as they are); a list of plain values (one
`value` column); one object (`name` and `value` columns). A list of nothing but `{}` or `[]`
gives an empty table and a count. Nested values become compact JSON text (`nested_values_as_json`).
Binary becomes base64 text; timestamps with a UTC offset, which a date cell cannot hold, become
text; NaN and infinities become text; each is counted. Empty text becomes an empty cell, as in
the table readers. Rejected: a bare value (`not_table_data`), a list mixing the three row kinds
(`mixed_rows`), a repeated member name.

**table -> document.** One table block with each cell's canonical `value`. The document model has
no header flag and its writers treat the first row as the header, so `header_row=false` puts a
row of generated `column_N` names above the data instead of promoting a data row.

**document -> table.** The text of one table; links, bold/italic and every other block are
counted and dropped. Cells are text unless `infer_cell_types` is set (JSON-grammar numbers and
true/false; `007` stays text).

**data -> document.** One code block, language `json`, two-space indentation, no trailing line
break; a real always keeps a `.` or exponent.

## Failures and limits

`invalid_options`, `invalid_model` (wrong model kind, unknown kinds, invalid UTF-8),
`duplicate_member`, `depth_limit` (256), `row_limit`, `column_limit`, `cell_limit`, `item_limit`,
`model_limit`, `text_limit`, `not_table_data`, `mixed_rows`, `data_path_invalid`,
`data_path_not_found`, `unrepresentable_number` (NaN or infinity inside JSON text), `empty_table`,
`no_table`, `table_not_found`, `allocation_failed`.

Rows: `Limits::maximumItems`, at most 1,048,576. Columns: 16,384. Cells: 2,000,000. Data nodes
(table -> data): `maximumItems`. Memory: `maximumModelBytes`, charged before allocation with the
real element sizes, including the member names repeated on every row. Generated JSON text:
`maximumOutputBytes`. All work is linear or n log n; JSON recursion is bounded at 256.

## Proof

