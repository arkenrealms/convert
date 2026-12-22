# arken_fmt_geo2_v1

Activity and map exchange formats, family `geo`, model kind `data` shaped as the GeoJSON
FeatureCollection that `arken_fmt_geo_v1` documents (positions `[longitude, latitude, elevation?]`,
values along a line in `coordinateProperties`, times under `times`). Third-party code: the pinned
`stb-image-2.30-v1` recipe (MIT or public domain), only its raw-deflate inflater, for KMZ.

| id | extension | media type | read | write |
| --- | --- | --- | --- | --- |
| `tcx` | `.tcx` | `application/vnd.garmin.tcx+xml` | Training Center Database v2 | v2 |
| `fit` | `.fit` | `application/vnd.ant.fit` | FIT protocol 1 and 2 | - |
| `kmz` | `.kmz` | `application/vnd.google-earth.kmz` | ZIP with a KML document | - |
| `topojson` | `.topojson` | `application/topo+json` | TopoJSON 1.0 | - |
| `wkt` | `.wkt` | `text/plain` | WKT and EWKT, one geometry per line | WKT, EWKT |

Option: `flatten_points` (all readers), as in the geo capsule. The rows have no place for collection members
(TCX `metadata`, WKT `crs`, TopoJSON `bbox`), which are counted. The writers also count what they do to a value
that is not a collection yet (`rows_as_points`, `wrapped_geometry`, `nested_values_as_json`, ...).

The capsule links `arken_fmt_geo_v1` and reuses its bounded XML and JSON readers, model builders,
validator and row flattening through that capsule's `src/internal.hpp`, included in one place
(`src/internal.hpp`). Those helpers are not public there; moving them to a public header would be cleaner.

## Activities (TCX and FIT)

One feature per TCX Activity or Course, or per FIT session (all records when a file has no session).

- Geometry: a LineString; one position gives a Point whose values are plain properties; no position at
  all (indoor training) gives a `null` geometry with the values in the property `samples`. When
  some points have a position, those without are dropped and counted.
- `kind`: `activity`, `course` or `course_point`. `start_time`, `sport`, `name`, `notes`, `creator`...
- `coordinateProperties`: `times`, `distance` (m), `hr`, `cad`, `speed` (m/s), `power` (W), `atemp`. `hr`,
  `cad` and `atemp` are the names the GPX reader gives Garmin's track point extension.
- `laps`: objects with the FIT profile's names (`start_time`, `total_timer_time`, `total_distance`,
  `avg_heart_rate`, `lap_trigger`, ...), `points` (positions in the lap) and `tracks` (positions per TCX Track).
- `flatten_points` replaces `laps` by the column `lap` (from 0).

### TCX

- Read: Activities, MultiSportSession (its activities), Courses with CoursePoints, Author, Creator, and
  every leaf of the TPX and LX extensions. `RunCadence` is `cad` when there is no `Cadence`.
- Dropped and counted: workouts, folders, transitions, positions repeated in course laps, attributes of
  extensions. Rejected: version 1 (`unsupported_variant`), DTDs, a position that is not numeric.
- Write: a line with times is an Activity, any other line a Course; points are CoursePoints. The schema
  requires values that the data may lack; each is counted: times from 1970-01-01 (`times_synthesised`),
  repeated neighbours for gaps (`missing_times_filled`), lap totals (`lap_totals_computed`), names
  (`names_added`). Heart rate, cadence and power outside the schema's range are dropped and counted.
  Laps are rebuilt from `points` and `tracks` when these add up, otherwise one lap is written.
  Values that the schema has no place for are counted: in a course also sport, start time, creator and most lap
  values, in any lap the elapsed time beside a timer time. An activity's name goes to Notes. Longer names than the schema's 15 and 10 characters are kept and counted.

### FIT

- Read: 12- and 14-byte headers, header and file CRC, chained files, both byte orders, all base types with
  their invalid values, normal and compressed-timestamp headers, developer fields (skipped by size),
  `compressed_speed_distance`, enhanced altitude and speed (preferred over the narrow fields).
  Messages: file_id, sport, session, lap, record, course, course_point.
- Records are divided between sessions, and between laps, by start time.
- Report: `file_type`, `manufacturer`, `product`, `serial_number`, `time_created`, `sport`, counts.
- Times below 0x10000000 count from power-on; they are dated from the FIT epoch like the SDK does and counted.
- Dropped and counted: other messages, developer values, record and lap fields outside `fit_profile.hpp`,
  array fields, fields whose size does not fit their type, fields of no size.
- Rejected: `crc_mismatch`, `truncated`, `invalid_header` (unfinished recording), `invalid_data`, `trailing_data`,
  protocol 3 and later, and files without activity or course data (`no_track_data`: settings, workouts,
  monitoring, weight).

## KMZ

`doc.kml` at the root is preferred, otherwise the first `.kml` in the directory; it is read by
`geo::DecodeKml`. Other members are ignored and counted. The document may not exceed the source limit
when expanded, must match its declared size exactly and its CRC. Stored and deflate only. Rejected: encrypted,
split and ZIP64 archives, other compressions, `no_kml`.

## TopoJSON

Each geometry of each object is a feature with its id and properties. With several objects the
property `folder` names the object, which the KML writer turns into Folders. Arcs are joined as in
topojson-client: collapsed lines are padded with their first position (counted). A quantised ring
whose ends are at most two grid steps apart is closed (counted; us-atlas 3 has such rings), a wider gap is
rejected. Copies of shared arcs
are charged to the budget before they are made. Ring direction is kept (counted when it is against
RFC 7946). Rejected: `invalid_topology`, `invalid_ring`.

## WKT

- Read: the seven types and LINEARRING (a line), any letter case, `Z`, `M`, `ZM` attached or apart, untagged third
  number as Z, the M of a collection for its untagged members, EMPTY, both MULTIPOINT forms, `SRID=n;`. M values are dropped and counted.
- An SRID other than 4326 becomes a `crs` member, so WGS 84 writers refuse the data (`unsupported_crs`)
  and the WKT writer restores the prefix. Different SRIDs in one file are rejected.
- Rejected: curves, surfaces, TIN, TRIANGLE (`unsupported_geometry`), coordinate system descriptions.
- Write: `Z` when any position of the geometry has an elevation; missing ones are 0 (counted).

## Limits

Registry limits, checked before allocation (`maximumItems` for model values, XML nodes, FIT records, FIT
values and ZIP members separately). Also: 128 names per line, 100 nested WKT collections, 128 nested
TopoJSON collections, one ZIP member below 2 GiB.

## Evidence

- `tests/geo2_tests.cpp`: 40,720 checks: exact mappings, round trips, every rejection, truncation at every
  byte, 4,000 seeded mutations of each sample (FIT with repaired checksums) to all five writers with
  every output read back, budget boundaries by bisection, determinism, registry routes. Clean under
  AddressSanitizer and UndefinedBehaviorSanitizer with libstdc++ assertions, as are the 114 FIT, TCX and KMZ corpus files.
- `tests/oracle.py` (not in ctest) over real files from dtcooper/python-fitparse, polyvertex/fitdecode,
  vkurup/python-tcxparser, placemark/togeojson, googlearchive/kml-samples, cleder/fastkml, topojson/world-atlas,
  topojson/topojson and topojson/topojson-client:

  | | files | equal to | rejected or not comparable |
  | --- | --- | --- | --- |
  | FIT | 80 | fitparse: 48, over a million values | 32: 19 without activity data, 12 damaged, 1 below |
  | TCX | 10 | xml.etree and python-tcxparser: 9 | 1: positions `no` and `undefined` |
  | KMZ | 24 | zipfile and the KML reader: 18 | 6 without a readable placemark |
  | TopoJSON | 14 | a decoder written from the specification: 14 | - |
  | WKT | 1,800 random geometries | shapely, both directions | - |

  Of the FIT files not compared, one (COROS) is accepted here and by fitdecode but refused by fitparse for a
  field size; the others are refused by both sides. Every output of the KML, GPX, TCX and WKT writers
  was read back. The corpus led to rejecting damaged data after a complete FIT file.

## Known gaps, by importance

1. FIT developer fields, HRV, events (pauses), device and monitoring messages are only counted.
2. A track of more than about 60,000 points with ten values each exceeds the default item limit.
   So do the 1:10m files of world-atlas (three model values per position, every polygon expanded).
3. No writer for FIT, KMZ or TopoJSON.
4. FIT `activity_type`, `left_right_balance` and manufacturers outside a short list stay numbers.
5. TCX workouts and version 1 files are not read.
6. TCX output is not validated against Garmin's XSD (not available offline); order and ranges follow it.
7. WKT curves and triangulated surfaces are rejected; ZIP64 KMZ is rejected.
