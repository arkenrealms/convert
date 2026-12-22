# arken_fmt_mesh_v1

**Ownership.** The product's monorepo has its own 3D model owner, which is not exported to this
repository. This capsule exists so that the standalone converter can convert meshes, and it may be
replaced by that owner. No third-party code.

Formats `stl`, `obj`, `ply`, `off`; family `model`; model kind `mesh`, whose C++ type is
`arken::fmt::mesh::Mesh` in `mesh.hpp` (indexed triangles; optional per-vertex normals, texture
coordinates and RGBA8 colours; a name). The header documents the invariants. It also offers
`Validate`, `FaceNormals` and `WeldPositions` to other capsules.

Coordinates are single precision. Decimal text is rounded to the nearest `float`, and output text is
the shortest that reads back as the same `float`.

## Read

- **STL**: binary when the size is exactly 84 + 50 x count, whatever the header says; otherwise ASCII
  when the text starts with `solid` and has no NUL byte; otherwise binary with a size error. Fewer than
  50 trailing bytes are tolerated and counted. ASCII keywords are case-insensitive, several solids are
  merged, and facets with more than three vertices are fan-triangulated. Facet normals are ignored.
  Corners at exactly equal positions are welded (`corners_welded`). The per-facet attribute word (vendor
  colours) is dropped and counted.
- **OBJ**: `v` (3 values, a fourth weight, or 6/7 values with colour), `vt` (1 to 3), `vn`, `f` with
  `v`, `v/vt`, `v//vn`, `v/vt/vn`, relative indices, any polygon size, `\` line continuation, LF, CRLF and
  CR. With `vt` or `vn` references the distinct (v, vt, vn) triples become vertices, ordered by those
  indices; with plain indices the vertices stay as listed. A corner without a normal gets the
  area-weighted normal of its vertex, one without a texture coordinate gets 0, 0; both are counted.
  References to `vt`/`vn` in a file without any such record are ignored and counted. A file without
  faces is a point cloud, and equally long `vn`/`vt` lists are paired with it. `o`, `g`, `s`, `usemtl`,
  `mtllib`, lines, points, free-form and display statements, unknown statements and ZBrush colour
  comments are counted. Referenced files are never opened.
- **PLY 1.0**: ASCII, binary little-endian, binary big-endian; all eight scalar types under both names;
  elements in any order; LF, CRLF and CR headers. `vertex`: x y z; nx ny nz (or normal_x...); s t, u v,
  texture_u texture_v or texture_s texture_t; red green blue [alpha] (or r g b [a], diffuse_red...) of any
  type. `face`: `vertex_indices` or `vertex_index` of any integer types; `texcoord` per face corner
  (MeshLab), which splits vertices only at seams; lists that are not two per corner are dropped and counted. `tristrips` with -1 restarts (Stanford scans). Everything
  else is skipped by its declared size and counted.
- **OFF**: text with the optional prefixes ST, C, N; comments; an edge count that is missing or on its own line. Face colours,
  colour-map indices and extra vertex values are dropped and counted.
- Colours without a declared integer type (OBJ, OFF, float PLY) are 0..1, or 0..255 when any value in the
  file is 2 or more (`color_scale`); values just above 1 are clamped. A non-finite normal, texture coordinate or colour component is replaced
  (0, 0 and 255) and counted; out-of-range colours are clamped and counted.
- PLY and OFF face elements and OBJ faces with fewer than three corners are dropped and counted.

## Write

- **STL**: binary, or text with `ascii=true`. Facet normals are recomputed (0 0 0 when degenerate).
  Always marked lossy. A point cloud is rejected (`no_triangles`).
- **OBJ**: `o`, `v` (with r g b as 0..1), `vt`, `vn`, `f`. Alpha is dropped and counted; `#` and `\` in the name become `_` (counted).
- **PLY**: binary little-endian, or text with `ascii=true`. All attributes; the name is dropped.
- **OFF**: `OFF`, or `COFF` with 0..255 RGBA (0..1 fractions when no channel exceeds 1/255, which would be ambiguous). Normals and texture coordinates are dropped and reported.

## Limits

Vertices and triangles are each limited to `maximumModelBytes / 72` (7.4 million by default); OBJ `vt`
and `vn` records share the vertex limit. `maximumItems` is not used: a mesh is one item. Declared
counts are checked against the limits and the remaining bytes before allocation. A PLY header is at
most 1 MiB with 256 elements and 4096 properties. Output is checked against `maximumOutputBytes` before
the work where the size is known, and while writing text. Worst cases measured at 64 MiB of source:
about 3 s and 260 MB.

## Rejections

`source_limit`, `limit_exceeded`, `output_limit`, `truncated`, `size_mismatch` (binary STL longer than its
count), `wrong_magic` (PLY, OFF), `invalid_header` (PLY), `invalid_syntax`, `non_finite_coordinate` (also
above the `float` range), `index_range`, `empty_mesh`, `no_triangles`, `invalid_mesh` (writer input),
`invalid_options`, `unsupported_variant` (UTF-16 OBJ; binary, 4-D and n-D OFF; PLY other than 1.0, with
unknown types, or without usable vertex or face properties).

OBJ has no end marker, so a file cut at a line boundary reads as a smaller mesh, and in all text
formats a cut inside the final number cannot be seen.

## Proof

`tests/mesh_tests.cpp` (52 thousand checks): exact values for every variant above, bit-exact round trips
over all attribute combinations with extreme floats, every rejection, limits at and one below the
boundary, every prefix and 6000 seeded mutations of every sample, determinism, and every registry route.
Also run once by hand under AddressSanitizer and UBSan with libstdc++ assertions, together with 15840
mutations of corpus files (up to 120 kB each): no findings.

`tests/oracle.py` (manual, needs `pip install trimesh numpy-stl plyfile`; build the target
`arken-fmt-mesh-convert` first) compares float32 triangles exactly, in both directions. Corpus: the
mesh files of alecjacobson/common-3d-test-models, mikedh/trimesh `models`, assimp/assimp test models and
CGAL/cgal `Data/data/meshes`, 363 files:

| | files | read | equal to trimesh | trimesh cannot read | rejected |
| --- | --- | --- | --- | --- | --- |
| STL | 38 | 35 | 35 | 0 | 3 |
| OBJ | 89 | 83 | 82 | 1 | 6 |
| PLY | 46 | 37 | 35 | 2 | 9 |
| OFF | 190 | 187 | 180 | 7 | 3 |

- `igea.ply` is made of triangle strips, which trimesh ignores; its volume and area equal those of `igea.obj`.
- Of the 21 rejected files 12 are empty or have no geometry. The others: a truncated PLY (`ant-half`),
  `number_formats.obj` (`3.1+e2`), UTF-16 OBJ, two PLY files whose data or header contradict each other
  (`fuze_ascii`, `issue623`), and four deliberately broken files.
- Everything read was written as binary and ASCII STL, OBJ, binary and ASCII PLY, and OFF: 327 meshes, all
  read back with identical triangles by trimesh, by numpy-stl (STL) and by plyfile (PLY).
- Attributes were checked separately on the corpus: PLY normals, texture coordinates and colours against
  plyfile, and OBJ ones against a small Python reader: equal except for colour values exactly halfway
  between two bytes. trimesh ignores COFF vertex colours, so only our own reader confirms those.

What the corpus changed: dangling `vt`/`vn` references without records, free text in old Blender PLY
headers, and comments glued to OFF numbers are now read.

## Known gaps, most useful first

1. OBJ materials and textures: `.mtl` files are separate and are not read; material names are dropped.
2. Polygons are fan-triangulated, so a concave polygon can produce overlapping triangles.
3. Face colours (PLY, OFF, STL attribute words) are dropped, not turned into vertex colours.
4. Objects, groups and solids are merged into one mesh.
5. Double-precision coordinates (geographic data) are reduced to single precision.
6. UTF-16 OBJ, binary OFF, and free-form OBJ geometry are not read.
7. OBJ vertices with only two coordinates (some 2-D tools write them) are rejected.
8. The extension `stl` is also used by EBU subtitles; the registry resolves names to the first owner.
