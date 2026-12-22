# arken_fmt_fb2_v1

FictionBook 2 e-books (`.fb2`), format id `fb2`, media type `application/x-fictionbook+xml`,
family `ebook`, model kind `document`. No third-party code.

## Read

- **XML**: own push reader with an explicit stack. Well-formedness is as strict as Expat's (tags,
  attributes, comments, `]]>`, XML characters) with three leniencies seen in real books: undeclared
  namespace prefixes, white space before the XML declaration, and the HTML 4 character names
  (`&nbsp;`; counted). Elements are matched by local name; namespaces are not checked. The root
  must be `FictionBook` (case-sensitive).
- **Encodings**: UTF-8; UTF-16 LE/BE with or without a mark; from the declaration windows-1250,
  1251, 1252, 1253, 1254, 1257, KOI8-R, KOI8-U, ISO-8859-1 (read as windows-1252), 2, 5, 9 (read as
  windows-1254), 15, and IBM 866. A byte order mark beats the declaration. A file that declares a
  single-byte page but is well-formed UTF-8 with at least 8 multi-byte characters (or with bytes the
  page does not assign) is read as UTF-8 and reported (`encoding_declaration_ignored`); 44 of 1,186
  corpus files are like this.
- **Mapping**
  - `book-title`: heading 1. Authors: one paragraph ("First Middle Last" or the nickname, comma separated).
  - Body title: heading 1; left out when it repeats the book title exactly (`duplicate_titles_merged`).
    Section titles: heading 1 + section depth, capped at 6 (counted). Lines of a title are LF.
  - `p`, `text-author`, `date`: paragraph. `subtitle` and poem/stanza titles: bold paragraph (a
    subtitle is often just `* * *`, so it is not a heading).
  - Inside `epigraph`, `cite` and a section `annotation`: block quotes. Tables there stay tables.
  - `stanza`: one paragraph, one line per `v`.
  - `empty-line`: a thematic break between two blocks; repeats and those beside a heading, in quotes
    or at the ends collapse (`empty_lines_collapsed`).
  - Paragraphs whose whole text is `code`: consecutive ones form one code block with white space
    kept. Other `code` is plain text (`inline_code_as_text`).
    White space between two `code` elements of such a line becomes one space.
  - `strong`, `emphasis`; `a` with an external target up to 4,096 bytes, exactly as authored
    (the serializers decide which schemes become links). Internal links keep their text (counted).
  - `table`: colspan/rowspan become empty cells, short rows are padded; both counted.
- **Options**: `include_notes` (default false) appends second and later bodies named `notes`,
  `comments` or `footnotes` under a level-2 `Notes` heading, each note's title in bold before its
  text. `include_annotation` (default false) puts the book's annotation after the authors as quotes.
- **Dropped and counted**: images, their descriptions, binaries (never decoded), notes and the
  annotation by default, other metadata, stylesheets, sub/sup/strikethrough/style formatting,
  empty paragraphs, external links without text, unknown children of the root. Notes outside any
  section count as one note.
- **Damaged structure** in well-formed XML is read through, never lost: text outside a paragraph
  becomes a paragraph, unknown elements are transparent, elements in the wrong place only break
  lines; each is counted.

Rejected: malformed or truncated XML, any DOCTYPE (`doctype_rejected`), other entities
(`unknown_entity`), other encodings, unassigned bytes, forbidden control characters, other roots, no
body (`missing_body`), no text at all, even with empty tables or code (`no_text`), and zipped `.fb2.zip` books (unpack first).

Limits: source, model bytes and blocks from the registry; 256 open elements; 64 attributes; 1,024
table columns; 1,000,000 table cells per book after expansion.

## Write

FictionBook 2.1, UTF-8, valid against the published schema.

- A leading level-1 heading is the book title and the body title. Other headings open nested
  sections; levels are relative, so skipped levels close up (`heading_levels_changed`). A section
  holds text or sections, never both, so text before a subsection gets an untitled section.
- List items are paragraphs with a marker (`•` or a number, four no-break spaces per level).
  A paragraph with line breaks is a poem (blank lines split stanzas). Block quotes are `cite`; a
  thematic break is `empty-line`; code is one `<p><code>` per line; line breaks in table cells
  become spaces. Code language labels have no place in FictionBook (`code_languages_dropped`).
- Links: http, https, ftp, mailto; others keep their text (counted).
- Options `title`, `author` (written as the nickname), `language` (default `und`). Without an author
  the required element is empty. Genre is `unrecognised`. The id is a hash of the content; the date
  is empty.

## Evidence

- `tests/fb2_tests.cpp`: 65,281 checks: exact models, every rejection, limits at their boundaries,
  span/nesting/link bombs, truncation at every byte, 60,000 seeded mutations (each readable result
  is re-encoded and re-read), determinism, the registry route. Also clean under ASan and UBSan.
- `tests/oracle.py` (manual, not in CTest) derives title, authors, headings with levels, all text in order, bold/italic
  character counts, links, tables and image counts from Python's `xml.etree` and compares them;
  it re-reads each written book and validates it with lxml against `FictionBook.xsd` of gribuser/fb2.
- Corpus: 1,186 distinct `.fb2` files from about 150 public GitHub repositories. 987 read, with no
  difference from the oracle (170.7 million characters, 36,325 headings, 10,157 links, 72 tables) and
  987 of 987 written books schema-valid. 199 rejected: 140 FBReader help templates with
  `&FBReaderVersion;`, 18 malformed, 2 truncated, 4 with invalid bytes, 16 other files named `.fb2`,
  7 with a DOCTYPE, 11 test files without text, 1 over 64 MiB.
- The corpus prompted: UTF-8 behind a windows-1251 declaration, and undeclared `l:`/`xlink:` prefixes.

## Known gaps

1. No image reaches the output; the document model has none.
2. `.fb2.zip` is not opened.
3. Bare `&` and stray control characters are rejected, not repaired, as in Expat.
4. Metadata other than title and authors (series, date, language, translators) is only counted.
5. Superscript, subscript and strikethrough become plain text; internal and note links are text.
6. Writing then reading merges adjacent code blocks and splits a paragraph at a blank line.
