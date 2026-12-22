# arken_fmt_threemf_v1

Formats `threemf` (`.3mf`, `model/3mf`) and `amf` (`.amf`, `application/x-amf`); family `model`; model kind
`mesh` of `arken_fmt_mesh_v1` (`mesh.hpp`), whose library is linked. Own ZIP and XML code; inflate and deflate
are private instantiations of the pinned stb headers (`stb-image-2.30-v1`, MIT or public domain).

Both readers place every instance, convert to millimetres and merge everything into one mesh. A mirrored
instance (negative determinant) has its triangles turned around, so front faces stay in front. Coordinates are
computed in double precision and rounded to `float` once, at the end. No decoder or encoder has options.

## Read: 3MF

- **Package**: ZIP with stored and deflated members, ZIP64 fields, data descriptors, comments, bytes after the
  archive; checksums are verified. Part names are compared without case, with and without percent-encoding.
  The model is the part that `_rels/.rels` names, or `3D/3dmodel.model` when there is no `.rels`.
- **Core**: `object` with `mesh` or `components`, `build` items, transforms on both, all six units. Objects that
  the build does not reach are left out and counted (`objects_not_built`), as the specification says; a package
  without build items is a library, and every object is placed as stored (`empty_build`); a cycle is rejected. Support objects are
  included and counted. The mesh name is that of the only build item's object, otherwise the `Title` metadata.
- **Production extension**: `p:path` on components and items, for parts in the same package, at any depth. The
  root part's unit governs; a part that states another one is counted (`part_unit_conflicts`).
- **Ignored and counted**: metadata, base materials, colours, textures, property groups, triangles with
  properties, slice stacks, beam lattices and beams, triangle sets, boolean/displacement/level-set shapes that are not
  required, vendor elements, and package parts that are not read. `lossy_output` is set when geometry or a
  triangle's appearance was ignored.
- `requiredextensions` may name production, material, slice, beam lattice, triangle sets and secure content.
  Any other required extension is rejected, because the plain mesh may then mean something else.

## Read: AMF

- Plain XML, or a ZIP archive with exactly one `.amf` file (or exactly one file of any name).
- Units millimeter (default), inch, feet, meter, micrometer, and centimeter; names in any case.
- `object`, one or more `mesh`, `vertices`, `volume`, `triangle`. All volumes are merged (`volumes_merged`), including
  support volumes and the modifier volumes of Slic3r and PrusaSlicer (`non_part_volumes_included`).
- `constellation` and `instance`, nested in any order: rotation about x, then y, then z, then displacement; also
  the `scale*` and `mirror*` fields that Slic3r and PrusaSlicer add. An object outside every constellation is
  kept where it is stored and counted.
- Ignored and counted: curvature (`normal`, `edge`), materials, volumes that name a material (`volumes_with_material`),
  colours, textures, texture maps, metadata. `lossy_output` is set for all but metadata and unused materials and textures.

## XML

UTF-8 only (another declared encoding is accepted while the content is ASCII). Namespaces are resolved, so
prefixes are free. A document type definition is rejected and only the five predefined entities and character
references are known. Nesting is at most 128, with 64 attributes per element and 64 namespace bindings. An element with an undeclared
prefix counts as an unknown extension, because two sample files of the 3MF Consortium have that mistake.

## Write

- **3MF**: `[Content_Types].xml`, `_rels/.rels`, `3D/3dmodel.model` with one object and one build item, unit
  millimeter, fixed 1980-01-01 timestamps, deflate where it is smaller.
- **AMF**: plain XML, version 1.1, one object with one volume.
- Numbers are the shortest that read back as the same `float`. Normals, texture coordinates and colours are
  dropped and reported with `lossy_output`. Triangles that use a vertex twice are invalid in 3MF and dropped and
  counted in both formats. A mesh without a usable triangle is rejected (`no_triangles`). Source meshes from formats without a unit
  are taken as millimetres. A name that XML cannot hold (not UTF-8, or with U+FFFE or U+FFFF) is dropped and reported.

## Limits

Vertices and triangles: `mesh::BoundedBy`, applied to what the file stores and again to what the placements
produce, before that is allocated. `maximumModelBytes` also bounds the sum of all inflated parts, and
the XML while writing (at most 512 MiB). Objects, components, constellations, instances and build items together, and
separately the placements visited: `min(maximumItems, 1000000)`. Component depth 64. 65535 package parts. Declared
sizes beyond deflate's 1032:1 are rejected before allocation. Hostile packages that inflate to 500 MB of tiny
elements took up to 9 s and 490 MB on the shared build host; a million-triangle mesh takes 4 s to write and 1 s to read.

## Rejections

`source_limit`, `limit_exceeded`, `output_limit`, `wrong_magic`, `truncated`, `invalid_package` (ZIP directory, ambiguous
part names or models), `corrupt_package` (inflate or checksum), `encrypted` (ZIP or secure content), `missing_part`,
`unsupported_variant` (other compression methods, split archives, external models, required extensions, DTD, not
UTF-8, only beams or other shapes), `invalid_syntax`, `index_range`, `non_finite_coordinate`, `missing_object`,
`duplicate_object`, `component_cycle`, `no_triangles`; for writers also `empty_mesh` and `invalid_mesh`.

## Proof

`tests/threemf_tests.cpp` (67 thousand checks): exact values for every feature above, bit-exact round trips, each ZIP field
broken in turn, limits at and one below the boundary, every prefix of every sample, 6000 seeded mutations of each
sample, 6000 more of the parts inside each package with correct checksums, and every registry route.
Also run once by hand under AddressSanitizer and UBSan with libstdc++ assertions, together with
14980 reads of mutated corpus files (packages up to 120 kB). This found one oversized shift in the ZIP writer, now fixed.

`tests/oracle.py` (manual; build the target `arken-fmt-threemf-convert` first) compares float32 triangles with
trimesh and with a small lxml reader. trimesh has no AMF support, so for AMF the lxml reader is the only oracle; it
was written with this capsule. Corpus: all `.3mf` and `.amf` files of 3MFConsortium/3mf-samples (without
`kinect_scan.3mf`), 3MFConsortium/lib3mf, assimp, trimesh, PrusaSlicer, Slic3r and BambuStudio.

| | files | read | equal to lxml | equal to trimesh | rejected |
| --- | --- | --- | --- | --- | --- |
| 3MF | 203 | 171 | 166 of 166 comparable | 158 of 167 comparable (7 within rounding) | 32 |
| AMF | 17 | 15 | 15 | not applicable | 2 |

- The nine differences from trimesh: it ignores `p:path` on build items (six files), and it returns
  slightly different matrices for transforms that are nearly rotations (three files). The lxml reader agrees with us on all nine.
- Not comparable: files that lxml or trimesh cannot open, or without build items.
- The 34 rejected files: 11 `unsupported_variant` (beam-only models, volumetric and unknown required extensions, a DTD),
  7 encrypted, and 16 broken ones (duplicate attributes, missing objects, bad checksum, several models and so on).
  Seven of them are `MUSTFAIL` files. The other `MUSTFAIL` files break rules about materials, metadata or thumbnails, and are read.
- 185 meshes written as 3MF were read back exactly by trimesh and lxml, and as AMF by lxml; 185 two-instance scenes
  exported by trimesh were read exactly by us.

What the corpus changed: undeclared prefixes, and packages that require secure content without encrypting anything.

## Known gaps, most useful first

1. Colours, materials and textures are not turned into vertex colours or texture coordinates.
2. Objects and instances are merged into one mesh; their names are lost when there are several.
3. Slicer project files: modifier and negative volumes, which PrusaSlicer and Bambu Studio describe in private
   configuration files, are merged like printed parts.
4. Beam lattices are not turned into triangles; models made only of beams are rejected.
5. AMF curvature is ignored: curved triangles stay flat.
6. Boolean, displacement, volumetric and encrypted 3MF models are not read.
7. AMF is written uncompressed, so large meshes reach the output limit sooner than as 3MF.
