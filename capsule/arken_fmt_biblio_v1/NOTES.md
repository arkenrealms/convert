# arken_fmt_biblio_v1

Bibliographic references over model kind `data`, shaped as a CSL-JSON array (Citation Style Language
item schema). Family `bibliography`. No third-party code. The JSON bridge carries every item to JSON,
YAML and the other data formats; the two writers accept any data model of that shape (a table row with
`title`, `author` = "Smith, J.; Doe, K." and `issued` = "2020-02-29" works too).

| format id | extensions | media type | read | write |
| --- | --- | --- | --- | --- |
| `bibtex` | `bib`, `bibtex` | `application/x-bibtex` | yes | yes |
| `ris` | `ris` | `application/x-research-info-systems` | yes | yes |
| `csljson` | `csl.json`, `csljson` | `application/vnd.citationstyles.csl+json` | yes | yes |
| `endnotexml` | `endnote.xml`, `endnotexml` | `application/x-endnote+xml` | yes | no |
| `medline` | `nbib` | `application/nbib` | yes | no |

The registry validator rejects a format without an extension, so CSL-JSON and EndNote XML register
compound names that never take `.json` or `.xml` from the generic formats; select them explicitly.

## Model

- Item: `id`, `type`, CSL variables, then `custom`. Numbers are text; dates are `date-parts` (one or two
  dates) with `season` 1-4, `circa` and `literal` for text that is not a date. An open range has a second
  part `[0]` (Pandoc's form). Years before Christ are negative without a year 0 (EDTF `-0043` is -44).
- Source fields without a CSL variable are kept, never dropped silently: `custom["bibtex:<field>"]` (raw TeX
  source), `custom["ris:<tag>"]`, `custom["medline:<tag>"]`, `custom["endnote:<element path>"]`; repeated ones
  are arrays. The report counts them (`fields_kept_as_custom`). The original entry type is kept there when
  the writer would choose another one. An unknown type is CSL `document`.
- Items without an id get first author (or title word) + year, `-2`, `-3` for repeats (`ids_generated`).
- Text encodings: UTF-8 with or without BOM, UTF-16 with BOM, otherwise Windows-1252 (reported). NUL is rejected.

## BibTeX / BibLaTeX

- Read: all entry types, `{}` and `()` entries, braces and quotes with nesting, `#`, `@string` (case-insensitive,
  redefinable; an undefined macro keeps its name and is reported), month macros, `@preamble` and `@comment` skipped,
  text outside entries ignored, entries commented out with `%` skipped, a missing comma between fields accepted and
  counted, entries without key accepted. `crossref` chains (at most 8, cycles end) with BibLaTeX inheritance rules
  (title to booktitle, periodical title to journaltitle; keys, options, pages, abstract, keywords are not inherited)
  and `xdata`.
- Names: `First von Last`, `von Last, First`, `von Last, Jr, First`, `{Corporate}`, `and others` (literal "others"),
  BibLaTeX `family=..., given=..., prefix=...`. The von part is `dropping-particle`; with `options = {useprefix=true}`
  it is `non-dropping-particle`.
- Dates: `date` (EDTF subset: ranges, open ranges, `~ ? %`, seasons 21-24, negative years, time of day ignored) or
  `year` + `month` + `day` ("mar # "~7"", "May--June", "Spring", "c. 1999", "1999/2000").
  A `year`, `month` or `day` that contradicts `date` stays in `custom`; the year `0000` is 1 BC, as in EDTF.
- TeX: accents ``\` \' \^ \" \~ \= \. \u \v \H \c \d \b \k \r \t \h \textcommabelow \horn`` over any argument
  form (composition table `src/accents.inc`, from the Unicode decomposition mappings), the symbol table `symbols` in
  `src/latex.cpp` (letters, quotes, currency, punctuation, Greek, operators, arrows), `--`, `---`, quote ligatures, `~`,
  styles to the CSL tags `<i> <b> <sup> <sub> <span ...small-caps>`, `\enquote`, `\href` (address in parentheses), simple
  `$...$` formulas to text with `<sup>`/`<sub>`. A formula with other commands stays TeX between dollar signs; an unknown
  command stays visible as `\name`; both are counted. `$5 and $6` is money. Capital-protecting braces are dropped and
  counted unless `keep_case_protection=true` (`<span class="nocase">`). Titles are not recased (Pandoc does).
- Write: `dialect=bibtex|biblatex`, `encoding=latex|unicode`, `protect_case`. Citation keys are kept; characters
  that BibTeX forbids become `_`, repeats get `-2` (counted). Dates that year/month/day cannot say also get a `date`
  field. CSL variables without a field are written `csl-<variable>` and read back; `custom` text goes back to its field.
  Characters without a TeX command stay UTF-8 (counted). Nested values are dropped and named in the report.

## RIS

- Read: tags `XX  - ` (one to three spaces), continuation lines, junk before and between records counted, `ER` with or
  without blank; repeated authors, keywords, notes; `PY`/`Y1`/`DA` merged to the most precise date of the same year;
  journal and series tags by type. A record without `ER` before the next `TY` is accepted and counted; at the end of
  the file it is `truncated`.
- Write: CRLF. Variables without a tag become notes `{:variable: value}` (`{:director: Family || Given}`), which the reader
  restores. Particles join the family name, a family name without given name reads back as a literal (counted).

## CSL-JSON, EndNote XML, MEDLINE

- CSL-JSON: arrays, one item, or `references` / `items` wrappers; duplicate names, wrong kinds and malformed dates are
  rejected; impossible dates become `literal` text; unknown members and types are kept and counted.
- EndNote XML: `xml/records/record` or `records/record`; ref-type by name, then number; style runs flattened (bold and italic
  are not kept, `style_runs_flattened`); DTD subsets and undeclared entities rejected.
- MEDLINE: records start at `PMID-` or after a blank line; `FAU` replaces its `AU` short form (counted); the first ISSN is the
  variable. The format has no end mark, so a file cut between fields cannot be recognised as truncated.

## Limits

Registry limits for source, output, model bytes and values; also 200,000 references, 8 MiB per field after macro
expansion, 1,000 distinct fields per BibTeX entry, depth 64 for braces, JSON and XML. 8 MB worst-case inputs
(unclosed math, nested accents, `@` floods, macro doubling, crossref chains) finish within 2 s.

## Evidence

- Tests: 64,128 checks: exact models for each format, every table character and U+00A1-U+024F, U+1E00-U+1EFF, Greek,
  Cyrillic and operators through the writer and back in four modes, every rejection, limits at the boundary, every
  truncation prefix and 3,000 seeded mutations per sample to all three writers (each output must be read
  again). Clean under AddressSanitizer and UBSan, corpus included.
- Corpus (`arken-fmt-biblio-biblio_tests --corpus DIR`), files of retorquere/zotero-better-bibtex, JabRef/jabref,
  citation-js/citation-js, inukshuk/bibtex-ruby, sciunto-org/python-bibtexparser, ropensci/refmanageR, plk/biblatex,
  jgm/pandoc, MrTango/rispy, biopython/biopython:

  | format | files | read | references | round-trip differences |
  | --- | --- | --- | --- | --- |
  | bibtex | 337 | 324 | 22302 | 14 |
  | csljson | 24 | 24 | 24465 | 0 |
  | endnotexml | 10 | 10 | 16 | 0 |
  | medline | 9 | 9 | 19 | 0 |
  | ris | 26 | 24 | 43 | 0 |

  The unread BibTeX files are empty or hold no entries (9) or have unbalanced braces, quotes or delimiters (4); the
  two unread RIS files have no `TY` line. The round-trip differences are duplicate citation keys that the
  writer must rename, plus formula or name text that the source had escaped and that becomes readable.
- Oracle, reading: Pandoc 3.1.3 (`-f bibtex|biblatex|ris|endnotexml -t csljson`). On the 11,331 references that both
  read in the zotero-better-bibtex tests: author 11,084 of 11,092, issued 11,183 of 11,189, DOI 9,443 of 9,466 (Pandoc
  keeps `doi:` prefixes), volume 9,698 of 9,705, page 10,012 of 10,022, container-title 10,279 of 10,286. The titles that differ (552)
  were sampled, not all examined: Pandoc loses `\textendash` text and leaves formulas as TeX. Known deliberate differences: no URL is invented from arXiv
  or JSTOR ids, `maintitle` is the container and not the title, "A and B" publisher lists are not split.
- Oracle, writing: 5,324 references of 368 files written as BibTeX were parsed by bibtexparser 2.1 without failed
  blocks and by Pandoc (titles 4,620 of 4,645, pages and DOIs all equal; it refuses three files, one of them after hanging on
  a self-referencing crossref), and as RIS by rispy 0.10 (titles, author counts, volumes and DOIs
  all equal). Pandoc rejects keys and entry types outside ASCII letters that the source already had.

## Known gaps

1. EndNote XML and MEDLINE cannot be written; EndNote styles (italic, superscript) are flattened.
2. BibLaTeX data annotations, `part`, `origlanguage`, `editora` roles, `@set` and related entries stay raw in `custom`.
3. Formulas beyond symbols, sub- and superscripts stay TeX.
4. `Family, Given` in RIS loses the particle split; suffixes of names in extension notes are dropped (reported).
5. PubMed XML, Web of Science tagged text and EndNote `.enw` are other formats and are not read.
