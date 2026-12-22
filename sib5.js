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
 "group": "S5-new",
 "workers": 6,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt",
 "verifiedPrefix": "verified",
 "items": [
  {
   "id": "ora",
   "title": "Layered-image package capsule arken_fmt_ora_v1 (OpenRaster and Krita merged images)",
   "capsules": [
    "arken_fmt_ora_v1"
   ],
   "brief": "arken_fmt_ora_v1: layered raster packages that carry a flattened preview -> model image (decode only); family image. addFormat ora (extension ora; image/openraster) and kra (extension kra; application/x-krita). Both are ZIP packages: verify the mimetype member, read mergedimage.png (the full-resolution flattened image both formats store) through your own bounded ZIP reader (central directory driven; stored and deflate through the pinned stb inflate (recipe stb-image-2.30-v1; see capsule/arken_document_extraction_v1/src/inflate.cpp for a private instantiation); CRC checked; sizes bounded before inflating; encrypted or ZIP64 members rejected) and decode it with the image capsule's PNG decoder (link arken_image_codecs_v1; private_dependencies). For ORA also parse stack.xml to Report the canvas size and the layer count, and when mergedimage.png is absent (old files) composite the layers yourself: PNG layers bottom to top at their x,y offsets with opacity and visibility, normal (src-over) blending only; any other composite-op is a typed failure naming it. For KRA without mergedimage.png fail with a typed failure that says the file has no flattened image. Dimensions and pixel limits before decoding. Oracle: Pillow opens mergedimage.png extracted with Python zipfile (exact pixels); author ORA fixtures with Python (zipfile + Pillow) including multi-layer ones for the compositor; corpus: .ora and .kra samples from public GitHub repositories."
  },
  {
   "id": "tnef",
   "title": "TNEF and Apple Mail capsule arken_fmt_tnef_v1 (winmail.dat, emlx)",
   "capsules": [
    "arken_fmt_tnef_v1"
   ],
   "brief": "arken_fmt_tnef_v1: Microsoft TNEF attachments and Apple Mail message files; no third-party code; family email. addFormat tnef (extensions tnef, dat is NOT claimed: winmail.dat is selected by content sniffing on the 0x223E9F78 signature or by input_format; media type application/vnd.ms-tnef) -> model archive (models/archive.hpp: every attachment as a file entry with a sanitised unique name, plus body.txt, body.html or body.rtf when the message carries a body) and -> model document (subject as a heading, a table of attachments, the text body). Parse the TNEF stream: signature and key, message and attachment level attributes with checksums verified, attAttachRenddata as the attachment boundary, attAttachTitle, attAttachData, attAttachment and attMAPIProps property lists (typed MAPI properties including multi-value and named properties; PR_ATTACH_LONG_FILENAME, PR_ATTACH_DATA_BIN, PR_ATTACH_MIME_TAG, PR_BODY, PR_BODY_HTML, PR_RTF_COMPRESSED with your own LZFu decompressor (compressed and uncompressed forms, CRC checked), PR_SUBJECT); code page from attOemCodepage for 8-bit strings (Windows-1252 and UTF-8 through your own tables; others a typed failure unless option lossy=true); embedded messages (attachments that are TNEF themselves) kept as .tnef entries to a depth limit. addFormat emlx (extension emlx; Apple Mail): the leading byte-count line, the RFC 822 message of exactly that length, and the trailing XML property list (flags to the Report); Transcoder emlx->eml when another capsule registers the id eml: you cannot rely on that, so register a Decoder emlx->archive with one entry message.eml plus the plist as metadata.plist, and say in NOTES that emlx->eml is the archive entry. Every length bounded against the stream. Oracle: tnefparse (pip install tnefparse) for attachment names, sizes and bytes; corpus: the tnef test files in verdammelt/tnef (tests/files) and koodaamo/tnefparse tests (shallow clones)."
  },
  {
   "id": "xps",
   "title": "XPS document reader capsule arken_fmt_xps_v1",
   "capsules": [
    "arken_fmt_xps_v1"
   ],
   "brief": "arken_fmt_xps_v1: XPS and OpenXPS documents -> model document (text extraction; never rendering); addFormat xps (extension xps; application/vnd.ms-xpsdocument) and oxps (extension oxps; application/oxps); family document; decode only. Own bounded ZIP reader (central directory; stored and deflate through the pinned stb inflate, recipe stb-image-2.30-v1, private instantiation as in capsule/arken_document_extraction_v1/src/inflate.cpp; interleaved piece members name/[n].piece and [n].last.piece reassembled; sizes bounded before inflating) and your own bounded XML reader (UTF-8 and UTF-16; no DTD). Follow _rels/.rels to the FixedDocumentSequence, each FixedDocument, and each FixedPage in order. On a page collect Glyphs elements: UnicodeString (with the {} escape), OriginX, OriginY, FontRenderingEmSize and the RenderTransform chain of the element and its Canvas ancestors (matrix composition); when UnicodeString is empty and only Indices are present the text is not recoverable: count it in the Report. Reconstruct reading order from positions: lines by baseline, words by gaps relative to the font size, paragraphs by line spacing; headings from font-size ratios when option detect_headings=true; a thematic break between pages when option page_breaks=true. Hyperlinks from FixedPage.NavigateUri. Options pages (a range), page_breaks, detect_headings. Limits on parts, pages and glyph runs. Oracle: a reference extractor in Python (zipfile + xml.etree) using the same ordering rule, compared word for word; fixtures authored by hand following the XPS specification, plus real .xps/.oxps files from public GitHub repositories."
  },
  {
   "id": "hwp",
   "after": [
    "cfb"
   ],
   "title": "Hangul word processor reader capsule arken_fmt_hwp_v1 (HWP 5 and HWPX)",
   "capsules": [
    "arken_fmt_hwp_v1"
   ],
   "brief": "arken_fmt_hwp_v1: Hancom Hangul documents -> model document (decode only; family document). addFormat hwp (extension hwp; application/x-hwp): HWP 5.x binary through the compound-file reader from fmt/cfb (link arken_fmt_cfb_v1; private_dependencies): the FileHeader stream (signature, version, flags: compressed, password-protected and DRM documents; the latter two are typed failures), DocInfo and BodyText/Section0..N streams, raw-deflate decompression of each stream through the pinned stb inflate (recipe stb-image-2.30-v1; a raw deflate stream without the zlib header: handle it explicitly) with an expansion bound, the record structure (tag, level, size with the 0xFFF extended size), HWPTAG_PARA_HEADER and HWPTAG_PARA_TEXT (UTF-16LE with inline, extended and char control codes of 1 or 8 code units: skip their payloads exactly), tables from HWPTAG_CTRL_HEADER 'tbl ' with HWPTAG_LIST_HEADER cells in row-major order, paragraph heading levels from the paragraph shape and style where reachable in your budget, footnotes and headers excluded from the main story and counted. The PrvText stream is a fallback when the body cannot be read (reported). addFormat hwpx (extension hwpx; application/hwp+zip): the OWPML package (your own bounded ZIP reader with stb inflate, and bounded XML): Contents/section*.xml with hp:p, hp:run, hp:t, hp:tbl/hp:tr/hp:tc, hp:lineBreak; headings from the outline styles. Oracle: pyhwp (pip install pyhwp; its hwp5txt tool) or olefile-based reference extraction written in the test tooling; corpus: .hwp and .hwpx samples from public GitHub repositories (mete0r/pyhwp tests, hahnlee/hwp.js)."
  },
  {
   "id": "avro",
   "title": "Apache Avro reader capsule arken_fmt_avro_v1",
   "capsules": [
    "arken_fmt_avro_v1"
   ],
   "brief": "arken_fmt_avro_v1: Apache Avro object container files (format id avro; extension avro; media type application/avro; family data; decode only) -> model data (an array of records as objects; models/data.hpp) and -> model table for flat record schemas (arken_document_extraction_v1/tabular.hpp). No third-party code. The container: magic Obj\\x01, the file metadata map (avro.schema, avro.codec), the 16-byte sync marker verified after every block, blocks with object counts and byte sizes bounded against the file; codecs null, deflate (raw deflate through the pinned stb inflate, recipe stb-image-2.30-v1, with an expansion bound) and snappy (your own small decoder plus the trailing CRC-32C check); bzip2, xz and zstandard are a typed failure naming the codec. The schema: your own bounded JSON reader; primitive types, records (nested), enums, arrays, maps, unions (null unions become nullable values; other unions take the branch value), fixed, named-type references and recursion bounded by depth; logical types decimal (exact text), uuid, date, time-millis/micros, timestamp-millis/micros (RFC 3339, UTC), local-timestamp, duration. Binary decoding with zig-zag varints bounded, block-encoded arrays and maps including negative counts with byte sizes. The table Decoder accepts records whose fields are scalars or nullable scalars (nested fields are flattened with dotted names one level deep by option flatten, otherwise a typed failure nested_schema naming the field). Report the schema name, codec, blocks and records. Oracle: fastavro (pip install fastavro python-snappy cramjam) writes fixtures at test time across codecs and types and reads the same values; corpus: the interop and test data of apache/avro (sparse shallow clone of share/test/data)."
  },
  {
   "id": "stats",
   "title": "Statistical data files capsule arken_fmt_stats_v1 (SPSS, Stata, SAS) via ReadStat",
   "capsules": [
    "arken_fmt_stats_v1"
   ],
   "brief": "arken_fmt_stats_v1: statistical package data files -> model table (arken_document_extraction_v1/tabular.hpp; decode only; family table) through pinned ReadStat 1.1.9 (MIT; GitHub release asset of WizardMac/ReadStat; recipe readstat-1.1.9-v1 with the selected-sources adapter: the library sources under src/ with the spss, stata and sas readers; no command-line tool, no tests, no fuzzers; iconv comes from glibc; zlib is needed only for .zsav: leave it out and report zsav as unsupported unless you can satisfy it from the pinned stb inflate with a small shim, which is not required). addFormat sav (extension sav; application/x-spss-sav; SPSS system files), por (extension por; SPSS portable), dta (extension dta; application/x-stata-dta; Stata 104-119), sas7bdat (extension sas7bdat; application/x-sas-data) and xpt (extension xpt; SAS transport v5/v8). Read strictly from memory through ReadStat's io handlers (open, close, seek, read, update all backed by the byte span; never a path). Map variables to columns (name as the header; option header = name | label), values to typed cells: numbers exactly, strings in UTF-8 (ReadStat converts from the file encoding), dates and date-times recognised from the variable format (SPSS DATE/DATETIME/ADATE..., Stata %td/%tc/%tm..., SAS DATE/DATETIME/TIME families) and rendered as ISO 8601, system-missing and tagged missing values as blank cells with a Report count; value labels applied when option value_labels=true (default false) and always reported. Row, column and cell limits enforced inside the handlers (return READSTAT_HANDLER_ABORT) so a hostile row count cannot allocate. The library is a parser of untrusted input written in C: run your tests under AddressSanitizer yourself, on a corpus, before pushing, and wrap anything it mishandles. Oracle: pyreadstat and pandas (pip install pyreadstat pandas) write fixtures at test time and read the same values; corpus: the test files of WizardMac/ReadStat and Roche/pyreadstat (shallow clones)."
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
