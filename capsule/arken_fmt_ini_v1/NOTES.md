# arken_fmt_ini_v1

Configuration text formats over the ordered `data` model (family `data`). No third-party code.

| format | extensions | media type |
| --- | --- | --- |
| `ini` | ini, cfg | text/plain |
| `properties` | properties | text/x-java-properties |
| `env` | env | text/plain |

None registers a signature: the files are plain text, and a guess would also claim TOML, YAML and
shell files. Name the format or use its extension.

## Common

- Lines end in LF, CRLF or CR. Output is UTF-8 with LF.
- `encoding` = `auto` (default), `utf-8`, `iso-8859-1`. `auto` takes a UTF-16 byte order mark, else
  UTF-8 (byte order mark skipped). Text that is not UTF-8 is `invalid_encoding` for ini and env; for
  properties it is read as ISO-8859-1, as Java resource bundles do. `source_encoding` reports the choice.
- `duplicate_keys` = `error`, `last` (first position, last value; `duplicate_values_dropped`) or
  `array`. Default `error` for ini; `last` for properties and env, whose own readers define it.
- Every value is text. A key without a delimiter is null (ini, env). A raw NUL is `invalid_character`.
- Comments are not carried (`comments_dropped`). Syntax failures name the line, never the text.
- Bounds: source bytes, values (`maximumItems`), model bytes (text plus the size of a member per
  value), output bytes, and 256 levels when writing. Reading and writing are linear apart from
  ordered-map lookups.

## INI

Read. `[section]` becomes an object, verbatim name (`[remote "origin"]`, `[a.b]` are not split);
keys before the first section stay at the top. The first `]` followed by nothing or by a `;`/`#`
comment closes the header. `=` or `:`, whichever comes first, separates (`delimiters`). Names keep
their case. Lines starting with `;` or `#` are comments.

- Quotes (`quotes`): `escapes` (default) removes `"` and `'`; double quotes decode `\n \r \t \a \b \f
  \v \0 \\ \" \' \/ \; \# \= \: \xHH \uHHHH` (surrogate pairs joined). When any escape is outside that
  list (`"C:\Users\me"`) or the closing quote is escaped (`"C:\dir\"`) the whole text is kept with its
  backslashes and counted (`literal_quoted_values`). A path such as `"C:\new"` does decode `\n`:
  use `quotes=literal`. `keep` leaves values and keys untouched, as configparser does. Text that does
  not form one quoted string (`"a" "b"`) stays verbatim. Keys may be double-quoted.
- `multiline` (default true): a line indented more than its key continues the value, with
  configparser's rules for blank lines and comments. `multiline=false` reads it as a new key.
- `inline_comments` (default false): white space then `;` or `#` ends an unquoted value. By default
  such text stays in the value, so nothing is lost. A comment after a closing quote or a section
  header is always recognised.
- `typed_values` (default false): unquoted true/false, yes/no, on/off (any case) and JSON-grammar
  numbers. Leading zeros and integers beyond 64 bits stay text.
- A repeated section follows `duplicate_keys`: a failure, else merged (`merged_sections`).
- `bracket_arrays`: `key[] = v` appends to `key`. `allow_no_value=false` rejects bare keys.
- No meaning is given to `[DEFAULT]`, `%(name)s`, `${...}`, `include` or a trailing backslash; the
  text is kept.

Write. Keys first, then a section per top-level object (also per element of a top-level array that
holds objects: `[users.0]`); deeper levels are flattened. Values are quoted only when needed
(surrounding white space, a leading quote, control characters). Multi-line text is written as
tab-indented lines when that reads back exactly, else as `"...\n..."` (`indented_lines=false`: always).
Keys that hold `=`, `:` or start like a comment or header are double-quoted (`quoted_names`):
configparser does not read those. `quote_all`, `compact`. A section name that is empty, has a
control character or would close early is `unsupported_name`. A first key that starts with U+FEFF is quoted
(escaped in properties), so it is not read back as a byte order mark.

## Java properties

Read: `java.util.Properties.load`: `=`, `:` or white space separators, `#`/`!` comments,
continuations, `\t \n \r \f \uXXXX`, any other escaped character stands for itself. Malformed `\u` is
`invalid_escape`; an unpaired surrogate, which UTF-8 cannot carry, is `invalid_unicode`. One JDK quirk
is not reproduced: a file ending in a line with only a backslash yields an empty key there, nothing here.
Dotted keys stay flat.

Write: the exact line `Properties.store` writes, without its date comment; `ascii=false` writes UTF-8
instead of `\uXXXX`.

## dotenv

Read: python-dotenv's grammar: `export` prefix, `KEY=value`, unquoted values up to ` #`, single quotes
(`\'`, `\\`), double quotes (`\\ \' \" \a \b \f \n \r \t \v`, others keep the backslash), line breaks inside
quotes, quoted keys. No interpolation (`references_not_expanded`). `KEY= # note` is empty.
Lines python-dotenv skips with a warning are failures here (`unexpected_text`, `missing_key`,
`unterminated_quote`), so `KEY: value` and shell scripts are rejected. Backtick quotes are plain text.

Write: bare when safe, else single quotes, else double quotes. Names that are not shell identifiers
(dots from flattening) are written and counted; `key_separator` = `underscore` or
`double_underscore` avoids them. `export`, `quote_all`. A NUL is `unsupported_value`.

## Writer options common to all

`flatten` (true; false makes nesting `nesting_unsupported`), `key_separator`, `arrays` = `index`
(`key.0`), `error`, and for ini `repeat`; `null_values` = `empty`, `omit`, `error`, and for ini and env
`bare`. Equal flattened keys are `name_conflict`; NaN and infinity `non_finite_number`; bytes become
base64. Numbers, booleans, flattening, nulls and dropped empty containers are counted and set
`lossy_output`. An empty object is `empty_output`.

## Evidence

`tests/ini_tests.cpp`: exact values, every rejection, 6000 random round trips, truncation at every
prefix, 20000 seeded mutations through all readers and writers, limits at their boundaries, all options
through the registry. Clean under AddressSanitizer and UndefinedBehaviorSanitizer.

`tests/oracle.py` (by hand; Python 3.13 configparser, javaproperties 0.8.2, python-dotenv 1.2.3,
OpenJDK 21, bash), seed 20261222, no unexplained difference:

- 20000 INI texts against configparser: 17128 equal, 2551 rejected by both, 285 rejected here only
  (text after a header or an empty name; key and section with one name), 36 differ by removed quotes.
- 20000 properties texts against Java: 14963 equal, 4398 rejected by both, 244 unpaired surrogates,
  395 with the final-backslash quirk.
- 20000 dotenv texts against python-dotenv: 10795 equal, 8686 rejected by both; 145 `KEY= # note`
  (fixed in python-dotenv after 1.2.3) and 374 lines naming a variable `export`.
- 5000 written files per format read back equal by configparser (values that need quotes keep them
  there), javaproperties, java.util.Properties and python-dotenv; 5000 properties entries equal the bytes of
  `Properties.store`; 148 dotenv files equal in bash (152 with escapes bash reads differently skipped).

Real files from 37 public repositories (Dolphin, Zephyr, FreeCAD, ReactOS, RetroPie, PHP, Kafka, Hadoop, Elasticsearch,
systemd, Twisted, Laravel, Cal.com, ...), duplicates set to `last`:

- properties: 346 files, all equal to Java.
- env: 83 files, 78 equal, 4 rejected by both (YAML-style, JavaScript, shell), 1 `KEY= # note`.
- ini/cfg: 1238 files, 867 equal to configparser, 21 differ only by quotes removed here, 348 rejected by
  both (Tcl scripts and nagios objects named .cfg, one ISO-8859-1 file, `==` lines), 2 with
  unterminated headers rejected here only. With the default `duplicate_keys=error`, 100 of them (configparser's strict mode) need `last` or `array`.

## Known gaps

1. Comments and layout are not kept; ini to ini rewrites the file.
2. Dotted keys and section names are not expanded back into nested objects.
3. No backslash line continuation in INI (git, Samba): the backslash stays in the text.
4. No windows-1252 or other legacy code pages.
5. No backtick quotes or `KEY: value` in dotenv.
