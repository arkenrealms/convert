# arken_fmt_cfb_v1

Reader for Microsoft Compound File Binary ([MS-CFB], OLE2 structured storage), the container of
legacy `.doc`, `.xls`, `.ppt`, `.msg` and `.msi` files and of encrypted OOXML. Format id `cfb`
(`.cfb`, `.ole`), media type `application/x-cfb`, model kind `archive`. No writer, no
third-party code, no options.

## Using it from another capsule

`cfb.hpp` is the whole API. `Open(bytes)` parses the structure; the returned `File` borrows the
bytes, so they must outlive it (passing a temporary vector does not compile). `file.read("WordDocument")`
or `file.read("Storage/Name")` returns a complete stream or a typed error; `find(path, base)`
resolves relative to a storage; `entries()` lists everything depth-first, parents first, with
`children`, class id, state bits and FILETIMEs. Control characters are part of the name:
`"\x05SummaryInformation"` (split the literal when a hex digit follows). Lookup tries the exact name,
then ignores case (ASCII, Latin-1, basic Greek, Cyrillic). Stream damage only fails `read()` of
that stream; structural damage fails `Open()`.

## Profile

- Sector sizes 512 (version 3) and 4096 (version 4); 64-byte mini sectors; FAT through the
  header and chained DIFAT sectors; mini FAT and mini stream; nested storages; a short last sector.
- Version 3 stream sizes use the low 32 bits, version 4 all 64.
- Archive decoding: streams become files and storages directories, in directory order. Control
  characters and `% / \ : * ? " < > |` in names become `%XX` (per UTF-8 byte), `.` and `..` become `%2E`
  and `%2E%2E`, an empty name a lone `%`. Storage modification times are kept to
  the second (`timestamps_rounded` counts those cut). MSI table names
  stay in their stored (CJK-looking) encoding.
- One damaged stream rejects the whole archive: no partial results.

Tolerated and counted (`anomalies()`, report `header_anomalies`): version number that disagrees with
the sector size, mini cutoff other than 4096 (4096 is used), FAT, DIFAT or mini FAT sector counts that
disagree with the chains, FAT sectors not marked as such in the FAT. Unlinked directory entries are
counted (`orphan_entries_skipped`). Unpaired surrogates become U+FFFD (`names_repaired`). Class
ids, state bits, creation times and the root's times are dropped and counted.

Not checked: red-black colours and sibling sort order (lookup does not depend on them), and sectors
shared between two streams (each reads normally; the total is bounded).

## Rejections

`wrong_magic`, `invalid_header` (byte order), `unsupported_version` (other sector or mini sector sizes),
`truncated` (data past the end of the file), `corrupt_fat` (also a FAT
sector listed twice), `corrupt_chain` (cyclic, ends before the
declared size, out of table), `corrupt_directory` (bad type, name length or link, entry reached twice),
`duplicate_path` (archive only), `source_limit`, `sector_limit`, `entry_limit`, `depth_limit`,
`stream_limit`, `allocation_failed`.

## Limits

Defaults: 512 MiB source, 4 Mi sectors, 262,144 entries, 512 MiB per stream, depth 128. The
registry route maps source bytes, items and model bytes; the model budget covers entry records, paths and
stream bytes together. Everything is iterative, and sizes are checked against the file before allocating.

## Evidence

- Tests: a separate writer builds v3/v4, reversed chains, balanced and list-shaped sibling trees,
  a 16 MB DIFAT file, 40,000 siblings; truncation (every prefix to 1100 bytes, then every 257), 40,000
  seeded mutations, limits at the boundary. Also green under AddressSanitizer and UBSan.
- Oracle: olefile (names, storages and CRC-32 of every stream; `--dump`). The generated files, v4
  included, also match (`--emit`), and 7z lists the v4 tree.
- Corpus, 1031 distinct files: apache/poi (793), apache/tika (131), ironfede/openmcdf (45),
  decalage2/oletools (37) and olefile (1), TeamMsgExtractor/msg-extractor (10), mdsteele/rust-cfb (9),
  richardlehane/mscfb (5). 974 are identical to olefile. The other 57 are fuzzer or deliberately corrupt
  inputs, except `extenxls_pwd123.xlsx` (EncryptedPackage chain shorter than its declared size),
  `unknown_properties.msg` (overwritten directory entries), `61300.xls`/`.bin` (declared size of 4 GB),
  `ReferencesInvalidSectors.mpp` and `deep-data.bin` (nested beyond the limit). All get a typed failure
  except one fuzzed file, where only the spelling of names with embedded NULs differs.
- 3,000 seeded mutations of corpus files under AddressSanitizer and UBSan: no finding.

- Independent review: files written by xlwt, msoffcrypto-tool, pyaaf2 (v3 and v4), libgsf and msitools
  (`.msi`) match olefile, as do 12 real `.msi`, 3 `.msp` (activescott/lessmsi) and 15 `.aaf` (14 of version 4)
  (markreidvfx/pyaaf2). `VBRuntime.msi` there is cut short (7z reports it too) and is rejected.

## Known gaps

1. MSI names are not decoded to table names.
2. No salvage mode for damaged files; no writer.
3. Case-insensitive lookup covers common scripts only.
