# Format capsules by directory

This is the source inventory. The root manifest selects the default formats. The AAC row
requires an explicit FDK AAC build. See [the default catalogue](FORMATS.md) for shipped routes.

One row per `capsule/arken_fmt_*_v1` directory of this repository: the format ids it
registers or extends, what it does with them, the third-party recipes its manifest links, and its
profile. The rows were produced from the capsule manifests and from running each capsule's
`register.cpp`; nothing checks this file automatically, so update it when a capsule changes.

- **Registers**: format ids this capsule owns.
- **Reads**, **Writes**: ids for which it adds a decoder or an encoder, and the model kind. An id in
  italics belongs to another capsule or to the built-in formats.
- **Direct**: format-to-format conversions, model bridges and filters.
- **Recipes**: entries of `external_dependencies`, under
  `sdk/arken_sdk_dev/external_packages/recipes/`. A dash means no third-party library of its own; a
  capsule may still link another capsule that has one.

The complete list of formats and conversions is [FORMATS.md](FORMATS.md). Built-in formats (PNG, WAV,
DOCX, CSV, HTML and so on) are registered by `capsule/arken_file_conversion_v1` and do not appear
under "Registers". Licences are in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

| Capsule | Registers | Reads | Writes | Direct | Recipes | Profile |
| --- | --- | --- | --- | --- | --- | --- |
| `arken_fmt_aac_v1` | `aac` | `aac`, *`m4a`*, *`mp4`*, *`mov`*, *`threegp`* (audio) | `aac`, *`m4a`* (audio) | – | `fdk-aac-2.0.3-v1` | [NOTES](../capsule/arken_fmt_aac_v1/NOTES.md) |
| `arken_fmt_alac_v1` | `alac` | *`m4a`*, *`mp4`*, *`mov`*, `alac` (audio) | `alac` (audio) | – | `alac-c38887c-v1` | [NOTES](../capsule/arken_fmt_alac_v1/NOTES.md) |
| `arken_fmt_amr_v1` | `amr`, `awb` | `amr`, `awb` (audio) | `amr` (audio) | – | `opencore-amr-0.1.6-v1` | [NOTES](../capsule/arken_fmt_amr_v1/NOTES.md) |
| `arken_fmt_au_v1` | `au` | `au` (audio) | `au` (audio) | – | – | [NOTES](../capsule/arken_fmt_au_v1/NOTES.md) |
| `arken_fmt_audioauto_v1` | – | – | *`opus`*, *`mp3`*, *`vorbis`*, *`amr`* (audio) | – | – | [NOTES](../capsule/arken_fmt_audioauto_v1/NOTES.md) |
| `arken_fmt_audiofx_v1` | – | – | – | audio filter | – | [NOTES](../capsule/arken_fmt_audiofx_v1/NOTES.md) |
| `arken_fmt_avcontainers_v1` | `avi`, `flv`, `mpegts`, `mpegps` | `avi`, `flv`, `mpegts`, `mpegps` (audio) | – | – | `minimp3-ea99364-v1` | [NOTES](../capsule/arken_fmt_avcontainers_v1/NOTES.md) |
| `arken_fmt_avro_v1` | `avro` | `avro` (data); `avro` (table) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_avro_v1/NOTES.md) |
| `arken_fmt_biblio_v1` | `bibtex`, `ris`, `csljson`, `endnotexml`, `medline` | `bibtex`, `ris`, `csljson`, `endnotexml`, `medline` (data) | `bibtex`, `ris`, `csljson` (data) | – | – | [NOTES](../capsule/arken_fmt_biblio_v1/NOTES.md) |
| `arken_fmt_binenc_v1` | `bin`, `base64`, `hex`, `base32`, `ascii85`, `uue`, `pem`, `der` | – | – | `bin` → `base64`, `base64` → `bin`, `bin` → `hex`, `hex` → `bin`, `bin` → `base32`, `base32` → `bin`, `bin` → `ascii85`, `ascii85` → `bin`, `bin` → `uue`, `uue` → `bin`, `pem` → `der`, `pem` → `bin`, `der` → `pem` | – | [NOTES](../capsule/arken_fmt_binenc_v1/NOTES.md) |
| `arken_fmt_binser_v1` | `msgpack`, `cbor`, `bson` | `msgpack`, `cbor`, `bson` (data) | `msgpack`, `cbor`, `bson` (data) | – | – | [NOTES](../capsule/arken_fmt_binser_v1/NOTES.md) |
| `arken_fmt_brotli_v1` | `brotli` | `brotli` (archive) | `brotli` (archive) | – | `brotli-1.1.0-v1` | [NOTES](../capsule/arken_fmt_brotli_v1/NOTES.md) |
| `arken_fmt_bzip2_v1` | `bzip2` | `bzip2` (archive) | `bzip2` (archive) | – | `bzip2-1.0.8-v1` | [NOTES](../capsule/arken_fmt_bzip2_v1/NOTES.md) |
| `arken_fmt_cfb_v1` | `cfb` | `cfb` (archive) | – | – | – | [NOTES](../capsule/arken_fmt_cfb_v1/NOTES.md) |
| `arken_fmt_comic_v1` | `cbz`, `cbt` | – | `cbz` (archive) | `cbz` → `pdf`, `cbt` → `pdf` | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_comic_v1/NOTES.md) |
| `arken_fmt_dae_v1` | `dae` | `dae` (mesh) | – | – | – | [NOTES](../capsule/arken_fmt_dae_v1/NOTES.md) |
| `arken_fmt_databridge_v1` | – | – | – | table → data model, data → table model, table → document model, document → table model, data → document model | – | [NOTES](../capsule/arken_fmt_databridge_v1/NOTES.md) |
| `arken_fmt_dbf_v1` | `dbf` | `dbf` (table) | `dbf` (table) | – | – | [NOTES](../capsule/arken_fmt_dbf_v1/NOTES.md) |
| `arken_fmt_doc_v1` | `doc` | `doc` (document) | – | – | – | [NOTES](../capsule/arken_fmt_doc_v1/NOTES.md) |
| `arken_fmt_docbridge_v1` | – | *`html`*, *`markdown`*, *`txt`* (document) | *`html`* (document) | – | – | [NOTES](../capsule/arken_fmt_docbridge_v1/NOTES.md) |
| `arken_fmt_docxw_v1` | – | – | *`docx`* (document) | – | – | [NOTES](../capsule/arken_fmt_docxw_v1/NOTES.md) |
| `arken_fmt_eml_v1` | `eml`, `mbox` | `eml` (document); `eml`, `mbox` (archive) | – | – | – | [NOTES](../capsule/arken_fmt_eml_v1/NOTES.md) |
| `arken_fmt_epubw_v1` | – | – | *`epub`* (document) | – | – | [NOTES](../capsule/arken_fmt_epubw_v1/NOTES.md) |
| `arken_fmt_exr_v1` | `exr` | `exr` (image) | – | – | `tinyexr-1.0.13-v1`, `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_exr_v1/NOTES.md) |
| `arken_fmt_fb2_v1` | `fb2` | `fb2` (document) | `fb2` (document) | – | – | [NOTES](../capsule/arken_fmt_fb2_v1/NOTES.md) |
| `arken_fmt_geo_v1` | `geojson`, `kml`, `gpx` | `geojson`, `kml`, `gpx` (data) | `geojson`, `kml`, `gpx` (data) | – | – | [NOTES](../capsule/arken_fmt_geo_v1/NOTES.md) |
| `arken_fmt_geo2_v1` | `tcx`, `fit`, `kmz`, `topojson`, `wkt` | `tcx`, `fit`, `kmz`, `topojson`, `wkt` (data) | `tcx`, `wkt` (data) | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_geo2_v1/NOTES.md) |
| `arken_fmt_gifw_v1` | – | – | *`gif`* (image) | – | – | [NOTES](../capsule/arken_fmt_gifw_v1/NOTES.md) |
| `arken_fmt_gltf_v1` | `glb`, `gltf` | `glb`, `gltf` (mesh) | `glb`, `gltf` (mesh) | – | – | [NOTES](../capsule/arken_fmt_gltf_v1/NOTES.md) |
| `arken_fmt_gzip_v1` | `gzip` | `gzip` (archive) | `gzip` (archive) | – | `zlib-1.3.1-v1` | [NOTES](../capsule/arken_fmt_gzip_v1/NOTES.md) |
| `arken_fmt_hwp_v1` | `hwp`, `hwpx` | `hwp`, `hwpx` (document) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_hwp_v1/NOTES.md) |
| `arken_fmt_icns_v1` | `icns` | `icns` (image) | `icns` (image) | – | – | [NOTES](../capsule/arken_fmt_icns_v1/NOTES.md) |
| `arken_fmt_imagefx_v1` | – | – | – | image filter | – | [NOTES](../capsule/arken_fmt_imagefx_v1/NOTES.md) |
| `arken_fmt_ini_v1` | `ini`, `properties`, `env` | `ini`, `properties`, `env` (data) | `ini`, `properties`, `env` (data) | – | – | [NOTES](../capsule/arken_fmt_ini_v1/NOTES.md) |
| `arken_fmt_ipynb_v1` | `ipynb`, `py` | `ipynb` (document) | – | `ipynb` → `markdown`, `ipynb` → `py` | – | [NOTES](../capsule/arken_fmt_ipynb_v1/NOTES.md) |
| `arken_fmt_jp2_v1` | `jp2`, `j2k`, `jpx` | `jp2`, `j2k`, `jpx` (image) | `jp2`, `j2k` (image) | – | `openjpeg-2.5.4-v1`, `skcms-f0bbebb-v1` | [NOTES](../capsule/arken_fmt_jp2_v1/NOTES.md) |
| `arken_fmt_json_v1` | `json5`, `jsonc`, `ndjson` | *`json`*, `json5`, `jsonc`, `ndjson` (data) | *`json`*, `json5`, `jsonc`, `ndjson` (data) | `json` → `json` | – | [NOTES](../capsule/arken_fmt_json_v1/NOTES.md) |
| `arken_fmt_l10n_v1` | `po`, `mo`, `xliff`, `resx`, `strings`, `androidxml`, `arb` | `po`, `mo`, `xliff`, `resx`, `strings`, `androidxml`, `arb` (table) | `po`, `xliff`, `resx`, `strings`, `androidxml`, `arb` (table) | – | – | [NOTES](../capsule/arken_fmt_l10n_v1/NOTES.md) |
| `arken_fmt_legacyimg_v1` | `xbm`, `xpm`, `sgi`, `ras`, `wbmp`, `farbfeld` | `xbm`, `xpm`, `sgi`, `ras`, `wbmp`, `farbfeld` (image) | `xbm`, `xpm`, `sgi`, `ras`, `wbmp`, `farbfeld` (image) | – | – | [NOTES](../capsule/arken_fmt_legacyimg_v1/NOTES.md) |
| `arken_fmt_libarchive_v1` | `rar`, `cab`, `lha`, `cpio`, `ar`, `iso` | `rar`, `cab`, `lha`, `cpio`, `ar`, `iso` (archive) | – | – | `libarchive-3.8.8-v1` | [NOTES](../capsule/arken_fmt_libarchive_v1/NOTES.md) |
| `arken_fmt_lz4_v1` | `lz4` | `lz4` (archive) | `lz4` (archive) | – | `lz4-1.10.0-convert-v1` | [NOTES](../capsule/arken_fmt_lz4_v1/NOTES.md) |
| `arken_fmt_markupr_v1` | – | *`rst`*, *`org`*, *`mediawiki`*, *`asciidoc`*, *`textile`* (document) | – | – | – | [NOTES](../capsule/arken_fmt_markupr_v1/NOTES.md) |
| `arken_fmt_markupw_v1` | `rst`, `asciidoc`, `org`, `mediawiki`, `textile`, `dokuwiki`, `jira`, `bbcode` | – | `rst`, `asciidoc`, `org`, `mediawiki`, `textile`, `dokuwiki`, `jira`, `bbcode` (document) | – | – | [NOTES](../capsule/arken_fmt_markupw_v1/NOTES.md) |
| `arken_fmt_matroska_v1` | `mkv`, `webm`, `mka` | `mkv`, `webm`, `mka` (audio) | – | – | `opus-1.5.2-v1`, `libogg-1.3.6-v1`, `libvorbis-1.3.7-v1`, `flac-1.5.0-v1`, `minimp3-ea99364-v1`, `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_matroska_v1/NOTES.md) |
| `arken_fmt_mesh_v1` | `stl`, `obj`, `ply`, `off` | `stl`, `obj`, `ply`, `off` (mesh) | `stl`, `obj`, `ply`, `off` (mesh) | – | – | [NOTES](../capsule/arken_fmt_mesh_v1/NOTES.md) |
| `arken_fmt_mobi_v1` | `mobi`, `azw3` | `mobi`, `azw3` (document) | – | – | – | [NOTES](../capsule/arken_fmt_mobi_v1/NOTES.md) |
| `arken_fmt_mp4_v1` | `m4a`, `mp4`, `mov`, `threegp` | `m4a`, `mp4`, `mov`, `threegp` (audio) | – | – | – | [NOTES](../capsule/arken_fmt_mp4_v1/NOTES.md) |
| `arken_fmt_mpa_v1` | `mp2`, `mp1` | `mp2`, `mp1` (audio) | – | – | `minimp3-ea99364-v1` | [NOTES](../capsule/arken_fmt_mpa_v1/NOTES.md) |
| `arken_fmt_msg_v1` | `msg` | `msg` (document); `msg` (archive) | – | – | – | [NOTES](../capsule/arken_fmt_msg_v1/NOTES.md) |
| `arken_fmt_odfw_v1` | – | – | *`odt`* (document); *`ods`* (table) | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_odfw_v1/NOTES.md) |
| `arken_fmt_officealias_v1` | `docm`, `dotx`, `dotm`, `xlsm`, `xltx`, `xltm`, `pptm`, `ppsx`, `ppsm`, `potx`, `potm`, `ott`, `ots`, `otp`, `fodt`, `fods`, `fodp` | `docm`, `dotx`, `dotm`, `pptm`, `ppsx`, `ppsm`, `potx`, `potm`, `ott`, `otp`, `fodt`, `fodp` (document); `xlsm`, `xltx`, `xltm`, `ots`, `fods` (table) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_officealias_v1/NOTES.md) |
| `arken_fmt_ora_v1` | `ora`, `kra` | `ora`, `kra` (image) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_ora_v1/NOTES.md) |
| `arken_fmt_parquet_v1` | `parquet` | `parquet` (table) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_parquet_v1/NOTES.md) |
| `arken_fmt_pcm_v1` | `w64`, `rf64`, `caf`, `raw` | *`wav`*, *`aiff`*, `w64`, `rf64`, `caf`, `raw` (audio) | `w64`, `rf64`, `caf`, `raw` (audio) | – | – | [NOTES](../capsule/arken_fmt_pcm_v1/NOTES.md) |
| `arken_fmt_pdf_v1` | `pdf` | `pdf` (document) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_pdf_v1/NOTES.md) |
| `arken_fmt_pdfw_v1` | – | – | *`pdf`* (image); *`pdf`* (document) | – | `stb-image-2.30-v1`, `dejavu-fonts-2.37-v1` | [NOTES](../capsule/arken_fmt_pdfw_v1/NOTES.md) |
| `arken_fmt_pdfx_v1` | – | – | – | `pdf` → `pdf` | – | [NOTES](../capsule/arken_fmt_pdfx_v1/NOTES.md) |
| `arken_fmt_playlist_v1` | `m3u`, `pls`, `xspf`, `wpl`, `asx`, `cue` | `m3u`, `pls`, `xspf`, `wpl`, `asx`, `cue` (table) | `m3u`, `pls`, `xspf`, `wpl`, `asx`, `cue` (table) | – | – | [NOTES](../capsule/arken_fmt_playlist_v1/NOTES.md) |
| `arken_fmt_plist_v1` | `plist` | `plist` (data) | `plist` (data) | – | – | [NOTES](../capsule/arken_fmt_plist_v1/NOTES.md) |
| `arken_fmt_pnm_v1` | `pbm`, `pgm`, `ppm`, `pnm`, `pam`, `pfm` | `pbm`, `pgm`, `ppm`, `pnm`, `pam`, `pfm` (image) | `pbm`, `pgm`, `ppm`, `pnm`, `pam`, `pfm` (image) | – | – | [NOTES](../capsule/arken_fmt_pnm_v1/NOTES.md) |
| `arken_fmt_ppt_v1` | `ppt` | `ppt` (document) | – | – | – | [NOTES](../capsule/arken_fmt_ppt_v1/NOTES.md) |
| `arken_fmt_pptxw_v1` | – | – | *`pptx`* (document) | – | – | [NOTES](../capsule/arken_fmt_pptxw_v1/NOTES.md) |
| `arken_fmt_psd_v1` | `psd`, `psb` | `psd`, `psb` (image) | – | – | `skcms-f0bbebb-v1` | [NOTES](../capsule/arken_fmt_psd_v1/NOTES.md) |
| `arken_fmt_qoi_v1` | `qoi` | `qoi` (image) | `qoi` (image) | – | – | [NOTES](../capsule/arken_fmt_qoi_v1/NOTES.md) |
| `arken_fmt_radiance_v1` | `hdr` | `hdr` (image) | `hdr` (image) | – | – | [NOTES](../capsule/arken_fmt_radiance_v1/NOTES.md) |
| `arken_fmt_rtfw_v1` | – | – | *`rtf`* (document) | – | – | [NOTES](../capsule/arken_fmt_rtfw_v1/NOTES.md) |
| `arken_fmt_sevenzip_v1` | `sevenzip` | `sevenzip` (archive) | `sevenzip` (archive) | – | `lzma-sdk-26.00-v1` | [NOTES](../capsule/arken_fmt_sevenzip_v1/NOTES.md) |
| `arken_fmt_shapefile_v1` | `shp`, `shapezip` | `shp`, `shapezip` (data) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_shapefile_v1/NOTES.md) |
| `arken_fmt_sql_v1` | `sql` | `sql` (table) | `sql` (table) | – | – | [NOTES](../capsule/arken_fmt_sql_v1/NOTES.md) |
| `arken_fmt_sqlite_v1` | `sqlite` | `sqlite` (data); `sqlite` (table) | – | – | `sqlite-3.50.3-v1` | [NOTES](../capsule/arken_fmt_sqlite_v1/NOTES.md) |
| `arken_fmt_stats_v1` | `sav`, `por`, `dta`, `sas7bdat`, `xpt` | `sav`, `por`, `dta`, `sas7bdat`, `xpt` (table) | – | – | `readstat-1.1.9-v1` | [NOTES](../capsule/arken_fmt_stats_v1/NOTES.md) |
| `arken_fmt_subtitle_v1` | `ass`, `sbv`, `ttml`, `lrc`, `microdvd` | *`srt`*, *`vtt`*, `ass`, `sbv`, `ttml`, `lrc`, `microdvd` (subtitle) | *`srt`*, *`vtt`*, `ass`, `sbv`, `ttml`, `lrc`, `microdvd` (subtitle) | subtitle filter | – | [NOTES](../capsule/arken_fmt_subtitle_v1/NOTES.md) |
| `arken_fmt_subtitle2_v1` | `scc`, `sami`, `ytjson`, `ytxml`, `subviewer`, `ebustl` | `scc`, `sami`, `ytjson`, `ytxml`, `subviewer`, `ebustl` (subtitle) | `scc`, `sami`, `ytjson`, `subviewer` (subtitle) | – | – | [NOTES](../capsule/arken_fmt_subtitle2_v1/NOTES.md) |
| `arken_fmt_svg_v1` | `svg`, `svgz` | `svg`, `svgz` (image) | – | – | `lunasvg-3.5.0-v1`, `plutovg-1.3.3-v1`, `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_svg_v1/NOTES.md) |
| `arken_fmt_tablemarkup_v1` | – | *`html`*, *`markdown`* (table) | *`html`*, *`markdown`* (table) | – | – | [NOTES](../capsule/arken_fmt_tablemarkup_v1/NOTES.md) |
| `arken_fmt_tar_v1` | `tar` | `tar` (archive) | `tar` (archive) | – | – | [NOTES](../capsule/arken_fmt_tar_v1/NOTES.md) |
| `arken_fmt_textenc_v1` | – | – | – | `txt` → `txt` | – | [NOTES](../capsule/arken_fmt_textenc_v1/NOTES.md) |
| `arken_fmt_texw_v1` | `latex`, `typst`, `docbook`, `man` | – | `latex`, `typst`, `docbook`, `man` (document) | – | – | [NOTES](../capsule/arken_fmt_texw_v1/NOTES.md) |
| `arken_fmt_threemf_v1` | `threemf`, `amf` | `threemf`, `amf` (mesh) | `threemf`, `amf` (mesh) | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_threemf_v1/NOTES.md) |
| `arken_fmt_tnef_v1` | `tnef`, `emlx` | `tnef`, `emlx` (archive); `tnef` (document) | – | – | – | [NOTES](../capsule/arken_fmt_tnef_v1/NOTES.md) |
| `arken_fmt_toml_v1` | `toml` | `toml` (data) | `toml` (data) | – | – | [NOTES](../capsule/arken_fmt_toml_v1/NOTES.md) |
| `arken_fmt_vcard_v1` | `vcard`, `ical` | `vcard`, `ical` (data) | `vcard`, `ical` (data) | – | – | [NOTES](../capsule/arken_fmt_vcard_v1/NOTES.md) |
| `arken_fmt_wavpack_v1` | `wavpack` | `wavpack` (audio) | `wavpack` (audio) | – | `wavpack-5.9.0-v1` | [NOTES](../capsule/arken_fmt_wavpack_v1/NOTES.md) |
| `arken_fmt_woff_v1` | `ttf`, `otf`, `ttc`, `woff` | `ttf`, `otf`, `ttc`, `woff` (font) | `ttf`, `otf`, `ttc`, `woff` (font) | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_woff_v1/NOTES.md) |
| `arken_fmt_woff2_v1` | `woff2` | `woff2` (font) | `woff2` (font) | – | `woff2-1.0.2-v1` | [NOTES](../capsule/arken_fmt_woff2_v1/NOTES.md) |
| `arken_fmt_xcf_v1` | `xcf` | `xcf` (image) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_xcf_v1/NOTES.md) |
| `arken_fmt_xls_v1` | `xls` | `xls` (table) | – | – | – | [NOTES](../capsule/arken_fmt_xls_v1/NOTES.md) |
| `arken_fmt_xlsb_v1` | `xlsb` | `xlsb` (table) | – | – | – | [NOTES](../capsule/arken_fmt_xlsb_v1/NOTES.md) |
| `arken_fmt_xlsxw_v1` | – | – | *`xlsx`* (table) | – | – | [NOTES](../capsule/arken_fmt_xlsxw_v1/NOTES.md) |
| `arken_fmt_xml_v1` | `xml` | `xml` (data) | `xml` (data) | `xml` → `xml` | – | [NOTES](../capsule/arken_fmt_xml_v1/NOTES.md) |
| `arken_fmt_xps_v1` | `xps`, `oxps` | `xps`, `oxps` (document) | – | – | `stb-image-2.30-v1` | [NOTES](../capsule/arken_fmt_xps_v1/NOTES.md) |
| `arken_fmt_xz_v1` | `xz`, `lzma` | `xz`, `lzma` (archive) | `xz`, `lzma` (archive) | – | `xz-5.8.3-v1` | [NOTES](../capsule/arken_fmt_xz_v1/NOTES.md) |
| `arken_fmt_yaml_v1` | `yaml` | `yaml` (data) | `yaml` (data) | – | `libyaml-0.2.5-v1` | [NOTES](../capsule/arken_fmt_yaml_v1/NOTES.md) |
| `arken_fmt_zip_v1` | `zip` | `zip` (archive) | `zip` (archive) | – | `zlib-1.3.1-v1` | [NOTES](../capsule/arken_fmt_zip_v1/NOTES.md) |
| `arken_fmt_zstd_v1` | `zstd` | `zstd` (archive) | `zstd` (archive) | – | `zstd-1.5.7-convert-v1` | [NOTES](../capsule/arken_fmt_zstd_v1/NOTES.md) |
