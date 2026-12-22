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
 "group": "S6-new",
 "workers": 8,
 "implCutoff": 1155,
 "verifyCutoff": 1240,
 "prefix": "fmt",
 "verifiedPrefix": "verified",
 "items": [
  {
   "id": "l10n",
   "title": "Localisation formats capsule arken_fmt_l10n_v1 (gettext PO/MO, XLIFF, RESX, Apple .strings, Android strings.xml, ARB)",
   "capsules": [
    "arken_fmt_l10n_v1"
   ],
   "brief": "arken_fmt_l10n_v1: translation and localisation files over model table (arken_document_extraction_v1/tabular.hpp) with a fixed, documented column layout so they convert to and from CSV/XLSX: key, source, target, context, comment, plural_index, flags (a header row always; the writers find columns by header name, in any order, and fail with a typed failure naming a missing required column). No third-party code; family localisation. addFormat po (extensions po, pot; text/x-gettext-translation): full PO syntax (multi-line strings and escapes, msgctxt, msgid_plural with msgstr[n], translator and extracted comments, references, flags such as fuzzy, obsolete #~ entries dropped and counted, the header entry kept as a row with an empty key; charset from the header: UTF-8, ISO-8859-1/15 and Windows-1252 through your own tables); reader and writer. mo (extension mo; application/x-gettext-mo): both byte orders, the string tables bounded, context (EOT) and plural (NUL) separators; reader only. xliff (extensions xlf, xliff; application/xliff+xml): XLIFF 1.2 (file/body/trans-unit with source, target, note, group nesting, inline tags reduced to their text with a count) and 2.0 (file/unit/segment); reader and writer (1.2 by default, option version). resx (extension resx): .NET resources (data name/value/comment; non-string and binary entries dropped and counted); reader and writer with the standard resheader block. strings (extension strings; Apple .strings: UTF-16 with BOM and UTF-8, \"key\" = \"value\"; with comments and escapes); reader and writer (UTF-8 by default, option utf16). androidxml (no extension, selected explicitly, since .xml belongs to another format; Android strings.xml: string, string-array, plurals with quantity, the translatable attribute, Android escaping); reader and writer. arb (extension arb; Flutter Application Resource Bundle JSON with @key metadata descriptions); reader and writer. Own bounded XML and JSON readers (no DTD, no external entities). Oracle: polib (pip install polib) for PO and MO in both directions, translate-toolkit (pip install translate-toolkit) for XLIFF, RESX and .strings where it supports them; corpus: PO files from public repositories (for example a sparse shallow clone of a project's locale directory)."
  },
  {
   "id": "biblio",
   "title": "Bibliography formats capsule arken_fmt_biblio_v1 (BibTeX, RIS, CSL-JSON, EndNote XML, MEDLINE)",
   "capsules": [
    "arken_fmt_biblio_v1"
   ],
   "brief": "arken_fmt_biblio_v1: bibliographic reference formats over model data (models/data.hpp) shaped as a CSL-JSON array (the Citation Style Language item schema: id, type, title, author as family/given objects, issued as date-parts, container-title, volume, issue, page, DOI, URL, publisher, abstract, keyword ...), which bridges to JSON, YAML and tables through other capsules. No third-party code; family bibliography. addFormat bibtex (extensions bib, bibtex; application/x-bibtex): entries of every type, @string macros and # concatenation, @preamble and @comment skipped, braces and quotes with nesting, the common TeX accents and special characters decoded to Unicode (a documented table) and encoded back on write, name lists split on 'and' with von/last/jr parts, month macros, crossref resolution; BibLaTeX field names (date, journaltitle, location) mapped as well; reader and writer with deterministic citation keys kept from the source. ris (extension ris; application/x-research-info-systems): tags with repeated authors and keywords, TY type mapping both ways, SP/EP pages, PY/Y1/DA dates, ER terminators; reader and writer. csljson (no extension, selected explicitly; application/vnd.citationstyles.csl+json): validated pass-through reader and writer with normalisation (own bounded JSON reader). endnotexml (no extension; EndNote XML export: records/record with ref-type, contributors, titles, dates, with style runs flattened); reader only. medline (extension nbib; PubMed/MEDLINE tagged format: PMID, TI, AU/FAU, JT, DP, VI, IP, PG, AB, LID/AID doi, continuation lines); reader only. Unknown fields are kept under a 'note' or a namespaced member and counted, never dropped silently. Oracle: bibtexparser and rispy (pip install bibtexparser rispy) and pandoc with citeproc when it can be installed (apt-get install pandoc: pandoc -f bibtex -t csljson) for the BibTeX to CSL mapping; corpus: .bib and .ris files from public repositories."
  },
  {
   "id": "comic",
   "title": "Comic book archive capsule arken_fmt_comic_v1 (CBZ/CBT to PDF, and back from images)",
   "capsules": [
    "arken_fmt_comic_v1"
   ],
   "brief": "arken_fmt_comic_v1: comic book archives. addFormat cbz (extension cbz; application/vnd.comicbook+zip) and cbt (extension cbt; application/x-cbt); family ebook. Registry Transcoders cbz->pdf and cbt->pdf (the id pdf is registered by another capsule: do NOT addFormat it; in standalone tests register a local stub FormatInfo): pages are the image members in natural sort order (numeric-aware, case-insensitive; directories flattened in order; non-image members such as ComicInfo.xml and thumbs.db skipped and counted; ComicInfo.xml title/series/number to the PDF Info dictionary and the Report). Own bounded container readers: ZIP (central directory; stored and deflate through the pinned stb inflate, recipe stb-image-2.30-v1, private instantiation as in capsule/arken_document_extraction_v1/src/inflate.cpp; CRC checked; sizes and counts bounded before inflating; encrypted or ZIP64 members rejected) and ustar/pax TAR. Own minimal deterministic PDF 1.7 writer: one page per image sized to the image at option dpi (default 96) or fitted to option page_size (image | a4 | letter); JPEG members are embedded as they are with DCTDecode after parsing their SOF marker for dimensions and components (baseline and progressive; CMYK flagged with a Decode array; a JPEG that cannot be parsed is a typed failure naming the member), which keeps them lossless and fast; PNG, WebP, GIF and BMP members are decoded with the image capsule (link arken_image_codecs_v1; private_dependencies) and written as Flate RGB with an optional soft mask (deflate through a private stb_image_write instantiation). Page, pixel and total-size limits. Also Encoders cbz<-archive when the archive model holds only images (models/archive.hpp; stored members, deterministic) so that zip and other archives of images can become CBZ. CBR and CB7 are not read here (other capsules own RAR and 7z): say so in NOTES. Oracle: pdfinfo and pdfimages (poppler-utils is installed with pdftotext; pdfimages -list and -all extract the embedded images: JPEGs byte-identical to the members, others pixel-identical via Pillow); qpdf --check (apt-get install qpdf) for structure; fixtures built with Python zipfile/tarfile and Pillow at test-authoring time, small ones embedded."
  },
  {
   "id": "xlsb",
   "after": [
    "dockit"
   ],
   "title": "Excel binary workbook reader capsule arken_fmt_xlsb_v1",
   "capsules": [
    "arken_fmt_xlsb_v1"
   ],
   "brief": "arken_fmt_xlsb_v1: Excel binary workbooks -> model table (format id xlsb; extension xlsb; media type application/vnd.ms-excel.sheet.binary.macroEnabled.12; family table; decode only; read arken_document_extraction_v1/tabular.hpp for Table). The package is an OOXML ZIP read through the dockit kit (capsule/arken_document_extraction_v1/kit.hpp from fmt/dockit; link arken_document_extraction_v1; private_dependencies) with XML relationships and binary BIFF12 parts. Record framing: variable-length record ids (1-2 bytes) and sizes (1-4 bytes, 7 bits each), every record bounded against its part. workbook.bin: BrtBundleSh (sheet names, visibility, relationship ids), BrtWbProp (the 1904 date flag). sharedStrings.bin: BrtSSTItem rich strings (text runs kept, formatting and phonetic data skipped). styles.bin: BrtFmt and BrtXF so that date and time number formats (built-in ids and custom format strings) are recognised. Worksheets: BrtRowHdr, BrtCellBlank, BrtCellRk (RK decoding with the /100 and integer flags), BrtCellReal, BrtCellIsst, BrtCellSt, BrtCellBool, BrtCellError, the formula records BrtFmlaString, BrtFmlaNum, BrtFmlaBool and BrtFmlaError (cached values; formulas counted), BrtMergeCell (reported); dates rendered as ISO 8601 from serials in the 1900 or 1904 system. Option sheet (index or name; default the first visible worksheet). Report sheet names, rows, columns, formulas and merged ranges. Encrypted packages (they are OLE2 files, not ZIPs) are a typed failure. Row, column and cell limits. Oracle: pyxlsb (pip install pyxlsb) values and types; fixtures: LibreOffice is not installed, so take real .xlsb files from public repositories (for example the test files of willtrnr/pyxlsb, SheetJS test_files via a sparse shallow clone, apache/poi test-data/spreadsheet/*.xlsb)."
  },
  {
   "id": "playlist",
   "title": "Playlist and cue-sheet formats capsule arken_fmt_playlist_v1 (M3U, PLS, XSPF, WPL, ASX, CUE)",
   "capsules": [
    "arken_fmt_playlist_v1"
   ],
   "brief": "arken_fmt_playlist_v1: playlists over model table (arken_document_extraction_v1/tabular.hpp) with a fixed, documented column layout: location, title, artist, album, duration_seconds, plus for cue sheets track, index_time and file; a header row always; writers find columns by header name and require only location. No third-party code; family playlist. addFormat m3u (extensions m3u, m3u8; audio/x-mpegurl): plain and extended (#EXTM3U, #EXTINF duration and 'artist - title', #EXTALB, #EXTART, #PLAYLIST to the Report), UTF-8 for .m3u8 and UTF-8 or Windows-1252 detection for .m3u, HLS media and master playlists recognised and rejected with a typed failure naming HLS (they are streaming manifests); reader and writer. pls (extension pls; audio/x-scpls): [playlist] with FileN, TitleN, LengthN, NumberOfEntries, case-insensitive keys, gaps tolerated; reader and writer. xspf (extension xspf; application/xspf+xml): trackList/track with location (percent-decoded file URIs kept as given), title, creator, album, duration in milliseconds, annotation; reader and writer. wpl (extension wpl; Windows Media Player SMIL): seq/media src; reader and writer. asx (extension asx): ENTRY/REF with TITLE and AUTHOR, case-insensitive tags, tolerant of unquoted attributes; reader and writer. cue (extension cue; application/x-cue): FILE, TRACK, INDEX mm:ss:ff, TITLE, PERFORMER, REM lines and quoted strings; one row per track with the index 01 time in seconds and frames; reader and writer. Locations are never opened or resolved: they are data. Own bounded XML reader (no DTD, no external entities). Oracle: ffmpeg/ffprobe do not read playlists generally, so write reference parsers in Python for each format in your test tooling and compare, and use real playlist files from public repositories as corpus."
  },
  {
   "id": "sqlw",
   "title": "SQL script capsule arken_fmt_sql_v1 (tables to SQL, and INSERT scripts back to tables)",
   "capsules": [
    "arken_fmt_sql_v1"
   ],
   "brief": "arken_fmt_sql_v1: SQL text over model table (arken_document_extraction_v1/tabular.hpp); format id sql (extension sql; media type application/sql; family table); no third-party code. Encoder sql<-table: a deterministic script with CREATE TABLE and INSERT statements; options table_name (default 'data', validated), dialect (ansi default | sqlite | postgres | mysql | mssql: identifier quoting, string escaping, boolean and NULL literals, the batch-insert form), header_row (default true: the first row gives column names, sanitised and de-duplicated deterministically), create_table (default true), batch_size (rows per INSERT, default 500), and column types inferred from the typed cells (INTEGER, REAL/DOUBLE PRECISION, BOOLEAN, DATE, TIMESTAMP, TEXT) with a Report of the choice per column; values are always emitted as correctly escaped literals (strings with quotes doubled, no backslash interpretation unless the dialect needs it, control characters handled per dialect); empty cells become NULL. Decoder sql->table: a bounded tokenizer for SQL scripts (comments, quoted identifiers of each dialect, string literals with doubled quotes and backslash escapes, E'' and N'' prefixes, hex and bit literals as text, numbers, NULL, TRUE/FALSE) that reads INSERT INTO statements (single and multi-row VALUES, with or without a column list, mysqldump extended inserts, pg_dump INSERT format) for one table (option table; default the first table that has inserts; Report every table found with its row count) and takes column names from the INSERT column list or from the matching CREATE TABLE; COPY ... FROM stdin blocks of pg_dump are read too (tab-separated with \\N); every other statement is skipped and counted; nothing is ever executed. Row, column and cell limits. Oracle: Python sqlite3 executes your sqlite-dialect output and returns the same rows; for the reader, dumps produced by `sqlite3 .dump` and hand-authored mysqldump/pg_dump style scripts; round trips for every dialect."
  },
  {
   "id": "xcf",
   "title": "GIMP XCF reader capsule arken_fmt_xcf_v1",
   "capsules": [
    "arken_fmt_xcf_v1"
   ],
   "brief": "arken_fmt_xcf_v1: GIMP images -> model image as a flattened composite (format id xcf; extension xcf; media type image/x-xcf; family image; decode only); no third-party code. The container: 'gimp xcf ' magic with versions file, v001-v003 (32-bit offsets) and v004-v014+ (64-bit offsets from v011), canvas size, base type (RGB, grayscale, indexed with the colormap property), precision (8-bit gamma integer, plus 16/32-bit integer and float, linear and perceptual: converted to 8-bit with the correct transfer function and rounding, Image::sourceBitsPerChannel set), image properties (compression: none, RLE; zlib-compressed tiles through the pinned stb inflate, recipe stb-image-2.30-v1), the layer offset list, each layer's properties (offsets, opacity, visible, mode, group/path items, layer mask with apply flag), hierarchy and levels with 64x64 tiles, per-channel RLE decoding with every run bounded against the tile size. Compositing bottom to top in the layer's blend space with straight alpha: Normal mode exactly; Multiply, Screen, Overlay, Addition, Subtract, Darken only, Lighten only, Difference and Dissolve-free legacy equivalents where the formula is simple and documented; any other mode on a visible layer is a typed failure unsupported_blend_mode naming it unless option ignore_blend_modes=true (then composited as Normal and reported); layer groups composited recursively with pass-through treated as Normal (reported); layer masks applied; invisible layers skipped. Limits: canvas pixels, layers, tiles and total decoded bytes bounded before allocating; offsets checked against the file; no unbounded recursion. Oracle: Pillow reads XCF (flattened, limited) and GIMP is not installed, so author fixtures with a small Python XCF writer in your test tooling (8-bit, RLE, several layers, offsets, opacity, masks) whose expected composite you compute independently with numpy, and use real .xcf files from public repositories (compare against Pillow where Pillow can open them; no crash on any)."
  },
  {
   "id": "shapefile",
   "title": "Esri shapefile capsule arken_fmt_shapefile_v1",
   "capsules": [
    "arken_fmt_shapefile_v1"
   ],
   "brief": "arken_fmt_shapefile_v1: Esri shapefiles -> model data shaped as a GeoJSON FeatureCollection (models/data.hpp: an object with type 'FeatureCollection' and a features array of objects with type 'Feature', geometry {type, coordinates} and properties; decode only; family geo; no third-party code beyond the pinned stb inflate). A shapefile is several files, and a conversion sees one, so register two formats: shp (extension shp; application/x-esri-shape): geometry only (the main file: header with file length and bounding box, records with big-endian headers and little-endian shapes; Null, Point, PolyLine, Polygon, MultiPoint and their Z and M variants with Z as the third coordinate and M dropped and counted, MultiPatch as a typed failure; polygon rings assembled into Polygons and MultiPolygons by ring orientation with holes assigned to their containing outer ring; every record length and part index bounded) and shapezip (extensions shz, shp.zip; selected explicitly with input_format=shapezip for a plain .zip; application/zip): a ZIP holding .shp, .dbf, .shx and optional .prj and .cpg, read through your own bounded ZIP reader (central directory; stored and deflate via stb inflate, recipe stb-image-2.30-v1, private instantiation as in capsule/arken_document_extraction_v1/src/inflate.cpp), joining each shape with its dBASE record as properties (your own dBASE III/IV reader: C, N, F, L, D fields typed; deleted records keep the index alignment; the code page from .cpg or the language driver id for UTF-8, 1252, 1250, 1251 and 437 through your own tables), and reporting the .prj WKT (coordinates are passed through unprojected: Report whether the .prj names WGS 84 and warn in the Report when it does not). Several shapefiles in one ZIP: option layer (a base name), default the first by name. Oracle: pyshp (pip install pyshp) geometry and attributes as GeoJSON via __geo_interface__, compared exactly; corpus: small shapefiles from public repositories (Natural Earth extracts such as nvkelso/natural-earth-vector 110m_cultural via a sparse shallow clone)."
  },
  {
   "id": "threemf",
   "after": [
    "mesh"
   ],
   "title": "3MF and AMF capsule arken_fmt_threemf_v1",
   "capsules": [
    "arken_fmt_threemf_v1"
   ],
   "brief": "arken_fmt_threemf_v1: 3D printing formats over the model kind `mesh` defined by the mesh capsule on your dependency branch (link arken_fmt_mesh_v1; private_dependencies; read its mesh.hpp and NOTES.md). addFormat, family model: threemf (extension 3mf; model/3mf): the OPC ZIP package read through your own bounded ZIP reader (stored and deflate via the pinned stb inflate, recipe stb-image-2.30-v1, private instantiation as in capsule/arken_document_extraction_v1/src/inflate.cpp) and written through your own deterministic stored/deflate ZIP writer (private stb_image_write instantiation for deflate); _rels/.rels to the 3D model part; resources/object/mesh vertices and triangles; components with transforms and build items with transforms composed (depth and cycle bounded) into one merged mesh; the unit attribute converted to millimetres and reported; materials, colours, textures, slices and beam lattices ignored and counted; the production extension's external model parts inside the same package followed. Writer: a valid core-spec package with [Content_Types].xml, relationships and one object, unit millimeter. amf (extension amf; application/x-amf): plain XML and the ZIP-compressed form; object/mesh/vertices/volume/triangle; units; constellations with instances composed; curved triangles and materials ignored and counted; reader and plain-XML writer. Own bounded XML reader (no DTD, no external entities). Vertex and triangle counts bounded from Limits. Oracle: trimesh (pip install trimesh lxml networkx) reads your 3MF and you read trimesh's exports with identical geometry; corpus: sample 3MF files from 3MFConsortium/3mf-samples (sparse shallow clone of a few small core-spec files)."
  },
  {
   "id": "dae",
   "after": [
    "mesh"
   ],
   "title": "COLLADA reader capsule arken_fmt_dae_v1",
   "capsules": [
    "arken_fmt_dae_v1"
   ],
   "brief": "arken_fmt_dae_v1: COLLADA 1.4/1.5 geometry -> the model kind `mesh` defined by the mesh capsule on your dependency branch (link arken_fmt_mesh_v1; private_dependencies; read its mesh.hpp and NOTES.md). addFormat dae (extension dae; model/vnd.collada+xml; family model; decode only). Own bounded XML reader (no DTD, no external entities). library_geometries: mesh sources (float_array with accessor stride, offset and params), vertices, and the primitives triangles, polylist (vcount; fan triangulation), polygons (p elements; holes ph as a typed failure), tristrips and trifans, with per-input offsets and sets for VERTEX/POSITION, NORMAL, TEXCOORD (set 0) and COLOR; the distinct index tuples become vertices. library_visual_scenes: the scene's node hierarchy with matrix, translate, rotate and scale composed in document order, instance_geometry and instance_node (depth and cycle bounded), instance_controller reduced to its skin's source geometry in bind pose (reported); asset unit and up_axis reported and up_axis converted to Y-up by option convert_up_axis (default true). Materials, effects, images, animations, cameras and lights ignored and counted. Everything merged into one mesh with transformed positions and normals. Limits on elements, floats, vertices and triangles. Oracle: pycollada or trimesh (pip install pycollada trimesh) with identical geometry; corpus: .dae samples from public repositories (KhronosGroup/COLLADA-CTS StandardDataSets or assimp/assimp test/models/Collada via sparse shallow clones)."
  },
  {
   "id": "pdfx",
   "after": [
    "pdftext"
   ],
   "title": "PDF page operations capsule arken_fmt_pdfx_v1 (extract, reorder, rotate, unlock; no rendering)",
   "capsules": [
    "arken_fmt_pdfx_v1"
   ],
   "brief": "arken_fmt_pdfx_v1: structural PDF operations as a registry Transcoder pdf->pdf (never rendering, never re-encoding page content). The id pdf and a bounded PDF object reader live in the PDF text capsule on your dependency branch (arken_fmt_pdf_v1): read its header, sources and NOTES.md and reuse its parser (link the library; include its internal headers by path if the public header does not expose objects, and say so in NOTES; do not edit that capsule; if its reader cannot be reused in your budget, write the minimal object reader you need). Operations, by declared options (at least one is required; a typed failure otherwise): pages (a list such as '1-3,7,10-' selecting and reordering pages), rotate (90 | 180 | 270 added to each selected page's /Rotate), remove_metadata (drop the Info dictionary and XMP), and implicit removal of encryption when the source uses the Standard security handler with an EMPTY user password (owner-restricted files): the output is written decrypted and the Report says so; a file that needs a user password is a typed failure encrypted. Method: resolve the page tree with inherited attributes made explicit on each kept page (Resources, MediaBox, CropBox, Rotate), then copy the transitive closure of objects each kept page references (content streams, fonts, XObjects, annotations whose destinations stay inside the kept set; links to dropped pages removed and counted; the document outline, named destinations, forms (AcroForm) and structure tree dropped and counted unless the page selection is the identity), renumber objects, and write a deterministic PDF 1.7 file with a classic cross-reference table; stream bytes are copied verbatim with their filters (object streams are unpacked into plain objects). Cycles and depth bounded; object and byte limits from Limits. Oracle: qpdf --check and qpdf --show-npages (apt-get install qpdf), pdfinfo, and pdftotext per page: the text of each kept page equals the text of the source page; corpus: a few dozen real PDFs from mozilla/pdf.js test/pdfs (sparse shallow clone), including owner-encrypted ones."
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
