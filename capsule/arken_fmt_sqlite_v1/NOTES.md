# arken_fmt_sqlite_v1

SQLite 3 database files (`.sqlite`, `.sqlite3`, `.db`), media type `application/vnd.sqlite3`,
family `data`, decode only. Two decoders, `data` first so that an output taking both models
(JSON) holds the whole database:

- `data`: an object that maps each table name to an array of row objects.
- `table`: one table or view; the first row holds the column names.

## Engine

SQLite 3.50.3, public domain (SPDX `blessing`), recipe `sqlite-3.50.3-v1`: the official
amalgamation archive, taken from the TensorFlow mirror on `storage.googleapis.com` because
`sqlite.org` is not reachable from the build hosts (it stays listed as second URL; the digest pins
the bytes). The amalgamation has no licence file; the declared file `sqlite3ext.h` carries the
dedication.

- `SQLITE_OS_OTHER=1`: the library contains no file, clock, randomness or dynamic-loading code.
  `src/engine.cpp` supplies `sqlite3_os_init` with a VFS that refuses every operation, so any other
  capsule that needs SQLite must link this capsule instead of defining its own.
- The bytes are copied once and opened with `sqlite3_deserialize`, read-only. Defensive mode on,
  `trusted_schema` off, no triggers, no ATTACH (compiled limit 0), no extension loading.
- `SQLITE_THREADSAFE=0`; a process-wide mutex is held for one conversion, so conversions of SQLite
  sources run one at a time. The engine's heap limit is process-wide for the same reason.
- Only our own statements run: `SELECT *` and `SELECT count(*)` on a quoted name. Two things in the
  file are still expressions: the definition of a view named by `table`, and VIRTUAL generated
  columns. They run under an authorizer (only tables and views of this database) and with every
  built-in scalar function classified as free, metered (charged for the bytes read and written) or
  refused.

## Read

- Page sizes 512 to 65536, UTF-8, UTF-16le, UTF-16be, schema formats 0 to 4, rowid, WITHOUT ROWID
  and STRICT tables, generated columns, columns added by ALTER TABLE, auto-vacuum, free pages,
  partial and expression indexes, legacy headers without a page count. Rows come in rowid or
  primary-key order. A rowid without an INTEGER PRIMARY KEY column is not a column and not shown.
- WAL-mode files: the checkpointed content is read (`wal_mode` is reported). Content that is still
  in a separate `-wal` file is not in these bytes and cannot be seen.
- Unknown collations (Android `LOCALIZED`, ICU) do not prevent reading; a view that has to compare
  with one fails with `unsupported_schema`.
- Before any row, the header size check and `PRAGMA quick_check` verify the structure of the whole
  file, free list and unread tables included. NOT NULL and type violations are counted
  (`constraint_violations`), not rejected. CHECK constraints are not evaluated. Index content is not
  compared with its table. When the check does not compile (a NOT NULL generated column calls a
  function this engine does not have) the file is refused with `unsupported_schema`.

Cells: integers; reals as the shortest decimal that reads back exactly, always with `.` or `e`;
text; NULL (an empty cell in `table`); blobs as uppercase hexadecimal text in `table`
(`blob_cells_as_hex`) and as bytes in `data`. Infinities are the text `Infinity`/`-Infinity` in
`table` and stay reals in `data`. Ill-formed text is repaired with U+FFFD and counted.

## Options

- `table`: a table or view, exact name first, else ignoring ASCII case. Default: the first user
  table that is not a virtual table's shadow table (`table`), every table (`data`).
- `row_limit`: 1 to 1048575 rows per table; the rest is counted in `rows_omitted`.

## Report

`table_names` and `table_row_counts` (parallel, every ordinary table), `view_names`,
`virtual_table_names`, `internal_tables` (`sqlite_*`, readable by name), the selected table and how
many tables were not converted, rows, and cells by type.

When the whole database is over the `data` budget, a JSON output falls back (registry rule: the
first route that succeeds) to the table route, that is to the first table; `selected_table` and
`tables_not_converted` say so.

## Rejected

`truncated`, `not_sqlite` (other formats and encrypted databases), `unsupported_version` (SQLite 2,
unknown read version, schema format or encoding), `invalid_header`, `corrupt_database`,
`unsupported_schema`, `no_tables`, `table_not_found`, `virtual_table` (FTS, R-Tree and others; their
shadow tables are ordinary tables), `function_refused` (random, CURRENT_TIMESTAMP, functions that
build JSON), `clock_refused` (`'now'`), `view_refused` (table-valued functions), and the limits:

| limit | value | code |
| --- | --- | --- |
| source | registry limit (64 MiB for this family) | `source_limit` |
| tables and views | 4096 | `table_limit` |
| rows, `table` | 1048575 | `row_limit` |
| cells with the header row, `table` | 2000000 or `maximumItems` | `cell_limit` |
| values, arrays and objects, `data` | `maximumItems` (1000000) | `cell_limit` |
| columns | 2000 (SQLite's own) | `corrupt_database` |
| one value | 16 MiB of text (8 MiB blob in `table`) | `cell_size_limit` |
| model memory | `maximumModelBytes` | `model_limit` |
| engine memory | 192 MiB | `engine_memory_limit` |
| instructions | 400 million; 20 million for a view or generated columns, pages visited included | `step_limit` |
| value in a view, or in a table with a generated column | 64 KiB, or 2 MiB with 1/32 of the instructions | `cell_size_limit` |
| bytes handled by SQL functions | 2^31 | `step_limit` |

## Proof

- Oracle: `tests/oracle.py` builds 18 databases with Python's `sqlite3` at test time (every page-size
  class, three encodings, WAL, auto-vacuum, free pages, odd names, WITHOUT ROWID, STRICT, generated
  and added columns, 2000 columns, 300 tables, ill-formed text, overflow pages, unknown collations,
  FTS5) and dumps every cell; both decoders must agree with it bit for bit. Without `python3` this
  part prints SKIPPED. Checked with SQLite 3.45.1 and 3.55.0 behind Python.
- Hostile files built the same way: endless and cartesian views, costly functions, clock, random and
  local-time views, a generated-column bomb, constraint violations.
- Every prefix of a sample, truncation of a database without a page count, 5200 seeded mutations
  (1890 still valid), limits at their boundaries, determinism, and the registry route of each sample.
- AddressSanitizer and UndefinedBehaviorSanitizer, engine included: no finding.
- Corpus, 303 files with the SQLite magic from public repositories (`lerocha/chinook-database`,
  `jpwhite3/northwind-SQLite3`, `codecrafters-io/sample-sqlite-databases`, `ngageoint/geopackage-js`,
  `mapbox/node-mbtiles`, `simonw/datasette`, `log2timeline/plaso`, `abrignoni/iLEAPP` and others; 148
  of them unpacked from iLEAPP's iOS test archives). Compared cell for cell with Python: 276 equal.
  The rest: 13 ZIP archives that merely contain the magic (`not_sqlite`), 10 WAL databases or empty
  databases without a table (`no_tables`; Python finds none either), 3 over 64 MiB (`source_limit`),
  1 truncated MBTiles file (`truncated`; Python reports it malformed). Their views were read too: of
  about 220, one was refused for using the current time and two for the cell limit. The corpus led to
  longer values in views (MBTiles keeps its tiles behind a view).

## Known gaps

1. Databases over 64 MiB (registry limit) and a `-wal` file next to the database.
2. Virtual tables are not read through their module (FTS text is in the shadow table `*_content`).
3. Views that build JSON (`json_object`, `json_group_array`, ...) or use `json_each` are refused.
4. The cost of one instruction in a view is bounded by the value length, not measured: string
   concatenation and comparison on 64 KiB values can make 20 million instructions take about a
   minute in a database written for that purpose.
5. SQLCipher and SEE encrypted databases are reported as `not_sqlite`.
