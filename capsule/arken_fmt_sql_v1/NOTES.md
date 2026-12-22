# arken_fmt_sql_v1

SQL scripts (`.sql`), format id `sql`, media type `application/sql`, model kind `table`. No
third-party code. Scripts are text to be parsed: nothing is executed and no database is involved.

## Write (table to SQL)

One `CREATE TABLE` and multi-row `INSERT` statements in UTF-8 with LF line ends, deterministic.

| option | values | default |
| --- | --- | --- |
| `table_name` | 1 to 3 parts separated by dots, each one quoted; no control characters; 63 (postgres), 64 (mysql) or 128 bytes per part | `data` |
| `dialect` | `ansi`, `sqlite`, `postgres`, `mysql`, `mssql` | `ansi` |
| `header_row` | first row holds the column names; else `column_1`, `column_2`, ... | `true` |
| `create_table` | write `CREATE TABLE` | `true` |
| `batch_size` | rows per INSERT, 1 to 100000 (mssql: at most 1000, its own limit) | `500` |

- Column names are trimmed, control characters become `_`, empty names become `column_N`, long
  names are cut to the dialect's limit, and duplicates (ignoring ASCII case) get `_2`, `_3`, ...
- Types come from the typed cells of the column: `INTEGER`, `BIGINT`, `DOUBLE PRECISION`,
  `BOOLEAN`, `DATE`, `TIMESTAMP`, `TIME`, `TEXT`, under each dialect's name. Mixed kinds, and
  numbers that neither int64 nor binary64 holds exactly, make the column `TEXT` with quoted
  values, so no digit is lost. The report gives the type of each column (the first 256).
- Empty cells are `NULL`; empty text is `''`. Booleans are `TRUE`/`FALSE`, or `1`/`0` for sqlite
  and mssql. ansi uses `DATE '...'`, `TIMESTAMP '...'`, `TIME '...'`; the others a plain string.
- Strings double the quote. mysql escapes backslash, NUL, CR, LF, tab and Ctrl-Z with a backslash
  (it assumes `NO_BACKSLASH_ESCAPES` is off); postgres uses `E'...'` when a backslash or control
  character occurs; ansi uses `U&'...'` for control characters other than tab, CR and LF; sqlite
  writes text with NUL as `CAST(X'..' AS TEXT)`; mssql writes `N'...'` and splits the literal at
  NUL, at a backslash before a line break and at `$(` (over 4000 bytes it starts with
  `CAST(N'' AS NVARCHAR(MAX))`, because T-SQL cuts a concatenation of short literals).
- Rejected: NUL in a postgres cell (`unsupported_character`); more columns than the dialect
  admits (sqlite 2000, postgres 1600, mysql 4096, mssql 1024: `column_limit`); an empty table.
- Lossy: display text is not written (counted), error cells become text (counted).

## Read (SQL to table)

| option | values | default |
| --- | --- | --- |
| `table` | `name` or `schema.name`, any case (quoted PostgreSQL names exactly) | first table with rows |
| `source_dialect` | `auto` or one of the five | `auto` |
| `source_encoding` | `auto`, `utf-8`, `utf-16le`, `utf-16be`, `windows-1252` | `auto` |
| `include_header` | column names as the first row | `true` |
| `expressions` | `text`: a non-literal value becomes its source text; `reject`: fail | `text` |

The names differ from the writer's because sql to sql passes both sets of options.

- Rows: `INSERT`/`REPLACE INTO ... VALUES` (modifiers, `OR REPLACE`, partial or no column list,
  `ROW(...)`, conflict and `RETURNING` clauses), MySQL `INSERT ... SET`, Oracle `INSERT ALL`, and
  text-form `COPY ... FROM stdin` with `DELIMITER`, `NULL` and `HEADER` (that line is skipped and
  counted). A backslash before a line break in COPY data keeps the break in the value.
- Names and types: the column list, else the `CREATE TABLE` in the script, else `column_N`. The
  declared type decides whether `'1.50'` is a number, `'t'` a boolean, `'2024-01-02 03:04:05'` a
  date; `2002/8/14`, `20020814` and times without seconds are rewritten as ISO (counted).
- Literals: numbers, NULL, booleans, strings with doubled quotes and the dialect's backslash rules
  (`standard_conforming_strings = off` and `NO_BACKSLASH_ESCAPES` are honoured), `E''`, `N''`,
  `U&''`, `q'[]'`, dollar quotes, `_charset''`, typed date literals, ODBC escapes. Hex and bit
  literals become the text `0x..` and `0b..`. `_binary` data that is not text becomes `0x..`.
- Constant expressions that dump tools write are resolved to their literal and counted: casts,
  `||`, T-SQL `+`, `char`/`chr`/`nchar`, `replace`, `unistr`, `concat`, `to_date` with an ISO
  format, SSMS `CAST(0x... AS DateTime)`. Casts do not round or truncate.
- MySQL `/*! ... */` comments are read as statements; `DELIMITER`, `GO`, SQL*Plus `/`, and psql,
  sqlite3 and sqlcmd command lines are understood. T-SQL needs no semicolons.
- PostgreSQL column names that differ only in case are separate columns; in other dialects a
  `CREATE TABLE` with such a pair is rejected for the selected table.
- SQL*Plus line continuation (a hyphen at the end of a line) is understood.
- Every other statement is skipped and counted. `UPDATE`, `DELETE`, `ALTER`, `TRUNCATE`, `DROP` after rows,
  `INSERT ... SELECT` and inserts inside routines are counted separately, because the table read
  may differ from what a database would hold.
- Report: dialect, encoding, selected table, row count per table (the first 256), source column
  types, and all counts above.
- Dialect detection reads markers at line starts (dump headers, `ENGINE=`, `COPY ... FROM stdin`,
  `PRAGMA`, `GO`, `[dbo]`, quoting of the first names). Without a marker the standard rules apply;
  only when that reading fails or yields expressions, and the text has `\'`, is the MySQL reading tried.
- Encoding: a byte order mark, else UTF-8. Bytes that are not UTF-8 are read as windows-1252 only
  if the script declares LATIN1 or WIN1252 itself; otherwise `invalid_encoding`.

Rejected: no table or no literal rows (`no_tables`, `no_rows`), unknown `table`
(`table_not_found`), row width other than the column list, or than the first row of the same
statement when there is no list (`column_count_mismatch`), malformed
statements that carry rows (`syntax_error` with the line), `COPY` in CSV or binary form for the
selected table (`unsupported_variant`), and `truncated`: an open string, comment, list or COPY
block, or a last statement without terminator when earlier ones have one.

Limits (all checked before the work): source and output 64 MiB or the family limit (32 MiB in the
server), 2,000,000 cells, 1,048,576 rows, 16,384 columns, 16 MiB per cell, 128 MiB of text,
10,000 tables, expression depth 32, 256 MiB produced by folding.

## Evidence

Test executable: exact output per dialect, round trips of 44 difficult strings in every dialect
and batch size, hand-written mysqldump, pg_dump, sqlite3, SSMS and Oracle scripts, every
rejection, limits at their boundary, every prefix of 8 scripts, 12,000 seeded mutations (each
accepted one is written and read again), and Python's sqlite3 executing the sqlite dialect.

By hand on 2026-12-22, with generated data only (300 rows, 8 typed columns, difficult strings):

- SQLite 3.45 executed the sqlite output, PostgreSQL 16 the postgres and the ansi output, MariaDB
  10.11 the mysql output: all rows equal. The mssql output was not executed (no server here).
- Read back exactly: `sqlite3 .dump`, Python `iterdump`, `pg_dump` (COPY, `--inserts`,
  `--column-inserts --rows-per-insert`), `mariadb-dump` (default, and
  `--hex-blob --complete-insert --skip-extended-insert`).

Public corpus (shallow clones of chinook-database, northwind-SQLite3, northwind_psql, test_db,
sakila, mysql-sample-db, pagila, postgresDBSamples, db-samples, pgexercises). Its scripts were
only parsed, never executed:

- 120 files; 59 convert with default options. The other 61 fail with a reason: 36 `no_tables` and
  21 `no_rows` (schemas, drop and delete scripts, queries), 3 `cell_limit` (test_db salaries, over
  2,000,000 cells), 1 `truncated` (COPY data with no end marker).
- Every table with rows in the convertible files, written as mysql and as mssql and read back: 642
  tables, all with the right row count. Not converted: 1 table over the cell limit, and 6 tables of a
  Latin-1 file that does not declare its encoding (`invalid_encoding`; `source_encoding` reads it).
- Chinook in 11 dialect variants against the project's own JSON export: 15,607 rows each, equal
  except one MySQL string whose lone backslashes MySQL itself drops.
- Sakila: 46,273 rows, the MySQL, SQL Server, Oracle and DB2 scripts equal to the SQLite one. The
  PostgreSQL scripts differ only where their source text does (array syntax, padding, `t`, a date
  without time, five rental ids).
- The corpus led to: unpadded and slashed dates, LATIN1 declared in the script, `(` + quoted name
  on its own line as a dialect marker, markers ignored inside comments and strings.

## Known gaps

- `INSERT ... SELECT 1, 'a' UNION ALL ...` rows are not read (counted).
- COPY in CSV form; COPY data ended by the end of the file instead of `\.`.
- One table per conversion; several tables need several conversions.
- Time zones are kept as text, since the table model has none.
- A file that uses backticks but is not MySQL needs `source_dialect` if it holds backslashes.
- MySQL compares names ignoring accents too; such duplicates are not renamed.
