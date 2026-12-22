# arken_fmt_shapefile_v1

Esri shapefiles, decode only, model kind `data`, family `geo`. The tree is a GeoJSON
FeatureCollection: `{"type": "FeatureCollection", "features": [{"type": "Feature",
"geometry": {"type", "coordinates"} | null, "properties": {...} | null}]}`.

| format | extensions | media type | input |
| --- | --- | --- | --- |
| `shp` | `shp` | `application/x-esri-shape` | the main file alone: geometry, empty `properties` |
| `shapezip` | `shz`, `shp.zip` (a plain `.zip` needs `input_format=shapezip`) | `application/zip` | a ZIP with `.shp`, `.dbf`, `.shx`, optional `.prj`, `.cpg` |

## Options

- `winding` (both): `source` (default) keeps the stored ring order, outer rings clockwise;
  `rfc7946` makes outer rings counterclockwise and holes clockwise.
- `layer` (`shapezip`): base name, or path without extension; exact spelling first, then any
  ASCII case. Default: the first by name. The layers not converted are reported.
- `encoding` (`shapezip`): `auto`, `utf-8`, `windows-1252`, `windows-1250`, `windows-1251`,
  `cp437`, `iso-8859-1`.

## Profile

Main file: version 1000; Null, Point, PolyLine, Polygon, MultiPoint and their Z and M variants.
Z is the third coordinate. M is dropped and counted; its block is optional in every variant.

- Rings: orientation decides outer (clockwise) or hole; a hole goes to the smallest outer ring
  that contains it (touching allowed). A hole in no outer ring becomes a polygon of its own and
  is counted. A record with only counterclockwise rings gives one polygon per ring. When no hole
  fits but every clockwise ring lies in a counterclockwise one, the record is read as wound
  backwards (`polygons_wound_backwards`).
- Repaired and counted: unclosed rings, empty parts, points outside every part, unused bytes in
  or between records, records of another type than the header names, a non-finite Z (that
  geometry is written in 2D), bytes after the last record, whole records past the length the
  header declares (`records_after_declared_length`). A header that declares an empty file with
  records behind it (a writer that stopped early) is `invalid_header`.
- Empty shapes keep their type with empty `coordinates`; a point of two NaNs is one.
- With an `.shx`, its offsets locate the records (0/0 = no shape); an unusable one is ignored
  and reported, as is one that lists no record of a file that has some. Without one, records are
  read in sequence, and stale bytes left by in-place editing are skipped to the next expected
  record number.

Attributes: dBASE III, IV, V, FoxPro and Visual FoxPro layouts with C, N, F, L and D fields.

- N without decimals: integer (up to unsigned 64 bits); a fraction in it stays a real number.
  N with decimals and F: real. L: true, false, null. D: a bare date `YYYY-MM-DD`; an invalid one
  stays text. C: trailing blanks and NULs removed. Blank numbers, dates and logicals: null.
  Numbers of asterisks and unreadable numbers and logicals: null, counted.
- A deleted record keeps its place: the feature keeps its geometry and has null `properties`.
  Surplus shapes get null `properties`; surplus rows get a null `geometry`. Both are counted.
- Bytes after the rows the header counts, other than the end marker and padding, are not read
  and are counted (`attribute_bytes_after_last_record`).
- Repeated field names get the suffix `_1`, `_2`, ... and are counted.
- Code page: the option, the `.cpg`, the language driver id, otherwise UTF-8 when all the text
  is valid UTF-8 and Windows-1252 when not. Reported with its source. A `.cpg` that is not a
  code page name is ignored and reported. Bytes a code page leaves undefined become C1 controls
  and are counted; a UTF-8 character cut by its field's width is removed and counted.

Projection: coordinates pass through unchanged. The report carries the `.prj` name and WKT (up
to 4096 bytes), `crs_wgs84`, and a `warning` unless the `.prj` is geographic on WGS 84.

ZIP: own reader. Central directory, stored and deflate, ZIP64, CRC-32 and sizes verified. Only
the members of the chosen layer are read.

## Rejected

`multipatch_unsupported`, `unsupported_shape_type`, `unsupported_version`, `wrong_magic`,
`invalid_header`, `invalid_record`, `invalid_part_index`, `invalid_coordinate` (non-finite x or
y), `truncated`, `unsupported_dbf_version` (dBASE II and 7), `invalid_dbf_header`,
`unsupported_field_type` (memo and binary fields), `unsupported_encoding` (non-ASCII text in a
code page without a table: choose one with `encoding`), `invalid_text`, `no_shapefile`,
`layer_not_found`, `ambiguous_layer`, `duplicate_member`, `not_a_zip`, `zip_malformed`,
`zip_unsupported`, `zip_encrypted`, `zip_corrupt_member`, and the limits below.

## Limits

`maximumItems` bounds the values in the tree (`item_limit`; a 2D position is three values, so
the registry default of 1,000,000 admits about 330,000 positions). `maximumModelBytes` bounds
the tree (`model_limit`) and, separately, the expanded ZIP members (`expansion_limit`). 100,000
ZIP entries (`zip_entry_limit`). Assigning holes costs at most 10^9 edge and box tests per file,
about two seconds (`polygon_complexity_limit`). Every count is checked before allocation.

## Evidence

`tests/shapefile_tests.cpp`: exact values for each shape and field type, assembly cases, every
rejection, truncation at every prefix, 80,000 seeded mutations (members are mutated before
packing, so checksums do not hide them), limits, the registry route for each sample. Also run
under AddressSanitizer and UBSan.

`tests/oracle_pyshp.py` compares with pyshp 3.2.0 on real files (not committed): Natural Earth
110m, GDAL autotest, GeoTools, GeoServer, pyshp, shapefile-js, go-shp, shapefile-rs,
rgeo-shapefile and mbostock/shapefile.

- 325 shapefiles, 89,144 features: identical types, coordinates and typed attributes.
- 8 differ by design: 3 wound backwards, 2 with holes outside their only outer ring (pyshp
  attaches them anyway), 2 with points outside every part, 1 unclosed ring.
- 8 convert that pyshp cannot read. For two of them (Natural Earth 10m railroads, 25,413
  features, and time zones, 120) all geometries equal the reference JSON in mbostock/shapefile.
- 13 are rejected: 4 MultiPatch, 7 deliberately damaged files, 1 GBK table, and `extraAtEnd.shp`
  of GeoTools, whose stale bytes after the last record cannot be told from damage without the
  `.shx`.

Not covered: code pages other than those listed (850, 852, 866, 932, 936, ...), memo files,
nested ZIPs, reprojection.

Third-party code: stb_image's inflater (recipe `stb-image-2.30-v1`, MIT), private instantiation.
