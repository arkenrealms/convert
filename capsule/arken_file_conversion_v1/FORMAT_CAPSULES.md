# Format capsules

The standalone converter grows by **one capsule per file format**:
`capsule/arken_fmt_<id>_v1/`. A format capsule owns its codec, its tests, its notes and
its registration with the public [format contract](../arken_format_contract_v1/registry.hpp).
Declare `arken_format_contract_v1` and every other direct dependency in the capsule manifest.
Use public headers and give the root composition an explicit manifest entry for each enabled format.

`capsule/arken_fmt_au_v1` is the reference example. Copy its shape.

## Layout

```
capsule/arken_fmt_<id>_v1/
  capsule.manifest.json     key "arken_fmt_<id>_v1", dependencies, external_dependencies (recipes)
  CMakeLists.txt            include ArkenFormatCapsule.cmake; arken_format_capsule(ID <id> SOURCES ... [LINK ...] TESTS ...)
  <id>.hpp                  public API (include as "arken_fmt_<id>_v1/<id>.hpp")
  src/*.cpp                 implementation
  src/register.cpp          void arken_fmt_<id>_register(arken::file_conversion::v1::registry::Registry&)
  tests/<name>_tests.cpp    every check runs with no arguments; exit 0 on success; supports --version
  tests/CMakeLists.txt      standalone qualification project (arken_format_capsule_standalone())
  tests/lib.manifest.json   names the capsule in private_dependencies
  NOTES.md                  profile, limits, rejections, options, licences, oracle and corpus results
```

`<id>` matches `^[a-z][a-z0-9_]*$` and is also the registry format id unless the capsule
registers several closely related formats (then the capsule id names the group).

Third-party code is pinned through a recipe under
`sdk/arken_sdk_dev/external_packages/recipes/` (see `flac-1.5.0-v1.json` for the cmake-source
adapter, `opus-1.5.2-v1.json` and `lame-3.100-v1.json` for selected-sources, `minimp3-ea99364-v1.json`
for a vendored tracked-source under `sdk/arken_sdk_dev/third_party/`). Exact archive digest,
declared licence files, no assembly/SIMD/threads, no build step that needs Perl, Python, nasm or
meson, `-ffp-contract=off`. Source changes are exact-file replacements under `patches/generated/`.
Licences: MIT, BSD, ISC, zlib, Apache-2.0, public domain/CC0/Unlicense. LGPL only when no
permissive implementation exists, and say so at the top of NOTES.md. Never GPL.

## Codec rules

- Memory-only: complete bytes in, complete result out. No files, stdio, environment, clock,
  randomness, threads, global mutable state or network.
- Bounded: every allocation and loop driven by source data is checked against an explicit
  limit **before** the work. Bound nesting depth, counts, sizes and total expanded bytes.
  Decompression bombs, cycles and absurd declared sizes are typed rejections.
- Typed failures, never a partial or empty success. A truncated or corrupt source never
  yields a model.
- Deterministic: the same input and options give the same bytes.
- Explicit profile: say exactly which variants are read and written. Anything outside it is
  rejected with a failure that names the reason. Never silently drop content: count it in the
  report.
- Compiles with `-Wall -Wextra -Wpedantic -Werror` on GCC 13 and Clang; C++20.

## Registration

`register.cpp` adds to the registry:

- a `FormatInfo` (id, display name, family, extensions, media type, `sniff`);
- a `Decoder` and/or `Encoder` bound to a **model kind**, or a `Transcoder` for a direct
  format-to-format conversion that has no meaningful model;
- a `Filter` for a same-model processing step that options select (resampling, resizing);
- every option as an `OptionSpec` (unknown options are rejected by the registry);
- `notes` stating the profile, `lossy` where the output cannot reproduce the model;
- `Report` entries for what was selected, dropped, rounded or approximated;
- at least one `Sample`: a tiny valid source file used by the generic proof.

Model kinds and their C++ types:

| kind | type | header |
| --- | --- | --- |
| `image` | `arken::image::v1::Image` (straight-alpha RGBA8, top-left origin) | `arken_image_codecs_v1/api.hpp` |
| `audio` | `arken::audio::v1::Audio` (interleaved int32 PCM, declared bit depth) | `arken_audio_codecs_v1/api.hpp` |
| `document` | `arken::document::v1::Document` (blocks, runs, tables) | `arken_document_extraction_v1/api.hpp` |
| `table` | the `Table` of | `arken_document_extraction_v1/tabular.hpp` |
| `data` | `models::Value` (ordered JSON-superset tree) | `arken_format_contract_v1/models/data.hpp` |
| `archive` | `models::Archive` | `arken_format_contract_v1/models/archive.hpp` |
| `font` | `models::FontCollection` | `arken_format_contract_v1/models/font.hpp` |
| `subtitle` | `models::SubtitleTrack` | `arken_format_contract_v1/models/subtitle.hpp` |

A format id is registered with `addFormat` exactly once. A capsule that adds a capability to a
format another owner already registers (a second decoder for a variant, or an encoder for a
read-only format) registers only the `Decoder`/`Encoder`. When a format has several decoders or
encoders the registry tries the routes in registration order and returns the first success, so a
decoder must fail fast with a typed failure on variants it does not handle.

Declare each owner whose public headers you include. Link runtime functions through the
owner's CMake target. Use `MakeModel` and `ModelAs` to retain and check the concrete payload
type even when two providers use the same model name.
The registry maps its `Limits` to the codec's own limits (see `Bounded` in the AU example).

## Tests

Each capsule proves, in its own test executable:

- round trips and exact expected values for every admitted variant;
- an **independent oracle** where one exists on the host (FFmpeg, Python standard library or
  Pillow, `unzip`/`zip`/`7z`/`xz`/`bzip2`/`zstd`, `pdftotext`, ...) and **real files** produced by
  other software (public corpora can be fetched with a shallow `git clone`; never commit them);
- every rejection in the profile, truncation at every prefix (or a dense sweep), a seeded
  mutation sweep (typed failure or valid output, never a crash), limits at their boundary,
  determinism, and the registry route for each sample;
- `--version`.

## Build

```sh
cmake -S capsule/arken_fmt_<id>_v1/tests -B build-fmt -DCMAKE_BUILD_TYPE=Release
cmake --build build-fmt --parallel 2
ctest --test-dir build-fmt --output-on-failure
```

The root project registers the formats selected in `lib.manifest.json`. FDK AAC requires
an explicit build option. Review the dependencies and notices before enabling a new format.
An exclusive transcoder owns its entire input and output pair. Its failure terminates
the request so that a lower-fidelity route cannot silently replace the requested operation.

The assembled registry is validated by the server at start and by `ConvertFormats.Registry`:
duplicate format ids, steps or samples naming an unregistered format, a missing or malformed
extension (lowercase, no leading dot), an empty media type and a step without a function are
errors that name the capsule. `ConvertFormats.Stdio` tries up to three samples per input
format and compares successful in-process results with actual server output. A listed pair
may require a specific input profile or additional options. Treat route discovery and
successful conversions as separate measurements.

`capsule/arken_file_conversion_v1/formats.hpp` holds the per-family limits and the built-in formats.
Report entries become JSON strings, a repeated name an array; `true`/`false` and whole numbers become
JSON scalars only under a count or flag name of the built-in formats or a name ending in `_dropped` or
`_count`, so name counters that way. `convert_file` adds `input_format_source`, `name_format` and
`output_extension_format` itself.
`{"lossy_output", "true"}` marks a result lossy when only some options make it so.

After adding a format, regenerate the catalogue that `ConvertFormats.Catalogue` checks:
`build/bin/arken-convert-commands --formats-markdown > docs/FORMATS.md`.
