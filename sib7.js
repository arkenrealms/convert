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
 "group": "S7-office",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt",
 "verifiedPrefix": "verified",
 "items": [
  {
   "id": "docxw",
   "after": [
    "dockit"
   ],
   "title": "DOCX writer capsule arken_fmt_docxw_v1",
   "capsules": [
    "arken_fmt_docxw_v1"
   ],
   "brief": "arken_fmt_docxw_v1: DOCX writer. The id docx is built in (decoder only): do NOT addFormat it; register Encoder docx<-document (arken_document_extraction_v1/api.hpp Document). Produce a valid WordprocessingML package with the dockit ZIP writer (capsule/arken_document_extraction_v1/kit.hpp from fmt/dockit; link arken_document_extraction_v1 and name it in private_dependencies): [Content_Types].xml, _rels/.rels, word/document.xml, word/styles.xml (Normal, Heading1-6, Title, ListParagraph, Quote, a code style, a table grid style, Hyperlink), word/numbering.xml (bullets and decimal numbering, 9 levels), word/settings.xml, docProps/core.xml without clock values; headings, paragraphs with bold and italic runs, line breaks and tabs, nested ordered and unordered lists, tables with a header row, hyperlinks through relationships (http, https, mailto only; others as plain text), block quotes, code blocks (monospace, whitespace preserved), thematic breaks; options page_size (a4|letter), font, font_size, title, author; deterministic bytes. Verify: your output re-read by the built-in DOCX extractor (ExtractDocx) yields an equal model; python-docx (pip install python-docx) opens it and yields the same text and structure; every part is well-formed XML and every relationship resolves."
  },
  {
   "id": "xlsxw",
   "after": [
    "dockit"
   ],
   "title": "XLSX writer capsule arken_fmt_xlsxw_v1",
   "capsules": [
    "arken_fmt_xlsxw_v1"
   ],
   "brief": "arken_fmt_xlsxw_v1: XLSX writer: Encoder xlsx<-table (the id xlsx is built in: do NOT addFormat; read arken_document_extraction_v1/tabular.hpp for Table). Valid SpreadsheetML through the dockit ZIP writer (kit.hpp from fmt/dockit; link arken_document_extraction_v1; private_dependencies): [Content_Types].xml, relationships, xl/workbook.xml, one worksheet (option sheet_name, validated against Excel's naming rules), shared strings, xl/styles.xml with date and date-time number formats, typed cells (numbers written exactly, booleans, ISO dates and date-times converted to serials in the 1900 date system, text with xml:space where needed, the _xHHHH_ escaping for control characters), option header_row (bold and frozen first row), column widths from content (bounded), grid limits 1,048,576 rows and 16,384 columns and 32,767 characters per cell enforced with typed failures, docProps without clock values. Deterministic. Verify: re-read by the built-in XLSX reader equals the source table; openpyxl (pip install openpyxl) reads the same values and types."
  },
  {
   "id": "doc",
   "after": [
    "cfb"
   ],
   "title": "Legacy Word .doc reader capsule arken_fmt_doc_v1",
   "capsules": [
    "arken_fmt_doc_v1"
   ],
   "brief": "arken_fmt_doc_v1: legacy Word 97-2003 binary documents -> model document (format id doc; extensions doc, dot; media type application/msword; family document; decode only). Use the compound-file reader from fmt/cfb (link arken_fmt_cfb_v1; private_dependencies). Parse the FIB (magic and version checks; the encrypted/obfuscated flag is a typed failure), locate the table stream (0Table or 1Table), read the piece table (Clx) and assemble the main document text from compressed (CP1252 with the 0x82-0x9F specials) and UTF-16 pieces; use ccpText, ccpFtn, ccpHdd, ccpAtn, ccpEdn so only the main story is returned (footnotes, headers, annotations excluded and counted); paragraph boundaries; heading levels from paragraph styles (PAPX in the bin table plus the stylesheet: built-in Heading 1-9 style ids) where reachable in your budget; tables from cell marks (0x07) and row ends; fields: keep the result text, drop the instruction, HYPERLINK fields become links; special characters (0x0B line break, 0x0C page break as a thematic break, 0x1E and 0x1F hyphens, 0x01/0x08 object and picture anchors dropped and counted). Word 6/95 and older files are a typed failure. Bound every offset against the stream sizes. Oracle: antiword or catdoc (apt-get install antiword catdoc) text comparison; corpus: apache/poi test-data/document/*.doc (sparse shallow clone)."
  },
  {
   "id": "xls",
   "after": [
    "cfb"
   ],
   "title": "Legacy Excel .xls reader capsule arken_fmt_xls_v1",
   "capsules": [
    "arken_fmt_xls_v1"
   ],
   "brief": "arken_fmt_xls_v1: legacy Excel 97-2003 BIFF8 workbooks -> model table (format id xls; extensions xls, xlt; media type application/vnd.ms-excel; family table; decode only; read arken_document_extraction_v1/tabular.hpp for Table). Compound-file reader from fmt/cfb (link arken_fmt_cfb_v1). Workbook stream records: BOF, BOUNDSHEET (names, hidden state, sheet type), SST with CONTINUE handling (compressed and uncompressed strings; rich-text and phonetic runs skipped), LABELSST, LABEL, RSTRING, NUMBER, RK, MULRK, FORMULA cached results (number; string through the following STRING record; boolean; error), BOOLERR, BLANK and MULBLANK, MERGEDCELLS (reported), XF and FORMAT for date detection (built-in and custom formats; 1900 or 1904 system from DATEMODE; dates rendered as ISO 8601), FILEPASS is a typed encrypted failure, BIFF5/7 read when it is simple, otherwise a typed failure naming the version. Option sheet (index or name; default the first visible worksheet). Report sheet names and count, rows, columns, formulas, merged ranges. Bound record lengths and cell coordinates. Oracle: xlrd (pip install xlrd) values and types; corpus: apache/poi test-data/spreadsheet/*.xls (sparse shallow clone)."
  },
  {
   "id": "ppt",
   "after": [
    "cfb"
   ],
   "title": "Legacy PowerPoint .ppt reader capsule arken_fmt_ppt_v1",
   "capsules": [
    "arken_fmt_ppt_v1"
   ],
   "brief": "arken_fmt_ppt_v1: legacy PowerPoint 97-2003 presentations -> model document (format id ppt; extensions ppt, pps, pot; media type application/vnd.ms-powerpoint; family document; decode only). Compound-file reader from fmt/cfb (link arken_fmt_cfb_v1). Parse the 'PowerPoint Document' stream record tree (containers and atoms, depth and size bounded), use the Current User stream, the UserEditAtom chain and PersistDirectoryAtom to find the live document and slides in presentation order (SlideListWithText and SlidePersistAtom), and extract text from TextCharsAtom, TextBytesAtom and CString under the TextHeaderAtom type: title placeholders become headings, body text becomes list items (indent levels from the paragraph style runs where reachable), other text paragraphs; emit a 'Slide N' heading per slide like the PPTX extractor; notes excluded by default (option include_notes); encrypted documents are a typed failure. Oracle: catppt (apt-get install catdoc) text comparison plus a reference record walk in Python with olefile; corpus: apache/poi test-data/slideshow/*.ppt (sparse shallow clone)."
  },
  {
   "id": "xml",
   "title": "Generic XML capsule arken_fmt_xml_v1 (XML to and from the data model, pretty/minify)",
   "capsules": [
    "arken_fmt_xml_v1"
   ],
   "brief": "arken_fmt_xml_v1: generic XML <-> model data (models/data.hpp); format id xml (extension xml; media type application/xml; family data). Own bounded XML 1.0 reader: UTF-8 and UTF-16 (BOM or declaration); no DTD processing (an internal subset is rejected; external entities are never resolved); the five predefined entities and numeric character references; namespaces kept as prefixed names; CDATA; comments and processing instructions dropped with Report counts; depth, attribute, name and size limits. Mapping (documented; reversible for its own output): an element becomes an object; attributes become members named with option attribute_prefix (default @); character data becomes member text_key (default #text), or the bare string when the element has only text; repeated child names become an array; option always_array (comma-separated element names) forces arrays; mixed content keeps order through a #mixed array; the document element name is the single top-level member. Writer: deterministic, escaped, option indent (0-8) and declaration (true|false); a data tree that is not a single-member object needs option root. Also a Transcoder xml->xml for pretty-print and minify without the model. Oracle: Python xml.etree plus a reference implementation of the same mapping written in the test; corpus: XML files from public repositories (pom.xml, SVG, RSS/Atom feeds, Android manifests)."
  },
  {
   "id": "epubw",
   "after": [
    "dockit"
   ],
   "title": "EPUB writer capsule arken_fmt_epubw_v1",
   "capsules": [
    "arken_fmt_epubw_v1"
   ],
   "brief": "arken_fmt_epubw_v1: EPUB 3 writer: Encoder epub<-document (the id epub is built in: do NOT addFormat). Valid EPUB 3.3 with an EPUB 2 NCX fallback through the dockit ZIP writer (kit.hpp from fmt/dockit; link arken_document_extraction_v1): mimetype first, stored and uncompressed; META-INF/container.xml; package.opf (options title, author, language default en; a deterministic identifier derived from a hash of the content, never the clock; dcterms:modified from an option or a fixed value); nav.xhtml; toc.ncx; chapters split at level-1 headings (option split_level 1-3); XHTML content documents with headings, paragraphs, nested lists, tables, links, block quotes, code blocks; one small embedded stylesheet. Verify with your own structural checks plus Python zipfile and XML parsers (mimetype position and storage, manifest/spine consistency, every href resolves, XHTML well-formed), and by re-reading with the built-in EPUB extractor to an equal model."
  },
  {
   "id": "wavpack",
   "title": "WavPack capsule arken_fmt_wavpack_v1",
   "capsules": [
    "arken_fmt_wavpack_v1"
   ],
   "brief": "arken_fmt_wavpack_v1: WavPack <-> model audio (format id wavpack; extension wv; media type audio/x-wavpack; family audio) through pinned WavPack 5.x (BSD-3-Clause; GitHub release asset of dbry/WavPack; recipe wavpack-<version>-v1; library sources only: no command-line tools, no assembly, no threads; DSD support disabled). Decode through the library's memory stream-reader callbacks: lossless integer audio 8 to 32 bits, mono to multichannel with the channel mask, hybrid lossy files (decoded, and reported as a lossy source), float WavPack as a typed failure unsupported_float, correction files not supported (stated), APEv2 and ID3 tags skipped and counted, the stored MD5 verified when present. Encode lossless with fixed settings (no tags, MD5 on), deterministic. Oracle: ffmpeg decodes your output to identical PCM, and you decode files written by ffmpeg and by the wavpack CLI (apt-get install wavpack) identically, across depths, rates and channel counts."
  },
  {
   "id": "pnm",
   "title": "Netpbm capsule arken_fmt_pnm_v1 (PBM, PGM, PPM, PAM, PFM)",
   "capsules": [
    "arken_fmt_pnm_v1"
   ],
   "brief": "arken_fmt_pnm_v1: the Netpbm family <-> model image; no third-party code. addFormat pbm (extension pbm), pgm (pgm), ppm (ppm), pnm (pnm: any of the three), pam (pam) and pfm (pfm); media types image/x-portable-bitmap, -graymap, -pixmap, -anymap, -arbitrarymap and image/x-portable-floatmap; family image. Read P1-P6 (ASCII and binary; comments wherever the specification allows; maxval 1-65535 scaled to 8 bits with rounding, with Image::sourceBitsPerChannel = 16 when maxval > 255; a binary file holding several images yields the first, with frameCount set), P7 PAM (TUPLTYPE BLACKANDWHITE, GRAYSCALE and RGB with their _ALPHA forms; DEPTH 1-4; MAXVAL to 65535) and PFM (Pf and PF; the scale sign gives endianness; rows bottom-up; floats clamped to [0,1] and sRGB-encoded by default, option transfer = srgb | linear; Report the count of clamped values). Header fields bounded before any allocation. Write: pbm only for pure black/white opaque images, pgm for opaque gray, ppm for opaque RGB (alpha is a typed failure that names pam), pam with the minimal tuple type, pnm as the smallest of the three that fits; binary by default, option ascii. Deterministic. Oracle: Pillow reads and writes PBM, PGM, PPM and PFM; ffmpeg reads and writes PAM; exact pixels both ways."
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
