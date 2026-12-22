# arken_fmt_doc_v1

Reader for legacy Word 97-2003 binary documents ([MS-DOC]), format id `doc` (`.doc`, `.dot`), media
type `application/msword`, model kind `document`. Decode only, no options, no third-party code. The
container is read by `arken_fmt_cfb_v1`. `src/builder.hpp` writes the registry samples and the test
documents; it is not a product encoder.

## Profile

- Versions: FIB magic `0xA5EC` and nFib 192 or later (Word 97, 2000, 2002, 2003, and `.doc` saved by
  2007 and later or by other software). Templates (`fDot`) read the same.
- Text: piece table with compressed (Windows-1252) and UTF-16 pieces, fast-saved files included. A file without
  a piece table reads as one piece when it is not fast-saved.
- Main story only. Footnotes, endnotes, headers, comments and text boxes are not returned; the
  report gives their lengths (as stored, with their marks). Text in the piece table beyond the stories that the
  header declares is counted too (`unassigned_characters_dropped`).
- Paragraphs: heading levels from built-in Heading 1-9 (7-9 clamp to 6, counted), Title as level 1, outline levels
  in styles or paragraphs, all through the base-style chain (16 steps). List items with level and
  ordered/bullet from the list tables and their overrides, and from Word 6 style list records; an unknown list is a
  bullet. Whitespace-only paragraphs are dropped and counted. Numbers that Word generates are not text.
- Bold and italic: paragraph style, character style, direct and piece properties, with Word's toggle rules. The look
  of a heading's own style is not reported as emphasis.
- Tables: cells from 0x07 marks, rows from row-end properties. Paragraphs in a cell are joined with a
  line feed. Nested tables are flattened into the outer cell (tab between cells, counted). Merged
  cells appear as stored.
- Fields: instruction dropped, result kept, also across paragraphs and nested. `HYPERLINK` becomes a link,
  with `\l` appended as a fragment; bookmark-only links stay text (counted). `SYMBOL` gives its character
  and `MACROBUTTON`/`GOTOBUTTON` their caption. Other fields without a result are counted. Unmatched field marks
  hide nothing: the marks are dropped, the text kept.
- Characters: 0x0B line break; 0x0C thematic break, except a section break that continues on the same
  page (dropped, counted) and inside a cell (line feed); 0x0E line break; 0x1E U+2011; 0x1F dropped (counted);
  picture, drawing, note and comment anchors dropped (counted); other controls dropped (counted);
  unpaired surrogates and noncharacters become U+FFFD.
- Symbol font characters map to Unicode (all of Symbol, common Wingdings). Others stay in the private use
  area (`symbols_unmapped`).
- Revisions: inserted text is kept, deleted text dropped (counted). Hidden text is kept (counted), as the DOCX reader does.
- Macros are never read (`macros_dropped`).

## Rejections

`unsupported_version` (Word 95, 6, 2, 1, Word for DOS, Write), `encrypted` (RC4, CryptoAPI, XOR obfuscation,
encrypted OOXML in a compound file), `wrong_magic` (RTF, HTML or anything else named `.doc`), `not_word_document`,
`corrupt_header`, `missing_table_stream`, `corrupt_piece_table`, `corrupt_formatting`, `corrupt_styles`,
`source_limit`, `text_limit`, `item_limit`, `work_limit`, `field_depth_limit`, `allocation_failed`, and the
compound-file codes of `arken_fmt_cfb_v1`.

Text is never taken from outside its stream. Damage that affects only appearance is tolerated and counted
in `anomalies`: a malformed property record (the rest of that record list is ignored), a style sheet cut
short, broken list tables, a table row without its end mark.

## Limits

Defaults: 256 MiB source, 64 Mi characters, 512 MiB model, 1,000,000 blocks plus cells, 512 MiB of
interpreted property data (repeated references to one property page count each time), field depth 64.
The registry route maps source, model and item limits. No recursion beyond the one permitted indirection into `Data`.

## Evidence

- Tests: every piece size and width combination, all 8-bit codes, styles, lists, nested tables, fields,
  stories, each rejection, limits at their boundary, truncation (every prefix to 1100 bytes, then every
  37), 40,000 seeded mutations, determinism, the registry route.
- Corpus: 552 distinct `.doc`/`.dot` files of apache/poi, apache/tika and LibreOffice/core. 421 are
  read. Rejected: 47 without a compound file (RTF, HTML, Word 2, and LibreOffice's CVE samples, which are
  stored scrambled), 33 of older Word versions, 3 encrypted, 48 damaged or fuzzed.
- Oracle: words compared as a multiset with antiword and catdoc, whichever is closer. Of the 421: 290
  identical; 105 where the oracle only has more (footnotes, headers and text boxes it prints too,
  generated list numbers, `[pic]`, field codes, deleted text); 21 differ, most of those looked at
  through symbols this reader maps, all-caps display or revisions; 5 gave no oracle output. The differing
  files were judged from their word lists, not proof-read. The oracles do not
  verify structure (headings, lists, cells): that was checked by the tests and by eye on a few files.
- AddressSanitizer and UBSan: the tests, the whole corpus, and 4,000 runs of seeded mutations of corpus files without a finding.

## Known gaps

1. Footnotes, endnotes, comments and text boxes are not returned.
2. Word 6/95 files are rejected; they are still common in old archives.
3. No decryption, even with the default password.
4. Cell merges are not described; the model has no spans. Nested tables are flattened.
5. Checkbox and drop-down form fields lose their state; equations and pictures are dropped.
6. Webdings, Wingdings 2/3 and rare Wingdings characters stay unmapped. Generated heading numbers are not reproduced.
7. Compressed text is always Windows-1252, as [MS-DOC] says; files that break this rule read wrongly.
