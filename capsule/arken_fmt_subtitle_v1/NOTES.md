# arken_fmt_subtitle_v1

Subtitle and lyrics formats over the model kind `subtitle`
(`capsule/arken_file_conversion_v1/models/subtitle.hpp`). No third-party code.

| id | extensions | read | write |
| --- | --- | --- | --- |
| `srt` (registered elsewhere) | srt | cue-level decoder | cue-level encoder |
| `vtt` (registered elsewhere) | vtt | cue-level decoder | cue-level encoder |
| `ass` | ass, ssa | ASS v4.00+ / v4.00++, SSA v4 | ASS v4.00+ |
| `sbv` | sbv | YouTube SBV | yes |
| `ttml` | ttml, dfxp | TTML1/2, IMSC text, EBU-TT-D, DFXP drafts, Apple Music lyrics | plain TTML1 |
| `lrc` | lrc | LRC, enhanced LRC | LRC |
| `microdvd` | sub | MicroDVD, MPL2, SubViewer 1 and 2 | MicroDVD |

The direct `srt` <-> `vtt` transcoders stay first in the registry. This capsule's route is used
when they reject the file (unsorted cues, blank lines inside cues, loose time stamps) or when an
option such as `shift_ms` or `text_encoding` is given.

## Options

- `shift_ms` (filter, -86400000..86400000): moves every cue. Cues that end at or before zero are
  dropped (`shifted_cues_dropped`), starts before zero become zero (`shifted_starts_clamped`).
- `fps` (microdvd reader and writer, default 23.976): decimal or ratio, 1 to 1000. A rate declared
  in the source (`{1}{1}25`) wins when reading; the report names the rate and its source. For
  microdvd to microdvd it therefore converts from the declared rate to `fps`.
- `text_encoding` (all readers): `auto`, `utf-8`, `windows-1250` .. `windows-1258`, `iso-8859-1`
  (read as windows-1252). `auto` reads UTF-8, UTF-16 and UTF-32 by byte order mark, UTF-16 without
  one by its zero bytes, and the XML declaration of TTML. Other text is rejected (`invalid_text`),
  never guessed.

## Common rules

- Output is UTF-8 with LF line breaks and no byte order mark. CR, CRLF and CR CR LF are read.
- Control characters other than tab, U+FFFE and U+FFFF are dropped and counted. Trailing blanks of
  lines and blank lines around a cue are white space and are not kept.
- Cues without text are dropped (`empty_cues_dropped`); a file without any cue is rejected
  (`no_cues`). Cues are sorted by start, stable (`cues_reordered`). An end at or before the start
  becomes start + 1 ms (`end_times_repaired`): the text survives, but such a cue is not visible.
- Formats without end times (LRC, SubViewer 1, open TTML intervals, `{n}{}`): the end is the next
  later start, else start + 5 s (`end_times_derived`). A TTML file that states ends elsewhere keeps
  open cues to the end of the document: its last end, or 5 s after its last start if later.
- A malformed timing line is a typed failure with its line number (`invalid_timestamp`), because
  its text would otherwise join the cue before it.
- Literal text that a target would read as markup (`<b>` in SRT, `\N` in ASS, `[br]` in SBV, a time
  tag in LRC, ...) gets a U+2060 word joiner after its first character, counted as
  `literal_markup_guarded`; this capsule's readers remove it again. FFmpeg does the same for ASS.

## Profile

- **SRT read**: missing, wrong or separated indices, missing blank lines, blank lines inside cues,
  `,` `.` `:` fractions of any length, blanks in stamps, `->`, hours optional. b/i/u/strong/em, br;
  font, s, span, ruby and `{\...}` codes are dropped and counted (`{\b1}`, `{\i1}`, `{\u1}` apply).
  Unknown tags are text. `\h` and `\N` are text.
- **WebVTT read**: header text, `Language:`; NOTE, STYLE, REGION, identifiers, settings, classes,
  ruby, lang and time tags dropped and counted; the first `<v>` is the speaker, further ones are
  counted (`extra_speakers_dropped`); numeric and the common named character references. Text that
  follows a blank line without timing is dropped and counted, as the specification says. A `<` that
  nothing closes stays text. `X-TIMESTAMP-MAP` is reported, not applied.
- **ASS/SSA read**: any Format order that ends with Text. Bold, italic and underline from the event's
  style, `\b` (weights from 600 are bold), `\i`, `\u`, `\r`, `\rStyle`; `\N`, `\n`, `\h`, `\{`, `\}`.
  Dropped and counted: all other override tags, karaoke tags, `\p` drawings, inline comments, Comment
  and media events, effects, layers, margins, styles, embedded fonts and pictures, other sections.
  Tags inside `\t(...)` do not apply. Write: one Default style, times rounded to 10 ms.
- **SBV**: `[br]` and real line breaks. No formatting exists; tags are text.
- **TTML read**: clock time with fraction or frames and sub-frames, offset time (h m s ms f t),
  frameRate, frameRateMultiplier, subFrameRate, tickRate, dropMode with the smpte time base; begin,
  end and dur on body, div, p and span; par and seq containers; intervals clipped by their parents.
  A paragraph with timed spans becomes one cue per distinct state. Bold, italic and underline from
  attributes, chained style references, nested region styles and inheritance; region begin, end and dur; white space collapses
  unless xml:space is preserve; ttm:agent is the speaker; tts:display none drops text (a single `set`
  to auto times it). Lenient: `12.5`, `1:02.5` and `00:00:01,250` times, missing namespace. Apple Music files
  (`itunes:timing`) use absolute times, and word times are dropped. Dropped and counted: all other
  styling, regions, animation, media and foreign elements. Rejected: wall-clock times, DTD internal
  subsets, undeclared entities, image profiles (`unsupported_variant`).
- **LRC**: `[mm:ss]`, `[mm:ss.x..]`, `[mm:ss:xx]`, `[hh:mm:ss.xx]`, several tags per line, `offset`
  applied, `la` as language, other ID tags in the report as `lrc_<tag>`, word times dropped. A tag
  without text clears the screen. Write: one tagged line per text line and a bare tag where a gap
  follows, so ends survive unless cues overlap.
- **MicroDVD**: `{y:}` / `{Y:}` b, i, u, a leading `/` for italics, `|`; other codes counted. The
  variant is reported. VobSub `.sub` picture streams are rejected (`unsupported_variant`). Write: rate
  on frame 1, whole-line styles only, `|` in text becomes a broken bar (counted).

## Limits

Registry limits for source, output, model bytes and items (cues; XML nodes, at most 1,000,000), and:
1 MiB of text per cue, 99999 hours, 10,000 ASS styles, 10,000 TTML styles, regions and agents, 64 XML
levels, 128 attributes per element, 256 namespaces, 10,000 LRC tags per line, and a work budget for
TTML timing (`complexity_limit`).

## Evidence (22 December 2026)

Tests: exact values for each variant above, exact round trips, every rejection, limits at their
boundaries, inputs built to provoke quadratic time, every prefix and 3,000 seeded mutations of 15
sources, each accepted track written to all seven formats. Clean under AddressSanitizer and UBSan,
as were the corpus runs.

Corpus: files from about 35 public GitHub repositories (libass, jassub, Aegisub, SubtitleEdit,
pysubs2, webvtt-py, pysrt, go-astisub, pycaption, ttconv, imscJS, W3C imsc-tests and ttml2-tests,
shaka-player, mpv, pylrc, ...). Not committed.

| source | read | rejected |
| --- | --- | --- |
| srt 58 | 49 | 5 legacy code pages, 4 not subtitles |
| vtt 197 | 172 | 10 malformed times, 11 without cues, 3 without header, 1 empty (mostly W3C negative tests) |
| ass/ssa 47 | 40 | 7 without dialogue |
| sbv 8 | 6 | 2 invalid on purpose |
| lrc 5 | 5 | 0 |
| sub 7 | 2 | 4 VobSub, 1 not a subtitle |
| ttml/xml 1323 | 632 | 631 without timed text (W3C validation fragments), 49 image profile, 9 bad times, 2 bad XML |

Every accepted srt, vtt, ass, sbv, lrc and sub file was also written to all seven formats.

- pysubs2: all 40 ASS/SSA files agree cue by cue (26,008 cues), both MicroDVD files agree, 37 SRT
  files agree (8,166 cues). In the 7 SRT differences pysubs2 misses cues with loose stamps (5), and
  unknown tags (1) and a repeated text (1) are treated differently.
- FFmpeg 6.1 (text shown over time, through SRT, WebVTT and ASS output): srt 41, vtt 131, ass 26 and
  microdvd 2 agree. Differences examined: FFmpeg returns nothing for files with STYLE blocks,
  2-digit fractions or indented scripts, prints inline comments and drawings, drops repeated cues,
  misreads `[0:1.730]` in LRC and gives its last cue no end. Not every difference was examined.
- ttconv (TTML): 454 files agree, 617 are empty for both, 85 fail in ttconv. 123 differ: nearly all in
  the end chosen for open intervals (ttconv adds 10 s) or in ruby and sheared text (kept here, dropped
  by ttconv's SRT writer), one in nested region references. 41 have text only here (checked by
  title: mostly ruby and hand-made files), 3 only in ttconv (invalid or wall-clock times).

The corpus led to: absolute times for Apple Music TTML, frame counts beyond the rate, `set` display
animation, region times, open ends that last to the end of the document, UTF-32, and a narrower malformed-line test for SBV.

## Known gaps

1. Position, colour, fonts and karaoke timing are never carried (the model has no place for them).
2. No East Asian code pages (GB 18030, Big5, Shift JIS, EUC-KR); convert such text to UTF-8 first.
3. Few real LRC, SBV and MicroDVD files were available; SubViewer and MPL2 rest on written examples.
4. Wall-clock TTML times, image profiles and VobSub are rejected.
5. One speaker per cue: further WebVTT voices lose their name.
6. TTML text whose region conflicts with its parent's region, or that names none although the file
   defines regions, is kept although a renderer would not show it.
7. TTML files that hold several languages come back as one track (`other_language_elements`).
