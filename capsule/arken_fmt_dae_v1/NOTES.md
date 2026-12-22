# arken_fmt_dae_v1

COLLADA 1.4 and 1.5 (`.dae`, `model/vnd.collada+xml`), family `model`, decode only, model kind `mesh`
(`arken::fmt::mesh::Mesh` of `arken_fmt_mesh_v1`, which this capsule links). No third-party code.

The default scene becomes one indexed triangle mesh: every geometry instance is transformed, turned to
Y up and appended. Geometries follow the order of their first use.

## Option

`convert_up_axis` (boolean, default `true`): rotate `X_UP` and `Z_UP` documents to Y up. With `false` the
coordinates stay in the axes of the document.

## Read

- **XML**: own reader (`src/xml.cpp`): UTF-8, UTF-16 with or without a byte order mark, ISO-8859-1 (also for
  windows-1252 and ASCII declarations); comments, processing instructions, CDATA, the five predefined and
  the numeric references; any namespace prefix. Iterative. A document type declaration is rejected, so
  there are no entities to expand and nothing external is ever opened. `extra` subtrees are skipped.
- **Sources**: `float_array` through its accessor: offset, stride, count, parameters by name (X Y Z, S T or
  U V, R G B A, in any order), otherwise in order; unnamed parameters are skipped; arrays shared between
  sources. Two-component positions get z = 0 (`flat_positions`). Decimal commas of localized exporters are
  read and counted. `INF`, `NaN` and `1.#IND` are legal text: they fail only where a position uses them.
- **Primitives**: `triangles`, `polylist`, `polygons`, `tristrips`, `trifans`, of `mesh` and `convex_mesh`.
  Polygons are fans around their first corner. Strip triangles that repeat a position are dropped and
  counted, as are polygons with fewer than three corners.
- **Inputs**: `VERTEX`, or `POSITION` directly, `NORMAL`, `TEXCOORD`, `COLOR`, each with its own offset, on the
  primitive or on `vertices` (the primitive wins). Set 0 is taken, otherwise the lowest set; others are
  counted. Distinct index tuples become vertices, in order of first appearance.
- **Scene**: the scene that `scene` selects, otherwise the first one. If that places no geometry, the
  geometries of the library are used as they are (`scene_used=false`). `matrix`, `translate`, `rotate`,
  `scale`, `lookat` and `skew` are composed in document order. Multiples of 90 degrees are exact.
  `instance_node` works in any order of definition; cycles are rejected.
- **Controllers**: a skin is its source geometry in bind pose, that is the bind shape matrix under the node
  that instances it; joints are not applied. A morph is its base geometry. Chains of both work.
- **Normals** transform by the inverse transpose and are normalized (unchanged under the identity).
  Mirrored instances get their winding reversed, so that front faces stay counter-clockwise.
- When only some primitives have an attribute, the others get computed normals, 0, 0 texture coordinates or
  opaque white, all counted. Colours outside 0..1 are clamped and counted.
- **Units** are reported (`unit_meter`, `unit_name`), not applied.
- **Assets below the root** (on a library, geometry, scene or node) apply to their element and to whatever
  is instanced inside without an asset of its own: axis and unit are converted to the enclosing system.
- Harmless slips are repaired and counted: a wrong name for the only `vertices` of a mesh or for the array
  inside the same source, and wrong `count` attributes.

Ignored and counted: materials, effects, images, animations, clips, cameras, lights, physics and
kinematics entries, lines, other scenes, geometries that are not instanced, references to other files,
spline and boundary representation geometries beside a readable one.

## Limits

64 MiB of source; 2 million XML elements, four times as many attributes and 64 per element; XML depth 256;
16 million numbers read from arrays plus components taken from them; `maximumModelBytes / 72` vertices;
4 million triangles; 1 million scene elements visited (instanced ones every time), 1024 nested nodes;
256 inputs per primitive, 32 per `vertices`. Element and attribute lookups share a budget of 100
million steps, so that many elements referring to one crowded or long-named element cannot multiply the work. `registry::Limits` lowers them. Everything is checked while
reading, before the matching storage grows. Worst documents tried (24 to 66 MB: millions of elements,
polygons, instances or primitives): at most 2.5 s and 340 MB.

## Rejections

`source_limit`, `limit_exceeded`, `truncated`, `wrong_magic` (not XML, other root), `invalid_syntax`,
`broken_reference`, `cyclic_reference`, `index_range`, `size_mismatch`, `non_finite_coordinate`,
`no_triangles`, `invalid_options`, and `unsupported_variant`: polygons with holes (`ph`), only splines,
`brep` or `convex_hull_of`, only geometry in other files, versions other than 1.4 and 1.5, document type
declarations, other encodings, `.zae` archives.

## Proof

`tests/dae_tests.cpp` (27 thousand checks): exact values for everything above, every rejection, limits at
and one below the boundary, every prefix of both samples, 24000 seeded mutations, determinism, the registry
route of each sample to every mesh format. Also run once by hand under AddressSanitizer and UBSan with
libstdc++ assertions, together with 20520 runs over mutated corpus files: no findings.

`tests/oracle.py` (manual; needs `pip install pycollada plyfile scipy`, optionally `apt-get install
assimp-utils`; build the target `arken-fmt-dae-convert` first) compares positions, normals and texture
coordinates of every triangle corner with pycollada. For pycollada the libraries that this capsule ignores
are removed first, because it refuses many files over their contents. Vertex colours are not compared
there; only the unit tests cover them. Corpus: the `.dae` files of assimp/assimp `test/models/Collada`
(25) and of KhronosGroup/COLLADA-CTS (351: geometries for 1.4 and 1.5; scenes, nodes, controllers, assets
for 1.4):

| files | read | equal to pycollada | differ | pycollada cannot read | rejected |
| --- | --- | --- | --- | --- | --- |
| 376 | 349 | 301 | 45 | 3 | 27 |

- Rejected: 21 have no triangles, 6 have only `brep`.
- The 45 differences are features that pycollada does not implement or fails on:
  - assets below the root (14). The nine unit and axis files checked by hand have exactly the vertices of the
    reference scenes that the test suite names for them;
  - `lookat` (7): assimp agrees on 4; on one with an up vector that is not perpendicular we make it so; two
    have no usable direction and keep only their position;
  - `skew` (4, and 1 stack with a skew): the direction and size were taken from the reference image of
    `node_skew_cube`, no program confirmed them;
  - accessor offsets and shared arrays (4): assimp agrees on the 1.4 files and fails on the 1.5 ones;
  - two-dimensional positions (6), morph chains (3), wrong `vertices` names (4): not confirmed by another program;
  - decimal commas (2): assimp agrees.
- The 3 files that pycollada cannot read instance nodes from inside a library node. assimp gives other
  results; `2insts` equals its reference scene and `1inst2inLN` was checked by hand.

What the corpus changed: decimal commas, wrong `vertices` and array names, lookat without direction, the
meaning of nested assets, the direction of `skew`.

## Known gaps, most useful first

1. Materials, colours of materials and textures are dropped.
2. Concave polygons are fan-triangulated, so their triangles can overlap; polygons with holes are rejected.
3. Skinned models are in bind pose; animations and morph weights are not applied.
4. `.zae` archives are not opened.
5. Units are reported but not applied, and the mesh formats we write cannot carry them.
6. Nodes and geometries are merged; their names are lost.
7. Splines, `brep` and convex hulls are not tessellated; geometry in other files is not followed.
8. Only the first texture coordinate set is kept; `bind_vertex_input` is ignored.
