# arken_fmt_msg_v1

Reader for Outlook message files ([MS-OXMSG]). Format id `msg` (`.msg`), media type
`application/vnd.ms-outlook`, family `email`, model kinds `document` and `archive`. No writer. No third-party
code: the container comes from `arken_fmt_cfb_v1`, HTML entity names from `arken_markup_conversion_v1`.

## Document

1. The subject as a level-1 heading (left out when the message has none).
2. A table with From, On behalf of, To, Cc, Bcc and Date; absent fields have no row. Appointments and
   meeting requests add Start, End, Location and Recurrence; tasks Start, Due, Completed and Owner; contacts
   company, title, e-mail, phone, fax, address and web page fields.
3. The body.
4. A table of attachments: name, type, size.

- **People.** `Name <address>`. The address is the SMTP property, else the stored address when it contains `@`;
  an Exchange directory name is shown only when there is no display name (`addresses_without_smtp`).
  Recipients come from the recipient storages (originators are counted as `recipients_not_shown`); the display list is used when it names more people than the
  storages do. The transport headers (folded, RFC 2047) fill in a missing subject, sender, To, Cc or Bcc.
- **Date.** UTC, RFC 3339, whole seconds: client submit time, else the `Date` header, delivery time, an
  unparseable `Date` header as written, creation time (`date_source`). Outlook's year-4501 "no date" is absent.
- **Body.** The first of plain, HTML and RTF that holds visible text; `body=plain|html|rtf` asks for one, and
  fails with `body_not_stored` when the message lacks it. Blank lines separate paragraphs of plain text.
  HTML keeps headings, lists, quotes, preformatted text, links, bold, italic and data tables; layout tables
  (one row or column, nested, or with block content) become paragraphs. RTF is decompressed (LZFu or
  stored, checksum verified) and reduced to text; RTF that wraps HTML gives back the HTML.
- **Text encoding.** Unicode properties first. 8-bit ones use the message code page, else the locale's, else the
  internet code page, else 1252; the HTML body uses the internet code page, then its own `<meta>`. Tables:
  437, 737, 775, 850-869, 874, 932, 936, 949, 950, 1250-1258, ISO 8859-1 to -9, -13, -15, KOI8-R/U, five
  Macintosh pages, UTF-8, UTF-16, EUC-JP, ISO-2022-JP. Undefined bytes become U+FFFD (`characters_replaced`).

## Archive

`body.txt` (always, possibly empty; a stored plain body keeps its exact text, in UTF-8) and one file per attachment.
`all_bodies=true` adds `body.html` as stored and `body.rtf` decompressed. Header fields are not carried;
link targets of an HTML body are counted (`body_links_dropped`).

- Names: long name, short name, display name, else `attachment-N`. Characters unsafe in paths,
  control and direction-changing characters become `_`; trailing dots and spaces go; Windows device names get a
  leading `_`; long names are shortened; repeats (ignoring ASCII case) become `name (2).ext`. Counted.
- An embedded message becomes a complete `.msg` file of its own (`src/compound_writer.cpp`: rewritten
  property header, shared named-property map), with its own embedded messages still inside. More than 16 levels is
  `depth_limit`. An OLE object storage becomes an `.ole` compound file.
- Attachments stored by reference have no data: listed in the document, counted (`attachments_without_data`).

## Rejections

`not_a_message` (compound file without a message property list), `truncated_properties`, `corrupt_property`,
`unsupported_code_page` (only when non-ASCII text needs it; UTF-7 included), `body_not_stored`,
`truncated_rtf`, `corrupt_rtf`, `rtf_checksum_mismatch`, `unsupported_rtf_compression`, `depth_limit`,
`item_limit`, `model_limit`, `allocation_failed`, and every failure of `arken_fmt_cfb_v1` (`wrong_magic`,
`truncated`, `corrupt_chain`, `corrupt_directory`, ...). A damaged property that the output needs, or a listed subject, body
or attachment whose stream is missing, rejects the message. The RTF body is not opened when another body is used.

## Limits

One budget (`maximumModelBytes`) covers every stream read, every decoded text and every copied stream; `maximumItems`
covers recipients, attachments and blocks. RTF groups nest to 1024, HTML tables to 64 and lists to 256
(deeper ones are flattened and counted). Nothing recurses.

## Evidence

- `tests/msg_tests.cpp`: exact results for headers, dates, code pages, HTML, RTF ([MS-OXRTFCP] examples, every
  single-bit flip rejected), attachments and embedded messages, limits at the boundary, truncation (every
  prefix to 1100 bytes, then every 61), 12,000 seeded mutations, 20,000 random token sequences, registry route.
- Oracle: extract-msg 0.59 through `tests/msg_oracle.py`, over 149 distinct real files (apache/poi, apache/tika,
  TeamMsgExtractor/msg-extractor, HiraokaHyperTools/msgreader, Sicos1977/MSGReader, bbottema/outlook-message-parser,
  vikramarsid/msg_parser, hfig/MAPI). It compares subject, plain body, date, recipients' SMTP addresses, HTML and
  RTF bytes, attachment bytes, and opens each extracted `.msg` with the oracle.
  - 132 the same.
  - 12 differ. Four are 8-bit messages where extract-msg falls back to 1252 and this reader finds the right page
    (1251, 932, 950). Six are S/MIME messages, whose `smime.p7m` this reader keeps whole. Two differ by a
    trailing space in an address.
  - 4 are deliberately corrupt and rejected here. `testMSG_nativeBodyRtf.msg` is read here but not by the oracle.
- The HTML and RTF bodies of these files were compared with their plain bodies (147 comparisons, letters and digits only):
  134 are at least 97% alike with no replaced character; the rest are short or store different texts on purpose.
- AddressSanitizer and UBSan: the tests pass, and 5,680 mutations of 142 real files (`--fuzz`) give no finding.

The corpus led to these changes: font character set 0 means 1252, not the document page; 8-bit HTML strings use the
internet code page; stored RTF whose raw size counts the header is accepted; a display name that already ends with the address does not get it twice.

## Known gaps

1. S/MIME messages are not opened: signed content stays inside `smime.p7m`, encrypted content cannot be read.
2. RTF bodies lose bold, lists and tables unless they wrap HTML.
3. Other properties (categories, importance, reply-to, voting, attendees' answers) are only counted.
4. UTF-7, ISO-2022-KR/CN and EBCDIC text is rejected; GB 18030 four-byte codes inside the BMP and JIS X 0212
   characters become U+FFFD.
5. Outlook templates (`.oft`) are the same format, but the extension is not registered.
