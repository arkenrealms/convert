# arken_fmt_geo_v1

Geographic vector formats, family `geo`, model kind `data` shaped as a GeoJSON FeatureCollection
(positions are `[longitude, latitude, elevation?]`, WGS 84). No third-party code.

| id | extension | media type | read | write |
| --- | --- | --- | --- | --- |
| `geojson` | `.geojson` | `application/geo+json` | RFC 7946 | FeatureCollection |
| `kml` | `.kml` | `application/vnd.google-earth.kml+xml` | KML 2.0-2.3, gx tracks | KML 2.2 with gx tracks |
| `gpx` | `.gpx` | `application/gpx+xml` | GPX 1.0, 1.1 | GPX 1.1 |

Options: `flatten_points` (all readers), `pretty` (GeoJSON writer), `lines_as=trk|rte` (GPX writer).

## GeoJSON

- Read: strict UTF-8 JSON (a byte-order mark is admitted), unique member names, all seven geometry
  types, numeric positions of two or more elements, closed rings of four or more positions, `bbox`,
  required members, string or number ids. A bare Feature or geometry is wrapped. Empty `coordinates`
  are admitted (section 3.1). Foreign members, ids and boxes are kept.
- Counted, not changed: positions out of range or with more than three elements, rings against the
  right-hand rule, `crs` members, integers beyond 64 bits (`integers_rounded`).
- Rejected: `forbidden_member` (section 7.1, for example `properties` on a FeatureCollection),
  `invalid_*` naming the rule broken, TopoJSON, newline-delimited GeoJSON, RFC 8142 sequences.
- Write: any GeoJSON object, or an array of flat objects with latitude and longitude members
  (`lat`/`latitude`, `lon`/`lng`/`long`/`longitude`, optional `ele`/`elevation`/`alt`/`altitude`; numeric
  text is accepted), each a Point. Reals keep a decimal point, numbers use the shortest exact text.

## KML

- Each Placemark is a Feature; its XML id is the feature id. Point, LineString, LinearRing (a
  LineString), Polygon with holes, Model (its Location, none if absent), `gx:Track` and `gx:MultiTrack`. MultiGeometry
  becomes MultiPoint, MultiLineString or MultiPolygon when its parts share a type, otherwise a
  GeometryCollection; nested collections are flattened. A Placemark without geometry has `null`.
- Properties: `name`, `description`, `address`, `phoneNumber`, `snippet`, `visibility`, `open`,
  `timestamp`, `begin`, `end`, then ExtendedData (`Data`, `SimpleData` typed by its Schema, and the
  leaves of custom XML), then `folder` (Folder names joined by `/`). A repeated name gets a suffix
  `_2`, `_3`, ... The outermost Document's name and description go on the collection.
- Track times and `gx:SimpleArrayData` become `coordinateProperties` (below).
- Repairs, all counted: open rings are closed, rings are turned to the right-hand rule, a one-position
  line becomes a Point, a ring with too few positions becomes a line, white space around commas is
  tolerated, numbers after the altitude are ignored when the tuple is unambiguous.
- Dropped and counted: styles, style references, views, regions, altitude and extrude settings,
  overlays, network links (never followed), tours, track angles, display names, other elements.
- Rejected: KMZ (`archive_input`), a file with only non-vector content (`no_vector_content`),
  malformed coordinates.
- Write: properties without a KML element become ExtendedData text (their types are lost and
  counted); consecutive features with one `folder` share a Folder; a line with valid times becomes
  `gx:Track`. Ids that are not XML names, or repeat, are dropped and counted.

## GPX

- `wpt` is a Point, `rte` a LineString, `trk` a MultiLineString. Elevation is the third coordinate (and
  `ele` on a waypoint). GPX elements keep their names; `link`, or `url` and `urlname`, become `links`
  (`[{href, text, type}]`). Extension leaves become text properties under their local name: an array
  when repeated, prefixed `extension_` when they would shadow a GPX name. Metadata goes to the
  collection's `metadata` and `bbox`.
- A track segment or route with one point becomes a separate Point; empty ones are counted.
- Write: points to `wpt`, lines to `trk` (or `rte`), polygon rings to track segments, a MultiPoint to
  several `wpt`, a GeometryCollection to both. Every other property is kept with its JSON type in
  `<extensions>` as `property` elements of `urn:arken:convert:properties:1`, which the reader restores.
  Features without a geometry, ids and boxes of features are dropped and counted.
- Rejected: a point without numeric `lat` and `lon`, a version other than 1.0 and 1.1.

## Values along a line

`properties.coordinateProperties` maps a name to an array parallel to the coordinates (one array per line
for a MultiLineString), with `null` where a point lacks the value; times are under `times`. This is
the convention of placemark/togeojson; the older `coordTimes` is read too.

## flatten_points

One row per position: `lat`, `lon`, `ele` (when any position has one, else `null`), then the
properties. When the file holds anything but Points, `feature` and `part` (both from 0) follow, so that lines can be
told apart. Nested values become JSON text. A property that would collide is prefixed `property_`, a
per-position one `point_`. Closing positions of rings are listed. No position at all is `no_points`.
Collection members (`name`, `metadata`, `bbox`, ...), feature ids and foreign members have no place in the rows and
are counted.

## XML reader

XML 1.0 with namespaces; UTF-8, UTF-16 (with a byte-order mark), US-ASCII, ISO-8859-1 and
Windows-1252. Any DOCTYPE is `doctype_forbidden`; only the five predefined entities and character
references exist. Undeclared prefixes are tolerated and counted. A GPX root with an
undeclared prefix is read when its children use the same prefix. Neither parsing nor walking recurses.

## Limits

Registry limits, checked before allocation: source, output, model bytes, and `maximumItems` for XML nodes, XML
attributes and model values separately. Also: JSON depth 256, XML depth 200, 256 attributes per
element, 256 namespace declarations in scope, 128 per-position names per line. With the default one million items about
240,000 3-D positions of a plain line fit, and about 100,000 waypoints.
KML and GPX output needs longitude within 180, latitude within 90 (`coordinate_range`) and no
foreign `crs` (`unsupported_crs`).

## Evidence

- `tests/geo_tests.cpp`: 129,288 checks: exact mappings, round trips, every rejection, truncation at every
  byte, 3,000 seeded mutations of each of 7 sources to all three outputs (every output is read
  back), budget boundaries by bisection, determinism, the registry route of each sample. Clean under
  AddressSanitizer and UndefinedBehaviorSanitizer with libstdc++ assertions.
- `tests/oracle.py` (not in ctest): mappings written separately with Python `json` and `xml.etree`, and
  gpxpy point counts, over real files from placemark/togeojson, mapbox/togeojson, mapbox/tokml, mapbox/geojsonhint,
  tkrajina/gpxpy, cleder/fastkml, twpayne/go-gpx, googlearchive/kml-samples and Turfjs/turf
  (each writer's output is also re-read by Python, and GPX by gpxpy):

  | | files | read and equal | rejected |
  | --- | --- | --- | --- |
  | KML | 250 | 241 | 9: 6 without vector content, 2 with a bare geometry root, 1 malformed coordinates |
  | GPX | 73 | 71 | 2: points without lat/lon |
  | GeoJSON | 304 | 247 | 57, each for a named RFC 7946 or JSON defect; most often (8) `properties` on the FeatureCollection |

  No unexplained difference. The corpus led to tolerating extra numbers in a KML tuple and to
  rejecting KML update files instead of returning an empty collection.

## Known gaps, by importance

1. Files above one million values (roughly 5-20 MB) are refused by the default item limit.
2. KMZ is not opened.
3. Projected coordinates are not transformed.
4. KML and GPX styling, KML overlays and Garmin route shape points (attribute-only elements) are only counted.
5. The per-position values of a line are written to KML only when it has times.
6. KML 2.0 custom elements declared by a Schema `parent` are counted as dropped.
7. Newline-delimited GeoJSON and TopoJSON are rejected.
