# arken_fmt_libarchive_v1

Read-only archives through a pinned libarchive reader build, model kind `archive`:

| id | extensions | media type |
| --- | --- | --- |
| `rar` | rar | application/vnd.rar |
| `cab` | cab | application/vnd.ms-cab-compressed |
| `lha` | lha, lzh | application/x-lzh-compressed |
| `cpio` | cpio | application/x-cpio |
| `ar` | ar, a | application/x-archive |
| `iso` | iso | application/x-iso9660-image |

Decode only, no options. There is no encoder for any of them.

**RAR reading is libarchive's independent BSD-licensed implementation.** It is not derived from
unrar and no unrar code or licence is involved. What it cannot read is listed under RAR below.

## Profile

Rules for every format: paths follow `models/archive.hpp` through the tar capsule's
`archive_rules.hpp` and are rejected, never rewritten; symlinks keep their stored target and are
never followed; hard links become copies within budget; devices, FIFOs and sockets are skipped and
counted; a directory entry named `.` (the archive root itself) is skipped and counted. Separators
that belong to the format (the backslash of CAB and RAR 4, 0xff in LHA) become `/`. Names are read as
UTF-8, or UTF-16 where the format says so, are kept exactly as stored (no normalisation), and never depend
on the process locale. DOS times carry no zone and are read as UTC (`local_times_read_as_utc`).

### RAR
- RAR 5: stored and all five methods, dictionary up to 64 MiB, solid archives, delta/x86/ARM filters,
  CRC-32 and BLAKE2sp verified, high-precision times, symlinks, hard links and file copies (both become
  copies), Windows junctions (become symlinks, counted), old file versions (named `name;N`).
- RAR 2.9 to 4.x: stored, LZSS, PPMd and the standard filters; CRC-32 verified. Stored files of older versions too.
- Not readable, each a typed failure: encrypted files or headers (`encrypted`), any volume of a multi-volume
  set (`multi_volume`), **solid RAR 4 archives** (`solid_archive`), RAR 1.5/2.x compression
  (`unsupported_compression`), custom RAR VM filter programs (`unsupported_filter`), RAR 5 dictionaries above 64 MiB
  and the RAR 7 extension (`dictionary_limit`), self-extracting executables (`wrong_format`), RAR before 1.50
  (`unsupported_variant`), RAR 2.x archives with an archive comment inside the main header (`checksum_mismatch`).
- Dropped and counted: `comments_dropped`, `alternate_streams_dropped`, `service_records_dropped` (recovery records, ACLs, ...).

### CAB
Stored, MSZIP and LZX; block checksums verified where present; UTF-8 names. Rejected: Quantum
(`unsupported_compression`), cabinet sets (`multi_volume`), InstallShield (`unsupported_variant`), cabinets
embedded in another file (`wrong_format`), 8-bit names that are not UTF-8 (`invalid_path_encoding`).

### LHA
Header levels 0 to 3, methods lh0, lz4 (stored), lh5, lh6, lh7 and lhd; header sums/CRCs and data
CRC-16 verified. Rejected: lh1, lh2, lh3, lh4, lhx, lzs, lz5 (`unsupported_compression`), pm* (`wrong_format`), names
that are not UTF-8 or UTF-16, such as Shift-JIS (`invalid_path_encoding`). A missing final zero byte is reported;
file comments (Amiga notes after the name, extended headers 0x3f and 0x71) are `comments_dropped`.

### cpio
newc, newc with checksum (verified here; libarchive does not), odc, old binary in both byte orders, afio large
headers. Hard links are joined by device and inode, whether the bytes sit with every link or only the last.
The `./` prefix that RPM payloads and some writers carry is `dot_segment_path`, as in the tar capsule. Compressed
cpio (`.cpio.gz`) and `.rpm` are not cpio here. Anything after the trailer (a second archive) is `trailing_bytes_ignored`.
Text after the NUL of a name or link target, and a directory with data, are `invalid_header`.

### ar
Common, GNU/SVR4 (`//` table) and BSD (`#1/N`) names; symbol tables skipped and counted. Thin archives are
`unsupported_variant`. Static libraries with two members of one name are `duplicate_path`. The format has no end
marker: a file cut exactly between two members cannot be told from a complete one; a cut anywhere else is `truncated`.

### ISO 9660
Rock Ridge (names, modes, owners dropped, links, relocated directories, continuation areas), else Joliet, else plain
names (version suffix removed), multi-extent files, zisofs. Entries come in the order of their data on the image. A UDF file system
or El Torito record beside it is reported, not read. Not read: UDF-only images, High Sierra, raw 2352-byte sectors, later
sessions, images below 48 KiB.

### Limits
Source, entry count, bytes per entry and total model bytes (entry records, names and data) come from the registry
limits. A declared size is checked before anything is unpacked, output is bounded again block by block, and a
file must expand to exactly its declared size (`size_mismatch`). Working memory outside the model: at most two RAR 5
windows (128 MiB) or one PPMd heap (256 MiB, touched as used),
or the pending ISO directory records (up to about 13 times the image size for an image of nothing else). Failures name the entry number, never a path or library text.

## Container scan

`src/scan.cpp` walks RAR blocks, the CAB header, newc and ar members, LHA headers (comments only) and ISO volume descriptors before libarchive runs, because
libarchive (a) ends quietly on some truncated RAR files, (b) reads the first volume of a set as far as it goes, (c) skips
service records without a word, (d) never verifies newc checksums or the CRC of stored RAR 4 files,
(e) takes an ar file cut inside a member header for a complete one. The number of entries
libarchive returns must match the scan.

## Third-party code

`libarchive-3.8.8-v1` (BSD-2-Clause; its BLAKE2 files are CC0/OpenSSL/Apache-2.0, PPMd is public domain), `cmake-source`,
depends on `zlib-1.3.1-v1` (MSZIP, zisofs, CRC-32). Replaced files, every change marked `ARKEN`:

- `CMakeLists.txt`, `build/cmake/config.h.in`: 24 sources (core and the seven readers), fixed configuration. No filters,
  writers, disk access, child processes, tools, tests, ACL, xattr, iconv, OpenSSL, Nettle, libxml2, expat, LZO, lz4, zstd, bzip2, lzma.
  `mktime`/`localtime_r` are `timegm`/`gmtime_r`.
- `archive_string.c`: the multibyte charset is always UTF-8 (built-in conversion); no NFC/NFD rewriting of names.
- `archive_read_support_format_cpio.c`: no linked list search per hard link (quadratic); the capsule joins links;
  names and link targets with text after their NUL fail instead of being cut there.
- `archive_read_support_format_lha.c`: level 1 to 3 headers of Amiga and Atari writers (attribute byte other than 0x20) are accepted.
- `archive_read_support_format_rar.c`: no shift of negative values in the audio filter (undefined behaviour the corpus reached under
  UBSan); filter channel counts are capped at the block length instead of counting to 2^32.
- `archive_read_support_format_rar5.c`: checksums of stored files are verified (upstream never does); outside solid archives the
  window is at most twice the file length, so 900,000 tiny files take seconds rather than clearing gigabytes each time.
- `archive_read_support_format_iso9660.c`: zisofs blocks of zeros at the end of a file are produced, and the last one is cut to size;
  files are links only when serial number, position and size agree (pycdlib numbers every file 0, and all came out empty); a relocated
  directory that is not found, over 50 million steps joining them, and a record running over its sector end are failures.

## Proof

`tests/libarchive_tests.cpp` (no arguments): hand-built samples and archives for every variant and rejection above, limits at
their exact boundary, every prefix of the small archives, 101 archives by the original tools from the pinned libarchive source
tree (decoded in memory; listing CRC, 60 prefixes each), 30,000 seeded mutations, time zone and locale independence, link joining at 200,000 entries,
registry route to tar.

`tests/archive_oracle.py` (manual): 7z 23.01, unar, lhasa, cabextract, GNU cpio, GNU ar and xorriso extract the same
files; paths, bytes and link targets must agree with the capsule.

Corpus: 630 archives (libarchive's own test archives; markokr/rarfile, ssokolow/rar-test-files, adamhathcock/sharpcompress,
fragglet/lhasa, jca02266/lha, kyz/libmspack, cavaliergopher/cpio, blakesmith/ar, kdomanski/iso9660, diskfs/go-diskfs,
barneygale/isoparser, u-root; and 17 made here with cpio, ar, genisoimage, xorriso, mkzftree, gcab and bsdtar), last run:

| | archives | accepted, equal to an oracle | accepted, other | rejected |
| --- | --- | --- | --- | --- |
| rar | 225 | 79 | 9 | 137 |
| cab | 104 | 15 | 0 | 89 |
| lha | 231 | 154 | 0 | 77 |
| cpio | 33 | 16 | 0 | 17 |
| ar | 6 | 6 | 0 | 0 |
| iso | 31 | 26 | 0 | 5 |

- The nine "other": six RAR 5 archives neither 7z nor unar extracts in full on this host (their checksums are verified by the reader),
  two whose old versions are named `name;N` here and otherwise by the oracles, one with a Windows junction the oracles rewrite.
- Most rejected files are what the profile excludes (78 volumes, 36 encrypted, 9 solid RAR 4, 50 unsupported methods) or deliberately
  malformed regression files. Readable elsewhere but not here, beyond the lists above: LHA level 2 headers of Atari lharc (their
  header CRC does not match), lhark's own lh7, one ISO whose relocated directories do not sit under `rr_moved`, names with a backslash.
- Found through the corpus and fixed: empty files in solid RAR 5 archives, unverified stored files, RAR 2.x data decoded as RAR 2.9,
  Amiga LHA headers, zero blocks in zisofs, a `./` that libarchive puts before ISO names whose root record is called `.`.

AddressSanitizer and UndefinedBehaviorSanitizer: the test executable and a listing of all 630 corpus archives are clean.

## Known gaps, by likely impact

1. Solid RAR 4 archives (libarchive has no support).
2. `./`-prefixed cpio (RPM payloads) and `ar` libraries with repeated member names, which the archive model excludes.
3. Names in legacy character sets (Shift-JIS LHA, code page CAB, KOI8 cpio): no conversion tables, no option to choose one.
4. LHA lh1 (common before 1990) and LArc methods; Quantum cabinets.
5. Volumes, encryption, self-extracting files, UDF-only images.
