# arken_fmt_brotli_v1

Brotli compressed stream (`.br`), media type `application/brotli`, format id `brotli`, model kind
`archive`: one file entry named `data`.

## Read

- One RFC 7932 stream, every window size (2^10 to 2^24), every block type.
- Large-window streams (the `brotli --large_window` extension, declared 2^10 to 2^30). Their header is
  invalid in RFC 7932, so admitting them never changes how a standard stream is read.
- `concatenated` (boolean, default `false`): read several streams stored back to back as one
  payload. Off by default because the reference tool also rejects data after the stream.
- Metadata blocks are skipped; their count and bytes are reported (`metadata_blocks_dropped`,
  `metadata_bytes_dropped`).
- The report also gives `compressed_bytes`, `expanded_bytes`, `window_bits`, `large_window`, `streams`.
- No tar detection: a `.tar.br` decodes to the tar file as `data`.
- The format has no checksum, name or time. Damage that still parses as a valid stream cannot be detected.
- No `sniff`: there is no magic number, and many short byte strings are plausible streams.

## Write

- One RFC 7932 stream, window 2^22, generic mode, size hint set. `quality` 0-11, default 9. Same bytes
  for the same input and quality, and the same bytes as `brotli -q N -w 22` 1.1.0.
- The archive must hold exactly one file. Several entries, none, a directory or a symbolic link
  fail with `single_file_required`; pack them with a tar or zip encoder first.
- Entry name, mode and time are dropped and reported.

## Limits and rejections

| code | reason |
| --- | --- |
| `truncated` | the stream ends before its last block |
| `corrupt_stream` | not a valid stream |
| `trailing_data` | bytes after the stream, `concatenated` off |
| `window_limit` | declared window above the model byte budget (16 MiB is always admitted) |
| `expansion_limit` | output above the model byte budget |
| `work_limit` | codec working memory above 1.5 GiB, or allocation failure |
| `stream_limit` | more concatenated streams than the item budget |
| `dictionary_required` | dictionary-compressed `dcb` file (`ff 44 43 42`) |
| `unsupported_framing` | Adler's `.br` framing format (`ce b2 cf 81`) |
| `single_file_required`, `output_limit`, `source_limit`, `item_limit`, `invalid_options` | as named |

With the default 512 MiB model budget a stream that declares a 2^30 window is refused even when its
content is small.

Expansion is checked on every chunk the decoder hands out. The library sizes its ring buffer from the
output the stream has declared, so a request above twice the remaining budget (and above 8 MiB) is
refused at allocation, before anything is expanded. All codec memory goes through a budgeted allocator.

## Third-party code

Recipe `brotli-1.1.0-v1`, MIT. google/brotli v1.1.0, commit
`ed738e842d2fbdf2d6459e39267a633c4a9b2f5d`. That release publishes no source asset (only Windows
binaries), so `LICENSE` and `c/{common,dec,enc,include}` are vendored unmodified under
`sdk/arken_sdk_dev/third_party/brotli` as a tracked source; `c/common/dictionary.bin` and
`dictionary.bin.br` are left out because `dictionary.c` holds the same data.

| component | target |
| --- | --- |
| `common` | `arken::external_brotli_common_v1` |
| `dec` | `arken::external_brotli_dec_v1` (links common) |
| `enc` | `arken::external_brotli_enc_v1` (links common and libm) |

A consumer must list `common` with `dec` or `enc` in its manifest.

- `BROTLI_ENCODER_CLEANUP_ON_OOM=1` is set for `enc`. Without it the encoder calls `exit()` when an
  allocation fails.
- Upstream defect, for anyone using the encoder with a bounded allocator: when the input ring buffer
  cannot be allocated, `BrotliEncoderCompressStream` returns success and produces an empty stream.
  This capsule checks its allocator after every call and fails with `work_limit`.

## Evidence (Release, GCC 13)

- Tests: every quality over ten sizes and three data shapes; every standard and large window from
  hand-written streams; truncation at every byte; 20,000 mutated and 20,000 random inputs;
  each limit at its boundary; encoder memory budgets from 1 kB to 43 MB; every sample through the
  registry. Also clean under AddressSanitizer and UBSan.
- Oracles: brotli command-line tool 1.1.0 and python brotli 1.2.1.
- Corpus: 259 files with a Brotli-like name in google/brotli, dropbox/rust-brotli, madler/brotli,
  foliojs and devongovett brotli.js, ende76/brotli-rs, fastify-static, sirv, tower-http and
  actix-web; 82 distinct. 52 decode, all equal to the reference file beside them. 30 are
  rejected: fuzzer inputs, text notes and mislabelled uncompressed files. Both oracles agree with
  this decoder on all 82.
- Oracle sweep over 260 ordinary repository files at rotating qualities: 260/260 encodings are read
  back by both oracles and are byte-identical to the command-line tool; 780/780 oracle streams
  (varied quality, window, large window, mode, block size, flushes) decode exactly.
- Cost: 64 MiB of mixed files takes about 0.4 s CPU at quality 0, 2.5 s at 5 and 18 s at 9, with a
  process peak of 176 MB; decoding takes 0.3 s. Quality 10 takes about 1 s per MiB and 11 about 2 s.

The test executable also accepts `--decode IN OUT`, `--decode-concatenated IN OUT` and
`--encode QUALITY IN OUT` for oracle comparisons.
