# arken_fmt_eml_v1

Internet email (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`). Reads only; no
third-party code. Nothing is decrypted, verified, fetched or executed.

| format | extension | media type | decoders |
| --- | --- | --- | --- |
| `eml` | `.eml` | `message/rfc822` | `document`, `archive` |
| `mbox` | `.mbox` | `application/mbox` | `archive` |

## Outputs

- **eml -> document**: subject as a level-1 heading (`(no subject)` when absent, reported); a
  table of From, To, Cc, Date and Reply-To (repeated address fields are joined; the first of
  repeated Subject/Date fields counts); the body; a table of attachments (name, type, decoded
  size). In `multipart/alternative` the plain text wins unless it is blank or `body=html`.
  Several inline texts of a mixed message are all shown, in order. `format=flowed` and `delsp`
  (RFC 3676) are unwrapped.
- **eml -> archive**: `headers.txt` (every root header, unfolded and decoded), `body.txt`
  and/or `body.html` (UTF-8, LF; the HTML gets a byte order mark when it is not plain ASCII,
  because its MIME charset is lost), then every other part byte-exact in message order. Attached
  messages stay `.eml`. Unnamed parts are `part-N.ext` or `message-N.eml`.
- **mbox -> archive**: `0001.eml`, ... byte-exact apart from the removed separator, its
  preceding blank line and one `>` of each `>From ` line (`unescape_from=false` keeps it). The
  separator's date becomes the entry time when it has no zone (UTC, RFC 4155), a numeric offset
  or GMT/UTC.

Names are reduced to portable ones: separators, `:*?"<>|`, controls and direction overrides
become `_`; trailing dots and spaces go; device names get `_`; 180 bytes at most; duplicates
(ignoring ASCII case) get ` (2)`, ` (3)`.

## Profile

- Headers: unfolding, obsolete white space before the colon, RFC 2047 words (B and Q, language
  suffix, characters split between adjacent words, malformed words kept as authored), RFC 2231
  continuations, charsets and percent encoding, encoded words in file names, comments, raw UTF-8
  headers (RFC 6532).
- Structure: any nested `multipart/*`; digest defaults; missing part headers; preamble and
  epilogue (counted); reused boundaries; inner multiparts closed only by an outer boundary.
- Transfer encodings: 7bit, 8bit, binary, base64, quoted-printable, uuencode, and common misspellings.
  Separately padded base64 pieces are joined (counted); other text after the padding is a footer and
  is counted as ignored. A second uuencoded file, or other text after `end`, in one part is rejected.
- Charsets: UTF-8, US-ASCII, ISO-8859-1, ISO-8859-15, Windows-1252, UTF-16/BE/LE. Judgement calls:
  - text labelled with another stateless superset of ASCII (ISO-8859-x, Windows-125x, KOI8, GBK,
    Big5, EUC, ...) is read when it holds only 7-bit bytes, which is exact;
  - undeclared or "US-ASCII" 8-bit text is read as UTF-8 when valid, else Windows-1252 (counted);
  - bytes 0x80-0x9F labelled ISO-8859-1 are read as Windows-1252 (counted).
- HTML reduction: headings, paragraphs, lists, quotes, rules, `pre`, `br`, bold, italic, links,
  image `alt` text, table cells separated by tabs. `script`, `style`, `title`, `template` and
  comments are dropped (elements counted); images are counted.
- S/MIME and PGP: encrypted parts are kept as they are and counted as
  `encrypted_parts_not_decrypted`; opaque S/MIME signatures (`smime.p7m`) are not unpacked;
  signatures are never verified (`signatures_not_verified`).
- mbox: mboxo, mboxrd, mboxcl, mboxcl2 and Mozilla's `From - `. A `From ` line separates when it
  carries a date, or when a header field follows it after a blank line; other ones stay text and
  are counted. Content-Length is not used. The first
  `From ` line must carry a date or precede a header field; otherwise the file is `not_mbox`.

## Rejections

`not_a_message`, `not_mbox`, `truncated` (cut header, no closing boundary at the end of the
file, cut encoding), `missing_boundary`, `malformed_multipart`, `unsupported_charset` (names the
charset), `corrupt_text`, `corrupt_encoding`, `unsupported_transfer_encoding`, and the limits
`source_limit`, `model_limit`, `part_limit`, `nesting_limit` (32), `header_limit` (1 MiB, 10,000
fields per part), `parameter_limit` (256), `block_limit`, `message_limit`.

`lossy=true` accepts everything but `not_a_message` and the limits: undecodable characters become
U+FFFD (encoded words stay encoded), damaged encodings keep what decodes, and the report says
`lossy_output`. Every other tolerated defect is counted in the report in both modes.

A message cut inside an unencoded single-part body, and a mailbox cut inside its last message,
carry no sign of the damage and are accepted.

## Evidence

`tests/eml_tests.cpp`: exact values for every feature above, each limit at its boundary, every
rejection, truncation of a nested message at every byte, 30,000 seeded mutations, near-quadratic
input shapes, and the registry route of every sample.

Oracle: `tests/oracle/compare.py` compares with Python's `email` and `mailbox` packages: number,
order and bytes of the MIME leaves, body text, file names and subject.

Corpus, 2026-12-22 (never committed): 287 `.eml`/`.txt` files from python/cpython
`test_email/data`, mikel/mail, zbateson/mail-mime-parser, nodemailer/mailparser and
jstedfast/MimeKit, many deliberately broken, and 5 MimeKit mailboxes.

| run | agree with Python | differ | rejected |
| --- | --- | --- | --- |
| strict | 241 | 4 | 42 as archive, 44 as document |
| `lossy=true` | 261 | 18 | 8 (none is a message) |
| mbox | 4 (188 messages) | 1 | 0 |

- 167 attachments were byte-identical in the strict run. Python re-serialises attached messages, so
  the script checks only their presence. 3 texts in charsets Python could not decode were skipped.
- Strict differences are malformed structures where Python loses or splits differently: a folded
  boundary parameter, one boundary reused by nested multiparts, a multipart without parts, and a
  broken header line. The other lossy ones are unsupported charsets.
- Strict rejections (archive): 17 unsupported charset, 9 truncated, 8 not a message, 3 unknown transfer
  encoding, 2 missing boundary, 2 corrupt encoding, 1 invalid UTF-8.
- The differing mailbox starts with a byte order mark, which hides its first message from Python,
  and holds an unquoted "From Russia with love" body line, which Python takes for a separator.
- The corpus changed the capsule: undated `From - ` separators, consecutive delimiters, parts after
  a reused closing boundary, blank inner multiparts, repeated Subject fields, `quoted printable`.

The tests and the corpus runs are clean under AddressSanitizer and UBSan (GCC 13).
In the assembled server `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass with this
capsule; `ConvertFormats.Catalogue` needs `docs/FORMATS.md` regenerated when it is merged.

## Known gaps

1. East Asian, Cyrillic and other legacy charsets, and UTF-7, are rejected (or lossy).
2. `winmail.dat` (TNEF), opaque S/MIME signatures and `message/partial` are kept, not unpacked.
3. Attached messages are listed or stored, not expanded; mbox has no direct document output.
4. `cid:` links in `body.html` are not rewritten to the entry names (Content-IDs are counted).
5. HTML tables are flattened to paragraphs; uuencoded files inside plain text stay text.
6. The separator line of an mbox message (envelope sender) is not kept.
