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
 "group": "S3-data",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt2",
 "verifiedPrefix": "verified2",
 "items": [
  {
   "id": "markupw",
   "title": "Lightweight markup writers capsule arken_fmt_markupw_v1 (reStructuredText, AsciiDoc, Org, MediaWiki, Textile, DokuWiki, Jira, BBCode)",
   "capsules": [
    "arken_fmt_markupw_v1"
   ],
   "brief": "arken_fmt_markupw_v1: lightweight markup writers from model document (arken_document_extraction_v1/api.hpp); Encoders only; family markup. addFormat rst (extension rst; text/x-rst), asciidoc (extensions adoc, asciidoc; text/asciidoc), org (extension org; text/org), mediawiki (extensions wiki, mediawiki; text/x-wiki), textile (extension textile; text/x-textile), dokuwiki (no extension), jira (no extension; Jira and Confluence wiki markup) and bbcode (no extension). Each writer: headings, paragraphs, bold and italic, links, nested ordered and unordered lists, tables, block quotes, code blocks with a language, thematic breaks, with that syntax's own escaping so literal text never becomes markup. Deterministic. Verify with exact expected strings, with docutils (pip install docutils: the reStructuredText output parses to the same text structure), and with pandoc when it can be installed (apt-get install pandoc: read each output back to plain text and compare)."
  },
  {
   "id": "geo",
   "title": "Geographic vector formats capsule arken_fmt_geo_v1 (GeoJSON, KML, GPX)",
   "capsules": [
    "arken_fmt_geo_v1"
   ],
   "brief": "arken_fmt_geo_v1: geographic vector formats over model data (models/data.hpp) shaped as a GeoJSON FeatureCollection; family geo. addFormat geojson (extension geojson; application/geo+json), kml (extension kml; application/vnd.google-earth.kml+xml) and gpx (extension gpx; application/gpx+xml). Decoders: geojson (RFC 7946 validated: geometry types, positions, bbox; a bare Feature or geometry is wrapped), kml (Placemarks with Point, LineString, Polygon with holes and MultiGeometry; name, description and ExtendedData become properties; folders flattened with a folder property; styles dropped and counted), gpx 1.0 and 1.1 (wpt to Point, rte to LineString, trk/trkseg to MultiLineString; ele, time and name as properties). Encoders: geojson, kml and gpx (points to wpt, lines to trk). Option flatten_points=true turns the tree into an array of flat objects (lat, lon, ele and the properties) so it bridges cleanly to tables. Own bounded XML reader (no DTD, no external entities). Oracle: Python json and xml.etree reference mappings, gpxpy (pip install gpxpy); corpus: sample GPX, KML and GeoJSON files from public GitHub repositories."
  },
  {
   "id": "sqlite",
   "title": "SQLite database reader capsule arken_fmt_sqlite_v1",
   "capsules": [
    "arken_fmt_sqlite_v1"
   ],
   "brief": "arken_fmt_sqlite_v1: SQLite database files (format id sqlite; extensions sqlite, sqlite3, db; media type application/vnd.sqlite3; family data; decode only) -> model table (arken_document_extraction_v1/tabular.hpp) and -> model data. Pin the SQLite amalgamation (public domain): sqlite.org is probably refused by the proxy, so look for a GitHub release asset that carries the official amalgamation, and otherwise vendor sqlite3.c and sqlite3.h as a tracked-source recipe with the version and origin recorded (recipe sqlite-<version>-v1). Open strictly in memory with sqlite3_deserialize on a private read-only copy: a VFS that refuses every file operation, SQLITE_OMIT_LOAD_EXTENSION, no ATTACH, defensive mode on, trusted_schema off, a progress-handler step limit, and sqlite3_limit for lengths, columns and expression depth. Never run SQL taken from the file: read the table and view names from sqlite_schema, then SELECT * with a correctly quoted identifier. Option table (a name; default the first user table); Report every table name with its row count; typed cells (integer, real, text, null; blobs as hex text with a Report count); row and cell limits. The data Decoder returns an object mapping each table name to an array of row objects, within budget. Oracle: Python sqlite3 builds fixtures at test time and reads the same rows; corpus: public sample databases (chinook, northwind) from GitHub repositories."
  },
  {
   "id": "vcard",
   "title": "vCard and iCalendar capsule arken_fmt_vcard_v1",
   "capsules": [
    "arken_fmt_vcard_v1"
   ],
   "brief": "arken_fmt_vcard_v1: contacts and calendars over model data (models/data.hpp) as arrays of flat objects, so they bridge to tables. addFormat vcard (extensions vcf, vcard; text/vcard; family contacts) and ical (extensions ics, ical; text/calendar; family calendar). A shared content-line parser: unfolding, quoted parameters, value escapes, base64 and quoted-printable (vCard 2.1), the charset parameter of 2.1 (UTF-8, ISO-8859-1 and Windows-1252 through your own tables), group prefixes. vCard 2.1, 3.0 and 4.0: FN, the N components, ORG, TITLE, TEL, EMAIL, ADR and URL with their types (repeats numbered, or arrays by option), BDAY, NOTE; PHOTO and other binary properties dropped and counted; the writer emits vCard 4.0 (3.0 by option). iCalendar (RFC 5545): VEVENT, VTODO and VJOURNAL with SUMMARY, DTSTART, DTEND and DURATION (dates versus date-times; TZID kept as text; only Z times normalised to UTC; VTIMEZONE definitions not evaluated and reported), RRULE kept as text (not expanded; reported), LOCATION, DESCRIPTION, ORGANIZER, ATTENDEE, STATUS and UID; alarms dropped and counted; the writer emits a valid VCALENDAR 2.0 with deterministic UIDs when missing (a content hash) and DTSTAMP from an option or the event start, never the clock. Oracle: Python vobject and icalendar (pip install vobject icalendar) in both directions."
  },
  {
   "id": "dbf",
   "title": "dBASE table capsule arken_fmt_dbf_v1",
   "capsules": [
    "arken_fmt_dbf_v1"
   ],
   "brief": "arken_fmt_dbf_v1: dBASE tables <-> model table (arken_document_extraction_v1/tabular.hpp); format id dbf (extension dbf; media type application/x-dbf; family table). Read dBASE III, IV and FoxPro headers (version byte variants; header and record lengths bounded and cross-checked against the file size; field descriptors; the language driver id mapped to a code page through your own tables for 437, 850, 1250, 1251, 1252 and UTF-8, with an encoding override option), field types C, N, F, L, D (to ISO dates), I, Y and T (FoxPro), M (memo files are separate, so the cell is blank and counted in the Report); deleted records skipped (option include_deleted); the 0x1A terminator. Write dBASE III with field types and lengths inferred from the table (C up to 254 bytes, N with decimals, L, D) and a code page option; deterministic (a fixed header date or an option, never the clock). Oracle: dbfread and dbf (pip install dbfread dbf) in both directions; corpus: .dbf files from public shapefile repositories."
  },
  {
   "id": "binser",
   "title": "Binary serialisation capsule arken_fmt_binser_v1 (MessagePack, CBOR, BSON)",
   "capsules": [
    "arken_fmt_binser_v1"
   ],
   "brief": "arken_fmt_binser_v1: binary serialisation formats <-> model data (models/data.hpp); family data; no third-party code. addFormat msgpack (extensions msgpack, mpk; application/msgpack), cbor (extension cbor; application/cbor) and bson (extension bson; application/bson). MessagePack: every type, the str/bin distinction, extension types as an object {$ext: type, data: bytes} with the timestamp extension (-1) as a timestamp, non-string map keys stringified with a Report count (or a typed failure by option), depth and size limits. CBOR (RFC 8949): definite and indefinite lengths, tags 0 and 1 (timestamps), 2 and 3 (bignums: text beyond 64 bits, reported), 21-23, 55799, simple values, half, single and double floats; deterministic (core canonical) encoding on write. BSON: documents and arrays, double, string, binary with subtypes, ObjectId as {$oid: hex}, boolean, datetime as a timestamp, null, regular expressions, int32, int64, decimal128 as text, timestamp, min and max keys; the top level must be a document (an array is wrapped by option); the writer maps the tree back (integers to int32 or int64, timestamps to datetime). Oracle: Python msgpack, cbor2 and pymongo's bson (pip install msgpack cbor2 pymongo) in both directions; corpus: the CBOR test vectors (cbor/test-vectors appendix_a.json) and kawanet/msgpack-test-suite."
  },
  {
   "id": "parquet",
   "title": "Apache Parquet reader capsule arken_fmt_parquet_v1",
   "capsules": [
    "arken_fmt_parquet_v1"
   ],
   "brief": "arken_fmt_parquet_v1: Apache Parquet -> model table (arken_document_extraction_v1/tabular.hpp) for flat schemas; format id parquet (extension parquet; media type application/vnd.apache.parquet; family table; decode only); no third-party code. Own bounded reader: the PAR1 magic and footer length; a Thrift compact-protocol decoder for FileMetaData, SchemaElement, RowGroup, ColumnChunk, ColumnMetaData and PageHeader (depth and size bounded); data pages V1 and V2 and dictionary pages; encodings PLAIN, the RLE/bit-packed hybrid (definition levels), PLAIN_DICTIONARY and RLE_DICTIONARY, DELTA_BINARY_PACKED, DELTA_LENGTH_BYTE_ARRAY, DELTA_BYTE_ARRAY and BYTE_STREAM_SPLIT; physical types BOOLEAN, INT32, INT64, INT96 (legacy timestamps), FLOAT, DOUBLE, BYTE_ARRAY and FIXED_LEN_BYTE_ARRAY with the logical and converted types STRING/UTF8, DATE, TIME, TIMESTAMP (millis, micros, nanos; the UTC flag), DECIMAL (exact text), signed and unsigned INT(8-64), UUID, JSON and ENUM as text; compression UNCOMPRESSED, SNAPPY (your own small decoder) and GZIP (the pinned stb inflate under a gzip wrapper); ZSTD, LZ4_RAW and BROTLI are a typed failure naming the codec; nested or repeated columns (lists, maps, structs) are a typed failure nested_schema naming the column; optional flat columns supported through definition levels; row, column and cell limits; page and column sizes cross-checked against the file. Oracle: pyarrow (pip install pyarrow) writes fixtures at test time across encodings, compressions and types, and reads back the same values; corpus: apache/parquet-testing data (shallow clone)."
  },
  {
   "id": "markupr",
   "after": [
    "markupw"
   ],
   "title": "Lightweight markup readers capsule arken_fmt_markupr_v1 (reStructuredText, Org, MediaWiki, AsciiDoc, Textile)",
   "capsules": [
    "arken_fmt_markupr_v1"
   ],
   "brief": "arken_fmt_markupr_v1: lightweight markup readers into model document (arken_document_extraction_v1/api.hpp); Decoders only; no third-party code. The format ids rst, org, mediawiki, asciidoc and textile are registered by the writers capsule on your dependency branch (arken_fmt_markupw_v1): do NOT addFormat them; in your standalone tests register local stub FormatInfos, and say in NOTES.md that this capsule needs that one in the server. Each reader handles the commonly used subset with a documented profile and never fails on unknown constructs (they become paragraphs or literal text, counted in the Report): rst (section titles by underline/overline adornment with levels assigned in order of first use, paragraphs, bullet and enumerated lists with nesting by indentation, literal blocks after '::' and code/code-block/sourcecode directives with a language, block quotes, simple and grid tables, inline *emphasis*, **strong**, ``literal``, hyperlinks `text <url>`_ and standalone URLs, field lists and other directives kept as literal text and counted, transitions as thematic breaks, comments dropped), org (headlines by stars with TODO keywords and tags stripped and counted, paragraphs, plain lists with nesting and checkboxes, #+BEGIN_SRC/EXAMPLE/QUOTE blocks, tables with header separators, *bold* /italic/ =code= ~verbatim~, [[url][text]] links, #+TITLE as a level-1 heading, drawers and other keywords dropped and counted), mediawiki (== headings ==, paragraphs, * and # nested lists, ; : definition lists as paragraphs, '''bold''' ''italic'', [[internal|text]] as text and [url text] as links, {| tables |}, <pre>, <nowiki>, <syntaxhighlight lang>, templates {{...}} dropped with a count including nested ones, ---- breaks, <ref> content dropped and counted, HTML comments removed), asciidoc (= title and == sections, paragraphs, * and . nested lists, ---- listing and .... literal blocks with [source,lang], ____ quotes, |=== tables, *bold* _italic_ `mono`, link:url[text] and bare URLs, attribute entries and block macros dropped and counted, ''' breaks), textile (h1. to h6., paragraphs, * and # lists, bq., bc. and pre., |tables| with |_. header cells, *strong* _em_ @code@, \"text\":url links). Verify with exact expected models; with docutils (pip install docutils) as the rst reference for structure; with pandoc when it can be installed (apt-get install pandoc: `pandoc -f rst|org|mediawiki|asciidoc is unavailable as reader|textile -t plain`) comparing plain text; corpus: README.rst, .org, .wiki and .adoc files from public repositories (no crashes, sensible block counts)."
  },
  {
   "id": "geo2",
   "after": [
    "geo"
   ],
   "title": "Activity and map exchange formats capsule arken_fmt_geo2_v1 (TCX, Garmin FIT, KMZ, TopoJSON, WKT)",
   "capsules": [
    "arken_fmt_geo2_v1"
   ],
   "brief": "arken_fmt_geo2_v1: further geographic formats over model data shaped as a GeoJSON FeatureCollection exactly as the geo capsule on your dependency branch documents it (read its geo.hpp and NOTES.md; keep the same property names for elevation and time so conversions between the two capsules line up; link arken_fmt_geo_v1 only if it exposes helpers you need). No third-party code; family geo. addFormat tcx (extension tcx; application/vnd.garmin.tcx+xml): Activities/Laps/Tracks/Trackpoints to one LineString feature per activity with per-point time, altitude, heart rate, cadence and distance as parallel property arrays, and courses; reader and writer. fit (extension fit; application/vnd.ant.fit): the Garmin FIT binary protocol: file header with its CRC, definition and data messages (normal and compressed-timestamp headers, developer fields skipped by size), little and big endian architectures, base types with their invalid values, the file CRC verified; decode record messages (position in semicircles to degrees, enhanced altitude and speed with scale and offset, timestamp from the FIT epoch to RFC 3339, heart rate, cadence, power, temperature), lap and session summaries to feature properties, and file_id/sport to the Report; decode only. kmz (extension kmz; application/vnd.google-earth.kmz): the first .kml in the ZIP (doc.kml preferred) through your own bounded ZIP reader with the pinned stb inflate (recipe stb-image-2.30-v1), parsed with the KML mapping of the geo capsule (reuse its public function if exposed, otherwise a compact reader of Placemarks with Point, LineString, Polygon and MultiGeometry); images and other members ignored and counted; decode only. topojson (extension topojson): arcs with delta encoding and the quantisation transform, all geometry types, shared arcs and negative arc indices, properties and ids, to GeoJSON features; decode only. wkt (extension wkt; text/plain): one geometry per line or a GEOMETRYCOLLECTION, all seven types with Z and M (M dropped and counted), EWKT SRID prefixes reported; reader and writer (geometry only, properties dropped and counted). Option flatten_points as in the geo capsule if it defines it. Oracle: fitparse or garmin-fit-sdk (pip install fitparse), python-tcxparser, shapely (pip install shapely) for WKT, a reference TopoJSON decode in Python; corpus: sample .fit, .tcx, .kmz and TopoJSON files from public GitHub repositories (dtcooper/python-fitparse tests/files, topojson/world-atlas)."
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
