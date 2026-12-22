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
 "group": "S2-media",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt2",
 "verifiedPrefix": "verified2",
 "items": [
  {
   "id": "mpa",
   "title": "MPEG audio Layer I/II capsule arken_fmt_mpa_v1 (MP2, MP1 decode)",
   "capsules": [
    "arken_fmt_mpa_v1"
   ],
   "brief": "arken_fmt_mpa_v1: MPEG-1/2 Audio Layer I and Layer II decode to model audio. addFormat mp2 (extensions mp2, mpa; audio/mpeg; family audio) and mp1 (extension mp1); decode only (state that there is no encoder). Use the vendored minimp3 (existing recipe minimp3-ea99364-v1: link arken::external_minimp3_v1 and instantiate the implementation privately in your capsule with unique static symbols, as capsule/arken_audio_codecs_v1/src/minimp3.c does). Frame sync scan with ID3v2, ID3v1 and APE tags skipped and counted, free-format streams rejected, a stream that changes layer or sample rate rejected, CRC-protected frames accepted, exact frame counts, 16-bit output, limits on frames and samples. Oracle: ffmpeg writes MP2 fixtures at test time (several bitrates and sample rates, mono and stereo) and its decode must match yours in length and within an SNR threshold."
  },
  {
   "id": "amr",
   "title": "AMR speech capsule arken_fmt_amr_v1",
   "capsules": [
    "arken_fmt_amr_v1"
   ],
   "brief": "arken_fmt_amr_v1: AMR speech files. addFormat amr (extension amr; audio/amr; AMR-NB, 8 kHz) and awb (extension awb; audio/amr-wb; AMR-WB, 16 kHz); family audio. Pin opencore-amr 0.1.6 (Apache-2.0; https://downloads.sourceforge.net/project/opencore-amr/opencore-amr/opencore-amr-0.1.6.tar.gz: sourceforge downloads work through this proxy; recipe opencore-amr-0.1.6-v1 with the selected-sources adapter: the AMR-NB decoder and encoder and the AMR-WB decoder sources; no autotools). Decode the single-channel storage formats ('#!AMR\\n' and '#!AMR-WB\\n'; the multichannel magics are a typed failure): every frame type including SID and NO_DATA, the frame quality bit, exactly 160 or 320 samples per frame, 16-bit mono output. Encoder amr<-audio (AMR-NB; option mode from 4.75 to 12.2 kbps, default 12.2; DTX off): the input must be mono, 8000 Hz, 16-bit, otherwise a typed failure naming the audio sample_rate and channels options. Mark it lossy. Oracle: ffmpeg decodes your AMR output and your decoder matches ffmpeg's decode of ffmpeg-made files in length and within an SNR threshold."
  },
  {
   "id": "lz4",
   "title": "LZ4 capsule arken_fmt_lz4_v1",
   "capsules": [
    "arken_fmt_lz4_v1"
   ],
   "brief": "arken_fmt_lz4_v1: LZ4 frame streams over model archive (format id lz4; extensions lz4, tar.lz4; media type application/x-lz4; family archive). Pin lz4 1.10.x (BSD-2-Clause for lib/; GitHub release asset of lz4/lz4; recipe lz4-<version>-v1; selected sources lz4.c, lz4hc.c, lz4frame.c, xxhash.c). The frame format: linked and independent blocks, block and content checksums verified, declared content size checked, concatenated and skippable frames, legacy frames read, dictionaries unsupported (typed failure); incremental expansion bound. A single file entry per models/archive.hpp; add tar payload detection only if fmt/archivekit exists on origin when you start (git fetch origin fmt/archivekit; if it exists merge it and link arken_fmt_tar_v1), otherwise single-file only and say so. Encoder: option level (1-12), content checksum on, deterministic. Oracle: the lz4 CLI (apt-get install lz4) and python lz4 (pip install lz4) in both directions."
  },
  {
   "id": "icns",
   "title": "Apple ICNS capsule arken_fmt_icns_v1",
   "capsules": [
    "arken_fmt_icns_v1"
   ],
   "brief": "arken_fmt_icns_v1: Apple icon images <-> model image (format id icns; extension icns; media type image/icns; family image). Read: the icns header and element table, bounded; choose the largest rendition by pixel area (Report every element type found; Image::frameCount = number of renditions; DecodeOptions-like option rendition to pick another by index); element kinds: PNG payloads (ic07-ic14, icp4-icp6 and the retina types) decoded with the image capsule's PNG decoder (link arken_image_codecs_v1; private_dependencies); JPEG 2000 payloads skipped and reported when another rendition exists, otherwise a typed failure unsupported_variant naming JPEG 2000; legacy 24-bit run-length RGB (is32, il32, ih32, it32 with its 4-byte prefix) with 8-bit masks (s8mk, l8mk, h8mk, t8mk); ARGB run-length (ic04, ic05, icsb); 1, 4 and 8-bit legacy icons with 1-bit masks (ICON, ICN#, icl4, icl8 and friends) using the classic Macintosh palettes; TOC, info and icnV elements skipped. Write: one PNG-backed element when the image is exactly 16, 32, 64, 128, 256, 512 or 1024 pixels square (any other size is a typed failure naming the allowed sizes; no resizing); deterministic. Oracle: Pillow reads and writes ICNS (exact pixels for PNG-backed elements); corpus: .icns files from public repositories."
  },
  {
   "id": "psd",
   "title": "Photoshop document reader capsule arken_fmt_psd_v1 (flattened composite)",
   "capsules": [
    "arken_fmt_psd_v1"
   ],
   "brief": "arken_fmt_psd_v1: Photoshop documents -> model image: the flattened composite only, no layers. addFormat psd (extension psd; image/vnd.adobe.photoshop) and psb (extension psb); family image; decode only. State at the top of NOTES.md that the product's Paint surface has its own PSD importer in the monorepo, and that this capsule exists so the standalone converter can read PSD and may be replaced by that owner. Header (8BPS; versions 1 and 2; 1-56 channels; depths 1, 8, 16 and 32; modes Bitmap, Grayscale, Indexed, RGB, CMYK, Duotone read as gray and reported, Lab converted to sRGB with a documented D50 adaptation; Multichannel is a typed failure); colour mode data (the palette); image resources scanned for the ICC profile (resource 1039: applied through the vendored skcms, recipe skcms-f0bbebb-v1, for RGB and gray; a CMYK profile through skcms when it parses, otherwise the simple inversion, reported) and the transparency index; the layer and mask section skipped by its length; composite image data raw or PackBits (per-row byte counts of 2 bytes, or 4 for PSB); 16-bit and 32-bit float samples converted to 8 bits (rounding; floats through the sRGB transfer function; reported); alpha from the first extra channel when the header's channel count exceeds the mode's; files saved without a composite detected where possible and reported. Dimension and pixel limits before allocation. Oracle: Pillow (composite of 8-bit RGB, gray and CMYK files) and psd-tools (pip install psd-tools) composites; corpus: psd-tools tests/psd_files (sparse shallow clone)."
  },
  {
   "id": "imagefx",
   "title": "Image processing filter capsule arken_fmt_imagefx_v1 (resize, rotate, flip, flatten)",
   "capsules": [
    "arken_fmt_imagefx_v1"
   ],
   "brief": "arken_fmt_imagefx_v1: a registry Filter for model image; it registers no format. Options: width and/or height (1-16384; aspect preserved when one is given; when both are given option fit = contain (default) | cover | stretch), resize_filter (lanczos3 default | bilinear | nearest | box) implemented as separable resampling in linear light with premultiplied alpha (sRGB decode and encode through tables; documented rounding), rotate (0 | 90 | 180 | 270), flip (horizontal | vertical), background (#rrggbb: flatten alpha onto it), grayscale (true: Rec.709 luma in linear light). Deterministic: prefer tables and integer or carefully ordered double arithmetic. Pixel and dimension limits enforced on the output before allocating. Report resized_from and resized_to; lossy when resampling or flattening. Oracle: Pillow resize with LANCZOS, BILINEAR, NEAREST and BOX: PSNR thresholds on photographic content and exact results for nearest and for integer box downscales; exact rotate and flip."
  },
  {
   "id": "radiance",
   "title": "Radiance HDR capsule arken_fmt_radiance_v1",
   "capsules": [
    "arken_fmt_radiance_v1"
   ],
   "brief": "arken_fmt_radiance_v1: Radiance RGBE pictures <-> model image (format id hdr; extension hdr; media type image/vnd.radiance; family image); no third-party code. Read: the #?RADIANCE or #?RGBE header (FORMAT 32-bit_rle_rgbe and 32-bit_rle_xyze; EXPOSURE, GAMMA and PRIMARIES noted in the Report), all eight resolution-string orientations, new-style run-length scanlines, old-style run-length and flat pixels; dimension limits before allocation. Converting high dynamic range to 8 bits is a rendering decision, made explicit: option tonemap (clamp, the default: linear values scaled by option exposure_stops and clamped; or reinhard: a global Reinhard curve on luminance), then the sRGB transfer function with rounding; XYZE converted to linear sRGB; Report tonemap, clipped_pixels and max_luminance. Write: 8-bit sRGB decoded to linear light and stored as RGBE with run-length encoding; alpha is a typed failure unless option background (#rrggbb) flattens it; deterministic. Lossy in both directions (say so). Oracle: check `ffmpeg -decoders | grep -i hdr`; otherwise imageio or OpenCV (pip install imageio opencv-python-headless) load the floats and the same tone curve applied in Python is compared within a threshold."
  },
  {
   "id": "exr",
   "title": "OpenEXR reader capsule arken_fmt_exr_v1",
   "capsules": [
    "arken_fmt_exr_v1"
   ],
   "brief": "arken_fmt_exr_v1: OpenEXR -> model image (format id exr; extension exr; media type image/x-exr; family image; decode only) through pinned tinyexr 1.0.x (BSD-3-Clause, single header; a GitHub release asset of syoyo/tinyexr if one exists, otherwise vendored as tracked-source with the exact commit; build it with TINYEXR_USE_MINIZ=0 and TINYEXR_USE_STB_ZLIB=1 against the pinned stb if that works, else with its bundled miniz (MIT) declared in the recipe; recipe tinyexr-<version>-v1; no threads, no OpenMP). Scanline and tiled single-part images; multipart files yield the first flat part (reported); deep images are a typed failure; channels R, G, B, A and Y (luminance-only gray); layer selection by option layer (default the unnamed or first layer); half, float and uint pixel types; the compressions tinyexr supports (NONE, RLE, ZIPS, ZIP, PIZ, and PXR24/B44 if present), others a typed failure naming the method; data and display windows (the data window placed inside the display window); non-Rec.709 chromaticities reported, not converted. High dynamic range to 8 bits is explicit, with the same option names as the Radiance capsule developed in parallel: tonemap (clamp default | reinhard), exposure_stops, then the sRGB transfer function; alpha clamped; Report clipped_pixels and max_luminance. tinyexr trusts headers: pre-parse and validate the version, channel list, windows, tile descriptions and offset tables yourself and reject anything outside limits BEFORE calling it. Oracle: OpenCV (pip install opencv-python-headless; set OPENCV_IO_ENABLE_OPENEXR=1) or imageio for float pixels with the same tone curve applied in Python; corpus: AcademySoftwareFoundation/openexr-images (sparse shallow clone of ScanLines, Tiles and TestImages); no crash or hang."
  },
  {
   "id": "zstd",
   "after": [
    "archivekit"
   ],
   "title": "Zstandard capsule arken_fmt_zstd_v1",
   "capsules": [
    "arken_fmt_zstd_v1"
   ],
   "brief": "arken_fmt_zstd_v1: Zstandard streams over model archive (format id zstd; extensions zst, tzst, tar.zst; media type application/zstd; family archive). Pin zstd 1.5.x (BSD-3-Clause; GitHub release asset of facebook/zstd; recipe zstd-<version>-v1; library only through selected sources from lib/common, lib/compress and lib/decompress; ZSTD_DISABLE_ASM; no threads, no legacy formats, no dictionary builder). Multi-frame and skippable frames, checksums verified, the window size limited from Limits (a frame needing more is a typed failure), incremental expansion bound, dictionaries unsupported (typed failure), tar payload detection through tar.hpp from fmt/archivekit (link arken_fmt_tar_v1). Encoder: option level (1-19, default 3), content checksum on, content size in the frame header, single-threaded and deterministic. Oracle: the zstd CLI and python zstandard (pip install zstandard) in both directions."
  },
  {
   "id": "alac",
   "after": [
    "mp4"
   ],
   "title": "Apple Lossless capsule arken_fmt_alac_v1",
   "capsules": [
    "arken_fmt_alac_v1"
   ],
   "brief": "arken_fmt_alac_v1: Apple Lossless through Apple's open-source ALAC codec (Apache-2.0; github.com/macosforge/alac has no release assets: vendor only the codec sources as a tracked-source recipe under sdk/arken_sdk_dev/third_party/alac with the exact commit recorded, not the CAF utility). MP4 container API from fmt/mp4 (link arken_fmt_mp4_v1). Register additional Decoders for the ids m4a, mp4 and mov (do NOT addFormat them) that decode the first ALAC track losslessly (16, 20, 24 and 32-bit; up to 8 channels with the ALAC channel layouts mapped to the model's channel order and mask; magic cookie parsing with its optional wrappers), failing fast with unsupported_codec on tracks that are not ALAC. addFormat alac (no extensions, so it is selected explicitly with output_format=alac; media type audio/mp4; family audio; notes say 'Apple Lossless in an M4A container') with an Encoder alac<-audio that writes an M4A holding one alac track through the mp4 muxer (frame size 4096; deterministic); exact round trip. Oracle: ffmpeg -c:a alac in both directions with bit-exact PCM across depths, rates and channel counts."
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
