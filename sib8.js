export const meta = {
  name: 'format-capsule-fanout',
  description: 'One Opus agent per file format builds a format capsule, then an independent agent verifies and fixes it; priority scheduler with dependencies and a clock cutoff',
  phases: [
    { title: 'Implement', detail: 'one agent per format capsule in an isolated worktree' },
    { title: 'Verify', detail: 'independent sanitizer build, adversarial review, fixes, verified/<id> branch' },
  ],
}

const SCRATCH = '/tmp/arken-scratch'
const CFG = {
 "group": "S8-codecs",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt",
 "verifiedPrefix": "verified",
 "items": [
  {
   "id": "aac",
   "after": [
    "mp4"
   ],
   "title": "AAC capsule arken_fmt_aac_v1 (ADTS and AAC in MP4/M4A/MOV, decode and AAC-LC encode)",
   "capsules": [
    "arken_fmt_aac_v1"
   ],
   "brief": "arken_fmt_aac_v1: AAC audio through pinned fdk-aac 2.0.3 (mstorsjo/fdk-aac: use a GitHub release asset if one exists, otherwise vendor the library sources as a tracked-source recipe with the exact commit recorded; it has a CMake build; recipe fdk-aac-2.0.3-v1). Licence: the 'Software License for The Fraunhofer FDK AAC Codec Library for Android': permissive for copyright, grants no patent licence, and is not an OSI licence. State that at the very top of NOTES.md and declare it in the recipe; this capsule is explicitly allowed to use it. Use the MP4 container API from fmt/mp4 (link arken_fmt_mp4_v1; private_dependencies). Register: addFormat aac (extensions aac, adts; audio/aac; family audio) with a Decoder (ADTS streams; an ID3v2 prefix skipped; ADIF rejected) and an Encoder (ADTS AAC-LC); additional Decoders for the container ids m4a, mp4, mov and threegp registered by the mp4 capsule (do NOT addFormat them) that decode the first AAC track (AAC-LC, and HE-AAC v1/v2 with SBR and PS as the library supports; AudioSpecificConfig from esds; fail fast with unsupported_codec when the track is not AAC), honouring the edit list and iTunSMPB so encoder delay and padding are trimmed and frame counts match ffmpeg; an Encoder m4a<-audio (AAC-LC in M4A through the mp4 muxer; options bitrate_kbps (default 128 for stereo, 96 for mono) and vbr (1-5); the edit list and iTunSMPB written so decoders reproduce the exact length). 16-bit output on decode; 1-8 channels decode, 1-2 encode; sample rates from the AAC tables only: any other rate is a typed failure naming the audio sample_rate option (no resampling here). Mark encoders lossy. Oracle: ffmpeg in both directions: exact frame counts and SNR thresholds against the source; ffmpeg decodes your M4A and ADTS with the right duration."
  },
  {
   "id": "sevenzip",
   "after": [
    "archivekit"
   ],
   "title": "7z archive capsule arken_fmt_sevenzip_v1",
   "capsules": [
    "arken_fmt_sevenzip_v1"
   ],
   "brief": "arken_fmt_sevenzip_v1: 7z archives over model archive (format id sevenzip; extension 7z; media type application/x-7z-compressed; family archive). Pin the public-domain LZMA SDK C sources: the C/ directory of the 7-Zip source release (GitHub release asset of ip7z/7zip, 7zXXXX-src.tar.xz). Use ONLY files under C/, which are public domain; record that in the recipe (lzma-sdk-<version>-v1, selected-sources) and at the top of NOTES.md. Reader through the SDK's 7z reader (7zArcIn, 7zDec with LZMA, LZMA2, BCJ and BCJ2, the ARM/PPC/SPARC branch filters, Delta, PPMd7 and Copy) over in-memory ISeekInStream/ILookInStream objects: solid blocks, empty files and directories, UTF-16 names to UTF-8, modification times and attributes (Unix mode from the high bits), CRC verified; encrypted archives or headers (AES) are a typed failure encrypted; coders the C reader lacks (Deflate, BZip2 inside 7z) are a typed failure naming the method; expansion bounded per folder before allocating. Writer: your own minimal container writer producing one LZMA2 solid folder (Lzma2Enc single-threaded; option level 0-9 default 5) with a plain header: files and directories, names, mtimes, CRCs; deterministic. Follow models/archive.hpp for paths. You merged fmt/archivekit: reuse nothing from it unless useful; do not create a zlib recipe. Oracle: the 7z CLI lists, tests and extracts your archives identically, and you read archives 7z creates with -m0=lzma2, -m0=lzma, -m0=ppmd, bcj2, solid on and off."
  },
  {
   "id": "xz",
   "after": [
    "archivekit"
   ],
   "title": "XZ and LZMA capsule arken_fmt_xz_v1",
   "capsules": [
    "arken_fmt_xz_v1"
   ],
   "brief": "arken_fmt_xz_v1: XZ and legacy LZMA streams over model archive. Pin liblzma from an xz 5.6 or newer release (0BSD; GitHub release asset of tukaani-project/xz; recipe xz-<version>-v1; liblzma only: no command-line tools, no threads, no assembly, no NLS). addFormat xz (extensions xz, txz, tar.xz; application/x-xz; family archive) and lzma (extension lzma; the legacy .lzma alone format; application/x-lzma). Multi-stream xz with stream padding; every integrity check verified (CRC32, CRC64, SHA-256); the BCJ and delta filters liblzma supports; the decoder memory limit set from Limits; expansion bounded incrementally (a small limit must stop a high-ratio stream early); tar payload detection as models/archive.hpp describes, using tar.hpp from fmt/archivekit (link arken_fmt_tar_v1). Encoder: option preset (0-9, default 6), CRC64 check, single-threaded and deterministic. Oracle: the xz CLI and Python lzma in both directions."
  },
  {
   "id": "bzip2",
   "after": [
    "archivekit"
   ],
   "title": "bzip2 capsule arken_fmt_bzip2_v1",
   "capsules": [
    "arken_fmt_bzip2_v1"
   ],
   "brief": "arken_fmt_bzip2_v1: bzip2 streams over model archive (format id bzip2; extensions bz2, tbz2, tbz, tar.bz2; media type application/x-bzip2; family archive). bzip2 1.0.8 (the bzip2 licence, BSD-like): sourceware.org is probably refused by the proxy, so use a GitHub mirror release asset if one exists, or vendor the seven library C files and headers as a tracked-source recipe (bzip2-1.0.8-v1) with the upstream source and commit recorded; library only, with BZ_NO_STDIO. Multi-stream read, CRCs verified by the library, incremental expansion bound (a 10 MiB limit must stop a high-ratio stream early), tar payload detection through tar.hpp from fmt/archivekit (link arken_fmt_tar_v1). Encoder: option level (1-9, default 9), deterministic. Oracle: the bzip2 CLI and Python bz2 in both directions."
  },
  {
   "id": "libarchive",
   "after": [
    "archivekit"
   ],
   "title": "Read-only archive formats capsule arken_fmt_libarchive_v1 (RAR, CAB, LHA, CPIO, AR, ISO 9660) via libarchive",
   "capsules": [
    "arken_fmt_libarchive_v1"
   ],
   "brief": "arken_fmt_libarchive_v1: read-only archive formats through pinned libarchive 3.7 or newer (BSD-2-Clause; GitHub release asset of libarchive/libarchive; recipe libarchive-<version>-v1; cmake-source with every optional piece OFF: no command-line tools (bsdtar, bsdcpio, bsdcat, bsdunzip), no tests, no ACL/xattr/iconv/OpenSSL/Nettle/libxml2/expat/LZO/lz4/zstd/bzip2/lzma dependencies; zlib ON only if you can point its find logic at the pinned zlib target from fmt/archivekit (recipe zlib-1.3.1-v1) with an exact-file replacement of the relevant CMake, otherwise OFF and say which formats lose compression support). Read only through archive_read_open_memory; enable the readers rar, rar5, cab, lha, cpio, ar and iso9660; map entries to model archive (paths checked against models/archive.hpp: absolute or traversal paths rejected, symlinks kept and never followed, hard links copied, device nodes skipped and counted); encrypted entries are a typed failure; per-entry and total expansion bounded while reading data blocks. addFormat rar (extension rar; application/vnd.rar), cab (cab; application/vnd.ms-cab-compressed), lha (lha, lzh), cpio (cpio), ar (ar, a) and iso (iso; application/x-iso9660-image); family archive; decode only. NOTES.md must state that RAR reading is libarchive's independent BSD implementation and list what it cannot read (for example some RAR 4 methods, multi-volume and encrypted archives). Oracle: 7z lists and extracts the same files (7z reads rar, cab, lha, cpio and iso); corpus: decode a selection of libarchive's own uuencoded test archives (libarchive/test/*.uu in its source tree) with Python at test time into the scratch corpus, and generate cpio, ar and iso fixtures with host tools (cpio, ar, genisoimage through apt-get if needed)."
  },
  {
   "id": "jxl",
   "after": [
    "brotli"
   ],
   "title": "JPEG XL capsule arken_fmt_jxl_v1",
   "capsules": [
    "arken_fmt_jxl_v1"
   ],
   "brief": "arken_fmt_jxl_v1: JPEG XL <-> model image (format id jxl; extension jxl; media type image/jxl; family image) through pinned libjxl 0.11.x (BSD-3-Clause) with highway 1.2.x (Apache-2.0 or BSD-3-Clause) and the shared brotli recipe from fmt/brotli (brotli-1.1.0-v1: link its component targets; do not create another brotli recipe). Take libjxl and highway from GitHub release assets (libjxl/libjxl, google/highway) or vendor them as tracked-source with exact commits if no asset exists; recipes libjxl-<version>-v1 and highway-<version>-v1; build the libraries only: tools, tests, examples, benchmarks, documentation, JNI and plugins off; colour management through the skcms this repository already vendors (sdk/arken_sdk_dev/third_party/skcms, recipe skcms-f0bbebb-v1) or libjxl's own copy if the archive carries it; no threads (no parallel runner); a fixed portable highway target so output is deterministic. Decode: bare codestreams and the container; still images (the first frame of an animation, with Image::frameCount set); request sRGB 8-bit RGBA output from the library's colour management; orientation applied; limits checked from the basic info BEFORE decoding pixels; PQ and HLG images are a typed failure hdr_unsupported unless the library's defined tone mapping to sRGB is used and reported; JPEG reconstruction data ignored. Encode: lossless by default (exact RGBA including alpha) or lossy with option distance (0.1-15) or quality (1-100 mapped to distance), option effort (1-9, default 7), single-threaded and deterministic; mark lossy when distance > 0. Oracle: check `ffmpeg -decoders | grep jxl`; otherwise pip install pillow-jxl-plugin or imagecodecs for an independent decode; corpus: libjxl/conformance test cases (sparse shallow clone) compared with their reference images within thresholds; no crash on any file."
  },
  {
   "id": "woff2",
   "after": [
    "brotli"
   ],
   "title": "WOFF2 capsule arken_fmt_woff2_v1",
   "capsules": [
    "arken_fmt_woff2_v1"
   ],
   "brief": "arken_fmt_woff2_v1: WOFF2 <-> model font (capsule/arken_file_conversion_v1/models/font.hpp); format id woff2 (extension woff2; media type font/woff2; family font). Pinned google/woff2 1.0.2 (MIT; a GitHub release asset if one exists, otherwise vendored library sources as tracked-source with the exact commit; recipe woff2-1.0.2-v1; library sources only, no command-line tools) and the shared brotli recipe from fmt/brotli (do not create another). Decode with the library's ConvertWOFF2ToTTF into a bounded output (ComputeWOFF2FinalSize checked against limits before allocating); collections become all faces, split into standalone sfnts through the table directory; validate the resulting sfnt structure yourself (table directory bounds, required tables) before returning it. Encode with ConvertTTFToWOFF2 (option quality 0-11, default 11; the glyf transform on); deterministic. A parallel agent builds arken_fmt_woff_v1, which registers ttf, otf, ttc and woff: you do NOT addFormat those; in your standalone tests register local stubs or test at the model level, and say in NOTES.md that ttf<->woff2 conversion needs both capsules. Oracle: fontTools (pip install fonttools brotli): your WOFF2 loads in fontTools with tables equal to the source; a fontTools-made WOFF2 decodes to the tables fontTools gets; corpus: open fonts from public GitHub repositories (a few google/fonts families by sparse shallow clone; the dejavu-fonts release asset)."
  },
  {
   "id": "jp2",
   "title": "JPEG 2000 capsule arken_fmt_jp2_v1",
   "capsules": [
    "arken_fmt_jp2_v1"
   ],
   "brief": "arken_fmt_jp2_v1: JPEG 2000 <-> model image through pinned OpenJPEG 2.5.x (BSD-2-Clause; GitHub release asset of uclouvain/openjpeg; recipe openjpeg-<version>-v1; the library only: no applications, no bundled third-party libraries, no threads). addFormat jp2 (extension jp2; image/jp2), j2k (extensions j2k, j2c, jpc; image/x-jp2-codestream) and jpx (extensions jpx, jpf; image/jpx; read when it is a compatible single-codestream file); family image. Memory streams through the opj_stream callbacks with strict bounds; limits checked from the header (image size, at most 4 components, precision) BEFORE decoding; components: gray, gray+alpha, RGB, RGBA and sYCC (4:4:4, 4:2:2 and 4:2:0 upsampled and converted); palettes (pclr/cmap) and channel definitions (cdef; premultiplied alpha un-premultiplied with documented rounding) from the JP2 boxes; bit depths 1-16 scaled to 8 with rounding and Image::sourceBitsPerChannel set; signed components offset; a restricted ICC profile in the colr box converted to sRGB through the vendored skcms (recipe skcms-f0bbebb-v1) for RGB data; enumerated colour spaces sRGB, grayscale and sYCC; CMYK and Lab are a typed failure. Encode: lossless by default (reversible 5/3) or lossy with option quality (a PSNR target) or rate; a JP2 container or a bare codestream by format id; alpha flagged in cdef; single-threaded and deterministic. Oracle: ffmpeg's native jpeg2000 decoder (an independent implementation) for pixel comparison, and Pillow (which wraps OpenJPEG) for container and colour handling; corpus: uclouvain/openjpeg-data (sparse shallow clone of the conformance and nonregression inputs) with reference comparisons, and no crash or hang on the broken files."
  },
  {
   "id": "qoi",
   "title": "QOI capsule arken_fmt_qoi_v1",
   "capsules": [
    "arken_fmt_qoi_v1"
   ],
   "brief": "arken_fmt_qoi_v1: the Quite OK Image format <-> model image (format id qoi; extension qoi; media type image/qoi; family image); no third-party code. Your own implementation of the specification: the 14-byte header (dimensions bounded before allocation; channels 3 or 4; colorspace 0 sRGB or 1 linear, where linear data is decoded as-is and reported, not converted), all chunk types, runs at the end of the stream, the 8-byte end marker required, trailing data rejected, truncated streams rejected. The encoder writes 3 channels when the image is fully opaque and 4 otherwise, and makes the reference encoder's choices so its files are byte-identical to the reference encoder's. Oracle: clone phoboslab/qoi for the reference header and build a tiny reference tool in your scratch directory to cross-check encode and decode byte for byte; Pillow (9.5 or newer) reads QOI; a seeded mutation sweep."
  },
  {
   "id": "mediacorpus",
   "special": true,
   "title": "Real-file validation of the existing image and audio codecs, with fixes",
   "capsules": [
    "arken_image_codecs_v1",
    "arken_audio_codecs_v1"
   ],
   "build": "cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 2 && ctest --test-dir build --output-on-failure   (24 tests)",
   "brief": "Not a format capsule: validate the existing image and audio codecs against real files and fix what they reveal. You MAY edit the sources and tests of capsule/arken_image_codecs_v1 (except tiff*.cpp, tiff*.hpp, tests/tiff_tests.cpp and test_support/tiff_fixtures.hpp, which another agent owns: report TIFF findings instead of fixing them) and capsule/arken_audio_codecs_v1; nothing else. Branch fmt/mediacorpus; no register function. An earlier unverified attempt is on origin/corpus-media-wip (git fetch origin corpus-media-wip && git show --stat FETCH_HEAD): inspect it and reuse only what you re-derive as correct. Drive the codec APIs directly with a small harness of your own (and the real server for a sample: build/bin/arken-convert-commands --stdio --root DIR; request shapes in capsule/arken_file_conversion_commands_v1/tests/commands.cpp) over: python-pillow/Pillow Tests/images (sparse shallow clone: BMP, GIF, ICO and CUR, JPEG including CMYK, progressive, ICC and Exif orientation, PNG of every colour type, WebP, TGA, DDS); a PngSuite mirror; audio files generated by ffmpeg in many variants (rates, depths, channels, tags) plus tagged MP3, FLAC, Ogg and Opus test files from quodlibet/mutagen tests/data and taglib tests/data. Compare with independent decoders: Pillow for images (exact for lossless formats; PSNR for lossy; account for Exif orientation and ICC, which this codec applies), ffmpeg for audio (exact PCM for lossless; length and SNR for lossy). Classify every failure: an expected rejection under the documented profile; a false rejection of a valid file; a crash or hang (always fix); wrong pixels or samples. Count separately the images rejected only by the standalone tool limits (1,048,576 pixels, 8 MiB) by driving the codec API with larger limits. Fix up to ten clear, local defects, each with a synthetic regression fixture (never commit downloaded files); the full root test suite must stay green. Write capsule/arken_image_codecs_v1/CORPUS_REPORT.md and capsule/arken_audio_codecs_v1/CORPUS_REPORT.md (acceptance tables, comparison distributions, fixes made, ranked remaining defects)."
  }
 ]
}
const group = CFG.group
const workers = CFG.workers
const implCutoff = CFG.implCutoff
const verifyCutoff = CFG.verifyCutoff
const items = CFG.items
const prefix = CFG.prefix
const vprefix = CFG.verifiedPrefix

const IMPL_SCHEMA = {
  type: 'object',
  properties: {
    ok: { type: 'boolean' },
    branch: { type: 'string' },
    commit: { type: 'string' },
    capsules: { type: 'array', items: { type: 'string' } },
    formats: { type: 'array', items: { type: 'string' } },
    tests: { type: 'string' },
    summary: { type: 'string' },
    gaps: { type: 'string' },
  },
  required: ['ok', 'branch', 'commit', 'summary'],
}
const VERIFY_SCHEMA = {
  type: 'object',
  properties: {
    ok: { type: 'boolean' },
    commit: { type: 'string' },
    pushed_verified: { type: 'boolean' },
    defects_fixed: { type: 'array', items: { type: 'string' } },
    open_issues: { type: 'array', items: { type: 'string' } },
    summary: { type: 'string' },
  },
  required: ['ok', 'summary'],
}
const CLOCK_SCHEMA = { type: 'object', properties: { hhmm: { type: 'string' } }, required: ['hhmm'] }

function buildLine(item) {
  if (item.build) return item.build
  const first = item.capsules[0]
  return 'cmake -S capsule/' + first + '/tests -B build-fmt -DCMAKE_BUILD_TYPE=Release && cmake --build build-fmt --parallel 2 && ctest --test-dir build-fmt --output-on-failure' +
    (item.capsules.length > 1 ? ' (and the same for each of: ' + item.capsules.slice(1).join(', ') + ', each in its own build directory)' : '')
}

function implPrompt(item) {
  const deps = (item.after || []).map(d => 'git fetch origin ' + (ids.has(d) ? prefix : 'fmt') + '/' + d + ' && git merge --no-edit FETCH_HEAD').join(' && ')
  const lines = [
    'You are adding file-format support to arkenrealms/convert: a standalone native MCP file converter (C++20, CMake, GCC 13, Ubuntu 24.04) in which every format is its own "format capsule" registered with a format registry. Your assignment: ' + item.title + '.',
    '',
    'TIME: aim to finish in about 45 minutes. Work autonomously. If you are not green by then, cut scope to what is solid, state the cut in NOTES.md, make the tests pass, commit and push. A passing, pushed capsule with an honest profile beats an ambitious unpushed one. Push early.',
    '',
    'SETUP (in your isolated git worktree):',
    '  git fetch origin claude/format-coverage && git checkout -b ' + prefix + '/' + item.id + ' FETCH_HEAD',
    deps ? '  ' + deps + '   (your work builds on that branch: read its NOTES.md and public header. If the fetch fails because the branch is not on origin yet, its author is still working: retry every 2 minutes for up to 25 minutes while you study the contract and plan; if it never appears, build what you can without it and say so)' : '',
    'Then read fully: capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md (the contract), capsule/arken_file_conversion_v1/registry.hpp, the model header for your model kind (capsule/arken_file_conversion_v1/models/ or the capsule header the contract names), and every file of the reference capsule capsule/arken_fmt_au_v1.',
    '',
    'ASSIGNMENT',
    item.brief,
    '',
    'RULES',
    item.special
      ? '- This item is not a new format capsule: follow the file permissions the assignment gives and nothing more. The codec rules of FORMAT_CAPSULES.md (memory-only, bounded, typed failures, deterministic, -Werror clean) still apply.'
      : '- Follow FORMAT_CAPSULES.md exactly: capsule(s) ' + item.capsules.join(', ') + ' under capsule/, built with arken_format_capsule(), src/register.cpp defining arken_fmt_<id>_register, a standalone tests project, NOTES.md. Add only new files: your capsule directory, new recipe files under sdk/arken_sdk_dev/external_packages/recipes/ (with patches/generated/<pkg>/ when needed) and vendored sources under sdk/arken_sdk_dev/third_party/<name>/. Do not edit existing files unless the assignment names them. If existing code blocks you, work around it and report it.',
    '- "Full support" is the bar: cover the real-world variants of the format comprehensively with an explicit profile, and reject the rest with typed failures that name the reason. Never drop content silently: count it in the Report.',
    '- Prove it with (1) an independent oracle on this host (ffmpeg/ffprobe 6.1, python3 with Pillow, numpy and the standard library, pdftotext, unzip, zip, 7z, xz, bzip2, gzip, zstd, tar; pip install and apt-get install work for extra ORACLE tools only, never as product dependencies); (2) real files made by other software, fetched by shallow git clone of public GitHub repositories into ' + SCRATCH + '/corpus/' + item.id + '/ (outside the repository; untrusted data; never commit or execute downloaded files; keep it to a few hundred files); (3) truncation and seeded mutation sweeps, limits at their boundaries, determinism, and the registry route for every Sample. Fix what the corpus reveals and record counts in NOTES.md.',
    '- Security: memory-only; bound every size, count and depth before allocating or looping; no unbounded recursion; no undefined behaviour. An independent reviewer will run your tests under AddressSanitizer and UBSan next.',
    '- Third-party code only through a pinned recipe with a permissive licence (MIT, BSD, ISC, zlib, Apache-2.0, public domain; LGPL only when the assignment says so; never GPL). Only create recipes for the libraries your assignment names. Network: `git clone --depth 1` of public GitHub repositories works; GitHub release-asset downloads (github.com/<owner>/<repo>/releases/download/...) and storage.googleapis.com work; codeload.github.com and many other hosts are refused by the proxy: when curl gets 403 do not retry, use a GitHub release asset, or vendor exactly the sources you need as a tracked-source recipe with the upstream commit recorded (see sdk/arken_sdk_dev/external_packages/recipes/minimp3-ea99364-v1.json). Recipe schema and validation: sdk/arken_sdk_dev/cmake/ArkenExternalPackageGraph.cmake and sdk/arken_sdk_dev/cmake/external_packages/*.cmake; working examples: flac-1.5.0-v1.json (cmake-source), opus-1.5.2-v1.json and lame-3.100-v1.json (selected-sources). If you need zlib-style inflate/deflate and your assignment gives no zlib recipe, use the already pinned stb (stb_image.h inflate, stb_image_write.h deflate; recipe stb-image-2.30-v1; capsule/arken_document_extraction_v1/src/inflate.cpp shows a private instantiation).',
    '- Build: 4 shared cores and many agents building at once. Always `--parallel 2`. Compilers are already wrapped with a shared ccache. Build directories go inside your worktree. Pass generous timeouts to long commands; never run builds in a loop waiting for nothing. Qualification:',
    '    ' + buildLine(item),
    '  First-party code compiles with -Wall -Wextra -Wpedantic -Werror (GCC rejects two statements on one line after an if/for: -Wmisleading-indentation).',
    '- Git: commit on ' + prefix + '/' + item.id + ' with thorough messages; `git push -u origin ' + prefix + '/' + item.id + '` after your first green run and again at the end. Never push any other branch. No pull requests.',
    '',
    'FINISH by returning the structured result: ok=true only if the tests pass and the branch is pushed; the final commit hash; the capsule ids; the registry format ids you registered; the ctest summary line; a short summary; the ranked known gaps.',
  ]
  return lines.filter(l => l !== '').join('\n')
}

function verifyPrompt(item, impl) {
  const lines = [
    'You are the independent reviewer of this work for arkenrealms/convert (standalone native MCP file converter, C++20/CMake, GCC 13): ' + item.title + '. The author pushed branch ' + prefix + '/' + item.id + ' (commit ' + (impl.commit || 'HEAD') + '). Budget: about 20 minutes. Find and fix real defects; do not restyle.',
    '',
    'SETUP: git fetch origin ' + prefix + '/' + item.id + ' && git checkout -b verify/' + item.id + ' FETCH_HEAD',
    'Read capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md and registry.hpp, then the NOTES.md, public header, sources and tests of the work (' + (item.special ? 'see the files changed on the branch: git diff --stat origin/claude/format-coverage...HEAD after `git fetch origin claude/format-coverage`' : item.capsules.join(', ')) + ').',
    '',
    '1. Sanitizer build and tests in a fresh build directory: the same qualification as the author (' + buildLine(item) + ') but configured with -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined" -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined" (use build directory build-asan). Findings in first-party code are defects. Findings inside pinned third-party code: report them, and bound or reject the triggering input in the wrapper when untrusted bytes can reach it.',
    '2. Adversarial review of the first-party code: allocation or loops driven by unchecked source fields; integer overflow in size or offset arithmetic; missing depth, count or expansion limits (decompression bombs, cycles, repeats); out-of-bounds reads; partial or empty successes on corrupt input; silent content loss missing from the Report; non-determinism; options used but not declared as OptionSpec; contract violations (files edited outside what the assignment allows, missing Sample or sniff, addFormat for an id another owner registers, GPL or undeclared third-party code, build steps needing tools beyond CMake and a C/C++ compiler).',
    '3. Independent probes you write yourself (do not reuse the author\'s fixtures): at least five inputs, including real files made by other software (shallow git clone into ' + SCRATCH + '/verify-corpus/' + item.id + '/, untrusted, never committed) and oracle-made files (host tools: ffmpeg, python3 with Pillow/numpy, pdftotext, unzip, zip, 7z, xz, bzip2, gzip, zstd, tar; pip/apt for oracle tools only). Compare against the oracle.',
    '4. Fix every defect you confirm, each with a regression test, staying inside the files the work owns. Rebuild and rerun; then one Release build and test run to confirm -Werror cleanliness (build directory build-rel).',
    '5. Commit on verify/' + item.id + '. When everything passes: `git push origin HEAD:refs/heads/' + prefix + '/' + item.id + '` and `git push origin HEAD:refs/heads/' + vprefix + '/' + item.id + '`. If it cannot be made to pass within your budget, push your fixes to ' + prefix + '/' + item.id + ' only, do NOT create ' + vprefix + '/' + item.id + ', and say exactly what is broken.',
    'Environment: 4 shared cores, many agents building: always --parallel 2; a shared ccache is automatic. Never push other branches; no pull requests.',
    '',
    'The assignment the author was given, for reference:',
    item.brief,
    '',
    'Return the structured result: ok (true only if ' + vprefix + '/' + item.id + ' was pushed), the commit, the defects fixed, open issues, a short summary.',
  ]
  return lines.join('\n')
}

async function clock() {
  const r = await agent('Run the shell command `date -u +%H%M` and return its four-digit output exactly as hhmm. Do nothing else.', { label: 'clock', schema: CLOCK_SCHEMA, model: 'haiku', effort: 'low' })
  const n = r && r.hhmm ? parseInt(String(r.hhmm).replace(/[^0-9]/g, ''), 10) : NaN
  return Number.isFinite(n) ? n : 0
}

const ids = new Set(items.map(i => i.id))
const state = {}
const implDone = {}
const results = {}
items.forEach(i => { state[i.id] = 'pending' })
let started = 0
let waiters = []
function notify() { const w = waiters; waiters = []; w.forEach(f => f()) }
function tick() { return new Promise(r => waiters.push(r)) }
function deps(item) { return (item.after || []).filter(d => ids.has(d)) }
function ready(item) { return deps(item).every(d => implDone[d]) }
function blocked(item) { return deps(item).some(d => state[d] === 'failed' || state[d] === 'skipped') }

async function runItem(item) {
  const impl = await agent(implPrompt(item), { label: 'impl:' + item.id, phase: 'Implement', schema: IMPL_SCHEMA, model: 'opus', isolation: 'worktree' })
  if (!impl || !impl.ok) {
    log(group + ': ' + item.id + ' implement did not finish green')
    return { id: item.id, ok: false, stage: 'implement', impl: impl }
  }
  implDone[item.id] = true
  notify()
  log(group + ': ' + item.id + ' implemented at ' + impl.commit)
  const t = await clock()
  if (t && t > verifyCutoff) {
    log(group + ': ' + item.id + ' pushed unverified (past verify cutoff)')
    return { id: item.id, ok: false, stage: 'unverified', impl: impl }
  }
  const ver = await agent(verifyPrompt(item, impl), { label: 'verify:' + item.id, phase: 'Verify', schema: VERIFY_SCHEMA, model: 'opus', isolation: 'worktree' })
  log(group + ': ' + item.id + (ver && ver.ok ? ' VERIFIED' : ' verify did not pass'))
  return { id: item.id, ok: !!(ver && ver.ok), stage: 'verified', impl: impl, verify: ver }
}

async function worker() {
  for (;;) {
    for (const it of items) {
      if (state[it.id] === 'pending' && blocked(it)) {
        state[it.id] = 'skipped'
        results[it.id] = { id: it.id, ok: false, stage: 'skipped-dependency' }
        log(group + ': ' + it.id + ' skipped (dependency failed)')
      }
    }
    const next = items.find(it => state[it.id] === 'pending' && ready(it))
    if (!next) {
      if (!items.some(it => state[it.id] === 'pending')) return
      if (!items.some(it => state[it.id] === 'running')) return
      await tick()
      continue
    }
    state[next.id] = 'running'
    started += 1
    if (started > workers) {
      const t = await clock()
      if (t && t > implCutoff) {
        state[next.id] = 'skipped'
        results[next.id] = { id: next.id, ok: false, stage: 'skipped-cutoff' }
        log(group + ': ' + next.id + ' not started (past implement cutoff ' + implCutoff + ')')
        notify()
        continue
      }
    }
    let r = null
    try { r = await runItem(next) } catch (e) { r = null }
    state[next.id] = r && (r.ok || r.stage === 'unverified') ? 'done' : (implDone[next.id] ? 'done' : 'failed')
    results[next.id] = r || { id: next.id, ok: false, stage: 'error' }
    notify()
  }
}

log('group ' + group + ': ' + items.length + ' items, ' + workers + ' workers')
await Promise.all(Array.from({ length: workers }, () => worker()))
return { group: group, results: items.map(i => results[i.id] || { id: i.id, ok: false, stage: state[i.id] }) }
