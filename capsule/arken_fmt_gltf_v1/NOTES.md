# arken_fmt_gltf_v1

glTF 2.0 over the model kind `mesh` of `arken_fmt_mesh_v1` (its `Mesh`, `Limits` and `Validate`). Formats
`glb` (`model/gltf-binary`) and `gltf` (`model/gltf+json`); family `model`. No third-party code; the JSON
reader is our own. No options.

The product's monorepo has its own 3D model owner, which is not exported here; like the mesh capsule,
this one may be replaced by it.

## Read

- **Containers**: GLB version 2 (unknown chunks and bytes after the declared length are counted; zero
  padding after the JSON is accepted), and `.gltf` JSON, with or without a byte order mark, whose buffers
  are base64 data URIs. A GLB may use data URIs too.
- **Scene**: `scene`, otherwise scene 0, otherwise all root nodes, otherwise every mesh once. Node
  matrices, or translation, rotation and scale, are composed in double precision. A node that is reached twice
  is an error, so cycles are too. A mirrored node (negative determinant) has its triangles turned round.
  `EXT_mesh_gpu_instancing` is expanded; instance attributes other than its transform are counted as ignored.
- **Primitives**: `TRIANGLES`, `TRIANGLE_STRIP` and `TRIANGLE_FAN`, with or without indices. Points and lines
  are skipped and counted, except that a scene with points and no triangles becomes a point cloud.
  Everything is merged into one mesh. Primitives of a mesh that share accessors keep sharing vertices;
  vertices that no triangle uses are dropped and counted.
- **Accessors**: component types 5120 to 5123, 5125 and 5126, normalized or not, for every attribute
  (`KHR_mesh_quantization` included); `byteStride`; sparse, with and without a base buffer view; accessors
  without a buffer view are zeros. Every range is checked before use.
- **Attributes**: `POSITION`, `NORMAL`, `TEXCOORD_0`, `COLOR_0`. Normals go through the inverse transpose and are
  brought to unit length unless the node only moves the mesh. `v` becomes `1 - v`, because the model's
  origin is the lower left. Colours become bytes without a colour-space conversion (glTF defines them as linear).
  When only some primitives have an attribute the others get computed smooth normals, 0,0 and white,
  counted. Non-finite normals and coordinates become 0 and out-of-range colours are clamped, counted.
- **Ignored and counted**: materials, textures, images, skins (a skinned mesh is read in its bind shape),
  morph targets, animations, cameras, other scenes, other attributes, unknown optional extensions. Hidden
  nodes (`KHR_node_visibility`) are included and counted. The name is that of the only mesh, else the scene's.
- `extensionsRequired` may name shading, texture, light, animation, visibility and metadata extensions; any
  other is a failure.

## Write

One scene, node, mesh, primitive and buffer: `POSITION` with `min` and `max`, then `NORMAL`, `TEXCOORD_0` (floats)
and `COLOR_0` (normalized bytes, RGBA) as far as the mesh has them, then indices, 16-bit up to 65535
vertices and 32-bit beyond. Parts are 4-byte aligned. A mesh without triangles is written as `POINTS`. No
material. glTF demands unit normals: longer or shorter ones are rescaled (tolerance 0.001) and missing ones
(0, 0, 0) computed from the triangles, or set to 0, 0, 1 when there is none; all three are counted.
`gltf` is the same with the buffer as a base64 data URI.

Positions, indices, colours and unit normals survive a round trip bit for bit; `v` within the rounding
of `1 - v`.

## Limits

Vertices and triangles as in the mesh capsule (7.4 million each by default, counted after instancing),
2 million JSON values, JSON depth 128, node depth 1024, 4 million primitive visits (primitives times
the nodes and instances that draw them), and sparse values in total four times the vertex limit. All are
checked before the work they bound. Worst cases measured through the registry: 2.6 s and 540 MiB.

## Rejections

`source_limit`, `limit_exceeded`, `output_limit`, `truncated`, `wrong_magic`, `invalid_container`, `invalid_json`
(also a repeated key), `invalid_document`, `invalid_data_uri`, `invalid_accessor`, `invalid_hierarchy`, `index_range`,
`missing_buffer`, `non_finite_coordinate`, `empty_mesh` (also a scene with only lines), `invalid_mesh` (writer
input), and:

- `external_resource`: a buffer or an image in another file, even an image that the mesh would not need;
- `unsupported_extension`: `KHR_draco_mesh_compression`, `EXT_meshopt_compression` and `KHR_meshopt_compression`,
  named in the message, when required or when there is no uncompressed fallback; and unknown required ones;
- `unsupported_variant`: glTF 1.0, `minVersion` above 2.0, undefined component types (64-bit), projective node
  matrices, data URIs without base64.

## Proof

`tests/gltf_tests.cpp` (50 thousand checks): exact values for every variant above, bit-exact round trips of
all attribute combinations and both index widths, every rejection, limits at and one below the boundary,
expansion bombs, every prefix and 12000 seeded mutations of every sample, determinism, and every registry route
to and from the mesh formats. Run by hand under AddressSanitizer and UBSan with libstdc++ assertions, together
with 25080 mutations of corpus files: no findings.

`tests/oracle.py` (manual; `pip install trimesh pygltflib plyfile scipy`; build the target `arken-fmt-gltf-convert`
first) reads each file with pygltflib and a numpy implementation of the specification, and with trimesh.
It compares positions, normals, texture coordinates and colours corner by corner with the former, and triangles
and their orientation with the latter. Corpus: 57 model directories of KhronosGroup/glTF-Sample-Assets, 14 groups of
KhronosGroup/glTF-Asset-Generator, and mikedh/trimesh `models`:

| | files | read | equal to the reference | equal to trimesh | rejected |
| --- | --- | --- | --- | --- | --- |
| GLB | 51 | 50 | 50 | 49 | 1 |
| glTF, self-contained | 36 | 34 | 34 | 32 | 2 |
| glTF with side files, embedded by the script | 146 | 123 | 123 | 116 | 23 |

- The 10 differences from trimesh are features it ignores: triangle fans, sparse accessors, instancing.
- The 146 files with side files are all rejected as they are.
- The 26 rejected: 15 without triangles or points (14 are lines or primitives without positions by design), 7 compressed,
  2 whose side files are missing from the repository, and 2 that demand a future version or an unknown extension
  by design.
- Everything read was written as GLB and glTF: 414 files, all read back equal by both (8 with repaired normals).

Compared with neither: the Khronos validator, and `EXT_mesh_gpu_instancing` beyond the reference (one file).

## Known gaps, most useful first

1. Draco and meshopt compressed geometry is rejected.
2. A model with external textures is rejected although its geometry may be complete.
3. Material base colours are not turned into vertex colours, and written files have no material.
4. Skins and morph targets are not applied: characters appear in their bind shape.
5. Only `TEXCOORD_0` is read, and `KHR_texture_transform` is not applied to it.
6. Nodes are merged; names, hierarchy, metadata and `extras` are lost (only a copyright notice is reported).
7. Primitives without normals beside others with them get smooth normals; glTF asks for flat ones.
