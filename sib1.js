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
 "group": "S1-documents",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt2",
 "verifiedPrefix": "verified2",
 "items": [
  {
   "id": "subtitle",
   "title": "Subtitle formats capsule arken_fmt_subtitle_v1 (ASS/SSA, SBV, TTML, LRC, MicroDVD over a cue model; SRT and WebVTT at cue level)",
   "capsules": [
    "arken_fmt_subtitle_v1"
   ],
   "brief": "arken_fmt_subtitle_v1: subtitle formats over model subtitle (capsule/arken_file_conversion_v1/models/subtitle.hpp). The ids srt and vtt are built in as direct transcoders: do NOT addFormat them; register Decoders srt->subtitle and vtt->subtitle and Encoders srt<-subtitle and vtt<-subtitle with your own cue-level parser and writer (tolerant input: BOM, CRLF, missing indices, WebVTT headers, NOTE/STYLE/REGION blocks and cue settings dropped with Report counts). New formats with addFormat, family subtitle: ass (extensions ass, ssa; Advanced SubStation Alpha and SSA v4: Script Info, styles, Events with Dialogue lines; override tags for bold, italic and underline mapped, all other override tags and drawing commands dropped and counted; \\N and \\n line breaks; Comment lines dropped; Name to the cue speaker; the writer emits one default style), sbv (extension sbv; YouTube), ttml (extensions ttml, dfxp; TTML1 and IMSC text profile: begin, end and dur in clock-time and offset-time forms, frames with the frame rate attributes, nested timing containers, spans and br, styling dropped and counted; the writer emits plain TTML), lrc (extension lrc; lyrics with [mm:ss.xx] tags, multiple tags per line, metadata tags to the Report; end times derived from the next cue and reported), microdvd (extension sub; {start}{end} frame numbers with option fps default 23.976; SubViewer text files detected and read). Options shift_ms and fps. Oracle: ffmpeg converts between srt, ass and vtt (ffmpeg -i in.srt out.ass): compare cue times and text; corpus: subtitle sample files from public GitHub repositories."
  },
  {
   "id": "eml",
   "title": "Email message capsule arken_fmt_eml_v1 (EML and mbox)",
   "capsules": [
    "arken_fmt_eml_v1"
   ],
   "brief": "arken_fmt_eml_v1: Internet email messages. addFormat eml (extension eml; media type message/rfc822; family email) and mbox (extension mbox; application/mbox; family email). Decoder eml->document: the subject as a level-1 heading, a header table (From, To, Cc, Date, and Reply-To when present), then the body (prefer text/plain; otherwise text/html reduced with a small tag stripper of your own: block elements to paragraphs, links kept, script/style dropped), then a table listing attachments by name, type and size. Decoder eml->archive (models/archive.hpp): every attachment and inline part as a file entry with a sanitised unique name, plus body.txt and/or body.html and headers.txt. Full MIME: header unfolding, RFC 2047 encoded words, RFC 2231 parameter continuations and charsets, nested multipart (mixed, alternative, related, signed) to a depth limit, base64 and quoted-printable transfer encodings, charsets UTF-8, US-ASCII, ISO-8859-1, ISO-8859-15, Windows-1252 and UTF-16 through your own tables (any other charset is a typed failure naming it, unless option lossy=true), message/rfc822 attachments kept as .eml entries, S/MIME and PGP encrypted parts reported and not decrypted. Decoder mbox->archive: split on From_ lines (with >From unescaping) into numbered .eml entries. Bound part counts, nesting and decoded sizes. Oracle: Python's email package; corpus: Lib/test/test_email/data from python/cpython (sparse shallow clone) and other public .eml samples."
  },
  {
   "id": "ipynb",
   "title": "Jupyter notebook capsule arken_fmt_ipynb_v1",
   "capsules": [
    "arken_fmt_ipynb_v1"
   ],
   "brief": "arken_fmt_ipynb_v1: Jupyter notebooks (format id ipynb; extension ipynb; media type application/x-ipynb+json; family document). Own bounded JSON reader. nbformat 4 (all minor versions) and 3 (worksheets). Transcoder ipynb->markdown (the id markdown is built in: do NOT addFormat): markdown cells verbatim, code cells as fenced blocks with the kernel language, outputs when option include_outputs=true (default): stream text and text/plain results as fenced text blocks, error tracebacks with ANSI escapes stripped, images and rich HTML dropped with Report counts; raw cells as fenced text. Transcoder ipynb->py (addFormat py: extension py, media type text/x-python, family code): the percent format ('# %%' code cells, '# %% [markdown]' cells as comments), magics commented. Decoder ipynb->document so notebooks can become DOCX/PDF/HTML: markdown cells parsed by a small block parser of your own (ATX headings, paragraphs, lists, fenced code, block quotes; anything else as paragraphs), code cells and text outputs as code blocks. Cell source may be a string or a list of strings. Oracle: nbformat and nbconvert (pip install nbformat nbconvert) for text comparison; corpus: notebooks from public GitHub repositories."
  },
  {
   "id": "rtfw",
   "title": "RTF writer capsule arken_fmt_rtfw_v1",
   "capsules": [
    "arken_fmt_rtfw_v1"
   ],
   "brief": "arken_fmt_rtfw_v1: RTF writer: Encoder rtf<-document (the id rtf is built in: do NOT addFormat). RTF 1.9: font table (a proportional and a monospace font), colour table, \\ansi\\ansicpg1252 with \\uN escapes plus a fallback character for everything outside ASCII, a stylesheet with heading styles and outline levels, bold and italic runs, nested bulleted and numbered lists in the form both Word and LibreOffice read (list table with \\ls and \\ilvl, plus \\pntext fallbacks), tables (\\trowd, \\cellx, \\cell, \\row) with column widths from content, hyperlinks as HYPERLINK fields (http, https, mailto only), block quotes by indentation, code blocks in the monospace font with \\line, thematic breaks as a bordered empty paragraph. Escapes for backslash and braces. Deterministic. Verify: the output re-read by the built-in RTF extractor (ExtractRtf in arken_document_extraction_v1; link it) yields an equal model; striprtf (pip install striprtf) or unrtf (apt) yields the same text."
  },
  {
   "id": "mobi",
   "title": "Kindle/Mobipocket reader capsule arken_fmt_mobi_v1",
   "capsules": [
    "arken_fmt_mobi_v1"
   ],
   "brief": "arken_fmt_mobi_v1: Kindle and Mobipocket e-books -> model document. addFormat mobi (extensions mobi, prc; media type application/x-mobipocket-ebook; family ebook) and azw3 (extensions azw3, azw; application/vnd.amazon.ebook; family ebook); decode only. PalmDB container (record offsets bounded and monotonic), PalmDOC and MOBI headers, EXTH metadata (title, author to the Report and a leading title heading), text decompression: none, PalmDOC LZ77, and HUFF/CDIC; per-record trailing entries (multibyte and TBS flags); encodings CP1252 and UTF-8; any encryption type other than 0 is a typed drm failure. MOBI 6 text: the HTML-like markup read with a tolerant minimal tag parser of your own into headings, paragraphs, lists, block quotes, bold and italic, external links (filepos anchors dropped), mbp:pagebreak as thematic breaks. KF8 (azw3 and joint files with a BOUNDARY record: prefer the KF8 part): reassemble the XHTML flow from the skeleton and fragment index tables (INDX/TAGX/IDXT) and apply the same mapping; if the reassembly cannot be completed in your budget, read the raw text records in order and say so in NOTES.md and the Report. Images dropped with counts. Oracle: the Python mobi package (pip install mobi) for text comparison; corpus: public sample .mobi and .azw3 files from GitHub repositories."
  },
  {
   "id": "fb2",
   "title": "FictionBook capsule arken_fmt_fb2_v1",
   "capsules": [
    "arken_fmt_fb2_v1"
   ],
   "brief": "arken_fmt_fb2_v1: FictionBook 2 e-books (format id fb2; extension fb2; media type application/x-fictionbook+xml; family ebook). Own bounded XML reader (no DTD, no external entities; UTF-8, UTF-16, and windows-1251/1252/KOI8-R from the XML declaration through your own tables). Decoder fb2->document: title-info (book title as a level-1 heading, authors as a paragraph), body sections with nested titles as heading levels, p, empty-line, subtitle, epigraph and cite as block quotes, poem/stanza/v as paragraphs with line breaks, emphasis and strong, external links, tables, footnote bodies appended under a Notes heading when option include_notes=true, binary images dropped with a Report count. Encoder fb2<-document: valid FictionBook 2.1 (sections from headings, a deterministic id, lists as paragraphs with markers since FB2 has no lists, tables). Oracle: Python xml.etree text extraction; corpus: public .fb2 samples from GitHub repositories."
  },
  {
   "id": "msg",
   "after": [
    "cfb"
   ],
   "title": "Outlook .msg reader capsule arken_fmt_msg_v1",
   "capsules": [
    "arken_fmt_msg_v1"
   ],
   "brief": "arken_fmt_msg_v1: Outlook message files (format id msg; extension msg; media type application/vnd.ms-outlook; family email; decode only) -> model document (subject as a level-1 heading, a header table with From, To, Cc and Date, the body, an attachment table) and -> model archive (attachments as file entries with sanitised unique names plus body.txt). Compound-file reader from fmt/cfb (link arken_fmt_cfb_v1). MAPI property streams (__substg1.0_XXXXYYYY and __properties_version1.0): subject, sender name and address (with the SMTP address fallbacks), display To and Cc, recipient storages, client submit and delivery times (FILETIME to RFC 3339), the plain body (unicode and code-page ANSI), the HTML body, and the compressed RTF body (implement the LZFu decompressor; reduce to text with a small control-word stripper when no plain body exists), attachments (__attach_version1.0_#: long file name, MIME tag, data; embedded messages as nested .msg entries to a depth limit). Oracle: extract-msg (pip install extract-msg); corpus: apache/poi test-data/hsmf/*.msg (sparse shallow clone)."
  },
  {
   "id": "ini",
   "title": "Configuration text formats capsule arken_fmt_ini_v1 (INI, Java properties, dotenv)",
   "capsules": [
    "arken_fmt_ini_v1"
   ],
   "brief": "arken_fmt_ini_v1: configuration text formats over model data (models/data.hpp), family data. addFormat ini (extensions ini, cfg; media type text/plain): sections become objects, key=value and key: value, ';' and '#' comments, quoted values with escapes, keys before any section under the root, option typed_values (resolve booleans and numbers; default false: values stay text), option duplicate_keys (error|last|array). addFormat properties (extension properties; text/x-java-properties): the full Java syntax (separators, escapes, \\uXXXX, line continuations; input ISO-8859-1 or UTF-8 by option encoding). addFormat env (extension env; dotenv: export prefix, single and double quotes with escapes, comments; no interpolation; values stay text). Writers for each: deterministic; ini allows one level of nesting, the others flatten nested objects into dotted keys (option flatten) or fail with a typed failure. Oracle: Python configparser, javaproperties and python-dotenv (pip install javaproperties python-dotenv) both directions."
  },
  {
   "id": "plist",
   "title": "Apple property list capsule arken_fmt_plist_v1",
   "capsules": [
    "arken_fmt_plist_v1"
   ],
   "brief": "arken_fmt_plist_v1: Apple property lists <-> model data (models/data.hpp); format id plist (extension plist; media type application/x-plist; family data). XML plists (own bounded XML reader; dict, array, string, integer, real, true, false, date, data; the DOCTYPE line is tolerated but never processed) and binary plists (bplist00: trailer, offset table and object table with their reference sizes, integers up to 64 bits (128-bit values are a typed failure), reals, dates (the 2001 epoch converted to RFC 3339), data, ASCII and UTF-16 strings, UID as an object {CF$UID: n}, arrays, sets as arrays, dicts; cycle, depth and count limits; every offset bounded). The Decoder detects the flavour; the Encoder takes option format (xml default | binary) and is deterministic. Oracle: Python plistlib both directions; corpus: .plist files from public repositories."
  },
  {
   "id": "tablemarkup",
   "title": "Tables in markup capsule arken_fmt_tablemarkup_v1 (HTML and Markdown tables to and from the table model)",
   "capsules": [
    "arken_fmt_tablemarkup_v1"
   ],
   "brief": "arken_fmt_tablemarkup_v1: tables in markup, over model table (arken_document_extraction_v1/tabular.hpp). The ids html and markdown are built in: do NOT addFormat them. Decoder html->table: tolerant table extraction with your own minimal tokenizer (option table_index default 0; thead, tbody, tfoot; th and td; colspan and rowspan expanded, repeating the value or leaving blanks by option span_fill; nested tables flattened to text; entity decoding; whitespace collapsing; Report the number of tables found). Decoder markdown->table: GFM pipe tables (delimiter row, escaped pipes, inline code; option table_index). Encoder html<-table (escaped; thead from the first row by option header_row) and Encoder markdown<-table (pipe table, escaped pipes, numeric columns right-aligned). Other owners register html and markdown decoders for the document model and the registry tries routes in order, so your decoders must fail fast with a typed failure when the source holds no table. Oracle: pandas.read_html (pip install pandas lxml) for HTML tables; corpus: tables in HTML pages and Markdown files from public repositories."
  },
  {
   "id": "odfw",
   "after": [
    "dockit"
   ],
   "title": "OpenDocument writer capsule arken_fmt_odfw_v1 (ODT and ODS output)",
   "capsules": [
    "arken_fmt_odfw_v1"
   ],
   "brief": "arken_fmt_odfw_v1: OpenDocument writers: Encoder odt<-document and Encoder ods<-table (the ids odt and ods are built in: do NOT addFormat). Valid ODF 1.3 packages through the dockit ZIP writer (kit.hpp from fmt/dockit; link arken_document_extraction_v1): mimetype first and stored, META-INF/manifest.xml, content.xml, styles.xml, meta.xml without clock values. ODT: headings with outline levels, paragraphs, bold and italic spans, nested ordered and unordered lists, tables, hyperlinks, block quotes, preformatted text with preserved spaces (text:s) and line breaks, page breaks for thematic breaks by option. ODS: one sheet (option sheet_name), typed cells (float, boolean, date and date-time, string) with office:value attributes, no column-repeat padding. Deterministic. Verify by re-reading with the built-in ODT and ODS readers to equal models and with odfpy (pip install odfpy)."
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
