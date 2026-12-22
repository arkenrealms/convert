# arken_fmt_tnef_v1

Microsoft TNEF messages (`tnef`, the `winmail.dat` attachment that Outlook and Exchange send) and
Apple Mail message files (`emlx`). Read only. No third-party code. Specifications: MS-OXTNEF
(stream), MS-OXRTFCP (compressed RTF).

| format | extensions | media type | decodes to |
| --- | --- | --- | --- |
| `tnef` | `tnef` | `application/vnd.ms-tnef` | `archive`, `document` |
| `emlx` | `emlx` | `message/x-emlx` | `archive` |

`.dat` is not claimed: `winmail.dat` is selected by its signature (`78 9F 3E 22`) or by
`input_format`. `.emlx` is recognised by its byte count, a mail header and a property list at the
counted position. **emlx to eml is the archive entry `message.eml`**; no transcoder is registered
because the id `eml` belongs to another capsule.

## TNEF profile

- Stream: signature, key, message- and attachment-level attributes, 16-bit checksum of every
  attribute, version 1.0. `attAttachRenddata` starts an attachment. Line ends, blanks or fewer than
  11 stray bytes after the last attribute are ignored and counted.
- MAPI property lists (`attMAPIProps`, `attAttachment`, `attRecipTable`): 16/32/64-bit integers,
  boolean, float, double, currency, times, error, GUID, 8-bit and Unicode strings, binary, object;
  multi-value forms; properties named by number or string. Two-byte values occupy four bytes, also
  inside multi-value properties. `PT_NULL`, `PT_UNSPECIFIED` and undefined types are rejected, since
  their size is unknown. A list that ends exactly before its declared count is accepted (a real
  Outlook file does this) and counted.
- Attachment data: `PR_ATTACH_DATA_BIN` (unless empty) or `PR_ATTACH_DATA_OBJ`, else `attAttachData`. The interface
  identifier in front of embedded messages and OLE storages is removed. Attachments by reference
  are counted, not carried. An attachment with properties but no data is an empty file (counted).
- Names: `PR_ATTACH_LONG_FILENAME`, transport name, `attAttachTitle`, `PR_ATTACH_FILENAME`,
  `PR_DISPLAY_NAME`, else `attachment-N` with an extension from the media type. Embedded objects
  prefer the display name to the placeholder title. Only the last path component is kept; reserved,
  control and bidirectional-override characters become `_`; device names get a `_` prefix; 200
  bytes at most; repeated names (ASCII case-insensitive) become `name (2).ext`.
- Times: `PR_LAST_MODIFICATION_TIME`, else `attAttachModifyDate` read as UTC (it has no zone).
- Bodies: every form present, as `body.txt` (`PR_BODY` or `attBody`, as UTF-8), `body.html`
  (`PR_BODY_HTML`: binary bytes as stored, their code page in the report) and `body.rtf`
  (`PR_RTF_COMPRESSED`, LZFu or stored, CRC and size checked).
- Embedded messages are kept as `<name>.tnef`; `expand_embedded=true` opens them, and attached
  `winmail.dat` files, into directories down to 8 levels. One that is damaged or holds nothing stays
  a file and is counted.
- `document`: subject heading, attachment table (name, bytes, type), body text from the first form
  that has any: plain, HTML (headings, list items, paragraphs, links; table cells tab-separated;
  scripts, styles and images left out), RTF (through `arken_document_extraction_v1`).
- 8-bit text uses `attOemCodepage` (1252 when absent): UTF-8, UTF-16LE, ASCII, Windows 874 and
  1250-1258, DOS 437, 737, 775, 850, 852, 855, 857, 858, 860-863, 865, 866, 869, ISO 8859-1 to -11
  and -13 to -16, KOI8-R/U, Mac Roman. Tables are generated from the Python 3 codecs.

| option | default | effect |
| --- | --- | --- |
| `lossy` | `false` | replaces undecodable text with U+FFFD (counted; the report then says `lossy_output`) instead of failing |
| `verify_checksums` | `true` | `false` counts wrong checksums, and a last checksum that is cut off |
| `expand_embedded` | `false` | archive only: opens embedded messages into directories |

Limits: the registry's source, model and item limits (attributes, properties, entries, blocks);
8 levels of embedded messages. Payloads stay views into the source until an entry is written.

Rejections: `wrong_signature`, `unsupported_version`, `truncated`, `checksum_mismatch`,
`malformed_stream`, `malformed_properties`, `unsupported_property_type`,
`malformed_embedded_message`, `unsupported_code_page`, `invalid_text`, `rtf_truncated`,
`rtf_malformed`, `rtf_unsupported`, `rtf_checksum_mismatch`, `no_content`, `source_limit`,
`model_limit`, `item_limit`, `invalid_options`, and the RTF codes of the document capsule.

## Apple Mail profile

A decimal byte count padded with blanks, LF or CRLF, exactly that many bytes of RFC 822 message
starting with a header field, then an XML property list. The archive holds `message.eml` and
`metadata.plist`, byte for byte. The list is checked for well-formedness and vocabulary (depth 64, no
internal DTD subset). Reported: flags (the number and the well-attested bits), attachment count,
`date-received` (also the time of `message.eml`) and `date-last-viewed`; of a repeated key, the last value. A `.partial.emlx` keeps
large parts in other files; the number of such parts is reported.

Rejections: `missing_byte_count`, `truncated`, `invalid_message`, `unsupported_property_list`
(binary), `invalid_property_list`, `depth_limit` and the limits above.

## Results

- Oracles: `tnefparse` (names, bytes, HTML) and `compressed_rtf` for TNEF; Python `plistlib` for
  emlx. `tests/oracle.py` is the comparison; it is a development aid that needs a corpus.
- Corpus, never committed: `verdammelt/tnef`, `koodaamo/tnefparse`, `Yeraze/ytnef`, `mikez/emlx`,
  `qqilihq/partial-emlx-converter`: 38 distinct TNEF and 12 emlx files.
  - TNEF to archive: 25 read with defaults. 4 have no body or attachment (`no_content`; two of them
    still have a subject and convert to `document`). 3 have wrong checksums (edited test files; 2 read with
    `verify_checksums=false`, 1 is a fuzz case). 4 are truncated (1 lacks only its last checksum and reads with
    `verify_checksums=false`). 1 needs `lossy=true` (code page 949). 1 fuzz case is malformed.
  - 43 of 43 compared attachments, 14 of 14 RTF bodies and 4 of 4 HTML bodies equal the oracle.
    tnefparse strips trailing NULs from property data, so those are compared without them.
  - 38 of 43 names are equal. The others are intended: 2 undecodable Korean names, 1 numbered
    duplicate, 1 display name in place of `Untitled Attachment`, 1 missing name.
  - emlx: 8 of 8 readable files equal the oracle. 3 were edited after their size was written
    (`truncated`); 1 is deliberately invalid.
- The two worked examples of MS-OXRTFCP, every prefix of each sample, and 20,000 seeded mutations of
  each. AddressSanitizer and UBSan runs of the tests, the corpus and 1,500 mutated corpus files are clean.

## Known gaps

1. East Asian multi-byte code pages (932, 936, 949, 950 and others) need `lossy=true`.
2. A TNEF stream has no end mark: a file cut exactly between two attributes reads as a shorter message.
3. HTML wrapped in RTF (`\fromhtml`) is not unwrapped; `body.rtf` is complete and `document` shows its text.
4. Recipients, sender, dates, calendar and contact properties are counted, not carried. A meeting
   request without a body or attachment is `no_content` as an archive.
5. Message-level metadata of an embedded message is only available inside its `.tnef` file.
6. No corpus file has a multi-value 16-bit property; the four-byte spacing follows the `tnef` and
   `ytnef` tools (tnefparse packs them).
