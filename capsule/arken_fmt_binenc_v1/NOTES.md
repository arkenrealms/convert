# arken_fmt_binenc_v1

Binary-to-text encodings as direct transcoders (no model), family `encoding`. First-party code
only; no third-party source and no recipe.

| Format | Extensions | Media type | Recognised by content |
| --- | --- | --- | --- |
| `bin` | bin, dat | application/octet-stream | never |
| `base64` | b64, base64 | text/plain | no |
| `hex` | hex | text/plain | no |
| `base32` | b32 | text/plain | no |
| `ascii85` | a85 | text/plain | complete `<~ ... ~>` text |
| `uue` | uu, uue | text/x-uuencode | begin line at offset 0 and a consistent first line |
| `pem` | pem | application/x-pem-file | first BEGIN line within 64 KiB |
| `der` | der | application/octet-stream | minimal SEQUENCE that spans the file, members that span it |

Steps: `bin` to and from `base64`, `hex`, `base32`, `ascii85`, `uue`; `pem` to `der`; `der` to
`pem`; `pem` to `bin` (the block unchecked, for payloads that are not DER such as
`OPENSSH PRIVATE KEY`).

## Rules shared by the decoders

- Every rejection is typed; a rejection caused by a byte carries its zero-based offset in the
  message and in `Failure::offset`. For `not_der` the offset is in the decoded block.
- Whitespace is space, tab, LF, VT, FF and CR; it is ignored and counted. A byte order mark is
  not whitespace (PEM treats it as text before the first block).
- Sources without encoded data are `empty_payload`: a valid encoding of zero bytes is rejected
  because the registry has no empty result.
- Linear time, no recursion, output bounded before each byte or before the allocation.
  Encoders compute the exact output size first.

## Profile

- **Base64** (RFC 4648). Write: `url_safe`, `padding` (default true), `wrap` (default 76, 0 for
  one line; wrapped output ends with a newline, a single line does not). Read: both alphabets,
  even mixed (reported), padding complete or absent. Rejected: anything else, misplaced or
  incomplete padding, data after the padding (concatenated Base64), nonzero leftover bits
  (`noncanonical_tail`), `data:` URIs.
- **Hex**. Write: `uppercase`, `wrap` (even, default 64). Read: digit pairs in either case,
  whitespace, `0x`/`0X` at the start of a group, single `:` or `-` between bytes (also at a line
  end, as openssl prints). Rejected: a byte split by whitespace or an odd group (`odd_digits`),
  doubled, leading or trailing separators, commas. Intel HEX records and dumps with addresses
  (xxd, `openssl s_client`, tcpdump, and `od -Ax` or Wireshark style when the second line's
  address equals the byte count of the first) are `unsupported_variant`: read as plain hex they
  would silently give wrong bytes. A one-line dump with a bare zero address and no colon looks
  exactly like grouped hex and is read as such.
- **Base32** (RFC 4648). `hex_alphabet` selects base32hex both ways; write also has `padding`
  and `wrap` (default 76). Reading ignores case; otherwise as Base64.
- **Ascii85** (Adobe). Write: `<~ ~>` frame unless `raw`, `z` for four zero bytes, `wrap`
  (default 76; `~>` is never split). Read: framed, or closed by `~>` alone as in PDF streams;
  `raw=true` reads text without a frame and rejects one with it. Rejected: groups above
  2^32 - 1, `z` inside a group, a single leftover digit, data after `~>`, btoa (`y`, checksum
  lines) and Z85. Several digit strings decode to the same final partial group; a
  non-canonical one is accepted and reported (`canonical_tail`).
- **uuencode**. Write: `mode` (3 or 4 octal digits), `name` (1 to 255 bytes, no control
  characters or outer spaces), grave accent for zero, classic form only. Read: the first file,
  classic or `begin-base64`, zero as space or grave accent, LF, CRLF or CR, last group with only
  the needed digits, missing zero-length line. Text before and after and further files are
  dropped, counted, and mark the result lossy. Nonzero filler bits, which old encoders leave,
  are counted (`lines_with_nonzero_padding`). Rejected: no begin line, no end line, characters
  outside the alphabet, per-line checksums and other longer lines. Shorter lines are
  `truncated_line` unless `restore_stripped_spaces=true`, since a stripped trailing space and a
  damaged line look the same.
- **PEM** (RFC 7468). Read: `index` selects a block (default 0); every label is reported. LF,
  CRLF or CR, any line width, blank lines, text outside blocks, RFC 1421 headers other than the
  encryption ones; what is dropped is counted and marks the result lossy. The structure of all
  blocks is checked; only the selected one is decoded. Rejected: `encrypted_pem` (Proc-Type
  ENCRYPTED or DEK-Info), other Proc-Type messages and OpenPGP armor (`unsupported_variant`),
  malformed, mismatched or missing boundary lines, missing padding, URL alphabet. PKCS #8
  `ENCRYPTED PRIVATE KEY` is ordinary DER and stays encrypted. Write: `label` (default
  CERTIFICATE, 1 to 64 printable characters; not checked against the content), 64 columns.
- **DER**. Checked as framing only: one or more complete BER/DER values that span the file
  (TRUSTED CERTIFICATE blocks hold two). Indefinite and non-minimal lengths are accepted and
  reported as `der_length_form`. The contents are not parsed as any ASN.1 type.

Fixed limits: 65536 wrap columns, 4096 PEM blocks, 128 characters per PEM label read, 256 header
lines per block, 64 nested indefinite-length values. Source and output sizes come from the
registry limits.

## Proof

- `binenc_tests`: RFC 4648 vectors, exact expected bytes, codes and offsets for every rule above,
  round trips of 1 to 200 bytes with the exact limit and one byte less, every option and sample
  through the registry, every prefix and 3000 seeded mutations of each of 18 sources.
- `oracle_tests` with `oracle.py` (python3 `base64` and `binascii`, and the openssl command):
  7871 generated cases, no disagreement; 248 of them, unpadded Base64 that python refuses by
  design, are only tallied. Without python3 or openssl that part is skipped and says so.
- Both pass under AddressSanitizer and UndefinedBehaviorSanitizer with libstdc++ assertions,
  which found and fixed one fault: a `-----BEGIN ` line with nothing after it.
- Real files, `oracle_tests --corpus DIR` over shallow clones of pyca/cryptography,
  openssl/openssl, libarchive/libarchive, php/php-src, pdfminer/pdfminer.six, python/cpython and
  mozilla/pdf.js (partial trees; 3271 conversions, no disagreement):

  | Set | Agree | Outside the oracle |
  | --- | --- | --- |
  | uuencoded files to bin | 518 | 1 (nonzero filler bits; python refuses the line) |
  | DER files to PEM | 715 | |
  | PEM blocks to bin | 934 | 12, all rejected |
  | PEM blocks to DER | 848 | 50 converted (several values, indefinite length), 36 not DER, 12 rejected |
  | Ascii85 text and PDF streams | 59 | 86 rejected by both (encrypted PDF streams, damaged files) |

  Every certificate file that openssl's own `04-test_pem_reading` expects to be readable is read.
- In the assembled server `ConvertFormats.Registry` and `ConvertFormats.Stdio` pass with this
  capsule linked. `ConvertFormats.Catalogue` needs `docs/FORMATS.md` regenerated at merge.

## Known gaps

1. PEM comments introduced by `-` at the end of a body (openssl reads `beermug.pem`) are rejected.
2. Several uuencoded files in one text: only the first is read.
3. Direct conversion between two text encodings needs two steps through `bin`.
4. No `bin` to `pem`: only BER/DER payloads can be wrapped.
5. Comma-separated hex (C arrays), Intel HEX, btoa, Z85, yEnc, xxencode and
   quoted-printable are not read.
