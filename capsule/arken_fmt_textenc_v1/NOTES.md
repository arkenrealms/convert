# arken_fmt_textenc_v1

Text encoding detection and conversion. Registers one transcoder, `txt` -> `txt`; the `txt` format
itself belongs to the converter and is not registered here. No third-party code is linked.

## Encodings (83)

- Unicode: UTF-8, UTF-16 LE/BE, UTF-32 LE/BE, each with or without a byte order mark.
- ISO-8859-1 to 16 (12 was never published), Windows-874 and 1250 to 1258, KOI8-R, KOI8-U, Mac Roman,
  IBM437, IBM850, US-ASCII.
- Shift_JIS and Windows-31J (cp932), EUC-JP (with JIS X 0212), ISO-2022-JP, GB2312, GBK, GB18030
  (all four-byte codes), Big5 and Windows-950, EUC-KR and Windows-949.
- By name only, never detected: IBM720/737/775/856-858/860-865/869/1125, the other Mac code pages,
  KOI8-T, KZ-1048, PTCP154, TIS-620, HP Roman-8, EBCDIC 037/273/424/500/875/1026/1140.
  IBM852, IBM855, IBM866 and Mac Cyrillic are detected as well.

Names are matched without case and punctuation; IANA names, `cpNNN` and Python's aliases work.

## Options

| option | values | default |
| --- | --- | --- |
| `source_encoding` | `auto` or a name; `utf-16`/`utf-32` take the byte order from the mark or the content | `auto` |
| `target_encoding` | a name; `utf-16`/`utf-32` mean little-endian with a mark | `utf-8` |
| `bom` | `true`, `false`; Unicode encodings and GB18030 only | `false` (`true` for `utf-16`, `utf-32`, `utf-8-sig`) |
| `newline` | `keep`, `lf`, `crlf` (rewrites CRLF, CR and LF) | `keep` |
| `lossy` | `true`, `false` | `false` |

Report: source encoding, confidence (0 to 100, a heuristic, not a probability), method, language model,
closest encoding that would give different text, encodings that would give the same text, characters,
marks removed and written, replaced sequences and characters, look-alikes, decomposed letters, newlines changed.

## Behaviour worth knowing

- Invalid source bytes and unmappable characters are failures that name the position. `lossy=true` replaces
  them (U+FFFD when reading, `?` when writing) and counts both.
- A leading mark of the source encoding is removed. A mark of the opposite byte order is `bom_mismatch`.
- The tables are Python's: Shift_JIS and EUC-JP read 8160/A1C1 as U+301C, Windows-31J as U+FF5E; GB18030 is the
  2000 edition (A8BC is U+E7C7). Characters that Python writes as a look-alike code (the yen sign as 5C in
  Shift_JIS, ...) are written and counted in `look_alike_characters`.
- Windows-1258: precomposed Vietnamese letters are written as base letter and tone mark (canonically equivalent,
  counted); reading does not recompose them.
- EUC-KR eight-byte composed syllables are read; they are not written (few programs read them), so such syllables
  are unmappable in EUC-KR. Use Windows-949.
- ISO-2022-JP also reads the katakana (`ESC ( I`) and JIS X 0212 (`ESC $ ( D`) sets; it writes ASCII, Roman and
  JIS X 0208 only. SO, SI and ESC characters in the text are unmappable there: they would read as code switching.

## Detection

Order: byte order mark; UTF-32 and UTF-16 structure, only when NUL or control bytes rule out 8-bit text;
ISO-2022-JP escapes; ASCII; UTF-8 validity; then statistics over the lines that hold non-ASCII bytes (at most
64 KiB). Each candidate that can decode the whole file costs the bits its text needs under letter-pair models of
44 languages, or character-frequency models of Japanese, Simplified and Traditional Chinese and Korean. If text
that differs is within 7 bits of the best, the result is `ambiguous_encoding` and the message lists the candidates.
If nothing fits it is `unrecognized_encoding`; NULs or many control characters that are not UTF-16/32 are
`binary_data`. 8-bit text with a NUL (NUL-terminated or NUL-separated strings) is `binary_data` as well, not UTF-16;
8-bit text with a stray control character is scored as usual. Damaged UTF-8 and ISO-2022-JP are named, and then
refused with the position. UTF-16 without a mark and without any ASCII or control byte cannot be told from 8-bit text.
Windows-31J, Windows-950, Windows-949 and GB18030 are reported under the narrower name (Shift_JIS, Big5, EUC-KR,
GB2312, GBK) when that reads the same text.

## Rejected

UTF-7, HZ, Johab, Big5-HKSCS, Shift_JIS-2004 and EUC-JIS-2004 (unknown name); ISO-2022-KR, ISO-2022-CN,
ISO-2022-JP-2 and ISO-2022-JP-3 (`unsupported_encoding`). EUC-TW and VISCII are not known either, and detection can
mistake them for GB18030 and Windows-1258. UTF-7 and HZ files are plain ASCII bytes, so detection calls them `us-ascii` and copies them.

## Generated files

Written at authoring time and committed; the build never runs Python.

- `src/tables.inc`, `src/names.inc`: `tools/generate_tables.py`, from the codecs of CPython 3.13.18.
- `src/models.inc`: `tools/train_models.py`. Only statistics are stored. Training text: Django's translation
  catalogues (BSD-3-Clause), the Universal Declaration of Human Rights from wooorm/udhr (MIT) and stopwords-iso (MIT).
- `tests/oracle.inc`: `tools/generate_tests.py`, hashes computed by CPython plus articles 1 to 5 of the Declaration.

## Limits

Source, decoded text and output are bounded by the registry limits, checked while writing. Detection samples
64 KiB; every other pass is linear in the source. The reverse table is built per call (256 KiB).

## Evidence

- **CPython 3.13.18 codecs** (`tools/oracle.py codecs`): every one- and two-byte code of all 83 encodings, every
  EUC-JP three-byte code and EUC-KR composed syllable, 250,400 GB18030 four-byte codes and random UTF-8/16/32
  sequences (6,304,032 decodings), every BMP character plus 5,000 others in each encoding, and 400 generated texts per
  encoding in both directions: no differences outside the deliberate ones listed above.
- **Test suite**: hashes of every table in both directions; five articles of the Declaration in 34 language versions
  and up to 14 encodings each: bytes equal CPython's, 280 of 281 whole texts detected correctly and one undecided
  (Welsh), 140 of 146 single paragraphs correct and six undecided, none wrong. Romanian ISO-8859-16 is excluded there
  (see gaps). These texts are also training text, so the corpus below is the meaningful measure.
- **Files from public repositories** (`tools/oracle.py files`; chardet/test-data and Ousret/char-dataset, not used for
  training; never committed; measured before IBM855 was made detectable and the UTF-16 guards were added): 1,750 files. Same text as under the label 1,670 (95.4 %), refused as ambiguous 62 (3.5 %),
  different text 18 (1.0 %). Costs and thresholds were adjusted while looking at these files, so expect somewhat less
  on others. Shift_JIS, Big5, GB2312, EUC-KR and TIS-620 labels also count as right when read as their Windows or
  GB18030 superset.
- **Second set of public files**, looked at in review only (runk/node-chardet generated corpus, uchardet's tests; 231
  files, 227 with a CPython codec): same text 197, refused 23, different text 7 (short texts of about 200 bytes in Mac Roman, IBM850,
  ISO-8859-14/15/16 and a list of lone Windows-1252 symbols).
- Truncation sweep, 150 seeded mutations and 50 random inputs for each encoding, limits at their boundary, determinism.
- The suite passes under AddressSanitizer and UndefinedBehaviorSanitizer (GCC 13).

## Known gaps

1. Text with few non-ASCII bytes is often ambiguous and then needs `source_encoding`; IBM437/IBM850 with only a few
   accents, and ISO-8859-14 or -4 text, can be read as a neighbouring encoding.
2. Romanian ISO-8859-16 is read as Windows-1250 (letters with cedilla instead of comma): the bytes are the same.
   `closest_other_encoding` in the report shows it.
3. Languages without a model (Kazakh, Tajik, Urdu, ...) and the by-name encodings are not detected; EBCDIC in particular.
4. Rejected encodings listed above.
