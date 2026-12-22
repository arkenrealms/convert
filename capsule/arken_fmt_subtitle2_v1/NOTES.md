# arken_fmt_subtitle2_v1

Broadcast and web caption formats over the `subtitle` model (see
`capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`). No third-party code.

| id | format | extensions | read | write |
| --- | --- | --- | --- | --- |
| `scc` | Scenarist closed captions (CEA-608) | `scc` | yes | yes |
| `sami` | SAMI | `smi`, `sami` | yes | yes |
| `ytjson` | YouTube json3 | `json3` | yes | yes |
| `ytxml` | YouTube timedtext srv1, srv2, srv3 | `srv3`, `srv2`, `srv1` | yes | no |
| `subviewer` | SubViewer 2.0 | `subviewer.sub`, `subviewer` | yes | yes |
| `ebustl` | EBU STL (Tech 3264) | `ebu.stl` | yes | no |

**Extensions.** The assembled registry rejects a format without an extension, so the formats that
were to have none carry unambiguous ones. The plain `.stl` (3D models) and `.sub` (MicroDVD,
VobSub) are **not** registered: such files need `input_format`, or no extension so that the content
sniffer decides. `ebustl` is registered last and sniffs the header block (`STLnn.01`).

## Options

- `shift_ms` (every reader, -86400000..86400000): added to every time. Cues that end at or before
  zero are dropped, cues that straddle zero are clipped; both are counted.
- `scc` read: `channel` 1 or 2. `scc` write: `lossy`, `drop_frame`.
- `sami` read: `language` (class name or language tag), `encoding`, `allow_truncated`.
- `subviewer` read: `encoding`. `ebustl` read: `times` = `relative` (default) or `absolute`.

## Profile

**All readers.** Cues are sorted by start. A missing end becomes the next later start, at most 4 s
away (`derived_end_times`). Blank lines, control characters and outer blanks are removed.

**SCC read.** Header `Scenarist_SCC V1.0`; `:` non-drop and `;` (`.`, `,`) drop-frame time codes;
one byte pair per 1001/30 ms frame, so a command deep in a line takes effect at its own frame. A
15 x 32 screen model with hidden and shown memories runs pop-on, roll-up (RU2-4) and paint-on, with
backspace, delete to end of row, tab offsets, preambles, mid-row codes (one blank column), standard,
special and extended characters, redundant commands sent twice or once. Each roll-up row becomes one
cue that lasts until the next row starts. Paint-on cues hold the whole screen. Colours, positions,
flash, background, XDS, text mode and the other channel are dropped and counted. Parity is not
enforced, only counted. 0x27 reads as `'`. Time codes that decrease, frame 30 and malformed hex are
failures. Text mode keeps its own cursor, so a roll-up row resumes after it. A doubled command may continue
on an adjoining line. Text loaded but never shown is counted (`captions_never_displayed`).

**SCC write.** Pop-on, channel 1, odd parity, doubled commands, wrap at 32 columns, centred on the
bottom rows, italics and underline. Extended characters follow a fallback character. Characters
outside the sets are `unsupported_character` unless `lossy=true` (accents, dashes and similar are
approximated, others become `?`). A curly apostrophe always becomes `'` (counted). More than 15 rows
is `too_many_rows`. Loading runs before the start time; when line 21 is too slow the caption is
late (`captions_delayed`, `maximum_delay_ms`). Load, erase and flip each start a line, because
FFmpeg times a whole line by its first frame. Overlapping cues merge. Times end before 24 hours.

**SAMI read.** Tag soup, optional end tags, style sheet `lang`, `lang` on P, one track per class,
`ID=Source` paragraphs as speaker, `End` attributes, SYNC blocks out of order, named and numeric
entities, CSS italic, bold and underline. UTF-8, UTF-16 (with or without mark), Windows-1252 by
option. A file without `</BODY>` and `</SAMI>` is `truncated` unless `allow_truncated=true`.

**EBU STL read.** Header code pages 437, 850, 860, 863, 865; 24, 25, 30 and 50 frames per second
(30 is exact, not 29.97); ISO 6937 with combining diacritics, ISO 8859-5, -6, -7, -8 text; extension
blocks; cumulative sets as one cue per screen state; comment, user-data and zero-duration blocks are
dropped and counted. Bytes 0x24 and 0xa4 both read as `$`. Times are relative to the programme start
code unless a cue precedes it. Fewer blocks than declared is `truncated`; other frame rates and code
pages are typed failures.

**YouTube.** json3: `wireMagic` `pb3`, pens for bold, italic, underline; window events, blank append
events and word times counted. XML: srv1 and srv2 unescape twice, srv3 once; DOCTYPE is rejected.
Overlapping automatic captions keep their times (`overlapping_cues`).

**SubViewer.** `[br]`, `{\b1}`, `{\i1}`, `{\u1}`; header fields dropped and counted; three-digit
fractions (SBV) are rejected. A literal `[br]` in text cannot be escaped (`literal_break_markers`).

## Limits

64 MiB source and output, 512 MiB model, 1 000 000 cues, 65 536 characters per cue, 64 open tags or
elements, 256 SAMI classes, 4096 pens. Hostile 60 MB files of each text format finish or fail in
1 to 4 CPU seconds. SCC, SAMI and SubViewer are line oriented: a file cut between two captions
cannot be told from a complete one (SAMI shows it by the missing end tag).

## Evidence

`tests/subtitle2_tests.cpp`: 65 906 checks, including every sample cut at every byte, 4000 seeded
mutations per sample (whatever decodes is also sent through all four writers), limits at their
boundaries, determinism, and all registry routes. Also run clean under AddressSanitizer and UBSan.

Real files (public GitHub clones: ttconv, go-astisub, caption-inspector, pycaption, CCExtractor,
SubtitleEdit, mantas-done/subtitles), 72 files:

- 61 `.stl`: 56 read. Two are Spruce STL (`wrong_magic`), two have no visible text, one declares
  1144 blocks and holds 2 (`truncated`). Against ttconv 1.2.3: same cue count, times within a frame,
  and text equal up to blanks at teletext codes, the reading of 0xa4, and ttconv moving an
  overlapping cue.
- 8 `.scc`: all read. Plan 9 (664 cues) and the SubtitleEdit file (74): text equals pycaption
  2.3.17; times within 100 and 160 ms (pycaption approximates drop-frame). FFmpeg 6.1 agrees on
  Plan 9 up to its curly apostrophes; it times by line and has no 1001/1000 correction otherwise.
- 3 SAMI: all read; pycaption example.sami (1847 cues) equals pycaption and FFmpeg.
- pycaption's own 144 SCC and 31 SAMI test strings: differences are pycaption splitting captions by
  position, and appending where a real decoder overwrites (see gaps).

Writers, from the 1847-cue SAMI file and the 664-cue SCC file: SCC read back by FFmpeg and pycaption
gives every cue with equal text, times within 100 ms apart from the reported delays; SAMI equals
FFmpeg and pycaption exactly; SubViewer equals FFmpeg, except that FFmpeg skips a caption that
begins with `[`; json3 equals Python's `json`. The YouTube readers have no public corpus here: they
were checked against generated json3 and documents shaped like SubtitleEdit's tests.

## Known gaps

1. SAMI in CP949, Shift-JIS and other legacy encodings except Windows-1252 is rejected.
2. Live roll-up encoders that repeat a preamble in the middle of a row: the text is overwritten, as
   on a real decoder, and counted (`characters_overwritten`); pycaption appends it.
3. Positions, colours and roll-up windows are not in the model.
4. EBU STL and timedtext XML have no writer. STL 23.98 and 29.97 frame rates are rejected.
5. SCC output does not shorten or drop text to meet the data rate; dense captions run late.
