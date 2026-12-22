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
 "group": "S4-new",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt",
 "verifiedPrefix": "verified",
 "items": [
  {
   "id": "mesh",
   "title": "3D mesh formats capsule arken_fmt_mesh_v1 (STL, OBJ, PLY, OFF)",
   "capsules": [
    "arken_fmt_mesh_v1"
   ],
   "brief": "arken_fmt_mesh_v1: triangle-mesh 3D formats over a new model kind `mesh` that this capsule defines in its public header mesh.hpp (namespace arken::fmt::mesh): struct Mesh { std::vector<float> positions (xyz); std::vector<float> normals (xyz per vertex, optional); std::vector<float> uvs (uv per vertex, optional); std::vector<std::uint8_t> colors (rgba per vertex, optional); std::vector<std::uint32_t> triangles (three indices each); std::string name; } with documented invariants (finite coordinates, indices in range), plus small shared helpers other capsules can link (validation, per-face normals, vertex welding by exact position). State at the top of NOTES.md that the product's monorepo has its own unexported 3D model owner and that this capsule exists so the standalone converter can convert meshes; it may be replaced by that owner. No third-party code. addFormat, family model: stl (extension stl; model/stl): ASCII and binary detected by structure not by the 'solid' prefix alone, the triangle count cross-checked against the file size, facet normals ignored on read and recomputed on write, vertices welded exactly on read; binary writer by default, option ascii. obj (extension obj; model/obj): v, vn, vt, f with every index form (v, v/vt, v//vn, v/vt/vn), negative indices, polygons fan-triangulated, vertex colours after v, line continuations; o, g, s, usemtl, mtllib ignored and counted (materials are separate files); the distinct (v,vt,vn) triples become vertices; deterministic writer. ply (extension ply; model/ply): ASCII, binary little and big endian; element vertex with x y z, nx ny nz, s t or u v, red green blue alpha (uchar or float); element face with list properties of any integer types, polygons fan-triangulated; other elements and properties skipped by their declared sizes and counted; binary little-endian writer by default, option ascii. off (extension off; model/off): OFF and COFF with comments, polygons triangulated. Limits: vertex and triangle counts bounded from Limits before allocating; non-finite coordinates rejected; index range checked. Report vertices, triangles, and what was dropped. Oracle: trimesh and numpy-stl (pip install trimesh numpy-stl plyfile) in both directions with exact geometry; corpus: mesh sample files from public GitHub repositories (for example a sparse shallow clone of alecjacobson/common-3d-test-models or mikedh/trimesh models/)."
  },
  {
   "id": "legacyimg",
   "title": "Legacy raster formats capsule arken_fmt_legacyimg_v1 (XBM, XPM, SGI, Sun raster, WBMP, farbfeld)",
   "capsules": [
    "arken_fmt_legacyimg_v1"
   ],
   "brief": "arken_fmt_legacyimg_v1: legacy raster formats <-> model image (arken_image_codecs_v1/api.hpp Image: straight-alpha RGBA8, top-left); no third-party code; family image. addFormat xbm (extension xbm; image/x-xbitmap; the C source form with width/height defines and hex bytes; read and write), xpm (extension xpm; image/x-xpixmap; XPM3 with any characters-per-pixel, hex colours of 3, 6 and 12 digits, the X11 colour names you embed as a table for the common set, None as transparent; the writer emits an exact palette when the image has few enough colours and otherwise fails with a typed failure naming the limit), sgi (extensions sgi, rgb, rgba, bw; image/sgi; verbatim and RLE, 1 and 2 bytes per channel scaled to 8 bits, 1 to 4 channels, rows bottom-up; RLE offset tables bounded; RLE writer), ras (extensions ras, sun; image/x-sun-raster; types old, standard, byte-encoded RLE and RGB; depths 1, 8, 24 and 32; colour maps; row padding to 16 bits; writer standard 24/32-bit), wbmp (extension wbmp; image/vnd.wap.wbmp; type 0, multi-byte integers; the writer needs a pure black and white opaque image, otherwise a typed failure), farbfeld (extension ff; image/x-farbfeld; 16-bit big-endian RGBA scaled to 8 with rounding, Image::sourceBitsPerChannel = 16; writer). Dimensions and pixel counts bounded from Limits before allocating. Oracle: Pillow reads and writes XBM, XPM (read), SGI; ffmpeg reads and writes sgi, sunrast and xbm; farbfeld and wbmp against reference files you generate with a few lines of Python; exact pixels both ways."
  },
  {
   "id": "officealias",
   "title": "Office package variants capsule arken_fmt_officealias_v1 (macro-enabled and template OOXML, ODF templates, flat ODF)",
   "capsules": [
    "arken_fmt_officealias_v1"
   ],
   "brief": "arken_fmt_officealias_v1: office file variants that the built-in readers should accept but which have their own extensions. Link arken_document_extraction_v1 (private_dependencies) and call its public extractors (api.hpp, tabular.hpp, text_documents.hpp). addFormat, each with the right media type and the same family as its base format: docm, dotx, dotm (Word macro-enabled documents and templates -> model document), xlsm, xltx, xltm (-> model table), pptm, ppsx, ppsm, potx, potm (-> model document), ott (-> document), ots (-> table), otp (-> document), and the flat OpenDocument forms fodt (-> document), fods (-> table), fodp (-> document). First test whether each built-in extractor already accepts the variant (the main part's content type differs for macro-enabled and template packages): if it rejects only on the content type or the mimetype member, re-package minimally in memory (rewrite the one content-type string in [Content_Types].xml or the mimetype member, with your own small stored-ZIP rewriter, CRCs correct) and call the extractor; never change the built-in capsule. Flat ODF is one XML file holding the same office:body: wrap it in memory into a minimal ODF package (mimetype plus content.xml with the document root renamed to office:document-content and styles kept inline) and call the built-in ODT/ODS/ODP reader; reject flat files with a DTD or entities. Macros (vbaProject.bin) are never read or executed: Report macros_present=true. Decode only. Oracle: python-docx, openpyxl (keep_vba) and python-pptx to create and read the variants; odfpy for templates; LibreOffice is not available, so author flat ODF fixtures by hand and from the specification, and take real ones from public repositories (search GitHub for .fodt and .fods files)."
  },
  {
   "id": "subtitle2",
   "title": "Broadcast and web caption formats capsule arken_fmt_subtitle2_v1 (SCC, SAMI, EBU STL, YouTube JSON/XML, SubViewer)",
   "capsules": [
    "arken_fmt_subtitle2_v1"
   ],
   "brief": "arken_fmt_subtitle2_v1: further caption formats over model subtitle (capsule/arken_file_conversion_v1/models/subtitle.hpp); no third-party code; family subtitle. addFormat scc (extension scc; Scenarist closed captions, CEA-608: decode pop-on, roll-up and paint-on caption modes for channel 1 into cues, the standard and special/extended character sets, preamble address codes dropped, drop-frame and non-drop timecodes at 29.97; the encoder writes pop-on captions with correct parity bytes, 32-column line breaking and a typed failure for characters outside the 608 sets unless option lossy=true), sami (extensions smi, sami; SYNC Start blocks with P class per language, option language for the class, &nbsp; clears, tags reduced to b/i/u; reader and writer), ebustl (no extension, selected explicitly, plus extension stl only when the content sniffs as EBU STL since .stl is also a 3D format: register the extension last or not at all and say which in NOTES; GSI block, TTI blocks, code pages 437, 850, 860, 863 and 865 for the GSI and ISO 6937 with its combining diacritics for text, the timecode with frame rates 25 and 30, cumulative and extension blocks; reader only), ytjson (no extension; YouTube json3: events with tStartMs, dDurationMs and segs; reader and writer) and ytxml (no extension; YouTube srv1/srv3 timedtext XML; reader), subviewer (no extension; SubViewer 2.0 text: HH:MM:SS.cc,HH:MM:SS.cc lines with [br]; reader and writer). Options shift_ms. Oracle: ffmpeg reads scc, sami and subviewer (ffmpeg -i in.scc out.srt): compare cue times and text; pycaption (pip install pycaption) for SCC and SAMI both directions; corpus: caption sample files from public GitHub repositories (pbs/pycaption tests, ffmpeg FATE samples if reachable through GitHub)."
  },
  {
   "id": "binenc",
   "title": "Binary-to-text encodings capsule arken_fmt_binenc_v1 (Base64, hex, Base32, Ascii85, uuencode, PEM/DER)",
   "capsules": [
    "arken_fmt_binenc_v1"
   ],
   "brief": "arken_fmt_binenc_v1: binary-to-text encodings as registry Transcoders; no model, no third-party code; family encoding. addFormat bin (extensions bin, dat; application/octet-stream; arbitrary bytes), base64 (extensions b64, base64; text/plain), hex (extension hex), base32 (extension b32), ascii85 (extension a85), uue (extensions uu, uue), pem (extension pem; application/x-pem-file) and der (extension der; application/x-x509-ca-cert is too narrow: use application/octet-stream). Transcoders bin->X and X->bin for base64 (RFC 4648; options url_safe, wrap (0 or a column, default 76), padding; the decoder tolerates whitespace and both alphabets and rejects anything else with the offset), hex (options uppercase, wrap; the decoder accepts whitespace, 0x prefixes and separators ':' and '-'), base32 (RFC 4648, option hex_alphabet), ascii85 (Adobe <~ ~> framing and the z shortcut; option raw for the unframed form), uue (begin/end lines, mode and name by option; the decoder reads the first file). PEM: pem->der decodes the first block (option index for another; Report every label found), der->pem wraps with option label (default CERTIFICATE) at 64 columns; encrypted PEM blocks (Proc-Type headers) are a typed failure. Sniffers only where the content is unambiguous (PEM by its BEGIN line; never for bin). Every decoder is strict, bounded and reports the byte offset of the first bad character. Oracle: Python base64, binascii and the openssl command line (present on most hosts; otherwise skip that oracle and say so)."
  },
  {
   "id": "avi",
   "title": "Legacy video containers audio extraction capsule arken_fmt_avcontainers_v1 (AVI, FLV, MPEG-TS, MPEG-PS)",
   "capsules": [
    "arken_fmt_avcontainers_v1"
   ],
   "brief": "arken_fmt_avcontainers_v1: audio extraction from legacy video containers -> model audio (decode the first audio stream, or option track); video is never decoded: Report the video streams found and ignored. addFormat, family video: avi (extension avi; video/x-msvideo; RIFF AVI and OpenDML: hdrl stream headers with WAVEFORMATEX, movi chunks through idx1 when valid and by a linear scan otherwise, RIFF AVIX extensions; audio formats PCM 8/16/24/32 (tag 1 and EXTENSIBLE), MP3 and MP2 (tags 0x55 and 0x50, including VBR-in-AVI), IMA and Microsoft ADPCM, A-law and mu-law; AC-3, DTS, AAC and WMA are a typed failure unsupported_codec naming the tag), flv (extension flv; video/x-flv; tags with SoundFormat 0 and 3 (PCM), 2 and 14 (MP3), 7 and 8 (A-law, mu-law); AAC (10), Nellymoser and Speex are unsupported_codec), mpegts (extensions ts, m2ts, mts; video/mp2t; 188-byte and 192-byte packets, PAT and PMT, PES reassembly with continuity checks; stream types 0x03 and 0x04 (MPEG audio) decoded; AAC, AC-3 and others are unsupported_codec naming the stream type), mpegps (extensions mpg, mpeg, vob; video/mpeg; pack headers and PES with MPEG audio stream ids 0xC0-0xDF; private streams (AC-3, LPCM in VOB: decode DVD LPCM 16/24-bit, AC-3 unsupported)). MPEG audio through the vendored minimp3 (existing recipe minimp3-ea99364-v1: link arken::external_minimp3_v1 and instantiate it privately with unique static symbols as capsule/arken_audio_codecs_v1/src/minimp3.c does). Every chunk, tag and packet length bounded against the file; resynchronisation bounded. 16-bit output for compressed audio. Oracle: ffmpeg muxes fixtures at test time (generated in the build directory, not committed) for each container and codec and decodes them: exact PCM for PCM tracks, length and SNR thresholds for MPEG audio; ffprobe for stream facts."
  },
  {
   "id": "pptxw",
   "after": [
    "dockit"
   ],
   "title": "PPTX writer capsule arken_fmt_pptxw_v1",
   "capsules": [
    "arken_fmt_pptxw_v1"
   ],
   "brief": "arken_fmt_pptxw_v1: PowerPoint writer: Encoder pptx<-document (arken_document_extraction_v1/api.hpp Document). The id pptx is built in (decoder only): do NOT addFormat it; in standalone tests register a local stub FormatInfo. Valid PresentationML through the dockit ZIP writer (capsule/arken_document_extraction_v1/kit.hpp from fmt/dockit; link arken_document_extraction_v1; private_dependencies): [Content_Types].xml, relationships, ppt/presentation.xml, one slide master with two layouts (title slide; title and content), a theme, slides, docProps without clock values. Mapping: the first level-1 heading (or option title) makes a title slide; each heading of level <= option split_level (default 2) starts a new slide and becomes its title; the blocks that follow fill the body placeholder: paragraphs, bold and italic runs, nested lists as paragraph levels with bullets or automatic numbering, block quotes in italics, code blocks in a monospace font with preserved whitespace, hyperlinks through relationships (http, https, mailto only), tables as graphicFrame tables with a header row; a slide whose body exceeds a documented line budget continues on further slides titled with '(continued)'; thematic breaks force a new slide; 16:9 by default, option aspect (16:9 | 4:3). Deterministic bytes. Verify: python-pptx (pip install python-pptx) opens every output and reads the same titles, body text, levels and table cells; the built-in PPTX extractor (ExtractPptx or its public equivalent in the documents capsule) re-reads the output to the expected text; every part is well-formed XML and every relationship resolves."
  },
  {
   "id": "texw",
   "title": "Typesetting markup writers capsule arken_fmt_texw_v1 (LaTeX, Typst, DocBook, man)",
   "capsules": [
    "arken_fmt_texw_v1"
   ],
   "brief": "arken_fmt_texw_v1: typesetting and structured-markup writers from model document (arken_document_extraction_v1/api.hpp); Encoders only; family markup; no third-party code. addFormat latex (extensions tex, latex; application/x-latex): a complete compilable article (options document_class, title, author; packages hyperref, longtable, graphicx only when needed, listings or verbatim for code), sectioning from heading levels, bold and italic, nested itemize and enumerate, tables as tabular or longtable with escaped cells, quotes, links through \\href, thematic breaks; complete escaping of the ten special characters and of Unicode that needs commands (a documented table for common Latin, Greek, dashes, quotes and symbols; everything else passes through as UTF-8 for inputenc/fontspec); option fragment=true emits the body only. typst (extension typ; text/x-typst): headings, emphasis, lists, tables through #table, raw blocks, links, quotes, with Typst's escaping. docbook (extensions dbk, docbook; application/docbook+xml): DocBook 5 article with nested sections built from heading levels, para, emphasis, itemizedlist and orderedlist, table, programlisting, blockquote, link; well-formed and escaped. man (extensions man, 1; text/troff): man macros (.TH from options name and section, .SH and .SS from headings, .PP, .IP lists, .nf/.fi for code, .B and .I), with roff escaping of backslashes, leading dots and quotes. Deterministic. Verify with exact expected strings; DocBook parses with Python xml.etree and yields the same text; LaTeX compiles if a TeX engine can be installed quickly (apt-get install -y texlive-latex-base; skip and say so if it takes more than five minutes) and pandoc (apt-get install pandoc) reads the LaTeX and DocBook back to the same plain text; man output renders through `man -l` or groff -man -Tutf8 to the same words."
  },
  {
   "id": "gltf",
   "after": [
    "mesh"
   ],
   "title": "glTF 2.0 / GLB capsule arken_fmt_gltf_v1",
   "capsules": [
    "arken_fmt_gltf_v1"
   ],
   "brief": "arken_fmt_gltf_v1: glTF 2.0 over the model kind `mesh` defined by the mesh capsule from your dependency branch (link arken_fmt_mesh_v1; private_dependencies; read its mesh.hpp and NOTES.md). addFormat, family model: glb (extension glb; model/gltf-binary) and gltf (extension gltf; model/gltf+json; only self-contained files: buffers as data: URIs; an external .bin or image reference is a typed failure external_resource, because a conversion sees one file). Own bounded JSON reader. Read: the default scene (or scene 0, or all root nodes), node hierarchy with matrices and TRS composed (depth and cycle bounded), every mesh primitive in mode TRIANGLES, TRIANGLE_STRIP and TRIANGLE_FAN (points and lines skipped and counted), accessors of every component type with normalisation, byteStride, and sparse accessors; POSITION, NORMAL, TEXCOORD_0, COLOR_0 and indices; all primitives merged into one mesh with transformed positions and normals; KHR_draco_mesh_compression and EXT_meshopt_compression are a typed failure naming the extension; skins, animations, cameras, materials and textures ignored and counted in the Report. Every bufferView and accessor range checked against its buffer before use. Write: a GLB with one buffer, one mesh, one node, POSITION (with min/max), optional NORMAL, TEXCOORD_0, COLOR_0, and 32-bit indices (16-bit when they fit); 4-byte alignment; deterministic. The gltf Encoder writes the same with a base64 data URI. Oracle: trimesh and pygltflib (pip install trimesh pygltflib) both directions; the Khronos validator is not required. Corpus: KhronosGroup/glTF-Sample-Assets or glTF-Sample-Models (sparse shallow clone of a dozen small models in glTF-Binary and glTF-Embedded form)."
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
