# arken_fmt_playlist_v1

Playlists and cue sheets, registry family `playlist`, model kind `table`
(`arken_document_extraction_v1/tabular.hpp`, header only). No third-party code.

| id | extensions | media type | read | write |
| --- | --- | --- | --- | --- |
| `m3u` | m3u, m3u8 | audio/x-mpegurl | yes | yes |
| `pls` | pls | audio/x-scpls | yes | yes |
| `xspf` | xspf | application/xspf+xml | yes | yes |
| `wpl` | wpl | application/vnd.ms-wpl | yes | yes |
| `asx` | asx, wax, wvx | video/x-ms-asf | yes | yes |
| `cue` | cue | application/x-cue | yes | yes |

## Table layout

The first row is always the header.

- Every format: `location`, `title`, `artist`, `album`, `duration_seconds`.
- CUE adds `track`, `index_time`, `file`.

`duration_seconds` is a plain decimal number (at most nine fraction digits), empty when unknown.
`index_time` is the INDEX 01 position as `mm:ss:ff`: minutes, seconds and frames of 1/75 s.
In a cue sheet `location` and `file` are both the name in the FILE line, so a cue sheet converts
to the other playlists; such a playlist names the same file once per track, and the start times
are counted in `index_time_dropped`.

Writers find columns by name, ASCII case-insensitively and in any order, and require only
`location` (`missing_location_column` otherwise). Cells of other columns are counted
(`other_cells_dropped`); rows without any content are skipped (`empty_rows_skipped`); rows with
content but no location are dropped and counted, except in XSPF, where a location is optional. When
that leaves no row at all the conversion fails (`no_entries`, `no_tracks` for CUE).

Locations are data. They are never opened, resolved, decoded or normalised: percent-escapes,
backslashes and relative paths stay as written (outer white space is trimmed). A base (`BASE` in
ASX, `xml:base` in XSPF) is reported, not applied.

## Readers

Report entries that count something appear only when the count is not zero.

**Text** (M3U, PLS, CUE, ASX). A byte order mark decides (UTF-8, UTF-16); otherwise UTF-8 when the
bytes are valid UTF-8, else Windows-1252. The five bytes Windows-1252 leaves undefined mean the
text is something else (often Shift_JIS) and give `unsupported_encoding`. NUL and control
characters give `not_text`. LF, CRLF and CR line ends. The `encoding` report entry names the
result; the `encoding` option forces it for M3U, PLS and CUE.

**M3U.** Plain and extended. `#EXTINF` with whole, fractional or clock durations (-1 is unknown),
`key="value"` attributes with commas inside quotes, `artist - title` split at the first ` - `
(option `split_artist`), `#EXTART`, `#EXTALB`, `#PLAYLIST` (report `playlist_title`), `#EXTENC`.
`#EXTART` wins over the split. A single `#EXTALB` or `#EXTART` ahead of the first entry describes
the whole list. Attributes, other directives (`#EXTVLCOPT`, `#KODIPROP`, `#EXTGRP`, ...) and
comments are counted. A list that describes a track but holds no location is `truncated`. Any HLS tag of RFC 8216 makes the source an HLS manifest: `hls_manifest`,
naming media or master. Markup and PLS under an M3U name are `wrong_format`.

**PLS.** `[playlist]` with `FileN`, `TitleN`, `LengthN` in any order and case, ordered by N; gaps,
a wrong or missing `NumberOfEntries` and lines ahead of the section are tolerated and counted. The
first value of a repeated key stands. Without any `FileN` only a declared `NumberOfEntries=0` is an empty
list; anything else is `malformed_playlist`.

**XSPF.** Versions 0 and 1, any namespace prefix, also without the namespace (counted). Strict
XML. First `location` of a track; alternates, annotations, `trackNum`, other fields and extensions
are counted. Tracks without a location are kept as rows with an empty location.

**WPL.** `media` (also `audio`, `video`, `ref`) with `src`, `trackTitle`, `trackArtist`,
`albumTitle`, `duration` in milliseconds. Strict XML except that a bare `&` is text. An auto
playlist without media entries is `unsupported_variant`; with entries, its rules are counted.

**ASX.** `ENTRY`/`REF` with `TITLE`, `AUTHOR`, `DURATION` and a `PARAM` named `Album` or
`WM/AlbumTitle`. Case-insensitive, unquoted attributes, bare `&`, unclosed elements, `REF` outside
an entry. The first `REF` is the location, alternates are counted. `ENTRYREF` becomes a row, never
followed. Also the `[Reference] Ref1=` form that Windows Media servers send. A metafile without a
closing `</ASX>` is `truncated`; anything after it is counted (`content_after_end_dropped`).

**CUE.** One row per TRACK. `TITLE` and `PERFORMER` of the track, else the disc's performer; the disc
title is the album; both may be set again after a later FILE line. INDEX 01 decides which file a
track belongs to, so sheets whose FILE line stands between INDEX 00 and INDEX 01 read correctly.
`duration_seconds` is derived (to the millisecond) from the next INDEX 01 of the same file; the
last track of a file has none. Quoted text runs to the last quote of the line; words after it are
counted (`text_after_quotes_dropped`). An unquoted FILE name may lack the type. REM, CATALOG, ISRC,
FLAGS, SONGWRITER, PREGAP, POSTGAP, CDTEXTFILE, other indexes, unknown lines, non-WAVE file types and
non-AUDIO tracks are each counted.

XML: own iterative reader; no DTD (`doctype`), only the five predefined entities and character
references. UTF-8, UTF-16 with a byte order mark, and declared ISO-8859-1 or Windows-1252.

## Writers

UTF-8, LF line ends, deterministic. `playlist_title` (all but PLS) sets the list's title.
Every writer is registered as lossy: no format holds every column.

- M3U: extended by default; whole-second durations; `#EXTART` only where the display name alone
  would be split differently; `#EXTENC:UTF-8` when the text is not ASCII. `extended=false`
  writes bare locations. A location that starts with `#` gets `./` in front (counted).
- PLS: version 2, whole seconds; the title is `artist - title`; album is counted.
- XSPF: version 1, milliseconds, `trackNum` from `track`. A location that is not a URI is written as
  it is and counted (`locations_not_uris`).
- WPL, ASX: as read above.
- CUE: 1 to 99 tracks (`track_limit`, `no_tracks`). Without an index time a row starts its own FILE
  at 00:00:00 (`index_times_defaulted`); decimal seconds are accepted as an index time. Values
  shared by every row become the disc's PERFORMER and TITLE; an album that differs per row is counted.
  A double quote in a title becomes `'` (counted). The file type follows the extension.

A line break or control character in a location is `unrepresentable_location` in every format, and
so is a double quote in a cue sheet; in free text it becomes a space (counted) in the line formats.

## Limits

Source and output 64 MiB, model 512 MiB (or the registry's, when lower), 250,000 entries, 64 KiB per
field, 64 levels of nesting, 64 attributes per element, 64 namespace bindings, playlist title 1 KiB.
Text in the report is clipped to 256 bytes.

## Qualification

`tests/playlist_tests.cpp`: exact expectations for every variant and rejection, writer text, round
trips, limits at their boundary, every prefix of every sample, 42,000 seeded mutations (whatever is
read is written to all six formats and read again), and all sample routes through the registry.

`tests/oracle.py` holds reference parsers written separately with Python's standard library
(`xml.etree`, `html.parser`, `re`). CTest runs it on 240 generated files (all six formats, 1,440
conversions read back). ffmpeg does not read these formats as playlists.

Real files, from public repositories (totem-pl-parser, xplayer-plparser, Clementine, Amarok, Quod
Libet, Mopidy, DeaDBeeF, flacon, libcue, whipper, CUETools.NET, atldotnet, PlaylistsNET, navidrome,
Airsonic, moOde, Kodi, Rhythmbox, beets, m3u8, iptv-org, Free-TV); never committed:

| | m3u | pls | xspf | wpl, zpl | asx, wax | cue |
| --- | --- | --- | --- | --- | --- | --- |
| rows equal the reference parser's | 204 | 13 | 18 | 12 | 10 | 181 |
| refused by both | 7 | 2 | 0 | 1 | 2 | 5 |

438 files read and 17 refused: 6 HLS manifests, 1 without any entry, 2 empty PLS files, 1 auto
playlist, 2 ASF media files named .asx, 5 broken cue sheets (one is binary, two hold no command, two
have invalid or repeated index lines). 2,591 conversions of them to all six formats were read
back by the reference parsers. No file read differently.

The same tests and the corpus run are clean under AddressSanitizer and UBSan, and 60 MB hostile inputs for
each reader finish within about two seconds.

An independent review compared 503 M3U files (77,784 entries, mostly iprd) and 150 cue sheets with a second
parser and with `cueprint`, and 6,000 damaged XSPF files with expat. The differences: the syntax inside the XML
declaration and undeclared prefixes of skipped elements are not checked, and `cueprint` names the file of INDEX 00.

The corpus led to these changes: performer and title set again per FILE in multi-file cue sheets,
lines ahead of `[playlist]`, `PlaylistName` in PLS, and counting attributes of the ASX root.

## Known gaps

1. M3U attributes (`tvg-id`, `tvg-logo`, `group-title`, ...), XSPF annotations and track numbers, and
   cue REM/ISRC/FLAGS data are counted, not carried: the column layout is fixed.
2. Legacy encodings other than Windows-1252 (Shift_JIS, GBK, Windows-1251, ...) are not decoded. Those
   that use no undefined Windows-1252 byte are misread as Windows-1252, as the report shows.
3. A line format has no end mark: a file cut between lines reads as a shorter list. PLS reports
   `declared_count_mismatch`.
4. ` - ` in a station or track name is taken for the artist separator unless `split_artist=false`.
5. The cue writer always writes AUDIO tracks and cannot restore pregaps.
6. Bare `ASF <url>` references and Zune `.zpl` are not registered (the WPL reader accepts ZPL content).
