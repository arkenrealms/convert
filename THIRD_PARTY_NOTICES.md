# Third-party notices

This file lists the third-party software compiled into the standalone MCP server binary
`arken-convert-commands` built by the root `CMakeLists.txt` of this repository, with the
exact pinned identity of each component, every modification applied to it, and the licence
texts copied verbatim from the pinned sources. The LGPL distribution obligations that follow
from statically linking libheif, libde265 and LAME are worked through in
[`LGPL_COMPLIANCE.md`](LGPL_COMPLIANCE.md).

How the set was determined: the root `CMakeLists.txt` builds the server from the root
`lib.manifest.json` and from every `capsule/arken_fmt_*_v1` directory it discovers. Each capsule's
`capsule.manifest.json` names the external package recipes it links, and the root manifest adds the
combined libheif recipe (`ARKEN_IMAGE_CODECS_V1_HEIF` ON links `arken::external_heif_v1` into
`arken_image_codecs_v1`). So the binary contains every recipe named below; none of the format
capsules is optional in a root build. [`docs/CAPSULES.md`](docs/CAPSULES.md) lists the recipes per capsule.

Digests: every licence file, patch file and vendored file digest below was recomputed with
SHA-256 against the files themselves (the pinned sources in the SDK package cache and the
files tracked in this repository). Source archives are not kept in the cache after
extraction, so an archive digest is the recipe's pin; for each archive the cache receipt
records the same archive digest and a source-tree digest, and that tree digest was
recomputed over the extracted tree and matches. For the libraries that format capsules
added, the archive and tree digests are the recipe's pins, which the SDK checks at configure time;
the licence and replacement file digests were recomputed here.

## Licence audit

For whoever decides about distribution. It lists every component that is **not** plainly MIT,
BSD-2-Clause, BSD-3-Clause, ISC, Zlib or Apache-2.0, plus those with an additional condition.
It was compiled from the licence files and source headers of the pinned sources, checked
against the `license` field of each recipe. It is not legal advice.

**No component is licensed under the GPL or AGPL, so no capsule has to be removed for that reason.**
One file needs an owner's attention all the same: `libmp3lame/fft.c` in LAME 3.100, compiled for MP3
encoding, carries the usual LGPL terms of LAME together with this remark by one of its authors: "it is kind
of a derivative of a routine I once authored and released under the GPL, so it may fall under the free
software foundation's restrictions". The LAME project distributes the file under the LGPL. If that
is not acceptable, LAME has to leave `arken_audio_codecs_v1` (`LGPL_COMPLIANCE.md` section 5.2).

How this was checked: the compiler's dependency files of a complete server build list every
source and header that went into the binary. Each third-party file among them was searched for GPL,
LGPL, AGPL, MPL, CDDL, unRAR and advertising terms. The matches that concern licensing are libheif, libde265 and LAME (LGPL),
and the either/or notice in Zstandard's files.

Several pinned archives *contain* GPL or LGPL files that are not compiled: LZ4 (`programs/`,
`tests/`), XZ Utils (scripts, build system, `lib/`, `extra/`), 7-Zip (everything outside the
selected `C/` files) and FLAC (programs). They matter only if a recipe's source list is
extended or if the archives themselves are redistributed, for example as LGPL source material.

| Component | Licence | Where | Obligation |
| --- | --- | --- | --- |
| **Fraunhofer FDK AAC 2.0.3** | FDK-AAC, **not OSI-approved, no patent licence** | in the binary (`arken_fmt_aac_v1`) | Use only for purposes covered by AAC patent licences, which the distributor must obtain. Ship the full licence text; offer the complete source free of charge; charge no copyright licence fee for it; rename a modified version. Removing `capsule/arken_fmt_aac_v1` removes it. |
| libheif 1.23.7 | LGPL-3.0-or-later | in the binary, static | Relinkable materials, source of the exact modified version, LGPL-3.0 and GPL-3.0 texts and a prominent notice with every copy; see `LGPL_COMPLIANCE.md`. HEVC and AV1 patents are a separate question. |
| libde265 1.1.3 | LGPL-3.0-or-later | in the binary, static (through libheif) | As libheif. |
| LAME 3.100 | LGPL-2.0-or-later; `gain_analysis.*` LGPL-2.1-or-later | in the binary, static (`arken_audio_codecs_v1`) | Relinkable materials, source, licence text and a prominent notice with every copy; no build switch removes it. |
| libaom 3.15.3 | BSD-2-Clause and AOM Patent License 1.0 | in the binary (through libheif) | Reproduce both texts. The patent licence ends for anyone who starts patent litigation over AV1 implementations. |
| OpenJPEG 2.5.4 | BSD-2-Clause with an explicit "no patent rights" statement | in the binary | Reproduce the notice. |
| DejaVu fonts 2.37 | Bitstream Vera and Arev font terms | three faces in the binary, subsets in written PDF files | Reproduce both notices; do not sell a font by itself; rename modified fonts. |
| FreeType-derived code in plutovg 1.3.3 | FTL (FreeType Project License), beside MIT | in the binary (`arken_fmt_svg_v1`) | State in the product documentation that the software is based in part on the work of the FreeType Team; keep `FTL.TXT`; do not use the authors' names for promotion. |
| libwebp 1.6.0 | BSD-3-Clause and a separate patent grant (`PATENTS`) | in the binary | Reproduce the notice. The patent grant ends for anyone who starts patent litigation over it. |
| Opus 1.5.2 | BSD-3-Clause; `COPYING` points to separate patent licences | in the binary | Reproduce the notice; read the patent references in `COPYING`. |
| bzip2 1.0.8 | bzip2-1.0.6 (BSD-style) | in the binary | Keep the notice with source; do not claim to have written it; mark changed versions; do not use the author's name for promotion. |
| liblzma (XZ Utils 5.8.3) | 0BSD | in the binary | None. The archive also holds GPL and LGPL files; none is compiled. |
| LZMA SDK 26.00 (7-Zip `C/`) | public domain, per file | in the binary | None for the compiled files. The rest of the archive is LGPL, partly with the unRAR restriction: do not add files from it without checking each one. |
| SQLite 3.50.3 | public domain (SPDX `blessing`) | in the binary | None. |
| minimp3; SipHash inside ReadStat | CC0-1.0 | in the binary | None. CC0 expressly grants no patent or trademark rights. |
| Zstandard 1.5.7 | BSD-3-Clause **or** GPL-2.0 | in the binary | Used under BSD-3-Clause; keep that choice stated. |
| stb | MIT or Unlicense | in the binary | Used under MIT; reproduce the notice. |
| opencore-amr 0.1.6 | Apache-2.0 with a `NOTICE` file and third-party statements | in the binary | Ship the `NOTICE` text (Apache-2.0 section 4(d)) and mark changed files. The notice itself warns that the codecs may be covered by patents. |
| Unicode data in generated tables | Unicode License | in the binary, as derived tables | Reproduce the Unicode copyright and permission notice (under "Embedded data and test fixtures"; check the copy against the original). |
| X11 `rgb.txt` colour names | MIT-style X11 terms | in the binary, as a table | Reproduce the notice; no use of the holder's name in advertising without permission. |
| BLAKE2 and PPMd files in libarchive 3.8.8 | CC0-1.0 (or OpenSSL, Apache-2.0); public domain | in the binary (`arken_fmt_libarchive_v1`) | None. Do not enable parts of libarchive that are not compiled without checking their terms. |
| Adobe Core 14 AFM widths | Adobe AFM notice | in the binary, as a table | Keep the Adobe copyright notices and permission paragraph; mark the data as modified. |

No component with a CDDL, MPL or AGPL licence, and no licence with an advertising clause
(four-clause BSD), was found. "No use of the name in advertising" terms (X11, Unicode, BSD-3-Clause
clause 3) are a different, weaker condition.

External tools named in capsule notes as test oracles (for example pyhwp, KindleUnpack, GIMP,
FFmpeg, catdoc, antiword) are run by hand on a development host. They are neither linked nor copied, so their
licences do not apply to the binary.

## Summary

| Component | Version | Licence (SPDX) | Used by | Linked into server binary |
| --- | --- | --- | --- | --- |
| stb_image / stb_image_write | stb_image 2.30, stb_image_write 1.16 (commit `013ac3be`) | MIT OR Unlicense (recipe: MIT) | image codecs, document extraction and the format capsules named in its entry | yes |
| skcms | commit `f0bbebbe` | BSD-3-Clause | image codecs, psd | yes |
| libwebp | 1.6.0 | BSD-3-Clause (+ patent grant) | image codecs | yes |
| libFLAC | 1.5.0 | BSD-3-Clause | audio codecs | yes |
| libogg | 1.3.6 | BSD-3-Clause | audio codecs | yes |
| libvorbis / libvorbisenc | 1.3.7 | BSD-3-Clause | audio codecs | yes |
| Opus (libopus) | 1.5.2 | BSD-3-Clause | audio codecs | yes |
| minimp3 | commit `ea99364f` | CC0-1.0 | audio codecs, mpa, avcontainers | yes |
| LAME (libmp3lame) | 3.100 | LGPL-2.0-or-later | audio codecs | yes (static) |
| zlib | 1.3.1 | Zlib | gzip, zip | yes |
| bzip2 (libbzip2) | 1.0.8 | bzip2-1.0.6 | bzip2 | yes |
| LZ4 (library) | 1.10.0 | BSD-2-Clause | lz4 | yes |
| Zstandard (libzstd) | 1.5.7 | BSD-3-Clause | zstd | yes |
| liblzma (XZ Utils) | 5.8.3 | 0BSD | xz | yes |
| LZMA SDK (7-Zip C sources) | 26.00 | public domain (LicenseRef) | sevenzip | yes |
| Brotli | 1.1.0 | MIT | brotli | yes |
| libyaml | 0.2.5 | MIT | yaml | yes |
| SQLite | 3.50.3 | public domain (blessing) | sqlite | yes |
| ReadStat (reader half) | 1.1.9 | MIT | stats | yes |
| opencore-amr | 0.1.6 | Apache-2.0 | amr | yes |
| Apple Lossless codec (ALAC) | commit `c38887c5` | Apache-2.0 | alac | yes |
| WavPack (libwavpack) | 5.9.0 | BSD-3-Clause | wavpack | yes |
| tinyexr | 1.0.13 | BSD-3-Clause | exr | yes |
| Fraunhofer FDK AAC | 2.0.3 | FDK-AAC (not OSI-approved) | aac | yes |
| OpenJPEG | 2.5.4 | BSD-2-Clause | jp2 | yes |
| libarchive (reader) | 3.8.8 | BSD-2-Clause, with CC0 and public-domain files | libarchive | yes |
| DejaVu fonts | 2.37 | Bitstream-Vera, with Arev terms | pdfw | yes |
| lunasvg | 3.5.0 | MIT | svg | yes |
| plutovg | 1.3.3 | MIT AND FTL | svg | yes |
| WOFF2 | 1.0.2 | MIT | woff2 | yes |
| Generated data tables | see section | Unicode, X11, PSF-2.0 sources | several capsules | yes |
| nlohmann/json | 3.12.0 (commit `f8eee1bb`) | MIT | MCP protocol, schema runtime | yes |
| libheif | 1.23.7 | LGPL-3.0-or-later | image codecs (HEIC/AVIF, `convert_file`) | yes (static) |
| libde265 | 1.1.3 | LGPL-3.0-or-later | via libheif (HEVC) | yes (static) |
| libaom | 3.15.3 | BSD-2-Clause AND LicenseRef-AOM-Patent-License-1.0 | via libheif (AV1) | yes (static) |
| libheif HEVC-only / AV1-only instances (recipes `libheif-1.23.7-hevc-v1`, `libheif-1.23.7-av1-v1`), libde265 recipe v1 | same versions | as above | `tests/heif_dependencies`, `tests/avif_dependencies` | no (test-only) |
| Apple `patch` 2.0-12u11 (recipe `apple-patch-2.0-12u11-macos-v1`) | system tool | NOASSERTION (system) | build tool profile, macOS | no (not compiled or linked) |

Components marked "yes (static)" are statically linked archives built from the pinned
sources. HEIC and AVIF are admitted by `convert_file` in the standalone server only; no
typed tool accepts them.

## stb_image and stb_image_write

- Upstream: https://github.com/nothings/stb
- Version: `stb_image.h` v2.30 and `stb_image_write.h` v1.16, at commit
  `013ac3beddff3dbffafd5177e7972067cd2b5083`.
- Pinned archive: `https://codeload.github.com/nothings/stb/tar.gz/013ac3beddff3dbffafd5177e7972067cd2b5083`,
  sha256 `b01aa93e1a968aed55f43e072c98ee401d2f20e897aabdb1a166c7166886ed11`
  (recipe `stb-image-2.30-v1`, header-only adapter).
- Licence: the `LICENSE` file offers a choice of MIT or public domain (Unlicense), i.e.
  `MIT OR Unlicense`; the recipe records `MIT`, the alternative this project relies on.
- Used by: `arken_image_codecs_v1` (PNG, JPEG, BMP, GIF decoding; PNG, JPEG, BMP and TGA
  encoding; zlib inflation for TIFF Deflate and JPEG for TIFF and BLP) and
  `arken_document_extraction_v1` (memory-only raw-deflate inflation of ZIP members for DOCX,
  XLSX, ODS, PPTX, ODT, ODP and EPUB). Format capsules compile their own private copies of the
  same headers, mostly for inflation. All capsules that name the recipe: `arken_document_extraction_v1`, `arken_fmt_avro_v1`, `arken_fmt_comic_v1`, `arken_fmt_exr_v1`, `arken_fmt_geo2_v1`, `arken_fmt_hwp_v1`, `arken_fmt_matroska_v1`, `arken_fmt_odfw_v1`, `arken_fmt_officealias_v1`, `arken_fmt_ora_v1`, `arken_fmt_parquet_v1`, `arken_fmt_pdf_v1`, `arken_fmt_pdfw_v1`, `arken_fmt_shapefile_v1`, `arken_fmt_svg_v1`, `arken_fmt_threemf_v1`, `arken_fmt_woff_v1`, `arken_fmt_xcf_v1`, `arken_fmt_xps_v1`, `arken_image_codecs_v1`.
- Modified: no. Headers are used as published.

`LICENSE` (sha256 `bebfe904b14301657e4e5d655c811d51fd31b97c455b9cc2d8600d6bac6cff63`):

~~~~text
This software is available under 2 licenses -- choose whichever you prefer.
------------------------------------------------------------------------------
ALTERNATIVE A - MIT License
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
------------------------------------------------------------------------------
ALTERNATIVE B - Public Domain (www.unlicense.org)
This is free and unencumbered software released into the public domain.
Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.
In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
~~~~

## skcms

- Upstream: https://skia.googlesource.com/skcms
- Version: commit `f0bbebbebb50851813e4f11d3d4b9edd2878a056`.
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/skcms` (recipe
  `skcms-f0bbebb-v1`, tracked source). Source-tree identity (the SDK's sorted
  `file:<path>:<size>:<sha256>` digest) `42452e2c4f83ccad5e50c99eef00ec5f3a08e847dd373c34c7cbb59ae87896b5`,
  recomputed and matching.
- Licence: BSD-3-Clause.
- Used by: ICC profile parsing and conversion to sRGB. All capsules that name the recipe: `arken_fmt_jp2_v1`, `arken_fmt_psd_v1`, `arken_image_codecs_v1`.
- Modified: no recorded patches. The vendored tree is a subset of upstream files
  (`skcms.cc`, `src/skcms_public.h`, `src/skcms_internals.h`, `src/skcms_Transform.h`,
  `src/Transform_inl.h`, `src/skcms_TransformBaseline.cc`, `LICENSE`).

`sdk/arken_sdk_dev/third_party/skcms/LICENSE` (sha256 `e59bb5c5c6ba426a9ac4ba9fe667ad14c5166b12aa25be8af1d122b14fbe2e36`):

~~~~text
// Copyright (c) 2018 Google Inc. All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//    * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//    * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//    * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

--------------------------------------------------------------------------------
~~~~

## libwebp

- Upstream: https://chromium.googlesource.com/webm/libwebp
- Version: 1.6.0.
- Pinned archive: `https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz`,
  sha256 `e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564`
  (recipe `libwebp-1.6.0-v1`, selected-sources adapter).
- Licence: BSD-3-Clause, with Google's additional patent grant (`PATENTS`).
- Used by: `arken_image_codecs_v1` (still WebP decoding and lossless WebP encoding).
- Modified: yes, one exact-file replacement:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/libwebp-1.6.0-histogram_enc.c` (sha256 `a14d6f26a7b6cc85c4e42728214d14000d9e7af4545f50a1bc3a0026fb0a917a`) replaces `src/enc/histogram_enc.c` (upstream sha256
    `b29e6185aeb75de958bfc53fc0cd638b471b2060e50b50d1c52ea060d4472d18`): adds an explicit
    `(HistogramIndex)` cast to one `GetPopulationInfo` argument so the file compiles
    without an implicit int-to-enum conversion under the project's strict warnings. No
    behavioural change.

`COPYING` (sha256 `5aec868f669e384a22372a4e8a1a6cd7d44c64cd451f960ca69cc170d1e13acf`):

~~~~text
Copyright (c) 2010, Google Inc. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

  * Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.

  * Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in
    the documentation and/or other materials provided with the
    distribution.

  * Neither the name of Google nor the names of its contributors may
    be used to endorse or promote products derived from this software
    without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

~~~~

`PATENTS` (sha256 `cc3273e0694ea5896145e0677699b53471b03ea43021ddc50e7923fbb9f5023c`):

~~~~text
Additional IP Rights Grant (Patents)
------------------------------------

"These implementations" means the copyrightable works that implement the WebM
codecs distributed by Google as part of the WebM Project.

Google hereby grants to you a perpetual, worldwide, non-exclusive, no-charge,
royalty-free, irrevocable (except as stated in this section) patent license to
make, have made, use, offer to sell, sell, import, transfer, and otherwise
run, modify and propagate the contents of these implementations of WebM, where
such license applies only to those patent claims, both currently owned by
Google and acquired in the future, licensable by Google that are necessarily
infringed by these implementations of WebM. This grant does not include claims
that would be infringed only as a consequence of further modification of these
implementations. If you or your agent or exclusive licensee institute or order
or agree to the institution of patent litigation or any other patent
enforcement activity against any entity (including a cross-claim or
counterclaim in a lawsuit) alleging that any of these implementations of WebM
or any code incorporated within any of these implementations of WebM
constitute direct or contributory patent infringement, or inducement of
patent infringement, then any patent rights granted to you under this License
for these implementations of WebM shall terminate as of the date such
litigation is filed.
~~~~

`AUTHORS` (sha256 `f251be89fd442bd9d701360730aea163cc8e2076ff03528f59267dc2c4f8b60a`):

~~~~text
Contributors:
- Aidan O'Loan (aidanol at gmail dot com)
- Alan Browning (browning at google dot com)
- Alexandru Ardelean (ardeleanalex at gmail dot com)
- Anuraag Agrawal (anuraaga at gmail dot com)
- Arthur Eubanks (aeubanks at google dot com)
- Brian Ledger (brianpl at google dot com)
- Charles Munger (clm at google dot com)
- Cheng Yi (cyi at google dot com)
- Christian Duvivier (cduvivier at google dot com)
- Christopher Degawa (ccom at randomderp dot com)
- Clement Courbet (courbet at google dot com)
- devtools-clrobot at google dot com (devtools-clrobot@google dot com)
- Djordje Pesut (djordje dot pesut at imgtec dot com)
- Frank (1433351828 at qq dot com)
- Frank Barchard (fbarchard at google dot com)
- Henner Zeller (hzeller at google dot com)
- Hui Su (huisu at google dot com)
- H. Vetinari (h dot vetinari at gmx dot com)
- Ilya Kurdyukov (jpegqs at gmail dot com)
- Ingvar Stepanyan (rreverser at google dot com)
- Istvan Stefan (Istvan dot Stefan at arm dot com)
- James Zern (jzern at google dot com)
- Jan Engelhardt (jengelh at medozas dot de)
- Jehan (jehan at girinstud dot io)
- Jeremy Maitin-Shepard (jbms at google dot com)
- Johann Koenig (johann dot koenig at duck dot com)
- Jonathan Grant (jgrantinfotech at gmail dot com)
- Jonliu1993 (13720414433 at 163 dot com)
- Jovan Zelincevic (jovan dot zelincevic at imgtec dot com)
- Jyrki Alakuijala (jyrki at google dot com)
- Konstantin Ivlev (tomskside at gmail dot com)
- Lode Vandevenne (lode at google dot com)
- Lou Quillio (louquillio at google dot com)
- Mans Rullgard (mans at mansr dot com)
- Marcin Kowalczyk (qrczak at google dot com)
- Martin Olsson (mnemo at minimum dot se)
- Maryla Ustarroz-Calonge (maryla at google dot com)
- Masahiro Hanada (hanada at atmark-techno dot com)
- Mikołaj Zalewski (mikolajz at google dot com)
- Mislav Bradac (mislavm at google dot com)
- natewood (natewood at fb dot com)
- Nico Weber (thakis at chromium dot org)
- Noel Chromium (noel at chromium dot org)
- Nozomi Isozaki (nontan at pixiv dot co dot jp)
- Oliver Wolff (oliver dot wolff at qt dot io)
- Owen Rodley (orodley at google dot com)
- Ozkan Sezer (sezeroz at gmail dot com)
- Parag Salasakar (img dot mips1 at gmail dot com)
- Pascal Massimino (pascal dot massimino at gmail dot com)
- Paweł Hajdan, Jr (phajdan dot jr at chromium dot org)
- Pierre Joye (pierre dot php at gmail dot com)
- Roberto Alanis (alanisbaez at google dot com)
- Sam Clegg (sbc at chromium dot org)
- Scott Hancher (seh at google dot com)
- Scott LaVarnway (slavarnway at google dot com)
- Scott Talbot (s at chikachow dot org)
- Slobodan Prijic (slobodan dot prijic at imgtec dot com)
- Somnath Banerjee (somnath dot banerjee at gmail dot com)
- Sriraman Tallam (tmsriram at google dot com)
- Tamar Levy (tamar dot levy at intel dot com)
- Thiago Perrotta (tperrotta at google dot com)
- Timothy Gu (timothygu99 at gmail dot com)
- Urvang Joshi (urvang at google dot com)
- Vikas Arora (vikasa at google dot com)
- Vincent Rabaud (vrabaud at google dot com)
- Vlad Tsyrklevich (vtsyrklevich at chromium dot org)
- Wan-Teh Chang (wtc at google dot com)
- wrv (wrv at utexas dot edu)
- Yang Zhang (yang dot zhang at arm dot com)
- Yannis Guyon (yguyon at google dot com)
- Zhi An Ng (zhin at chromium dot org)
~~~~

## libFLAC

- Upstream: https://github.com/xiph/flac
- Version: 1.5.0.
- Pinned archive: `https://github.com/xiph/flac/releases/download/1.5.0/flac-1.5.0.tar.xz`,
  sha256 `f2c1c76592a82ffff8413ba3c4a1299b6c7ab06c734dee03fd88630485c2b920`
  (recipe `flac-1.5.0-v1`, cmake-source adapter, library only: no programs, no libFLAC++,
  no Ogg, no assembly, no multithreading).
- Licence: BSD-3-Clause (`COPYING.Xiph`). The GPL programs, the LGPL/GPL helpers under
  `src/share/` and the FDL documentation in the archive are not built.
- Used by: `arken_audio_codecs_v1` (FLAC decoding and deterministic encoding).
- Modified: yes, two exact-file replacements, both build-system only:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/flac-1.5.0/CMakeLists.txt` (sha256 `346cdc37093158e415d074772b99aa843b93755f04b0d0697af55028b70d4cdf`) replaces `CMakeLists.txt`: removes upstream's forced `CMAKE_BUILD_TYPE=Release`
    cache default, removes the `git describe` probe so the vendor string stays the release
    identity `reference libFLAC 1.5.0 20250211`, and probes iconv only when programs or
    tests are built.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/flac-1.5.0/src/CMakeLists.txt` (sha256 `df527e85a593099a824fde3693c026b00a70e27d307618a27e51ed4ebb78ca29`) replaces `src/CMakeLists.txt`: defines the `share/` helper targets (getopt,
    grabbag, utf8, replaygain) only when programs, tests, examples or utilities are built.

`COPYING.Xiph` (sha256 `7866ee98760fc1f0156b4fe6bf530257e02be487ab3fd94e2b63799dd32d6b2c`):

~~~~text
Copyright (C) 2000-2009  Josh Coalson
Copyright (C) 2011-2025  Xiph.Org Foundation

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of the Xiph.Org Foundation nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~

`AUTHORS` (sha256 `89d44b9c876a8a5cbfc886348a151abd74eeb49e4b690b0cfe96d44a9afe8118`):

~~~~text
/* FLAC - Free Lossless Audio Codec
 * Copyright (C) 2001-2009  Josh Coalson
 * Copyright (C) 2011-2025  Xiph.Org Foundation
 *
 * This file is part the FLAC project.  FLAC is comprised of several
 * components distributed under different licenses.  The codec libraries
 * are distributed under Xiph.Org's BSD-like license (see the file
 * COPYING.Xiph in this distribution).  All other programs, libraries, and
 * plugins are distributed under the GPL (see COPYING.GPL).  The documentation
 * is distributed under the Gnu FDL (see COPYING.FDL).  Each file in the
 * FLAC distribution contains at the top the terms under which it may be
 * distributed.
 *
 * Since this particular file is relevant to all components of FLAC,
 * it may be distributed under the Xiph.Org license, which is the least
 * restrictive of those mentioned above.  See the file COPYING.Xiph in this
 * distribution.
 */

This file lists major contributors to the FLAC project. This list is not
exhaustive. For an exhaustive list, run the command `git shortlog -s` on
the git repo or visit https://gitlab.xiph.org/xiph/flac/-/graphs/master

For a complete list of contributions, run the command `git log` on the
git repo, visit https://github.com/xiph/flac/commits or visit
https://gitlab.xiph.org/xiph/flac/commits

Original author: Josh Coalson <jcoalson@users.sourceforge.net>
Maintainer 2012-2020: Erik de Castro Lopo <erikd@mega-nerd.com>
Maintainer from 2022: Martijn van Beurden <mvanb1@gmail.com>

Website : https://www.xiph.org/flac/

Other major contributors and their contributions:

"lvqcl" <lvqcl@users.sourceforge.net>
* Visual Studio build system.
* Optimisations in the encoder and decoder.

"Janne Hyvärinen" <cse@sci.fi>
* Visual Studio build system.
* Unicode handling on Windows.

"Andrey Astafiev" <andrei@tvcell.ru>
* Russian translation of the HTML documentation

"Miroslav Lichvar" <lichvarm@phoenix.inf.upol.cz>
* IA-32 assembly versions of several libFLAC routines

"Brady Patterson" <bpat@users.sourceforge.net>
* AIFF file support, PPC assembly versions of libFLAC routines

"Daisuke Shimamura" <Daisuke_Shimamura@nifty.com>
* i18n support in the XMMS plugin

"X-Fixer" <x-fixer@narod.ru>
* Configuration system, tag editing, and file info in the Winamp2 plugin

"Matt Zimmerman" <mdz@debian.org>
* Libtool/autoconf/automake make system, flac man page
~~~~

## libogg

- Upstream: https://github.com/xiph/ogg
- Version: 1.3.6.
- Pinned archive: `https://github.com/xiph/ogg/releases/download/v1.3.6/libogg-1.3.6.tar.xz`,
  sha256 `5c8253428e181840cd20d41f3ca16557a9cc04bad4a3d04cce84808677fa1061`
  (recipe `libogg-1.3.6-v1`, selected-sources adapter: `src/bitwise.c`, `src/framing.c`).
- Licence: BSD-3-Clause.
- Used by: `arken_audio_codecs_v1` (Ogg page sync, CRC and packet framing for the Vorbis and
  Opus demuxer and muxers).
- Modified: yes, one exact-file replacement:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libogg-1.3.6/include/ogg/os_types.h` (sha256 `dfd39d81172b29081e621b3cc233c5d98a2b5db03b23e17c5fd461a4a168a388`) replaces `include/ogg/os_types.h`: the release ships only `config_types.h.in`; the
    replacement defines the `ogg_int*_t` types directly from C99 `<stdint.h>`, exactly as
    configure/CMake would generate them for Linux, macOS and WebAssembly, so no configure
    step or generated header is needed.

`COPYING` (sha256 `d2ab5758336489da61c12cc5bb757da5339c4ae9001f9bb0562b4370249af814`):

~~~~text
Copyright (c) 2002, Xiph.org Foundation

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of the Xiph.org Foundation nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~

`AUTHORS` (sha256 `6fcb33d0cdd60b5054e7df820916388b590427514288c2bab01c626bb8ae9506`):

~~~~text
Monty <monty@xiph.org>
Greg Maxwell <greg@xiph.org>
Ralph Giles <giles@xiph.org>
Cristian Adam <cristian.adam@gmail.com>
Tim Terriberry <tterribe@xiph.org>

and the rest of the Xiph.Org Foundation.
~~~~

## libvorbis and libvorbisenc

- Upstream: https://github.com/xiph/vorbis
- Version: 1.3.7.
- Pinned archive: `https://github.com/xiph/vorbis/releases/download/v1.3.7/libvorbis-1.3.7.tar.xz`,
  sha256 `b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b`
  (recipe `libvorbis-1.3.7-v1`, selected-sources adapter; libvorbis and libvorbisenc only,
  no vorbisfile, no tools; depends on `libogg-1.3.6-v1`).
- Licence: BSD-3-Clause.
- Used by: `arken_audio_codecs_v1` (Vorbis decoding and VBR encoding).
- Modified: no.

`COPYING` (sha256 `ec1815db59fcd302846df949d7424876cb2e2dc5ed1606c5fb0b36787b1cf43a`):

~~~~text
Copyright (c) 2002-2020 Xiph.org Foundation

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of the Xiph.org Foundation nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~

`AUTHORS` (sha256 `f5cab9f16035f770f50299f85cf2938c06dc3a9a30425961067788102ec896d3`):

~~~~text
Monty <monty@xiph.org>

and the rest of the Xiph.org Foundation.
~~~~

## Opus (libopus)

- Upstream: https://github.com/xiph/opus (https://opus-codec.org)
- Version: 1.5.2.
- Pinned archive: `https://github.com/xiph/opus/releases/download/v1.5.2/opus-1.5.2.tar.gz`,
  sha256 `65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1`
  (recipe `opus-1.5.2-v1`, selected-sources adapter; float build without intrinsics,
  runtime CPU detection, DNN features or custom modes).
- Licence: BSD-3-Clause; `COPYING` also points to the royalty-free patent licences
  declared to the IETF.
- Used by: `arken_audio_codecs_v1` (Opus decoding and encoding).
- Modified: no.

`COPYING` (sha256 `01e1167d54a096d123cf6dfbbeb19587278845c6481d2d66d545669846079551`):

~~~~text
Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
                    Jean-Marc Valin, Timothy B. Terriberry,
                    CSIRO, Gregory Maxwell, Mark Borgerding,
                    Erik de Castro Lopo, Mozilla, Amazon

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Opus is subject to the royalty-free patent licenses which are
specified at:

Xiph.Org Foundation:
https://datatracker.ietf.org/ipr/1524/

Microsoft Corporation:
https://datatracker.ietf.org/ipr/1914/

Broadcom Corporation:
https://datatracker.ietf.org/ipr/1526/
~~~~

`AUTHORS` (sha256 `f9fd849e652219ce98e008303370b352d37663d0ffb27b8dc514ad93c9c7438b`):

~~~~text
Jean-Marc Valin (jmvalin@jmvalin.ca)
Koen Vos (koenvos74@gmail.com)
Timothy Terriberry (tterribe@xiph.org)
Karsten Vandborg Sorensen (karsten.vandborg.sorensen@skype.net)
Soren Skak Jensen (ssjensen@gn.com)
Gregory Maxwell (greg@xiph.org)
~~~~

## minimp3

- Upstream: https://github.com/lieff/minimp3
- Version: commit `ea99364f61c14656440e8d77e9c233ccf3124633`.
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/minimp3` (`minimp3.h`,
  `minimp3_ex.h`, `LICENSE`; recipe `minimp3-ea99364-v1`, tracked source). Source-tree
  identity `3c0017c43be58f1415a2bd7095684223369e00be3e68033364c23f282913d025`, recomputed
  and matching.
- Licence: CC0-1.0.
- Used by: MPEG audio decoding. `arken_audio_codecs_v1` compiles it for Layer III with
  `MINIMP3_ONLY_MP3` and `MINIMP3_NO_SIMD`; format capsules compile private copies, also for
  Layers I and II. All capsules that name the recipe: `arken_audio_codecs_v1`, `arken_fmt_avcontainers_v1`, `arken_fmt_matroska_v1`, `arken_fmt_mpa_v1`.
- Modified: no.

`sdk/arken_sdk_dev/third_party/minimp3/LICENSE` (sha256 `6a1ee543e5282cd9061881edf462e6fdab181f328da71fc2c9a6950a80e94d01`):

~~~~text
CC0 1.0 Universal

Statement of Purpose

The laws of most jurisdictions throughout the world automatically confer
exclusive Copyright and Related Rights (defined below) upon the creator and
subsequent owner(s) (each and all, an "owner") of an original work of
authorship and/or a database (each, a "Work").

Certain owners wish to permanently relinquish those rights to a Work for the
purpose of contributing to a commons of creative, cultural and scientific
works ("Commons") that the public can reliably and without fear of later
claims of infringement build upon, modify, incorporate in other works, reuse
and redistribute as freely as possible in any form whatsoever and for any
purposes, including without limitation commercial purposes. These owners may
contribute to the Commons to promote the ideal of a free culture and the
further production of creative, cultural and scientific works, or to gain
reputation or greater distribution for their Work in part through the use and
efforts of others.

For these and/or other purposes and motivations, and without any expectation
of additional consideration or compensation, the person associating CC0 with a
Work (the "Affirmer"), to the extent that he or she is an owner of Copyright
and Related Rights in the Work, voluntarily elects to apply CC0 to the Work
and publicly distribute the Work under its terms, with knowledge of his or her
Copyright and Related Rights in the Work and the meaning and intended legal
effect of CC0 on those rights.

1. Copyright and Related Rights. A Work made available under CC0 may be
protected by copyright and related or neighboring rights ("Copyright and
Related Rights"). Copyright and Related Rights include, but are not limited
to, the following:

  i. the right to reproduce, adapt, distribute, perform, display, communicate,
  and translate a Work;

  ii. moral rights retained by the original author(s) and/or performer(s);

  iii. publicity and privacy rights pertaining to a person's image or likeness
  depicted in a Work;

  iv. rights protecting against unfair competition in regards to a Work,
  subject to the limitations in paragraph 4(a), below;

  v. rights protecting the extraction, dissemination, use and reuse of data in
  a Work;

  vi. database rights (such as those arising under Directive 96/9/EC of the
  European Parliament and of the Council of 11 March 1996 on the legal
  protection of databases, and under any national implementation thereof,
  including any amended or successor version of such directive); and

  vii. other similar, equivalent or corresponding rights throughout the world
  based on applicable law or treaty, and any national implementations thereof.

2. Waiver. To the greatest extent permitted by, but not in contravention of,
applicable law, Affirmer hereby overtly, fully, permanently, irrevocably and
unconditionally waives, abandons, and surrenders all of Affirmer's Copyright
and Related Rights and associated claims and causes of action, whether now
known or unknown (including existing as well as future claims and causes of
action), in the Work (i) in all territories worldwide, (ii) for the maximum
duration provided by applicable law or treaty (including future time
extensions), (iii) in any current or future medium and for any number of
copies, and (iv) for any purpose whatsoever, including without limitation
commercial, advertising or promotional purposes (the "Waiver"). Affirmer makes
the Waiver for the benefit of each member of the public at large and to the
detriment of Affirmer's heirs and successors, fully intending that such Waiver
shall not be subject to revocation, rescission, cancellation, termination, or
any other legal or equitable action to disrupt the quiet enjoyment of the Work
by the public as contemplated by Affirmer's express Statement of Purpose.

3. Public License Fallback. Should any part of the Waiver for any reason be
judged legally invalid or ineffective under applicable law, then the Waiver
shall be preserved to the maximum extent permitted taking into account
Affirmer's express Statement of Purpose. In addition, to the extent the Waiver
is so judged Affirmer hereby grants to each affected person a royalty-free,
non transferable, non sublicensable, non exclusive, irrevocable and
unconditional license to exercise Affirmer's Copyright and Related Rights in
the Work (i) in all territories worldwide, (ii) for the maximum duration
provided by applicable law or treaty (including future time extensions), (iii)
in any current or future medium and for any number of copies, and (iv) for any
purpose whatsoever, including without limitation commercial, advertising or
promotional purposes (the "License"). The License shall be deemed effective as
of the date CC0 was applied by Affirmer to the Work. Should any part of the
License for any reason be judged legally invalid or ineffective under
applicable law, such partial invalidity or ineffectiveness shall not
invalidate the remainder of the License, and in such case Affirmer hereby
affirms that he or she will not (i) exercise any of his or her remaining
Copyright and Related Rights in the Work or (ii) assert any associated claims
and causes of action with respect to the Work, in either case contrary to
Affirmer's express Statement of Purpose.

4. Limitations and Disclaimers.

  a. No trademark or patent rights held by Affirmer are waived, abandoned,
  surrendered, licensed or otherwise affected by this document.

  b. Affirmer offers the Work as-is and makes no representations or warranties
  of any kind concerning the Work, express, implied, statutory or otherwise,
  including without limitation warranties of title, merchantability, fitness
  for a particular purpose, non infringement, or the absence of latent or
  other defects, accuracy, or the present or absence of errors, whether or not
  discoverable, all to the greatest extent permissible under applicable law.

  c. Affirmer disclaims responsibility for clearing rights of other persons
  that may apply to the Work or any use thereof, including without limitation
  any person's Copyright and Related Rights in the Work. Further, Affirmer
  disclaims responsibility for obtaining any necessary consents, permissions
  or other rights required for any use of the Work.

  d. Affirmer understands and acknowledges that Creative Commons is not a
  party to this document and has no duty or obligation with respect to this
  CC0 or use of the Work.

For more information, please see
<http://creativecommons.org/publicdomain/zero/1.0/>

~~~~

## LAME (libmp3lame)

- Upstream: https://lame.sourceforge.io/
- Version: 3.100.
- Pinned archive: `https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz`,
  sha256 `ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e`
  (recipe `lame-3.100-v1`, selected-sources adapter: the 20 `libmp3lame` C files, no
  frontend, no mpglib decoder, no SIMD or NASM; configuration by the recipe's
  `compileDefinitions` instead of a generated `config.h`).
- Licence: LGPL-2.0-or-later. `COPYING` is the GNU Library General Public License
  version 2; the source headers (e.g. `libmp3lame/lame.c`) grant "version 2 of the License,
  or (at your option) any later version". The licence text is reproduced once in
  [GNU Library General Public License, version 2](#gnu-library-general-public-license-version-2-lame).
  LAME's own `LICENSE` file (an FAQ note, not licence terms) is reproduced there too.
- Two compiled files, `libmp3lame/gain_analysis.c` and `gain_analysis.h`, name the GNU Lesser
  General Public License "version 2.1 of the License, or (at your option) any later version", so the
  recipe's `LGPL-2.0-or-later` is not exact for them. LAME ships no copy of version 2.1; version 3,
  which "any later version" permits, is reproduced below.
- `libmp3lame/fft.c` contains an author's remark about a GPL origin; see the
  [licence audit](#licence-audit).
- Used by: `arken_audio_codecs_v1` (MP3 encoding with a LAME gapless tag; tools
  `wav_to_mp3`, `flac_to_mp3` and `convert_audio` with an `mp3` output).
- Linking: statically linked into `arken-convert-commands`. See `LGPL_COMPLIANCE.md`.
- Modified: no source file is changed. The build compiles a selected file list with
  explicit preprocessor definitions (`STDC_HEADERS`, `HAVE_ERRNO_H`, `HAVE_FCNTL_H`,
  `HAVE_INTTYPES_H`, `HAVE_STDINT_H`, `HAVE_LIMITS_H`, `HAVE_STDLIB_H`, `HAVE_STRING_H`,
  `HAVE_STRCHR`, `HAVE_MEMCPY`, `ieee754_float32_t=float`, `LAME_LIBRARY_BUILD`), recorded
  in `sdk/arken_sdk_dev/external_packages/recipes/lame-3.100-v1.json`.
- Licence files: `COPYING` sha256 `bfe4a52dc4645385f356a8e83cc54216a293e3b6f1cb4f79f5fc0277abf937fd`,
  `LICENSE` sha256 `7a40cbd8818c57e5285e83c772a459a996d1662c824a879836b97b473c07cae4`.

## nlohmann/json

- Upstream: https://github.com/nlohmann/json
- Version: 3.12.0 (header version macros), snapshot of upstream commit
  `f8eee1bb7953c6a4bff384d45052d5acc3d69698` as recorded in
  `sdk/arken_sdk_dev/cmake/ArkenPinnedNlohmannJson.cmake`.
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/nlohmann`; the build refuses
  any other content: `json.hpp` sha256
  `acaa0c0e8cb75bbb2001ef3312549140f0ede093cf6f772683b612db75ecd004`, `json_fwd.hpp`
  sha256 `93d2c8f52015dfc200249a42a94c488df73c3c1a73139915ae66d34e314e656d` (both
  recomputed and matching).
- Licence: MIT.
- Used by: `arken_mcp_protocol_v1` (JSON-RPC over stdio), `arken_schema_core_v1` and the
  `arken_schema_cpp_v1` runtime (tool schemas and argument binding).
- Modified: no.

`sdk/arken_sdk_dev/third_party/nlohmann/LICENSE.MIT` (sha256 `8838e206e44184072a772982558b267ab22c6161375fca7fa21de61cfde570f7`):

~~~~text
MIT License

Copyright (c) 2013-2026 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
~~~~

## libheif

- Upstream: https://github.com/strukturag/libheif
- Version: 1.23.7.
- Pinned archive: `https://github.com/strukturag/libheif/releases/download/v1.23.7/libheif-1.23.7.tar.gz`,
  sha256 `f7483e818503ea6224c8863e4a56ac02c7089021a98472c811c12aa19faf2475`. The server uses
  recipe `libheif-1.23.7-hevc-av1-v1` (target `arken::external_heif_v1`, static, plugin
  loading off, only the libde265 decoder and the libaom decoder and encoder enabled;
  depends on `libde265-1.1.3-v2` and `libaom-3.15.3-v1`).
- Licence: LGPL-3.0-or-later. `COPYING` states that the library is under the GNU LGPL and
  that the sample applications and the Go and C++ wrappers are MIT (none of those are
  compiled; the capsule uses the C API only); the source headers grant "version 3 of the
  License, or (at your option) any later version". `COPYING` (sha256
  `fa81ce652315b013359d6e8e4744335f31a50c7c192907176d3632f78a3b4596`) is reproduced once in
  [GNU Lesser General Public License, version 3](#gnu-lesser-general-public-license-version-3-libheif-and-libde265);
  it carries the LGPL-3.0 text, the GNU GPL-3.0 text it incorporates, and the MIT text. An
  identical copy ships in `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/COPYING`
  and `.../libheif-1.23.7-av1/COPYING`.
- Used by: `arken_image_codecs_v1` with `ARKEN_IMAGE_CODECS_V1_HEIF` ON: memory-only HEIC
  decoding (`src/heif.cpp`) and still-AVIF decoding and encoding (`src/avif.cpp`) through
  `src/heif_common.cpp`. Admitted by the `convert_file` MCP tool only.
- Linking: statically linked into `arken-convert-commands`. See `LGPL_COMPLIANCE.md`.
- Modified: yes, six exact-file replacements. On the native server build only the two
  CMake files and an added `#include <stdexcept>` take effect; the other changes are
  confined to Emscripten builds.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7-av1/CMakeLists.txt` (sha256 `f4852157314d03574ad811e83ce67b29121d5568f5f313ed2c0d21990069afe9`) replaces `CMakeLists.txt`: `find_package(LIBDE265)` and `find_package(AOM)` are
    replaced by the pinned `arken::external_de265_v1` and `arken::external_aom_v1` targets
    (configuration fails if they are not resolved), so no system copy can be picked up.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/libheif/CMakeLists.txt` (sha256 `15877dc9bf6cb17fcec086c87d3016f7a11ac2a439d060a69d3733e128fc028b`) replaces `libheif/CMakeLists.txt`: the public build-interface include directories
    point at `libheif/api` and the libheif binary directory, so consumers inside the same
    CMake graph see the public headers.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/libheif/plugins/decoder_libde265.cc` (sha256 `18e3f081bad0d737de9da25e1e1749fded89b974d292f98ac4350a8d4318b24d`) replaces `libheif/plugins/decoder_libde265.cc`: in Emscripten builds upstream turns
    off HEVC deblocking and SAO for speed; the replacement keeps these normative filters on,
    so browser output matches native output.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/libheif/box.cc` (sha256 `44ea92bef06bb436c7a24f5f67529aaec234265423075cbd68a81900f8bf391f`) replaces `libheif/box.cc`: adds `#include <stdexcept>`; in standalone-Wasm builds
    the temporary-file path is compiled out and requesting it throws.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/libheif/box.h` (sha256 `439c567fd20e6f60c5da13432114f6123f1625587243ea0aac1c471aeee4a91a`) replaces `libheif/box.h`: in standalone-Wasm builds `m_use_tmpfile` is a
    `constexpr false`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libheif-1.23.7/libheif/file.cc` (sha256 `f611f3179c51149fac62822047f5554230eff702cbff95a2c529bbd5becfc637`) replaces `libheif/file.cc`: in standalone-Wasm builds reading from a file path
    returns `heif_error_Unsupported_feature` (memory-only decoder).

  The unified diffs `patches/libheif-1.23.7-pinned-decoder.patch` and
  `patches/libheif-1.23.7-memory-only.patch` are the authoring references for these
  replacements; no recipe applies them.

## libde265

- Upstream: https://github.com/strukturag/libde265
- Version: 1.1.3.
- Pinned archive: `https://github.com/strukturag/libde265/releases/download/v1.1.3/libde265-1.1.3.tar.gz`,
  sha256 `554228bd17788c99a7e63b37ab5634722190e6e2bf60c1dcb01cef328e133905`. The server uses
  recipe `libde265-1.1.3-v2` (target `arken::external_de265_v1`, static, library only: no
  decoder/encoder programs, no SDL, no SIMD).
- Licence: LGPL-3.0-or-later (source headers: "version 3 of the License, or (at your
  option) any later version"). `COPYING` (sha256
  `02cc1585a20677992e0ba578fa692635dc193735f2691dc81de924b51c4e8020`) differs from
  libheif's only in its first two lines, quoted verbatim here; from line 3 on it is
  identical (checked line by line) to the text reproduced in
  [GNU Lesser General Public License, version 3](#gnu-lesser-general-public-license-version-3-libheif-and-libde265).
  Copies ship in `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libde265-1.1.3/COPYING`
  and `.../libde265-1.1.3-v2/COPYING`.

~~~~text
* The library `libde265` is distributed under the terms of the GNU Lesser General Public License.
* The sample applications are distributed under the terms of the MIT license.
~~~~

- Used by: libheif's HEVC decoder plugin (compiled in, not dynamically loaded) for HEIC.
- Linking: statically linked into `arken-convert-commands`. See `LGPL_COMPLIANCE.md`.
- Modified: yes, two exact-file replacements, build-system only (no compiled source changes):
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libde265-1.1.3-v2/CMakeLists.txt` (sha256 `19adc1c9197c65b03b9d6652baffba5e0929b8cd940830e46ee629b1373fe1e8`) replaces `CMakeLists.txt`: the maintainer `dist` tarball target is defined only in a
    top-level libde265 build, because libaom defines a `dist` target too and both share one
    CMake graph.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libde265-1.1.3/libde265/CMakeLists.txt` (sha256 `2d0d94661f48312cab4029ef5b9da6d4f38a3bdc392aae231c71f2cb12721de8`) replaces `libde265/CMakeLists.txt`: adds public build-interface include directories
    to the `de265` target so libheif finds the headers through the target.

  The unified diff `patches/libde265-1.1.3-target-includes.patch` is the authoring
  reference for the second replacement; no recipe applies it.

## libaom

- Upstream: https://aomedia.googlesource.com/aom
- Version: 3.15.3.
- Pinned archive: `https://storage.googleapis.com/aom-releases/libaom-3.15.3.tar.gz`,
  sha256 `12c01dc731ed7b5a999e28120b45bf58a002ba3435a4ba2cfbc1e084a27c9c04` (recipe
  `libaom-3.15.3-v1`, cmake-source adapter: static, `AOM_TARGET_CPU=generic`, AV1 decoder
  and encoder, 8-bit only, no runtime CPU detection, no apps, tests, tools or docs,
  `-ffp-contract=off`).
- Licence: BSD-2-Clause together with the Alliance for Open Media Patent License 1.0
  (`LICENSE` and `PATENTS`, both reproduced in full below).
- Used by: libheif's AV1 decoder and encoder (compiled in) for still AVIF.
- Linking: statically linked into `arken-convert-commands`.
- Modified: yes, four exact-file replacements, build-system only (no codec source changes):
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libaom-3.15.3/CMakeLists.txt` (sha256 `c85faa7cf364bf57fff14d0e601466c596dbe3f996a3d9103b4533fc35a5b15f`) replaces `CMakeLists.txt`: saves and restores the consumer's
    `CMAKE_<LANG>_FLAGS*` cache entries around libaom's configuration (upstream forces its
    own flags into them, which would leak into every other target), and exposes only the
    public `aom/*.h` headers to consumers through a copied include directory.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libaom-3.15.3/cmake/aom_configure.cmake` (sha256 `040ae115f1df8007b26e9766ddb05087da2a8dd7f77aeca8223b0494cb66f251`) replaces `cmake/aom_configure.cmake`: drops the Git probe and the Perl `rtcd.pl`
    step; the three RTCD headers (`aom_dsp_rtcd.h`, `aom_scale_rtcd.h`, `av1_rtcd.h`) are
    embedded as the exact output of upstream `rtcd.pl --arch=generic` for this
    configuration, with digests, and configuration is refused if the options would change
    that output.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libaom-3.15.3/cmake/aom_optimization.cmake` (sha256 `0158565f876c8d21f2e8f0e79764b115ee136c4fe11279f6c4b1168c26168f38`) replaces `cmake/aom_optimization.cmake`: `add_rtcd_build_step` no longer runs Perl;
    it requires the pinned header written at configure time.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libaom-3.15.3/cmake/version.cmake` (sha256 `f9021f564c7e7049bd11bb4cd7f90559b8506f835198c15aa9894f38a4824046`) replaces `cmake/version.cmake`: reads the release version from `CHANGELOG` in CMake
    (no Git, no `version.pl`) and writes a byte-identical `aom_version.h`.

`LICENSE` (sha256 `4764a286d8b2faeaf42f4418e7d7a28d58fc8fd4d00a3d0a7f44b0a4099de7f2`):

~~~~text
Copyright (c) 2016, Alliance for Open Media. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in
   the documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

~~~~

`PATENTS` (sha256 `661fb8e504744e95587b556b94a58343448300606a41bea8c7a9b97125696e61`):

~~~~text
Alliance for Open Media Patent License 1.0

1. License Terms.

1.1. Patent License. Subject to the terms and conditions of this License, each
     Licensor, on behalf of itself and successors in interest and assigns,
     grants Licensee a non-sublicensable, perpetual, worldwide, non-exclusive,
     no-charge, royalty-free, irrevocable (except as expressly stated in this
     License) patent license to its Necessary Claims to make, use, sell, offer
     for sale, import or distribute any Implementation.

1.2. Conditions.

1.2.1. Availability. As a condition to the grant of rights to Licensee to make,
       sell, offer for sale, import or distribute an Implementation under
       Section 1.1, Licensee must make its Necessary Claims available under
       this License, and must reproduce this License with any Implementation
       as follows:

       a. For distribution in source code, by including this License in the
          root directory of the source code with its Implementation.

       b. For distribution in any other form (including binary, object form,
          and/or hardware description code (e.g., HDL, RTL, Gate Level Netlist,
          GDSII, etc.)), by including this License in the documentation, legal
          notices, and/or other written materials provided with the
          Implementation.

1.2.2. Additional Conditions. This license is directly from Licensor to
       Licensee.  Licensee acknowledges as a condition of benefiting from it
       that no rights from Licensor are received from suppliers, distributors,
       or otherwise in connection with this License.

1.3. Defensive Termination. If any Licensee, its Affiliates, or its agents
     initiates patent litigation or files, maintains, or voluntarily
     participates in a lawsuit against another entity or any person asserting
     that any Implementation infringes Necessary Claims, any patent licenses
     granted under this License directly to the Licensee are immediately
     terminated as of the date of the initiation of action unless 1) that suit
     was in response to a corresponding suit regarding an Implementation first
     brought against an initiating entity, or 2) that suit was brought to
     enforce the terms of this License (including intervention in a third-party
     action by a Licensee).

1.4. Disclaimers. The Reference Implementation and Specification are provided
     "AS IS" and without warranty. The entire risk as to implementing or
     otherwise using the Reference Implementation or Specification is assumed
     by the implementer and user. Licensor expressly disclaims any warranties
     (express, implied, or otherwise), including implied warranties of
     merchantability, non-infringement, fitness for a particular purpose, or
     title, related to the material. IN NO EVENT WILL LICENSOR BE LIABLE TO
     ANY OTHER PARTY FOR LOST PROFITS OR ANY FORM OF INDIRECT, SPECIAL,
     INCIDENTAL, OR CONSEQUENTIAL DAMAGES OF ANY CHARACTER FROM ANY CAUSES OF
     ACTION OF ANY KIND WITH RESPECT TO THIS LICENSE, WHETHER BASED ON BREACH
     OF CONTRACT, TORT (INCLUDING NEGLIGENCE), OR OTHERWISE, AND WHETHER OR
     NOT THE OTHER PARTY HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

2. Definitions.

2.1. Affiliate.  "Affiliate" means an entity that directly or indirectly
     Controls, is Controlled by, or is under common Control of that party.

2.2. Control. "Control" means direct or indirect control of more than 50% of
     the voting power to elect directors of that corporation, or for any other
     entity, the power to direct management of such entity.

2.3. Decoder.  "Decoder" means any decoder that conforms fully with all
     non-optional portions of the Specification.

2.4. Encoder.  "Encoder" means any encoder that produces a bitstream that can
     be decoded by a Decoder only to the extent it produces such a bitstream.

2.5. Final Deliverable.  "Final Deliverable" means the final version of a
     deliverable approved by the Alliance for Open Media as a Final
     Deliverable.

2.6. Implementation.  "Implementation" means any implementation, including the
     Reference Implementation, that is an Encoder and/or a Decoder. An
     Implementation also includes components of an Implementation only to the
     extent they are used as part of an Implementation.

2.7. License. "License" means this license.

2.8. Licensee. "Licensee" means any person or entity who exercises patent
     rights granted under this License.

2.9. Licensor.  "Licensor" means (i) any Licensee that makes, sells, offers
     for sale, imports or distributes any Implementation, or (ii) a person
     or entity that has a licensing obligation to the Implementation as a
     result of its membership and/or participation in the Alliance for Open
     Media working group that developed the Specification.

2.10. Necessary Claims.  "Necessary Claims" means all claims of patents or
      patent applications, (a) that currently or at any time in the future,
      are owned or controlled by the Licensor, and (b) (i) would be an
      Essential Claim as defined by the W3C Policy as of February 5, 2004
      (https://www.w3.org/Consortium/Patent-Policy-20040205/#def-essential)
      as if the Specification was a W3C Recommendation; or (ii) are infringed
      by the Reference Implementation.

2.11. Reference Implementation. "Reference Implementation" means an Encoder
      and/or Decoder released by the Alliance for Open Media as a Final
      Deliverable.

2.12. Specification. "Specification" means the specification designated by
      the Alliance for Open Media as a Final Deliverable for which this
      License was issued.

~~~~

## zlib

- Upstream: https://github.com/madler/zlib
- Version: 1.3.1.
- Pinned archive: `https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz`,
  sha256 `9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23`
  (recipe `zlib-1.3.1-v1`, selected-sources adapter).
- Licence: Zlib (recipe: `Zlib`).
- Note: The `LICENSE` text asks for, but does not require, an acknowledgement in the product documentation.
- Used by: `arken_fmt_gzip_v1`, `arken_fmt_zip_v1` (gzip members and ZIP entries: DEFLATE and CRC-32).
- Compiled: eight library units; no `gz*` file I/O, no `contrib/`.
- Modified: no.

`LICENSE` (sha256 `845efc77857d485d91fb3e0b884aaa929368c717ae8186b66fe1ed2495753243`):

~~~~text
Copyright notice:

 (C) 1995-2022 Jean-loup Gailly and Mark Adler

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Jean-loup Gailly        Mark Adler
  jloup@gzip.org          madler@alumni.caltech.edu
~~~~


## bzip2 (libbzip2)

- Upstream: https://sourceware.org/bzip2/
- Version: 1.0.8.
- Pinned archive: `https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz`,
  sha256 `ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269`
  (recipe `bzip2-1.0.8-v1`, selected-sources adapter); fetched first from
  `https://storage.googleapis.com/bazel-mirror/sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz`, same digest.
- Licence: bzip2-1.0.6 (recipe: `bzip2-1.0.6`).
- Note: The SPDX identifier for this text is `bzip2-1.0.6` (the text is unchanged in 1.0.8). It is a BSD-style licence with its own clauses 2 to 4; it has no advertising clause.
- Used by: `arken_fmt_bzip2_v1` (bzip2 streams).
- Compiled: seven library units with `BZ_NO_STDIO`; no command-line sources.
- Modified: no.

`LICENSE` (sha256 `c6dbbf828498be844a89eaa3b84adbab3199e342eb5cb2ed2f0d4ba7ec0f38a3`):

~~~~text

--------------------------------------------------------------------------

This program, "bzip2", the associated library "libbzip2", and all
documentation, are copyright (C) 1996-2019 Julian R Seward.  All
rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. The origin of this software must not be misrepresented; you must 
   not claim that you wrote the original software.  If you use this 
   software in a product, an acknowledgment in the product 
   documentation would be appreciated but is not required.

3. Altered source versions must be plainly marked as such, and must
   not be misrepresented as being the original software.

4. The name of the author may not be used to endorse or promote 
   products derived from this software without specific prior written 
   permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS
OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Julian Seward, jseward@acm.org
bzip2/libbzip2 version 1.0.8 of 13 July 2019

--------------------------------------------------------------------------
~~~~


## LZ4 (library)

- Upstream: https://github.com/lz4/lz4
- Version: 1.10.0.
- Pinned archive: `https://github.com/lz4/lz4/releases/download/v1.10.0/lz4-1.10.0.tar.gz`,
  sha256 `537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b`
  (recipe `lz4-1.10.0-v1`, selected-sources adapter).
- Licence: BSD-2-Clause (recipe: `BSD-2-Clause`).
- Note: The same archive holds GPL-2.0 programs and tests (`programs/`, `tests/`); none of them is compiled.
- Used by: `arken_fmt_lz4_v1` (LZ4 block decoding, XXH32 and frame encoding).
- Compiled: `lib/lz4.c`, `lib/lz4hc.c`, `lib/lz4frame.c`, `lib/xxhash.c` with symbols prefixed `LZ4_`.
- Modified: no.

`lib/LICENSE` (sha256 `8b58c446121a109ccf32edc094bba3010a3d85e4ee3702950db55e4d3e87736c`):

~~~~text
LZ4 Library
Copyright (c) 2011-2020, Yann Collet
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice, this
  list of conditions and the following disclaimer in the documentation and/or
  other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~


## Zstandard (libzstd)

- Upstream: https://github.com/facebook/zstd
- Version: 1.5.7.
- Pinned archive: `https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz`,
  sha256 `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`
  (recipe `zstd-1.5.7-v1`, selected-sources adapter).
- Licence: BSD-3-Clause (recipe: `BSD-3-Clause`).
- Note: Upstream offers the library under BSD-3-Clause **or** GPL-2.0 (source headers: "You may select, at your option, one of the above-listed licenses"). This project uses it under BSD-3-Clause only; the GPL text (`COPYING`) does not apply.
- Used by: `arken_fmt_zstd_v1` (Zstandard frames).
- Compiled: 23 selected units of `lib/common`, `lib/compress` and `lib/decompress`; no assembly, intrinsics, threads, dictionary builder or legacy decoders.
- Modified: no.

`LICENSE` (sha256 `7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8`):

~~~~text
BSD License

For Zstandard software

Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

 * Neither the name Facebook, nor Meta, nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~


## liblzma (XZ Utils)

- Upstream: https://github.com/tukaani-project/xz
- Version: 5.8.3.
- Pinned archive: `https://github.com/tukaani-project/xz/releases/download/v5.8.3/xz-5.8.3.tar.gz`,
  sha256 `3d3a1b973af218114f4f889bbaa2f4c037deaae0c8e815eec381c3d546b974a0`
  (recipe `xz-5.8.3-v1`, selected-sources adapter).
- Licence: 0BSD (recipe: `0BSD`).
- Note: `COPYING` states that liblzma is 0BSD. The same archive holds GPL-2.0/3.0 scripts and build files, LGPL-2.1 `getopt_long` files under `lib/` and other files under `extra/`; none of them is compiled. The recipe declares `COPYING` and `COPYING.0BSD`.
- Used by: `arken_fmt_xz_v1` (XZ and legacy LZMA streams).
- Compiled: 53 selected `src/liblzma` units.
- Modified: no.

`COPYING.0BSD` (sha256 `0b01625d853911cd0e2e088dcfb743261034a091bb379246cb25a14cc4c74bf1`):

~~~~text
Permission to use, copy, modify, and/or distribute this
software for any purpose with or without fee is hereby granted.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL
WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL
THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR
CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT,
NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN
CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
~~~~

`COPYING` (sha256 `616a3ad264ce29b8f1cb97e53037b139d406899ca8d1f799651e17bfa09830b8`):

~~~~text

XZ Utils Licensing
==================

    Different licenses apply to different files in this package. Here
    is a summary of which licenses apply to which parts of this package:

      - liblzma is under the BSD Zero Clause License (0BSD).

      - The command line tools xz, xzdec, lzmadec, and lzmainfo are
        under 0BSD except that, on systems that don't have a usable
        getopt_long, GNU getopt_long is compiled and linked in from the
        'lib' directory. The getopt_long code is under GNU LGPLv2.1+.

      - The scripts to grep, diff, and view compressed files have been
        adapted from GNU gzip. These scripts (xzgrep, xzdiff, xzless,
        and xzmore) are under GNU GPLv2+. The man pages of the scripts
        are under 0BSD; they aren't based on the man pages of GNU gzip.

      - Most of the XZ Utils specific documentation that is in
        plain text files (like README, INSTALL, PACKAGERS, NEWS,
        and ChangeLog) are under 0BSD unless stated otherwise in
        the file itself. The files xz-file-format.txt and
        lzma-file-format.xt are in the public domain but may
        be distributed under the terms of 0BSD too.

      - Translated messages and man pages are under 0BSD except that
        some old translations are in the public domain.

      - Test files and test code in the 'tests' directory, and
        debugging utilities in the 'debug' directory are under
        the BSD Zero Clause License (0BSD).

      - The GNU Autotools based build system contains files that are
        under GNU GPLv2+, GNU GPLv3+, and a few permissive licenses.
        These files don't affect the licensing of the binaries being
        built.

      - The 'extra' directory contains files that are under various
        free software licenses. These aren't built or installed as
        part of XZ Utils.

    The following command may be helpful in finding per-file license
    information. It works on xz.git and on a clean file tree extracted
    from a release tarball.

        sh build-aux/license-check.sh -v

    For the files under the BSD Zero Clause License (0BSD), if
    a copyright notice is needed, the following is sufficient:

        Copyright (C) The XZ Utils authors and contributors

    If you copy significant amounts of 0BSD-licensed code from XZ Utils
    into your project, acknowledging this somewhere in your software is
    polite (especially if it is proprietary, non-free software), but
    it is not legally required by the license terms. Here is an example
    of a good notice to put into "about box" or into documentation:

        This software includes code from XZ Utils <https://tukaani.org/xz/>.

    The following license texts are included in the following files:
      - COPYING.0BSD: BSD Zero Clause License
      - COPYING.LGPLv2.1: GNU Lesser General Public License version 2.1
      - COPYING.GPLv2: GNU General Public License version 2
      - COPYING.GPLv3: GNU General Public License version 3

    If you have questions, don't hesitate to ask for more information.
    The contact information is in the README file.
~~~~


## LZMA SDK (7-Zip C sources)

- Upstream: https://github.com/ip7z/7zip
- Version: 26.00.
- Pinned archive: `https://github.com/ip7z/7zip/releases/download/26.00/7z2600-src.tar.xz`,
  sha256 `3e596155744af055a77fc433c703d54e3ea9212246287b5b1436a6beac060f16`
  (recipe `lzma-sdk-26.00-v1`, selected-sources adapter).
- Licence: public domain, by statement in each compiled file (recipe: `LicenseRef-LZMA-SDK-Public-Domain`).
- Note: **The archive as a whole is not public domain**: `DOC/License.txt` puts every file without its own statement under the GNU LGPL, `CPP/7zip/Compress/Rar*` under the LGPL with the unRAR restriction, and `C/ZstdDec.c` and `C/Xxh64.c` under BSD licences. Each compiled `C/` file and each header it includes carries the statement "Igor Pavlov : Public domain"; `C/Ppmd7*` also name Dmitry Shkarin (PPMd var.H, 2001) and Dmitry Subbotin (carryless range coder, 1999), both "Public domain". There is no licence text to reproduce.
- Used by: `arken_fmt_sevenzip_v1` (7z archives: LZMA, LZMA2, PPMd, branch filters).
- Compiled: 18 units of `C/` only.
- Modified: yes, one exact-file replacement of `C/CpuArch.h`: CPU detection, SIMD and unaligned access are disabled.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lzma-sdk-26.00/C/CpuArch.h` (sha256 `81ebb3acdc94585b84548a1b08e58a4dc198a25690de3e1a9aa14d49493215ec`) replaces `C/CpuArch.h`.


## Brotli

- Upstream: https://github.com/google/brotli
- Version: 1.1.0 (commit `ed738e842d2fbdf2d6459e39267a633c4a9b2f5d`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/brotli` (recipe `brotli-1.1.0-v1`, tracked source).
  Source-tree identity `657f09204e45d1e3390766ead7d16e49c37204c4ebe88d162ff259da5c92732e`.
- Licence: MIT (recipe: `MIT`).
- Note: The vendored tree leaves out `c/common/dictionary.bin` and `dictionary.bin.br`; `dictionary.c` holds the same data.
- Used by: `arken_fmt_brotli_v1` (Brotli streams).
- Compiled: `c/common`, `c/dec`, `c/enc`.
- Modified: no.

`LICENSE` (sha256 `3d180008e36922a4e8daec11c34c7af264fed5962d07924aea928c38e8663c94`):

~~~~text
Copyright (c) 2009, 2010, 2013-2016 by the Brotli Authors.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
~~~~


## libyaml

- Upstream: https://github.com/yaml/libyaml
- Version: 0.2.5.
- Pinned archive: `https://github.com/yaml/libyaml/releases/download/0.2.5/yaml-0.2.5.tar.gz`,
  sha256 `c642ae9b75fee120b2d96c712538bd2cf283228d2337df2cf2988e3c02678ef4`
  (recipe `libyaml-0.2.5-v1`, selected-sources adapter).
- Licence: MIT (recipe: `MIT`).
- Used by: `arken_fmt_yaml_v1` (YAML scanning and event parsing).
- Compiled: `src/api.c`, `src/reader.c`, `src/scanner.c`, `src/parser.c`.
- Modified: yes, four exact-file replacements (`include/yaml.h`, `src/yaml_private.h`, `src/scanner.c`, `src/parser.c`) that make the YAML 1.1 parser follow YAML 1.2; the changes are listed in `capsule/arken_fmt_yaml_v1/NOTES.md`.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libyaml-0.2.5/include/yaml.h` (sha256 `cf108f87005537334cf57bafe30fa5d6b822d95b71ab2cf29aed3a7b4419fe09`) replaces `include/yaml.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libyaml-0.2.5/src/yaml_private.h` (sha256 `698cac11396b123a4b16ec130af1fbec448486f58d6e257b2ff92e236ce98f0f`) replaces `src/yaml_private.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libyaml-0.2.5/src/scanner.c` (sha256 `84a856ef0804fc4de7326db773b4a003fb6ce82eb4d46c31cbe8f5ef043c27ca`) replaces `src/scanner.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libyaml-0.2.5/src/parser.c` (sha256 `b766ebc87eb5b9afa9b1fcd4de57bf29423adebf8effa2641dea39a0346804d2`) replaces `src/parser.c`.

`License` (sha256 `c40112449f254b9753045925248313e9270efa36d226b22d82d4cc6c43c57f29`):

~~~~text
Copyright (c) 2017-2020 Ingy döt Net
Copyright (c) 2006-2016 Kirill Simonov

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
~~~~


## SQLite

- Upstream: https://www.sqlite.org/
- Version: 3.50.3.
- Pinned archive: `https://www.sqlite.org/2025/sqlite-amalgamation-3500300.zip`,
  sha256 `9ad6d16cbc1df7cd55c8b55127c82a9bca5e9f287818de6dc87e04e73599d754`
  (recipe `sqlite-3.50.3-v1`, selected-sources adapter); fetched first from
  `https://storage.googleapis.com/mirror.tensorflow.org/www.sqlite.org/2025/sqlite-amalgamation-3500300.zip`, same digest.
- Licence: public domain (blessing) (recipe: `blessing`).
- Note: SQLite is dedicated to the public domain. The amalgamation has no licence file; the recipe declares `sqlite3ext.h`, whose header carries the dedication quoted here.
- Used by: `arken_fmt_sqlite_v1` (SQLite database files).
- Compiled: the amalgamation `sqlite3.c`, without an operating-system layer, extension loading, ATTACH or threads.
- Modified: no.

`sqlite3ext.h`, lines 2 to 12 (sha256 of the file `9a91de0d5e5ccc04ec59041275c67972d6f8894f7543a10033e387b69987beb5`):

~~~~text
** 2006 June 7
**
** The author disclaims copyright to this source code.  In place of
** a legal notice, here is a blessing:
**
**    May you do good and not evil.
**    May you find forgiveness for yourself and forgive others.
**    May you share freely, never taking more than you give.
**
*************************************************************************
** This header file defines the SQLite interface for use by
~~~~


## ReadStat (reader half)

- Upstream: https://github.com/WizardMac/ReadStat
- Version: 1.1.9 (commit `104ba03a8da116eb8c094abc18bc2530b733eda9`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/readstat` (recipe `readstat-1.1.9-v1`, tracked source).
  Source-tree identity `c9b0a65355c32508a2129778423a04e397feadab4988b081a1dd13b061a2763b`.
- Licence: MIT (recipe: `MIT`).
- Note: `LICENSE` says "except where otherwise noted". One file is noted otherwise: `src/CKHashTable.c` contains the SipHash reference implementation, "Copyright (c) 2012 Jean-Philippe Aumasson, Copyright (c) 2012 Daniel J. Bernstein", dedicated to the public domain under CC0-1.0 (that text is reproduced under [minimp3](#minimp3)). The recipe's single `MIT` identifier omits it.
- Used by: `arken_fmt_stats_v1` (SPSS, Stata and SAS data files).
- Compiled: the reader sources; no writers, command line, zlib (`.zsav`) or file-system access.
- Modified: yes. The files are upstream `master` at commit `dec82a9da87598ac05a3a137b1dfc7155fad82df`, not the tagged release, plus local changes; `sdk/arken_sdk_dev/third_party/readstat/ARKEN_CHANGES.md` lists the origin and every change.

`LICENSE` (sha256 `416b611ef9448b3c7c71f584b1ebf78baff8f553b4b5368f2af732255ca19a3e`):

~~~~text
Copyright (c) 2013-2016 Evan Miller (except where otherwise noted)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
~~~~


## opencore-amr

- Upstream: https://sourceforge.net/projects/opencore-amr/
- Version: 0.1.6.
- Pinned archive: `https://downloads.sourceforge.net/project/opencore-amr/opencore-amr/opencore-amr-0.1.6.tar.gz`,
  sha256 `483eb4061088e2b34b358e47540b5d495a96cd468e361050fae615b1809dc4a1`
  (recipe `opencore-amr-0.1.6-v1`, selected-sources adapter).
- Licence: Apache-2.0 (recipe: `Apache-2.0`).
- Note: Copyright (C) 1998-2010 PacketVideo; portions derived from 3GPP TS 26.073 and TS 26.173, "(C) 2004 [other files: 2007], 3GPP Organizational Partners (ARIB, ATIS, CCSA, ETSI, TTA, TTC)", used by permission stated in the file headers. Apache-2.0 section 4(d) requires the `NOTICE` file to travel with the binary; it is reproduced below in full, including its statements about code that is not compiled here (MPEG-4 video, AAC).
- Used by: `arken_fmt_amr_v1` (AMR narrowband decoding and encoding, AMR wideband decoding).
- Compiled: selected AMR-NB and AMR-WB sources.
- Modified: yes, six exact-file replacements, one in `amr_nb/enc/src` and five in `amr_wb/dec/src`; see `capsule/arken_fmt_amr_v1/NOTES.md`.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pitch_fr.cpp` (sha256 `d8f5d4adbbf1ff2bc92be7f42ad894a23fc570779a166fe03fd99f35c43b4aea`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pitch_fr.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/agc2_amr_wb.cpp` (sha256 `e51b76c41225ed2a84d894aefd523fbe18fb47036678351c24fa4484697a7e1d`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/agc2_amr_wb.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pred_lt4.cpp` (sha256 `b72cb02663ff0b5b57cd14adf6a82df150d6296995bee012ea46f46d1e531a8e`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pred_lt4.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pvamrwbdecoder_basic_op_cequivalent.h` (sha256 `98158ef1eba5db2675954da57bf241f574283d1f6cbc380d2aca6acd0bda2753`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pvamrwbdecoder_basic_op_cequivalent.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/voice_factor.cpp` (sha256 `21d499c5996745f8948062e1daae09d04b226174b252709a3e8eccd938ad3564`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/voice_factor.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/opencore-amr-0.1.6/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/wb_syn_filt.cpp` (sha256 `9a03229d5c74c26b45b078eacc26a1e6b9e6ab6a19c4b9484f0d90f2df8f224c`) replaces `opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/wb_syn_filt.cpp`.

`LICENSE` (sha256 `8b3f1762349248d444ab9acbafe73941254e36e1064954da56bb9ddbd5873ddb`) is the Apache License 2.0; its text is reproduced once in
[Apache License, version 2.0](#apache-license-version-20).

`opencore/NOTICE` (sha256 `d106802b5e406073c1d10fbe9f638234c6973ebce37df71773179642085eb489`):

~~~~text
/* ------------------------------------------------------------------
 * Copyright (C) 2009 PacketVideo
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
 * express or implied.
 * See the License for the specific language governing permissions
 * and limitations under the License.
 * -------------------------------------------------------------------
 */

Portions of the PacketVideo supplied code contain contributions which may be
covered by the following copyright statements:


/*     -------------------------------------------------------------------       *
 *                    MPEG-4 Simple Profile Video Decoder
 *     -------------------------------------------------------------------       *
 *
 * This software module was originally developed and/or edited by
 *
 *   Paulo Nunes (IST / ACTS-MoMuSyS)
 *   Robert Danielsen (Telenor / ACTS-MoMuSyS)
 *   Luis Ducla-Soares (IST / ACTS-MoMuSys).
 *   Cor Quist (KPN / ACTS-MoMuSys).
 *   Minhua Zhou (HHI / ACTS-MoMuSys).
 *
 * in the course of development of the MPEG-4 Video (ISO/IEC 14496-2) standard.
 * This software module is an implementation of a part of one or more MPEG-4
 * Video (ISO/IEC 14496-2) tools as specified by the MPEG-4 Video (ISO/IEC
 * 14496-2) standard.
 *
 * ISO/IEC gives users of the MPEG-4 Video (ISO/IEC 14496-2) standard free
 * license to this software module or modifications thereof for use in hardware
 * or software products claiming conformance to the MPEG-4 Video (ISO/IEC
 * 14496-2) standard.
 *
 * Those intending to use this software module in hardware or software products
 * are advised that its use may infringe existing patents. The original
 * developer of this software module and his/her company, the subsequent
 * editors and their companies, and ISO/IEC have no liability for use of this
 * software module or modifications thereof in an implementation. Copyright is
 * not released for non MPEG-4 Video (ISO/IEC 14496-2) Standard conforming
 * products.
 *
 * ACTS-MoMuSys partners retain full right to use the code for his/her own
 * purpose, assign or donate the code to a third party and to inhibit third
 * parties from using the code for non MPEG-4 Video (ISO/IEC 14496-2) Standard
 * conforming products. This copyright notice must be included in all copies or
 * derivative works.
 *
 * Copyright (c) 1996, 1997
 *
 *****************************************************************************/



/****************************************************************************

SC 29 Software Copyright Licencing Disclaimer:

This software module was originally developed by
  Coding Technologies

and edited by
  -

in the course of development of the ISO/IEC 13818-7 and ISO/IEC 14496-3 
standards for reference purposes and its performance may not have been 
optimized. This software module is an implementation of one or more tools as 
specified by the ISO/IEC 13818-7 and ISO/IEC 14496-3 standards.
ISO/IEC gives users free license to this software module or modifications 
thereof for use in products claiming conformance to audiovisual and 
image-coding related ITU Recommendations and/or ISO/IEC International 
Standards. ISO/IEC gives users the same free license to this software module or 
modifications thereof for research purposes and further ISO/IEC standardisation.
Those intending to use this software module in products are advised that its 
use may infringe existing patents. ISO/IEC have no liability for use of this 
software module or modifications thereof. Copyright is not released for 
products that do not conform to audiovisual and image-coding related ITU 
Recommendations and/or ISO/IEC International Standards.
The original developer retains full right to modify and use the code for its 
own purpose, assign or donate the code to a third party and to inhibit third 
parties from using the code for products that do not conform to audiovisual and 
image-coding related ITU Recommendations and/or ISO/IEC International Standards.
This copyright notice must be included in all copies or derivative works.
Copyright (c) ISO/IEC 2003.

*******************************************************************************/


/**************************************************************************

This software module was originally developed by

Mikko Suonio (Nokia)

in the course of development of the MPEG-2 NBC/MPEG-4 Audio standard
ISO/IEC 13818-7, 14496-1,2 and 3. This software module is an
implementation of a part of one or more MPEG-2 NBC/MPEG-4 Audio tools
as specified by the MPEG-2 NBC/MPEG-4 Audio standard. ISO/IEC gives
users of the MPEG-2 NBC/MPEG-4 Audio standards free license to this
software module or modifications thereof for use in hardware or
software products claiming conformance to the MPEG-2 NBC/ MPEG-4 Audio
standards. Those intending to use this software module in hardware or
software products are advised that this use may infringe existing
patents. The original developer of this software module and his/her
company, the subsequent editors and their companies, and ISO/IEC have
no liability for use of this software module or modifications thereof
in an implementation. Copyright is not released for non MPEG-2
NBC/MPEG-4 Audio conforming products. The original developer retains
full right to use the code for his/her own purpose, assign or donate
the code to a third party and to inhibit third party from using the
code for non MPEG-2 NBC/MPEG-4 Audio conforming products. This
copyright notice must be included in all copies or derivative works.

Copyright (c) 1997.

***************************************************************************/


/**************************************************************************

This software module was originally developed by
Nokia in the course of development of the MPEG-2 AAC/MPEG-4 
Audio standard ISO/IEC13818-7, 14496-1, 2 and 3.
This software module is an implementation of a part
of one or more MPEG-2 AAC/MPEG-4 Audio tools as specified by the
MPEG-2 aac/MPEG-4 Audio standard. ISO/IEC  gives users of the
MPEG-2aac/MPEG-4 Audio standards free license to this software module
or modifications thereof for use in hardware or software products
claiming conformance to the MPEG-2 aac/MPEG-4 Audio  standards. Those
intending to use this software module in hardware or software products
are advised that this use may infringe existing patents. The original
developer of this software module, the subsequent
editors and their companies, and ISO/IEC have no liability for use of
this software module or modifications thereof in an
implementation. Copyright is not released for non MPEG-2 aac/MPEG-4
Audio conforming products. The original developer retains full right to
use the code for the developer's own purpose, assign or donate the code to a
third party and to inhibit third party from using the code for non
MPEG-2 aac/MPEG-4 Audio conforming products. This copyright notice
must be included in all copies or derivative works.
Copyright (c)1997.  

***************************************************************************/


------------------------------------------------------------------------------

MPEG-2 NBC Audio Decoder
   "This software module was originally developed by AT&T, Dolby
   Laboratories, Fraunhofer Gesellschaft IIS in the course of development
   of the MPEG-2 NBC/MPEG-4 Audio standard ISO/IEC 13818-7, 14496-1,2 and
   3. This software module is an implementation of a part of one or more
   MPEG-2 NBC/MPEG-4 Audio tools as specified by the MPEG-2 NBC/MPEG-4
   Audio standard. ISO/IEC gives users of the MPEG-2 NBC/MPEG-4 Audio
   standards free license to this software module or modifications thereof
   for use in hardware or software products claiming conformance to the
   MPEG-2 NBC/MPEG-4 Audio  standards. Those intending to use this software
   module in hardware or software products are advised that this use may
   infringe existing patents. The original developer of this software
   module and his/her company, the subsequent editors and their companies,
   and ISO/IEC have no liability for use of this software module or
   modifications thereof in an implementation. Copyright is not released
   for non MPEG-2 NBC/MPEG-4 Audio conforming products.The original
   developer retains full right to use the code for his/her own purpose,
   assign or donate the code to a third party and to inhibit third party
   from using the code for non MPEG-2 NBC/MPEG-4 Audio conforming products.
   This copyright notice must be included in all copies or derivative
   works." 
   Copyright(c)1996.

------------------------------------------------------------------------------


/*
 * snprintf.c - a portable implementation of snprintf
 *
 * AUTHOR
 *   Mark Martinec <mark.martinec@ijs.si>, April 1999.
 *
 *   Copyright 1999, Mark Martinec. All rights reserved.
 *
 * TERMS AND CONDITIONS
 *   This program is free software; you can redistribute it and/or modify
 *   it under the terms of the "Frontier Artistic License" which comes
 *   with this Kit.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty
 *   of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *   See the Frontier Artistic License for more details.
 *
 *
 */

The "Frontier Artistic License" may be found at
 http://www.spinwardstars.com/frontier/fal.html


/*---------------------------------------------------------------------------*/

/*
 * Copyright (c) 2005 The Khronos Group Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject
 * to the following conditions:
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
 * CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 */

/*---------------------------------------------------------------------------*/

/**@@@+++@@@@****************************************************************** 
** 
** Microsoft Windows Media 
** Copyright (C) Microsoft Corporation. All rights reserved. 
** 
***@@@---@@@@****************************************************************** 
*/ 


-------------------------------------------------------------------------------
Portions of this file are derived from the following 3GPP standard:
 
    3GPP TS 26.073
    ANSI-C code for the Adaptive Multi-Rate (AMR) speech codec
    Available from http://www.3gpp.org
 
(C) 2004, 3GPP Organizational Partners (ARIB, ATIS, CCSA, ETSI, TTA, TTC)
Permission to distribute, modify and use this file under the standard license
terms listed above has been obtained from the copyright holder.
-------------------------------------------------------------------------------


-------------------------------------------------------------------------------
Portions of this file are derived from the following 3GPP standard:
 
    3GPP TS 26.173
    ANSI-C code for the Adaptive Multi-Rate - Wideband (AMR-WB) speech codec
    Available from http://www.3gpp.org
 
(C) 2007, 3GPP Organizational Partners (ARIB, ATIS, CCSA, ETSI, TTA, TTC)
Permission to distribute, modify and use this file under the standard license
terms listed above has been obtained from the copyright holder.
-------------------------------------------------------------------------------
~~~~


## Apple Lossless codec (ALAC)

- Upstream: https://github.com/macosforge/alac
- Version: commit `c38887c5c5e64a4b31108733bd79ca9b2496d987`.
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/alac` (recipe `alac-c38887c-v1`, tracked source).
  Source-tree identity `dd38b0dd71db1d9ab96a2df4708fa7a209f3e5030b573385eb5d679e2ff9dcf3`.
- Licence: Apache-2.0 (recipe: `Apache-2.0`).
- Note: Copyright (c) 2011 Apple Inc. All rights reserved. Upstream has no `NOTICE` file. Upstream's older `codec/APPLE_LICENSE.txt` is not vendored; every vendored source and the repository `LICENSE` say Apache-2.0.
- Used by: `arken_fmt_alac_v1` (ALAC in MP4, M4A, QuickTime).
- Compiled: ten codec units.
- Modified: yes: bounds checks, validation and portability. The changed files carry a "Modified" notice (Apache-2.0 section 4(b)); `sdk/arken_sdk_dev/third_party/alac/ARKEN_CHANGES.md` lists them.

`LICENSE` (sha256 `a337314dd82d26791112c1e5a85725b2eb92f5b7e6f9102fa4eaa2903f77518f`) is the Apache License 2.0; its text is reproduced once in
[Apache License, version 2.0](#apache-license-version-20).


## WavPack (libwavpack)

- Upstream: https://github.com/dbry/WavPack
- Version: 5.9.0.
- Pinned archive: `https://github.com/dbry/WavPack/releases/download/5.9.0/wavpack-5.9.0.tar.xz`,
  sha256 `b5291bc4e6d69ebbd3da3800c5bf4a70f19bb92679b23e09b3b612c1e648d1ff`
  (recipe `wavpack-5.9.0-v1`, selected-sources adapter).
- Licence: BSD-3-Clause (recipe: `BSD-3-Clause`).
- Used by: `arken_fmt_wavpack_v1` (WavPack decoding and lossless encoding).
- Compiled: 15 library units; no command-line tools, assembly, threads, DSD, pre-4.0 decoder, file access or tags.
- Modified: yes, one exact-file replacement of `src/pack.c`: channel information always stores at least one mask byte.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/wavpack-5.9.0/src/pack.c` (sha256 `0b9ce71c4a7c78127c18872d499a71ce9fa7ff98e4ce73b96594c60749ad779c`) replaces `src/pack.c`.

`COPYING` (sha256 `1703dd391c9b422910287add8483a27d9bead0b0b5ccd6d5017e995a7192b3e2`):

~~~~text
                  Copyright (c) 1998 - 2025 David Bryant
                          All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

    * Redistributions of source code must retain the above copyright notice,
      this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above copyright notice,
      this list of conditions and the following disclaimer in the
      documentation and/or other materials provided with the distribution.
    * Neither the name of the copyright holder nor the names of its
      contributors may be used to endorse or promote products derived from
      this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~


## tinyexr

- Upstream: https://github.com/syoyo/tinyexr
- Version: 1.0.13 (commit `4946b5d92e13bcc8102ac2c8efd129596a90bf75`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/tinyexr` (recipe `tinyexr-1.0.13-v1`, tracked source).
  Source-tree identity `ce2318230a72f944eb87dc974ca8cd9756a901bd2e9c207ad08b43a9631dba99`.
- Licence: BSD-3-Clause (recipe: `BSD-3-Clause`).
- Note: `tinyexr.h` also contains code from OpenEXR under BSD-3-Clause: "Copyright (c) 2002" and "Copyright (c) 2004, Industrial Light & Magic, a division of Lucas Digital Ltd. LLC". `LICENSE` does not repeat that notice, so it is quoted from the header after it.
- Used by: `arken_fmt_exr_v1` (OpenEXR chunk codecs: RLE, PIZ wavelet, B44, half floats).
- Compiled: `tinyexr.h` with the two headers it includes; miniz, threads and ZFP off.
- Modified: no.

`LICENSE` (sha256 `b90388aaadc2b6f77a5c01278697a2a0539eab471a3befc6a081728becdc3390`):

~~~~text
BSD 3-Clause License

Copyright (c) 2014 - 2021, Syoyo Fujita and many contributors.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~

`tinyexr.h`, lines 30 to 66 (sha256 of the file `56e041e8ca7e76748d1730790b11c5f5daa5fe03c18cf371ded1e672bec49dbb`):

~~~~text
// TinyEXR contains some OpenEXR code, which is licensed under ------------

///////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2002, Industrial Light & Magic, a division of Lucas
// Digital Ltd. LLC
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
// *       Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
// *       Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
// *       Neither the name of Industrial Light & Magic nor the names of
// its contributors may be used to endorse or promote products derived
// from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
///////////////////////////////////////////////////////////////////////////

// End of OpenEXR license -------------------------------------------------
~~~~


## Fraunhofer FDK AAC

- Upstream: https://github.com/mstorsjo/fdk-aac
- Version: 2.0.3 (commit `716f4394641d53f0d79c9ddac3fa93b03a49f278`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/fdk_aac` (recipe `fdk-aac-2.0.3-v1`, tracked source).
  Source-tree identity `f803462e9e91ca5589affbba65c41ff177ef868d6e7ad23d6a78863fffcf4bcc`.
- Licence: FDK-AAC (not OSI-approved) (recipe: `FDK-AAC`).
- Note: **This licence is not OSI-approved and grants no patent licence.** Section 3: "You may use this FDK AAC Codec software or modifications thereto only for purposes that are authorized by appropriate patent licenses." Section 2 also requires that recipients of a binary can get the complete source free of charge, that no copyright licence fee is charged for it, and that a modified version is renamed.
- Used by: `arken_fmt_aac_v1` (AAC decoding and AAC-LC encoding).
- Compiled: 170 library units; the x86 inline-assembly multiply is left out.
- Modified: no.

`NOTICE` (sha256 `95ec80da40b4af12ad4c4f3158c9cfb80f2479f3246e4260cb600827cc8c7836`):

~~~~text
Software License for The Fraunhofer FDK AAC Codec Library for Android

© Copyright  1995 - 2018 Fraunhofer-Gesellschaft zur Förderung der angewandten
Forschung e.V. All rights reserved.

 1.    INTRODUCTION
The Fraunhofer FDK AAC Codec Library for Android ("FDK AAC Codec") is software
that implements the MPEG Advanced Audio Coding ("AAC") encoding and decoding
scheme for digital audio. This FDK AAC Codec software is intended to be used on
a wide variety of Android devices.

AAC's HE-AAC and HE-AAC v2 versions are regarded as today's most efficient
general perceptual audio codecs. AAC-ELD is considered the best-performing
full-bandwidth communications codec by independent studies and is widely
deployed. AAC has been standardized by ISO and IEC as part of the MPEG
specifications.

Patent licenses for necessary patent claims for the FDK AAC Codec (including
those of Fraunhofer) may be obtained through Via Licensing
(www.vialicensing.com) or through the respective patent owners individually for
the purpose of encoding or decoding bit streams in products that are compliant
with the ISO/IEC MPEG audio standards. Please note that most manufacturers of
Android devices already license these patent claims through Via Licensing or
directly from the patent owners, and therefore FDK AAC Codec software may
already be covered under those patent licenses when it is used for those
licensed purposes only.

Commercially-licensed AAC software libraries, including floating-point versions
with enhanced sound quality, are also available from Fraunhofer. Users are
encouraged to check the Fraunhofer website for additional applications
information and documentation.

2.    COPYRIGHT LICENSE

Redistribution and use in source and binary forms, with or without modification,
are permitted without payment of copyright license fees provided that you
satisfy the following conditions:

You must retain the complete text of this software license in redistributions of
the FDK AAC Codec or your modifications thereto in source code form.

You must retain the complete text of this software license in the documentation
and/or other materials provided with redistributions of the FDK AAC Codec or
your modifications thereto in binary form. You must make available free of
charge copies of the complete source code of the FDK AAC Codec and your
modifications thereto to recipients of copies in binary form.

The name of Fraunhofer may not be used to endorse or promote products derived
from this library without prior written permission.

You may not charge copyright license fees for anyone to use, copy or distribute
the FDK AAC Codec software or your modifications thereto.

Your modified versions of the FDK AAC Codec must carry prominent notices stating
that you changed the software and the date of any change. For modified versions
of the FDK AAC Codec, the term "Fraunhofer FDK AAC Codec Library for Android"
must be replaced by the term "Third-Party Modified Version of the Fraunhofer FDK
AAC Codec Library for Android."

3.    NO PATENT LICENSE

NO EXPRESS OR IMPLIED LICENSES TO ANY PATENT CLAIMS, including without
limitation the patents of Fraunhofer, ARE GRANTED BY THIS SOFTWARE LICENSE.
Fraunhofer provides no warranty of patent non-infringement with respect to this
software.

You may use this FDK AAC Codec software or modifications thereto only for
purposes that are authorized by appropriate patent licenses.

4.    DISCLAIMER

This FDK AAC Codec software is provided by Fraunhofer on behalf of the copyright
holders and contributors "AS IS" and WITHOUT ANY EXPRESS OR IMPLIED WARRANTIES,
including but not limited to the implied warranties of merchantability and
fitness for a particular purpose. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
CONTRIBUTORS BE LIABLE for any direct, indirect, incidental, special, exemplary,
or consequential damages, including but not limited to procurement of substitute
goods or services; loss of use, data, or profits, or business interruption,
however caused and on any theory of liability, whether in contract, strict
liability, or tort (including negligence), arising in any way out of the use of
this software, even if advised of the possibility of such damage.

5.    CONTACT INFORMATION

Fraunhofer Institute for Integrated Circuits IIS
Attention: Audio and Multimedia Departments - FDK AAC LL
Am Wolfsmantel 33
91058 Erlangen, Germany

www.iis.fraunhofer.de/amm
amm-info@iis.fraunhofer.de
~~~~


## OpenJPEG

- Upstream: https://github.com/uclouvain/openjpeg
- Version: 2.5.4 (commit `6c4a29b00211eb0430fa0e5e890f1ce5c80f409f`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/openjpeg` (recipe `openjpeg-2.5.4-v1`, tracked source).
  Source-tree identity `d33dfb611cf66ff3289bbeafc28ccef5d231f86e00e1f6c58f7da12ae9ce59c6`.
- Licence: BSD-2-Clause (recipe: `BSD-2-Clause`).
- Note: The licence text says that the software "may be subject to other third party and contributor rights, including patent rights, and no such rights are granted under this license". Individual files name further copyright holders (among them Jerome Fimes, IntoPIX SA, Even Rouault), all under the same terms.
- Used by: `arken_fmt_jp2_v1` (JPEG 2000 codestreams).
- Compiled: 22 units of `src/lib/openjp2`; no applications, threads or SIMD.
- Modified: no; two configuration headers that CMake would generate are supplied.

`LICENSE` (sha256 `a6af136f3e15038a666b61f376612a07d9a4e48cb7c01adbf3e33b3f14ab49b6`):

~~~~text
/*
 * The copyright in this software is being made available under the 2-clauses 
 * BSD License, included below. This software may be subject to other third 
 * party and contributor rights, including patent rights, and no such rights
 * are granted under this license.
 *
 * Copyright (c) 2002-2014, Universite catholique de Louvain (UCL), Belgium
 * Copyright (c) 2002-2014, Professor Benoit Macq
 * Copyright (c) 2003-2014, Antonin Descampe
 * Copyright (c) 2003-2009, Francois-Olivier Devaux
 * Copyright (c) 2005, Herve Drolon, FreeImage Team
 * Copyright (c) 2002-2003, Yannick Verschueren
 * Copyright (c) 2001-2003, David Janssens
 * Copyright (c) 2011-2012, Centre National d'Etudes Spatiales (CNES), France 
 * Copyright (c) 2012, CS Systemes d'Information, France
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS `AS IS'
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
~~~~


## libarchive (reader)

- Upstream: https://github.com/libarchive/libarchive
- Version: 3.8.8.
- Pinned archive: `https://github.com/libarchive/libarchive/releases/download/v3.8.8/libarchive-3.8.8.tar.gz`,
  sha256 `038918ea315cdd446cc63acfe880d6011832bbe1711c887de5de5441b306c190`
  (recipe `libarchive-3.8.8-v1`, cmake-source adapter).
- Licence: BSD-2-Clause, with CC0 and public-domain files (recipe: `BSD-2-Clause`).
- Note: The recipe says `BSD-2-Clause`. Compiled files under other terms: `archive_blake2*` ("Copyright 2012, Samuel Neves", CC0-1.0 or OpenSSL or Apache-2.0 at the user's option; used here under CC0-1.0, whose text is under [minimp3](#minimp3)) and `archive_ppmd7*` ("Igor Pavlov : Public domain", based on PPMd var.H by Dmitry Shkarin, public domain). RAR support is libarchive's own BSD-licensed code; no unRAR source is included.
- Used by: `arken_fmt_libarchive_v1` (RAR, CAB, LHA, cpio, ar and ISO 9660 archives).
- Compiled: 24 units: the core and the readers; no filters, writers, disk access or optional libraries.
- Modified: yes, eight exact-file replacements, every change marked `ARKEN`; see `capsule/arken_fmt_libarchive_v1/NOTES.md`.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/CMakeLists.txt` (sha256 `61cc9865248d43a0971350b992ac8a2ad306ea225433775860e49fb9f6a03a9d`) replaces `CMakeLists.txt`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/build/cmake/config.h.in` (sha256 `29bc1759c0fd7f8ef8489d6b6245e95f3c7aee14c50a83b6a078bfee3fe8f0c5`) replaces `build/cmake/config.h.in`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_read_support_format_cpio.c` (sha256 `9721dc8a232d4b2a600676b1be125fd314ac4d7617a92aec0413c70b6aab97f7`) replaces `libarchive/archive_read_support_format_cpio.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_read_support_format_iso9660.c` (sha256 `5d3ed73406cff91fe3497e31b107d5bcd935ef5f92fb76fe7ac836dd421cbb6e`) replaces `libarchive/archive_read_support_format_iso9660.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_read_support_format_lha.c` (sha256 `e941ed9cdd04722824ce992e9c1c19654b16773110ad1bb99f2cf4de86c8aa08`) replaces `libarchive/archive_read_support_format_lha.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_read_support_format_rar.c` (sha256 `3fa106190f7078f54908710fb6f3d9465ad3b9bcb3f3e0c5de64db7140a05ffd`) replaces `libarchive/archive_read_support_format_rar.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_read_support_format_rar5.c` (sha256 `df160c3ad26f9536a454d1856519cb5bca109ad8330c4563470361a3feaea148`) replaces `libarchive/archive_read_support_format_rar5.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/libarchive-3.8.8/libarchive/archive_string.c` (sha256 `c50fdbaa38972c607182c792774ca99b35b96297254018b3e6a233cadb431035`) replaces `libarchive/archive_string.c`.

`COPYING` (sha256 `30e556b3959e3985d66efefec5eaac51d4995053caa1d3cffe6eb916f146f229`):

~~~~text
The libarchive distribution as a whole is Copyright by Tim Kientzle
and is subject to the copyright notice reproduced at the bottom of
this file.

Each individual file in this distribution should have a clear
copyright/licensing statement at the beginning of the file.  If any do
not, please let me know and I will rectify it.  The following is
intended to summarize the copyright status of the individual files;
the actual statements in the files are controlling.

* Except as listed below, all C sources (including .c and .h files)
  and documentation files are subject to the copyright notice reproduced
  at the bottom of this file.

* The following source files are also subject in whole or in part to
  a 3-clause UC Regents copyright; please read the individual source
  files for details:
   libarchive/archive_read_support_filter_compress.c
   libarchive/archive_write_add_filter_compress.c
   libarchive/mtree.5

* The following source files are in the public domain:
   libarchive/archive_parse_date.c

* The following source files are triple-licensed with the ability to choose
  from CC0 1.0 Universal, OpenSSL or Apache 2.0 licenses:
   libarchive/archive_blake2.h
   libarchive/archive_blake2_impl.h
   libarchive/archive_blake2s_ref.c
   libarchive/archive_blake2sp_ref.c

* The build files---including Makefiles, configure scripts,
  and auxiliary scripts used as part of the compile process---have
  widely varying licensing terms.  Please check individual files before
  distributing them to see if those restrictions apply to you.

I intend for all new source code to use the license below and hope over
time to replace code with other licenses with new implementations that
do use the license below.  The varying licensing of the build scripts
seems to be an unavoidable mess.


Copyright (c) 2003-2018 <author(s)>
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer
   in this position and unchanged.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR(S) ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR(S) BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~


## DejaVu fonts

- Upstream: https://dejavu-fonts.github.io/
- Version: 2.37.
- Pinned archive: `https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.tar.bz2`,
  sha256 `fa9ca4d13871dd122f61258a80d01751d603b4d3ee14095d65453b4e846e17d7`
  (recipe `dejavu-fonts-2.37-v1`, header-only adapter).
- Licence: Bitstream-Vera, with Arev terms (recipe: `Bitstream-Vera`).
- Note: The recipe says `Bitstream-Vera`. `LICENSE` holds two sets of terms, Bitstream Vera (Copyright (c) 2003 Bitstream, Inc.) and Arev (Copyright (c) 2006 Tavmjong Bah), and puts the DejaVu changes in the public domain. Modified fonts must not use the names "Bitstream", "Vera", "Tavmjong Bah" or "Arev", and a font may not be sold by itself.
- Used by: `arken_fmt_pdfw_v1` (glyphs embedded in written PDF files).
- Compiled: three faces (DejaVu Sans, Sans Bold, Sans Mono) compiled in as data.
- Modified: no; written PDF files embed subsets.

`LICENSE` (sha256 `7a083b136e64d064794c3419751e5c7dd10d2f64c108fe5ba161eae5e5958a93`):

~~~~text
Fonts are (c) Bitstream (see below). DejaVu changes are in public domain.
Glyphs imported from Arev fonts are (c) Tavmjong Bah (see below)


Bitstream Vera Fonts Copyright
------------------------------

Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is
a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license ("Fonts") and associated
documentation files (the "Font Software"), to reproduce and distribute the
Font Software, including without limitation the rights to use, copy, merge,
publish, distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to the
following conditions:

The above copyright and trademark notices and this permission notice shall
be included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional glyphs or characters may be added to the Fonts, only if the fonts
are renamed to names not containing either the words "Bitstream" or the word
"Vera".

This License becomes null and void to the extent applicable to Fonts or Font
Software that has been modified and is distributed under the "Bitstream
Vera" names.

The Font Software may be sold as part of a larger software package but no
copy of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING
ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE
FONT SOFTWARE.

Except as contained in this notice, the names of Gnome, the Gnome
Foundation, and Bitstream Inc., shall not be used in advertising or
otherwise to promote the sale, use or other dealings in this Font Software
without prior written authorization from the Gnome Foundation or Bitstream
Inc., respectively. For further information, contact: fonts at gnome dot
org.

Arev Fonts Copyright
------------------------------

Copyright (c) 2006 by Tavmjong Bah. All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining
a copy of the fonts accompanying this license ("Fonts") and
associated documentation files (the "Font Software"), to reproduce
and distribute the modifications to the Bitstream Vera Font Software,
including without limitation the rights to use, copy, merge, publish,
distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to
the following conditions:

The above copyright and trademark notices and this permission notice
shall be included in all copies of one or more of the Font Software
typefaces.

The Font Software may be modified, altered, or added to, and in
particular the designs of glyphs or characters in the Fonts may be
modified and additional glyphs or characters may be added to the
Fonts, only if the fonts are renamed to names not containing either
the words "Tavmjong Bah" or the word "Arev".

This License becomes null and void to the extent applicable to Fonts
or Font Software that has been modified and is distributed under the 
"Tavmjong Bah Arev" names.

The Font Software may be sold as part of a larger software package but
no copy of one or more of the Font Software typefaces may be sold by
itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL
TAVMJONG BAH BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.

Except as contained in this notice, the name of Tavmjong Bah shall not
be used in advertising or otherwise to promote the sale, use or other
dealings in this Font Software without prior written authorization
from Tavmjong Bah. For further information, contact: tavmjong @ free
. fr.

TeX Gyre DJV Math
-----------------
Fonts are (c) Bitstream (see below). DejaVu changes are in public domain.

Math extensions done by B. Jackowski, P. Strzelczyk and P. Pianowski
(on behalf of TeX users groups) are in public domain.

Letters imported from Euler Fraktur from AMSfonts are (c) American
Mathematical Society (see below).
Bitstream Vera Fonts Copyright
Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera
is a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license (“Fonts”) and associated
documentation
files (the “Font Software”), to reproduce and distribute the Font Software,
including without limitation the rights to use, copy, merge, publish,
distribute,
and/or sell copies of the Font Software, and to permit persons  to whom
the Font Software is furnished to do so, subject to the following
conditions:

The above copyright and trademark notices and this permission notice
shall be
included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional
glyphs or characters may be added to the Fonts, only if the fonts are
renamed
to names not containing either the words “Bitstream” or the word “Vera”.

This License becomes null and void to the extent applicable to Fonts or
Font Software
that has been modified and is distributed under the “Bitstream Vera”
names.

The Font Software may be sold as part of a larger software package but
no copy
of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION
BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING ANY GENERAL,
SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, WHETHER IN AN
ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF THE USE OR
INABILITY TO USE
THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE FONT SOFTWARE.
Except as contained in this notice, the names of GNOME, the GNOME
Foundation,
and Bitstream Inc., shall not be used in advertising or otherwise to promote
the sale, use or other dealings in this Font Software without prior written
authorization from the GNOME Foundation or Bitstream Inc., respectively.
For further information, contact: fonts at gnome dot org.

AMSFonts (v. 2.2) copyright

The PostScript Type 1 implementation of the AMSFonts produced by and
previously distributed by Blue Sky Research and Y&Y, Inc. are now freely
available for general use. This has been accomplished through the
cooperation
of a consortium of scientific publishers with Blue Sky Research and Y&Y.
Members of this consortium include:

Elsevier Science IBM Corporation Society for Industrial and Applied
Mathematics (SIAM) Springer-Verlag American Mathematical Society (AMS)

In order to assure the authenticity of these fonts, copyright will be
held by
the American Mathematical Society. This is not meant to restrict in any way
the legitimate use of the fonts, such as (but not limited to) electronic
distribution of documents containing these fonts, inclusion of these fonts
into other public domain or commercial font collections or computer
applications, use of the outline data to create derivative fonts and/or
faces, etc. However, the AMS does require that the AMS copyright notice be
removed from any derivative versions of the fonts which have been altered in
any way. In addition, to ensure the fidelity of TeX documents using Computer
Modern fonts, Professor Donald Knuth, creator of the Computer Modern faces,
has requested that any alterations which yield different font metrics be
given a different name.

$Id$
~~~~


## lunasvg

- Upstream: https://github.com/sammycage/lunasvg
- Version: 3.5.0 (commit `83c58df8103dc7dca423dfd824992af94d49bed6`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/lunasvg` (recipe `lunasvg-3.5.0-v1`, tracked source).
  Each file is pinned by its own digest in the recipe.
- Licence: MIT (recipe: `MIT`).
- Used by: `arken_fmt_svg_v1` (SVG rendering).
- Compiled: ten units; system fonts are never loaded.
- Modified: yes, 13 exact-file replacements.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/include/lunasvg.h` (sha256 `6d0024d980c3c27f2ae578065c10af253e8af00b0d98728ec815368a938bfa68`) replaces `include/lunasvg.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/graphics.cpp` (sha256 `9a79a5503cc768780a2883b4a00311536cc39869930b616ebf74961c9cc844c3`) replaces `source/graphics.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/graphics.h` (sha256 `6683c1b69a05677c5a0e1c0de04fcd6424c14ae6538e4b43e44df5f82d4b47be`) replaces `source/graphics.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/lunasvg.cpp` (sha256 `079fb754a278431b40ccd4b5b271538d6f49060e37a255aa3e2c835b2e62f908`) replaces `source/lunasvg.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgelement.cpp` (sha256 `6277a86440c9cd05f66344ca68d5dbb6883f2bf08f1653075ecbe21c2773f22d`) replaces `source/svgelement.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgelement.h` (sha256 `b7915d72669148baa9adb0c8cf5ee1bafdef25c74661e5681e7787124cfddadb`) replaces `source/svgelement.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svggeometryelement.cpp` (sha256 `c717d7d20cac833a65bef55b4e0a2d4c69f68884475ee0ca4c9f8a91cf036a1e`) replaces `source/svggeometryelement.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svglayoutstate.cpp` (sha256 `934365e0983d192c8e1f327dfc22b2c2f4cdc796fdad52d29feb5a8dface2403`) replaces `source/svglayoutstate.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgpaintelement.cpp` (sha256 `63ec610ecb6c70aea9ccea9b0a00c83c57b45e9009db3b365032760bc4d4c0d1`) replaces `source/svgpaintelement.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgparser.cpp` (sha256 `be0d3b4915c84aa8d4dd953c99a6be2a7b0694ea8cd3c734659be06066d3a50c`) replaces `source/svgparser.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgproperty.cpp` (sha256 `95446c53c4b662f1ed06eaebd68542f0fe23ab6716514312f7620e6096765b09`) replaces `source/svgproperty.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgrenderstate.cpp` (sha256 `e6fd31f237abe46afa1b87b756681a2d4dcc54e319fd7974d8be3389d2d2a19e`) replaces `source/svgrenderstate.cpp`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/lunasvg-3.5.0/source/svgrenderstate.h` (sha256 `9e64e56d61d7a3788cb284f4f6d0f472c226724a844912fe51352821fb4aa8c8`) replaces `source/svgrenderstate.h`.

`LICENSE` (sha256 `e008ab9f8b36ec517cc47be20e776e68d69f5ba75f8f774d506ae4696d0e50c4`):

~~~~text
MIT License

Copyright (c) 2020-2025 Samuel Ugochukwu <sammycageagle@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
~~~~


## plutovg

- Upstream: https://github.com/sammycage/plutovg
- Version: 1.3.3 (commit `bbd91f0d06a71491691b36330f29dffa4af87ccf`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/plutovg` (recipe `plutovg-1.3.3-v1`, tracked source).
  Each file is pinned by its own digest in the recipe.
- Licence: MIT AND FTL (recipe: `MIT AND FTL`).
- Note: `source/plutovg-ft-*` is derived from FreeType and is under the FreeType Project License (FTL), which requires the documentation of a binary to say so: **Portions of this software are copyright (C) 1996-2014 The FreeType Project (www.freetype.org). All rights reserved.** plutovg also bundles `stb_image`, `stb_image_write` and `stb_truetype` headers (MIT or Unlicense, Copyright (c) 2017 Sean Barrett; text under [stb](#stb_image-and-stb_image_write)). The recipe's `MIT AND FTL` does not name them separately.
- Used by: `arken_fmt_svg_v1` (vector rasteriser for lunasvg).
- Compiled: 11 units.
- Modified: yes, seven exact-file replacements.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-blend.c` (sha256 `8edd830792369fcbfe9afcf1f2a01a3326e05b650db08cd315d6868e077b3557`) replaces `source/plutovg-blend.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-font.c` (sha256 `a802ac593d77d6109d6559ffce8915f0b11d0901983989ca043795ec66f415f7`) replaces `source/plutovg-font.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-ft-raster.c` (sha256 `60402d64e77a8a73441e15fdeeb8f0b7f500fddf5005d6014daebfa1173bc400`) replaces `source/plutovg-ft-raster.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-ft-stroker.c` (sha256 `e61d1c4d661b1766af951493ba1b583cc7c3e90b2fb05edd05fab9c022fec909`) replaces `source/plutovg-ft-stroker.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-path.c` (sha256 `33197e81061b9bd022d502a97a54e563413c096e1c1c8606ec94a953d91bb00b`) replaces `source/plutovg-path.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-rasterize.c` (sha256 `91f661d4becbf0dddd8316aea2d76fa4f5e7cb191d39798cff81167a17afaf56`) replaces `source/plutovg-rasterize.c`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/plutovg-1.3.3/source/plutovg-surface.c` (sha256 `73cc264a7c59ada813ea3afcf227f2adeeeef8dc2adafce3ec62d37638156765`) replaces `source/plutovg-surface.c`.

`LICENSE` (sha256 `a55d1e78eaf75779c336b4ba061e74aae56a21195d234474fb24a398935d6ce1`):

~~~~text
MIT License

Copyright (c) 2020-2026 Samuel Ugochukwu <sammycageagle@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
~~~~

`source/FTL.TXT` (sha256 `e60d07dfb2c5264f9f405fa52bf0d4f85429dd9ae1bc2ffcff8af1924ef720d1`):

~~~~text
                    The FreeType Project LICENSE
                    ----------------------------

                            2006-Jan-27

                    Copyright 1996-2002, 2006 by
          David Turner, Robert Wilhelm, and Werner Lemberg



Introduction
============

  The FreeType  Project is distributed in  several archive packages;
  some of them may contain, in addition to the FreeType font engine,
  various tools and  contributions which rely on, or  relate to, the
  FreeType Project.

  This  license applies  to all  files found  in such  packages, and
  which do not  fall under their own explicit  license.  The license
  affects  thus  the  FreeType   font  engine,  the  test  programs,
  documentation and makefiles, at the very least.

  This  license   was  inspired  by  the  BSD,   Artistic,  and  IJG
  (Independent JPEG  Group) licenses, which  all encourage inclusion
  and  use of  free  software in  commercial  and freeware  products
  alike.  As a consequence, its main points are that:

    o We don't promise that this software works. However, we will be
      interested in any kind of bug reports. (`as is' distribution)

    o You can  use this software for whatever you  want, in parts or
      full form, without having to pay us. (`royalty-free' usage)

    o You may not pretend that  you wrote this software.  If you use
      it, or  only parts of it,  in a program,  you must acknowledge
      somewhere  in  your  documentation  that  you  have  used  the
      FreeType code. (`credits')

  We  specifically  permit  and  encourage  the  inclusion  of  this
  software, with  or without modifications,  in commercial products.
  We  disclaim  all warranties  covering  The  FreeType Project  and
  assume no liability related to The FreeType Project.


  Finally,  many  people  asked  us  for  a  preferred  form  for  a
  credit/disclaimer to use in compliance with this license.  We thus
  encourage you to use the following text:

   """
    Portions of this software are copyright � <year> The FreeType
    Project (www.freetype.org).  All rights reserved.
   """

  Please replace <year> with the value from the FreeType version you
  actually use.


Legal Terms
===========

0. Definitions
--------------

  Throughout this license,  the terms `package', `FreeType Project',
  and  `FreeType  archive' refer  to  the  set  of files  originally
  distributed  by the  authors  (David Turner,  Robert Wilhelm,  and
  Werner Lemberg) as the `FreeType Project', be they named as alpha,
  beta or final release.

  `You' refers to  the licensee, or person using  the project, where
  `using' is a generic term including compiling the project's source
  code as  well as linking it  to form a  `program' or `executable'.
  This  program is  referred to  as  `a program  using the  FreeType
  engine'.

  This  license applies  to all  files distributed  in  the original
  FreeType  Project,   including  all  source   code,  binaries  and
  documentation,  unless  otherwise  stated   in  the  file  in  its
  original, unmodified form as  distributed in the original archive.
  If you are  unsure whether or not a particular  file is covered by
  this license, you must contact us to verify this.

  The FreeType  Project is copyright (C) 1996-2000  by David Turner,
  Robert Wilhelm, and Werner Lemberg.  All rights reserved except as
  specified below.

1. No Warranty
--------------

  THE FREETYPE PROJECT  IS PROVIDED `AS IS' WITHOUT  WARRANTY OF ANY
  KIND, EITHER  EXPRESS OR IMPLIED,  INCLUDING, BUT NOT  LIMITED TO,
  WARRANTIES  OF  MERCHANTABILITY   AND  FITNESS  FOR  A  PARTICULAR
  PURPOSE.  IN NO EVENT WILL ANY OF THE AUTHORS OR COPYRIGHT HOLDERS
  BE LIABLE  FOR ANY DAMAGES CAUSED  BY THE USE OR  THE INABILITY TO
  USE, OF THE FREETYPE PROJECT.

2. Redistribution
-----------------

  This  license  grants  a  worldwide, royalty-free,  perpetual  and
  irrevocable right  and license to use,  execute, perform, compile,
  display,  copy,   create  derivative  works   of,  distribute  and
  sublicense the  FreeType Project (in  both source and  object code
  forms)  and  derivative works  thereof  for  any  purpose; and  to
  authorize others  to exercise  some or all  of the  rights granted
  herein, subject to the following conditions:

    o Redistribution of  source code  must retain this  license file
      (`FTL.TXT') unaltered; any  additions, deletions or changes to
      the original  files must be clearly  indicated in accompanying
      documentation.   The  copyright   notices  of  the  unaltered,
      original  files must  be  preserved in  all  copies of  source
      files.

    o Redistribution in binary form must provide a  disclaimer  that
      states  that  the software is based in part of the work of the
      FreeType Team,  in  the  distribution  documentation.  We also
      encourage you to put an URL to the FreeType web page  in  your
      documentation, though this isn't mandatory.

  These conditions  apply to any  software derived from or  based on
  the FreeType Project,  not just the unmodified files.   If you use
  our work, you  must acknowledge us.  However, no  fee need be paid
  to us.

3. Advertising
--------------

  Neither the  FreeType authors and  contributors nor you  shall use
  the name of the  other for commercial, advertising, or promotional
  purposes without specific prior written permission.

  We suggest,  but do not require, that  you use one or  more of the
  following phrases to refer  to this software in your documentation
  or advertising  materials: `FreeType Project',  `FreeType Engine',
  `FreeType library', or `FreeType Distribution'.

  As  you have  not signed  this license,  you are  not  required to
  accept  it.   However,  as  the FreeType  Project  is  copyrighted
  material, only  this license, or  another one contracted  with the
  authors, grants you  the right to use, distribute,  and modify it.
  Therefore,  by  using,  distributing,  or modifying  the  FreeType
  Project, you indicate that you understand and accept all the terms
  of this license.

4. Contacts
-----------

  There are two mailing lists related to FreeType:

    o freetype@nongnu.org

      Discusses general use and applications of FreeType, as well as
      future and  wanted additions to the  library and distribution.
      If  you are looking  for support,  start in  this list  if you
      haven't found anything to help you in the documentation.

    o freetype-devel@nongnu.org

      Discusses bugs,  as well  as engine internals,  design issues,
      specific licenses, porting, etc.

  Our home page can be found at

    http://www.freetype.org
~~~~


## WOFF2

- Upstream: https://github.com/google/woff2
- Version: 1.0.2 (commit `1bccf208bca986e53a647dfe4811322adb06ecf8`).
- Pinned source: vendored in `sdk/arken_sdk_dev/third_party/woff2` (recipe `woff2-1.0.2-v1`, tracked source).
  Source-tree identity `0fb26680378881d8dd74b95f1a22d891ef61f29249c65b0915888c163890ec34`.
- Licence: MIT (recipe: `MIT`).
- Used by: `arken_fmt_woff2_v1` (WOFF2 fonts).
- Compiled: ten library units.
- Modified: yes, 13 exact-file replacements: upstream `master` at commit `116d85cea28f27754acda0d0469ff8c0cc92e593` plus local fixes listed in `capsule/arken_fmt_woff2_v1/NOTES.md`.
- Replacement files:
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/include/woff2/output.h` (sha256 `236c3ac960ffe371bff7b7c382a709d88396b9f9ae37927a28e9387112230fe1`) replaces `include/woff2/output.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/buffer.h` (sha256 `fea67790f387c5fa24c1753591ef8da6ee2eda6036882ceb357386184713c8ac`) replaces `src/buffer.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/font.cc` (sha256 `40bf7eed99ebc45ceae8cb9533a89e4bb8d8bd98bc8f23b1e7753037beb99419`) replaces `src/font.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/glyph.cc` (sha256 `ea87134e1bf3756f6ebaae0d946a870bd9dd3756db569985de3954db634ae1b9`) replaces `src/glyph.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/glyph.h` (sha256 `d23b465aa8bccff3b0b72f79ea7b2fed119e950db1dbfbec8be18a6b1c69d817`) replaces `src/glyph.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/normalize.cc` (sha256 `21802a0fa0b89e18c63b6accda16bfeda8d4084a7a3b71496282328db322735d`) replaces `src/normalize.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/store_bytes.h` (sha256 `7476497ffd5a0d10b6cfaa7e99282d88621f992d79977f8e486d184fee67395f`) replaces `src/store_bytes.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/transform.cc` (sha256 `94dac0e7bc140d26483372964826429c6500a404432191541104fd78bd1cb87a`) replaces `src/transform.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/woff2_common.cc` (sha256 `f37311e6f107466e4a80591d1a317061fb1e49135f2946a40c96e30b4dd1d4e3`) replaces `src/woff2_common.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/woff2_common.h` (sha256 `5b432b77a24872bce08dc1284ccb355e8c32a5adf1316ad0f33a8edaeeb87af0`) replaces `src/woff2_common.h`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/woff2_dec.cc` (sha256 `805ef6cda468e2c4ca898d3f56bf666001bc70fc7aa9eb0e68d1379630e9e594`) replaces `src/woff2_dec.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/woff2_enc.cc` (sha256 `fe8c1159875617ab9a4204896a64e2fa4367a31d353474c805c81beeb0168f64`) replaces `src/woff2_enc.cc`.
  - `sdk/arken_sdk_dev/external_packages/recipes/patches/generated/woff2-1.0.2/src/woff2_out.cc` (sha256 `b1d31d83acf89c62596cffb70c7e24d6becd738620ed930fdd93868588fa2f75`) replaces `src/woff2_out.cc`.

`LICENSE` (sha256 `d42a3e363d99da22b860ab760faa37dfa9781d74c9f3ed634d05109081616513`):

~~~~text
Copyright (c) 2013-2017 by the WOFF2 Authors.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
~~~~

## Embedded data and test fixtures

A search of every file under `capsule/` for copyright and licence headers found no third-party
source file: capsule code is first-party. These capsules embed data derived from other works.

### Unicode data

- `capsule/arken_fmt_json_v1/src/identifier_ranges.hpp`: code point ranges computed from the Unicode
  15.1.0 general categories through Python's `unicodedata`.
- `capsule/arken_fmt_biblio_v1/src/accents.inc`: letter compositions from the decomposition mappings
  of the Unicode Character Database.
- Licence: the Unicode License (the JSON capsule's notes name version 3), a permissive licence that
  requires its copyright and permission notice to accompany copies of the data.
- The text below is the copy distributed as `LICENSE-UNICODE` in the crates.io package `unicode-ident`
  1.0.18, because https://www.unicode.org/license.txt was not reachable when this file was
  prepared. Its copyright years are that copy's; compare it with the original before a release.

~~~~text
UNICODE LICENSE V3

COPYRIGHT AND PERMISSION NOTICE

Copyright © 1991-2023 Unicode, Inc.

NOTICE TO USER: Carefully read the following legal agreement. BY
DOWNLOADING, INSTALLING, COPYING OR OTHERWISE USING DATA FILES, AND/OR
SOFTWARE, YOU UNEQUIVOCALLY ACCEPT, AND AGREE TO BE BOUND BY, ALL OF THE
TERMS AND CONDITIONS OF THIS AGREEMENT. IF YOU DO NOT AGREE, DO NOT
DOWNLOAD, INSTALL, COPY, DISTRIBUTE OR USE THE DATA FILES OR SOFTWARE.

Permission is hereby granted, free of charge, to any person obtaining a
copy of data files and any associated documentation (the "Data Files") or
software and any associated documentation (the "Software") to deal in the
Data Files or Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, and/or sell
copies of the Data Files or Software, and to permit persons to whom the
Data Files or Software are furnished to do so, provided that either (a)
this copyright and permission notice appear with all copies of the Data
Files or Software, or (b) this copyright and permission notice appear in
associated Documentation.

THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF
THIRD PARTY RIGHTS.

IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS INCLUDED IN THIS NOTICE
BE LIABLE FOR ANY CLAIM, OR ANY SPECIAL INDIRECT OR CONSEQUENTIAL DAMAGES,
OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THE DATA
FILES OR SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall
not be used in advertising or otherwise to promote the sale, use or other
dealings in these Data Files or Software without prior written
authorization of the copyright holder.
~~~~

### Character set tables

- `capsule/arken_document_extraction_v1/src/code_pages.inc`, `capsule/arken_fmt_fb2_v1/src/tables.inc`,
  `capsule/arken_fmt_msg_v1/src/code_pages.inc`, the code page tables of `arken_fmt_dbf_v1`, `arken_fmt_xls_v1` and
  `arken_fmt_tnef_v1`, and `capsule/arken_fmt_textenc_v1/src/tables.inc` and `names.inc`: byte-to-character
  mappings computed by running the codecs of CPython. No CPython source text is included.
- HTML character names (`entities.inc` in `arken_fmt_eml_v1`, `arken_fmt_mobi_v1` and
  `arken_fmt_tablemarkup_v1`, and a table in `arken_fmt_fb2_v1`) are the names of the HTML 4.01 and HTML5
  specifications; the last capsule's list was generated from Python's `html.entities.html5`.
- `capsule/arken_fmt_textenc_v1/src/models.inc`: letter-pair and character statistics computed from Django's
  translation catalogues (BSD-3-Clause), the Universal Declaration of Human Rights as published in
  wooorm/udhr (MIT) and stopwords-iso (MIT), as its notes state. Only numbers are stored.

### X11 colour names

`capsule/arken_fmt_legacyimg_v1/src/x11_colors.hpp` holds the names and values of the X Consortium
`rgb.txt`. The notice of the X.Org `rgb` application, which distributes that file, quoted from the
Debian and Ubuntu package `x11-xserver-utils`:

~~~~text
Copyright 1985, 1989, 1998  The Open Group

Permission to use, copy, modify, distribute, and sell this software and its
documentation for any purpose is hereby granted without fee, provided that
the above copyright notice appear in all copies and that both that
copyright notice and this permission notice appear in supporting
documentation.

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE OPEN GROUP BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of The Open Group shall
not be used in advertising or otherwise to promote the sale, use or
other dealings in this Software without prior written authorization
from The Open Group.

Copyright (c) 1994, 2008, Oracle and/or its affiliates. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
~~~~

### Adobe font metrics and glyph names

`capsule/arken_fmt_pdfw_v1/src/afm_widths.inc` holds advance widths taken from the Adobe Core 14 AFM files.
Its header:

~~~~text
Advance widths (1/1000 em) of the PDF standard text fonts in WinAnsiEncoding, 0 = undefined code.
MODIFIED DERIVATIVE of the Adobe Core 14 AFM files: only the WX values, re-indexed by WinAnsi code.
Copyright (c) 1985, 1987, 1989, 1990, 1993, 1997 Adobe Systems Incorporated.  All Rights Reserved.
Copyright (c) 1985, 1987, 1989, 1990, 1997 Adobe Systems Incorporated.  All Rights Reserved.
Copyright (c) 1989, 1990, 1991, 1992, 1993, 1997 Adobe Systems Incorporated.  All Rights Reserved.
Copyright (c) 1989, 1990, 1991, 1993, 1997 Adobe Systems Incorporated.  All Rights Reserved.

This file and the 14 PostScript(R) AFM files it accompanies may be used, copied,
and distributed for any purpose and without charge, with or without modification,
provided that all copyright notices are retained; that the AFM files are not
distributed without this file; that all modifications to this file or any of
the AFM files are prominently noted in the modified file(s); and that this
paragraph is not modified. Adobe Systems has no responsibility or obligation
to support the use of the AFM files.
~~~~

`capsule/arken_fmt_pdf_v1/src/glyph_data.inc` holds the names and code points of the Adobe Glyph List and
the ZapfDingbats list (Adobe, BSD-3-Clause), encodings from ISO 32000-1 Annex D and advances from the same AFM
files. Its header names the sources without the Adobe notice, which is quoted here from the glyph list as
distributed in fontTools 4.60.1 (`fontTools/agl.py`):

~~~~text
Copyright 2002-2019 Adobe (http://www.adobe.com/).

Redistribution and use in source and binary forms, with or
without modification, are permitted provided that the
following conditions are met:

Redistributions of source code must retain the above
copyright notice, this list of conditions and the following
disclaimer.

Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials
provided with the distribution.

Neither the name of Adobe nor the names of its contributors
may be used to endorse or promote products derived from this
software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
~~~~

### Test fixtures and samples

Small files that the tests, and some registry samples, embed. They were made for this project by
running other software on synthetic input, as each file's header or generator script says: FFmpeg,
TwoLAME, opencore-amr and vo-amrwbenc (audio), Pillow and the OpenEXR library (images), pyarrow
(Parquet), the zip, 7-Zip, xz, bzip2, lz4, zstd, tar and brotli tools (archives). No third-party
sample file was found. `capsule/arken_fmt_textenc_v1/tests/oracle.inc` (test only) contains articles 1 to 5 of the
Universal Declaration of Human Rights in several languages. Corpora named in the notes are not in the
repository.

## Shared licence texts

### Apache License, version 2.0

Used by the components above whose entry says Apache-2.0. `sdk/arken_sdk_dev/third_party/alac/LICENSE` (sha256 `a337314dd82d26791112c1e5a85725b2eb92f5b7e6f9102fa4eaa2903f77518f`):

~~~~text
Apache License

Version 2.0, January 2004

http://www.apache.org/licenses/

TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

1. Definitions.

"License" shall mean the terms and conditions for use, reproduction, and distribution as defined by Sections 1 through 9 of this document.

"Licensor" shall mean the copyright owner or entity authorized by the copyright owner that is granting the License.

"Legal Entity" shall mean the union of the acting entity and all other entities that control, are controlled by, or are under common control with that entity. For the purposes of this definition, "control" means (i) the power, direct or indirect, to cause the direction or management of such entity, whether by contract or otherwise, or (ii) ownership of fifty percent (50%) or more of the outstanding shares, or (iii) beneficial ownership of such entity.

"You" (or "Your") shall mean an individual or Legal Entity exercising permissions granted by this License.

"Source" form shall mean the preferred form for making modifications, including but not limited to software source code, documentation source, and configuration files.

"Object" form shall mean any form resulting from mechanical transformation or translation of a Source form, including but not limited to compiled object code, generated documentation, and conversions to other media types.

"Work" shall mean the work of authorship, whether in Source or Object form, made available under the License, as indicated by a copyright notice that is included in or attached to the work (an example is provided in the Appendix below).

"Derivative Works" shall mean any work, whether in Source or Object form, that is based on (or derived from) the Work and for which the editorial revisions, annotations, elaborations, or other modifications represent, as a whole, an original work of authorship. For the purposes of this License, Derivative Works shall not include works that remain separable from, or merely link (or bind by name) to the interfaces of, the Work and Derivative Works thereof.

"Contribution" shall mean any work of authorship, including the original version of the Work and any modifications or additions to that Work or Derivative Works thereof, that is intentionally submitted to Licensor for inclusion in the Work by the copyright owner or by an individual or Legal Entity authorized to submit on behalf of the copyright owner. For the purposes of this definition, "submitted" means any form of electronic, verbal, or written communication sent to the Licensor or its representatives, including but not limited to communication on electronic mailing lists, source code control systems, and issue tracking systems that are managed by, or on behalf of, the Licensor for the purpose of discussing and improving the Work, but excluding communication that is conspicuously marked or otherwise designated in writing by the copyright owner as "Not a Contribution."

"Contributor" shall mean Licensor and any individual or Legal Entity on behalf of whom a Contribution has been received by Licensor and subsequently incorporated within the Work.

2. Grant of Copyright License. Subject to the terms and conditions of this License, each Contributor hereby grants to You a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable copyright license to reproduce, prepare Derivative Works of, publicly display, publicly perform, sublicense, and distribute the Work and such Derivative Works in Source or Object form.

3. Grant of Patent License. Subject to the terms and conditions of this License, each Contributor hereby grants to You a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable (except as stated in this section) patent license to make, have made, use, offer to sell, sell, import, and otherwise transfer the Work, where such license applies only to those patent claims licensable by such Contributor that are necessarily infringed by their Contribution(s) alone or by combination of their Contribution(s) with the Work to which such Contribution(s) was submitted. If You institute patent litigation against any entity (including a cross-claim or counterclaim in a lawsuit) alleging that the Work or a Contribution incorporated within the Work constitutes direct or contributory patent infringement, then any patent licenses granted to You under this License for that Work shall terminate as of the date such litigation is filed.

4. Redistribution. You may reproduce and distribute copies of the Work or Derivative Works thereof in any medium, with or without modifications, and in Source or Object form, provided that You meet the following conditions:

You must give any other recipients of the Work or Derivative Works a copy of this License; and

You must cause any modified files to carry prominent notices stating that You changed the files; and

You must retain, in the Source form of any Derivative Works that You distribute, all copyright, patent, trademark, and attribution notices from the Source form of the Work, excluding those notices that do not pertain to any part of the Derivative Works; and

If the Work includes a "NOTICE" text file as part of its distribution, then any Derivative Works that You distribute must include a readable copy of the attribution notices contained within such NOTICE file, excluding those notices that do not pertain to any part of the Derivative Works, in at least one of the following places: within a NOTICE text file distributed as part of the Derivative Works; within the Source form or documentation, if provided along with the Derivative Works; or, within a display generated by the Derivative Works, if and wherever such third-party notices normally appear. The contents of the NOTICE file are for informational purposes only and do not modify the License. You may add Your own attribution notices within Derivative Works that You distribute, alongside or as an addendum to the NOTICE text from the Work, provided that such additional attribution notices cannot be construed as modifying the License. You may add Your own copyright statement to Your modifications and may provide additional or different license terms and conditions for use, reproduction, or distribution of Your modifications, or for any such Derivative Works as a whole, provided Your use, reproduction, and distribution of the Work otherwise complies with the conditions stated in this License.

5. Submission of Contributions. Unless You explicitly state otherwise, any Contribution intentionally submitted for inclusion in the Work by You to the Licensor shall be under the terms and conditions of this License, without any additional terms or conditions. Notwithstanding the above, nothing herein shall supersede or modify the terms of any separate license agreement you may have executed with Licensor regarding such Contributions.

6. Trademarks. This License does not grant permission to use the trade names, trademarks, service marks, or product names of the Licensor, except as required for reasonable and customary use in describing the origin of the Work and reproducing the content of the NOTICE file.

7. Disclaimer of Warranty. Unless required by applicable law or agreed to in writing, Licensor provides the Work (and each Contributor provides its Contributions) on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied, including, without limitation, any warranties or conditions of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A PARTICULAR PURPOSE. You are solely responsible for determining the appropriateness of using or redistributing the Work and assume any risks associated with Your exercise of permissions under this License.

8. Limitation of Liability. In no event and under no legal theory, whether in tort (including negligence), contract, or otherwise, unless required by applicable law (such as deliberate and grossly negligent acts) or agreed to in writing, shall any Contributor be liable to You for damages, including any direct, indirect, special, incidental, or consequential damages of any character arising as a result of this License or out of the use or inability to use the Work (including but not limited to damages for loss of goodwill, work stoppage, computer failure or malfunction, or any and all other commercial damages or losses), even if such Contributor has been advised of the possibility of such damages.

9. Accepting Warranty or Additional Liability. While redistributing the Work or Derivative Works thereof, You may choose to offer, and charge a fee for, acceptance of support, warranty, indemnity, or other liability obligations and/or rights consistent with this License. However, in accepting such obligations, You may act only on Your own behalf and on Your sole responsibility, not on behalf of any other Contributor, and only if You agree to indemnify, defend, and hold each Contributor harmless for any liability incurred by, or claims asserted against, such Contributor by reason of your accepting any such warranty or additional liability.
~~~~

### GNU Lesser General Public License, version 3 (libheif and libde265)

The complete `COPYING` file of libheif 1.23.7, verbatim. It contains the GNU LGPL
version 3, the GNU GPL version 3 that the LGPL incorporates by reference (LGPL-3.0 section 4
requires both to accompany the object code), and the MIT licence of libheif's sample
applications and wrappers (not compiled here). libde265's `COPYING` is the same file except
for its first two lines, quoted in the [libde265](#libde265) section.

`libheif-1.23.7/COPYING` (sha256 `fa81ce652315b013359d6e8e4744335f31a50c7c192907176d3632f78a3b4596`):

~~~~text
* The library `libheif` is distributed under the terms of the GNU Lesser General Public License.
* The sample applications and the Go and C++ wrappers are distributed under the terms of the MIT License.

License texts below and in the `COPYING` files of the corresponding subfolders.

----------------------------------------------------------------------

                   GNU LESSER GENERAL PUBLIC LICENSE
                       Version 3, 29 June 2007

 Copyright (C) 2007 Free Software Foundation, Inc. <http://fsf.org/>
 Everyone is permitted to copy and distribute verbatim copies
 of this license document, but changing it is not allowed.


  This version of the GNU Lesser General Public License incorporates
the terms and conditions of version 3 of the GNU General Public
License, supplemented by the additional permissions listed below.

  0. Additional Definitions.

  As used herein, "this License" refers to version 3 of the GNU Lesser
General Public License, and the "GNU GPL" refers to version 3 of the GNU
General Public License.

  "The Library" refers to a covered work governed by this License,
other than an Application or a Combined Work as defined below.

  An "Application" is any work that makes use of an interface provided
by the Library, but which is not otherwise based on the Library.
Defining a subclass of a class defined by the Library is deemed a mode
of using an interface provided by the Library.

  A "Combined Work" is a work produced by combining or linking an
Application with the Library.  The particular version of the Library
with which the Combined Work was made is also called the "Linked
Version".

  The "Minimal Corresponding Source" for a Combined Work means the
Corresponding Source for the Combined Work, excluding any source code
for portions of the Combined Work that, considered in isolation, are
based on the Application, and not on the Linked Version.

  The "Corresponding Application Code" for a Combined Work means the
object code and/or source code for the Application, including any data
and utility programs needed for reproducing the Combined Work from the
Application, but excluding the System Libraries of the Combined Work.

  1. Exception to Section 3 of the GNU GPL.

  You may convey a covered work under sections 3 and 4 of this License
without being bound by section 3 of the GNU GPL.

  2. Conveying Modified Versions.

  If you modify a copy of the Library, and, in your modifications, a
facility refers to a function or data to be supplied by an Application
that uses the facility (other than as an argument passed when the
facility is invoked), then you may convey a copy of the modified
version:

   a) under this License, provided that you make a good faith effort to
   ensure that, in the event an Application does not supply the
   function or data, the facility still operates, and performs
   whatever part of its purpose remains meaningful, or

   b) under the GNU GPL, with none of the additional permissions of
   this License applicable to that copy.

  3. Object Code Incorporating Material from Library Header Files.

  The object code form of an Application may incorporate material from
a header file that is part of the Library.  You may convey such object
code under terms of your choice, provided that, if the incorporated
material is not limited to numerical parameters, data structure
layouts and accessors, or small macros, inline functions and templates
(ten or fewer lines in length), you do both of the following:

   a) Give prominent notice with each copy of the object code that the
   Library is used in it and that the Library and its use are
   covered by this License.

   b) Accompany the object code with a copy of the GNU GPL and this license
   document.

  4. Combined Works.

  You may convey a Combined Work under terms of your choice that,
taken together, effectively do not restrict modification of the
portions of the Library contained in the Combined Work and reverse
engineering for debugging such modifications, if you also do each of
the following:

   a) Give prominent notice with each copy of the Combined Work that
   the Library is used in it and that the Library and its use are
   covered by this License.

   b) Accompany the Combined Work with a copy of the GNU GPL and this license
   document.

   c) For a Combined Work that displays copyright notices during
   execution, include the copyright notice for the Library among
   these notices, as well as a reference directing the user to the
   copies of the GNU GPL and this license document.

   d) Do one of the following:

       0) Convey the Minimal Corresponding Source under the terms of this
       License, and the Corresponding Application Code in a form
       suitable for, and under terms that permit, the user to
       recombine or relink the Application with a modified version of
       the Linked Version to produce a modified Combined Work, in the
       manner specified by section 6 of the GNU GPL for conveying
       Corresponding Source.

       1) Use a suitable shared library mechanism for linking with the
       Library.  A suitable mechanism is one that (a) uses at run time
       a copy of the Library already present on the user's computer
       system, and (b) will operate properly with a modified version
       of the Library that is interface-compatible with the Linked
       Version.

   e) Provide Installation Information, but only if you would otherwise
   be required to provide such information under section 6 of the
   GNU GPL, and only to the extent that such information is
   necessary to install and execute a modified version of the
   Combined Work produced by recombining or relinking the
   Application with a modified version of the Linked Version. (If
   you use option 4d0, the Installation Information must accompany
   the Minimal Corresponding Source and Corresponding Application
   Code. If you use option 4d1, you must provide the Installation
   Information in the manner specified by section 6 of the GNU GPL
   for conveying Corresponding Source.)

  5. Combined Libraries.

  You may place library facilities that are a work based on the
Library side by side in a single library together with other library
facilities that are not Applications and are not covered by this
License, and convey such a combined library under terms of your
choice, if you do both of the following:

   a) Accompany the combined library with a copy of the same work based
   on the Library, uncombined with any other library facilities,
   conveyed under the terms of this License.

   b) Give prominent notice with the combined library that part of it
   is a work based on the Library, and explaining where to find the
   accompanying uncombined form of the same work.

  6. Revised Versions of the GNU Lesser General Public License.

  The Free Software Foundation may publish revised and/or new versions
of the GNU Lesser General Public License from time to time. Such new
versions will be similar in spirit to the present version, but may
differ in detail to address new problems or concerns.

  Each version is given a distinguishing version number. If the
Library as you received it specifies that a certain numbered version
of the GNU Lesser General Public License "or any later version"
applies to it, you have the option of following the terms and
conditions either of that published version or of any later version
published by the Free Software Foundation. If the Library as you
received it does not specify a version number of the GNU Lesser
General Public License, you may choose any version of the GNU Lesser
General Public License ever published by the Free Software Foundation.

  If the Library as you received it specifies that a proxy can decide
whether future versions of the GNU Lesser General Public License shall
apply, that proxy's public statement of acceptance of any version is
permanent authorization for you to choose that version for the
Library.

----------------------------------------------------------------------

                    GNU GENERAL PUBLIC LICENSE
                       Version 3, 29 June 2007

 Copyright (C) 2007 Free Software Foundation, Inc. <http://fsf.org/>
 Everyone is permitted to copy and distribute verbatim copies
 of this license document, but changing it is not allowed.

                            Preamble

  The GNU General Public License is a free, copyleft license for
software and other kinds of works.

  The licenses for most software and other practical works are designed
to take away your freedom to share and change the works.  By contrast,
the GNU General Public License is intended to guarantee your freedom to
share and change all versions of a program--to make sure it remains free
software for all its users.  We, the Free Software Foundation, use the
GNU General Public License for most of our software; it applies also to
any other work released this way by its authors.  You can apply it to
your programs, too.

  When we speak of free software, we are referring to freedom, not
price.  Our General Public Licenses are designed to make sure that you
have the freedom to distribute copies of free software (and charge for
them if you wish), that you receive source code or can get it if you
want it, that you can change the software or use pieces of it in new
free programs, and that you know you can do these things.

  To protect your rights, we need to prevent others from denying you
these rights or asking you to surrender the rights.  Therefore, you have
certain responsibilities if you distribute copies of the software, or if
you modify it: responsibilities to respect the freedom of others.

  For example, if you distribute copies of such a program, whether
gratis or for a fee, you must pass on to the recipients the same
freedoms that you received.  You must make sure that they, too, receive
or can get the source code.  And you must show them these terms so they
know their rights.

  Developers that use the GNU GPL protect your rights with two steps:
(1) assert copyright on the software, and (2) offer you this License
giving you legal permission to copy, distribute and/or modify it.

  For the developers' and authors' protection, the GPL clearly explains
that there is no warranty for this free software.  For both users' and
authors' sake, the GPL requires that modified versions be marked as
changed, so that their problems will not be attributed erroneously to
authors of previous versions.

  Some devices are designed to deny users access to install or run
modified versions of the software inside them, although the manufacturer
can do so.  This is fundamentally incompatible with the aim of
protecting users' freedom to change the software.  The systematic
pattern of such abuse occurs in the area of products for individuals to
use, which is precisely where it is most unacceptable.  Therefore, we
have designed this version of the GPL to prohibit the practice for those
products.  If such problems arise substantially in other domains, we
stand ready to extend this provision to those domains in future versions
of the GPL, as needed to protect the freedom of users.

  Finally, every program is threatened constantly by software patents.
States should not allow patents to restrict development and use of
software on general-purpose computers, but in those that do, we wish to
avoid the special danger that patents applied to a free program could
make it effectively proprietary.  To prevent this, the GPL assures that
patents cannot be used to render the program non-free.

  The precise terms and conditions for copying, distribution and
modification follow.

                       TERMS AND CONDITIONS

  0. Definitions.

  "This License" refers to version 3 of the GNU General Public License.

  "Copyright" also means copyright-like laws that apply to other kinds of
works, such as semiconductor masks.

  "The Program" refers to any copyrightable work licensed under this
License.  Each licensee is addressed as "you".  "Licensees" and
"recipients" may be individuals or organizations.

  To "modify" a work means to copy from or adapt all or part of the work
in a fashion requiring copyright permission, other than the making of an
exact copy.  The resulting work is called a "modified version" of the
earlier work or a work "based on" the earlier work.

  A "covered work" means either the unmodified Program or a work based
on the Program.

  To "propagate" a work means to do anything with it that, without
permission, would make you directly or secondarily liable for
infringement under applicable copyright law, except executing it on a
computer or modifying a private copy.  Propagation includes copying,
distribution (with or without modification), making available to the
public, and in some countries other activities as well.

  To "convey" a work means any kind of propagation that enables other
parties to make or receive copies.  Mere interaction with a user through
a computer network, with no transfer of a copy, is not conveying.

  An interactive user interface displays "Appropriate Legal Notices"
to the extent that it includes a convenient and prominently visible
feature that (1) displays an appropriate copyright notice, and (2)
tells the user that there is no warranty for the work (except to the
extent that warranties are provided), that licensees may convey the
work under this License, and how to view a copy of this License.  If
the interface presents a list of user commands or options, such as a
menu, a prominent item in the list meets this criterion.

  1. Source Code.

  The "source code" for a work means the preferred form of the work
for making modifications to it.  "Object code" means any non-source
form of a work.

  A "Standard Interface" means an interface that either is an official
standard defined by a recognized standards body, or, in the case of
interfaces specified for a particular programming language, one that
is widely used among developers working in that language.

  The "System Libraries" of an executable work include anything, other
than the work as a whole, that (a) is included in the normal form of
packaging a Major Component, but which is not part of that Major
Component, and (b) serves only to enable use of the work with that
Major Component, or to implement a Standard Interface for which an
implementation is available to the public in source code form.  A
"Major Component", in this context, means a major essential component
(kernel, window system, and so on) of the specific operating system
(if any) on which the executable work runs, or a compiler used to
produce the work, or an object code interpreter used to run it.

  The "Corresponding Source" for a work in object code form means all
the source code needed to generate, install, and (for an executable
work) run the object code and to modify the work, including scripts to
control those activities.  However, it does not include the work's
System Libraries, or general-purpose tools or generally available free
programs which are used unmodified in performing those activities but
which are not part of the work.  For example, Corresponding Source
includes interface definition files associated with source files for
the work, and the source code for shared libraries and dynamically
linked subprograms that the work is specifically designed to require,
such as by intimate data communication or control flow between those
subprograms and other parts of the work.

  The Corresponding Source need not include anything that users
can regenerate automatically from other parts of the Corresponding
Source.

  The Corresponding Source for a work in source code form is that
same work.

  2. Basic Permissions.

  All rights granted under this License are granted for the term of
copyright on the Program, and are irrevocable provided the stated
conditions are met.  This License explicitly affirms your unlimited
permission to run the unmodified Program.  The output from running a
covered work is covered by this License only if the output, given its
content, constitutes a covered work.  This License acknowledges your
rights of fair use or other equivalent, as provided by copyright law.

  You may make, run and propagate covered works that you do not
convey, without conditions so long as your license otherwise remains
in force.  You may convey covered works to others for the sole purpose
of having them make modifications exclusively for you, or provide you
with facilities for running those works, provided that you comply with
the terms of this License in conveying all material for which you do
not control copyright.  Those thus making or running the covered works
for you must do so exclusively on your behalf, under your direction
and control, on terms that prohibit them from making any copies of
your copyrighted material outside their relationship with you.

  Conveying under any other circumstances is permitted solely under
the conditions stated below.  Sublicensing is not allowed; section 10
makes it unnecessary.

  3. Protecting Users' Legal Rights From Anti-Circumvention Law.

  No covered work shall be deemed part of an effective technological
measure under any applicable law fulfilling obligations under article
11 of the WIPO copyright treaty adopted on 20 December 1996, or
similar laws prohibiting or restricting circumvention of such
measures.

  When you convey a covered work, you waive any legal power to forbid
circumvention of technological measures to the extent such circumvention
is effected by exercising rights under this License with respect to
the covered work, and you disclaim any intention to limit operation or
modification of the work as a means of enforcing, against the work's
users, your or third parties' legal rights to forbid circumvention of
technological measures.

  4. Conveying Verbatim Copies.

  You may convey verbatim copies of the Program's source code as you
receive it, in any medium, provided that you conspicuously and
appropriately publish on each copy an appropriate copyright notice;
keep intact all notices stating that this License and any
non-permissive terms added in accord with section 7 apply to the code;
keep intact all notices of the absence of any warranty; and give all
recipients a copy of this License along with the Program.

  You may charge any price or no price for each copy that you convey,
and you may offer support or warranty protection for a fee.

  5. Conveying Modified Source Versions.

  You may convey a work based on the Program, or the modifications to
produce it from the Program, in the form of source code under the
terms of section 4, provided that you also meet all of these conditions:

    a) The work must carry prominent notices stating that you modified
    it, and giving a relevant date.

    b) The work must carry prominent notices stating that it is
    released under this License and any conditions added under section
    7.  This requirement modifies the requirement in section 4 to
    "keep intact all notices".

    c) You must license the entire work, as a whole, under this
    License to anyone who comes into possession of a copy.  This
    License will therefore apply, along with any applicable section 7
    additional terms, to the whole of the work, and all its parts,
    regardless of how they are packaged.  This License gives no
    permission to license the work in any other way, but it does not
    invalidate such permission if you have separately received it.

    d) If the work has interactive user interfaces, each must display
    Appropriate Legal Notices; however, if the Program has interactive
    interfaces that do not display Appropriate Legal Notices, your
    work need not make them do so.

  A compilation of a covered work with other separate and independent
works, which are not by their nature extensions of the covered work,
and which are not combined with it such as to form a larger program,
in or on a volume of a storage or distribution medium, is called an
"aggregate" if the compilation and its resulting copyright are not
used to limit the access or legal rights of the compilation's users
beyond what the individual works permit.  Inclusion of a covered work
in an aggregate does not cause this License to apply to the other
parts of the aggregate.

  6. Conveying Non-Source Forms.

  You may convey a covered work in object code form under the terms
of sections 4 and 5, provided that you also convey the
machine-readable Corresponding Source under the terms of this License,
in one of these ways:

    a) Convey the object code in, or embodied in, a physical product
    (including a physical distribution medium), accompanied by the
    Corresponding Source fixed on a durable physical medium
    customarily used for software interchange.

    b) Convey the object code in, or embodied in, a physical product
    (including a physical distribution medium), accompanied by a
    written offer, valid for at least three years and valid for as
    long as you offer spare parts or customer support for that product
    model, to give anyone who possesses the object code either (1) a
    copy of the Corresponding Source for all the software in the
    product that is covered by this License, on a durable physical
    medium customarily used for software interchange, for a price no
    more than your reasonable cost of physically performing this
    conveying of source, or (2) access to copy the
    Corresponding Source from a network server at no charge.

    c) Convey individual copies of the object code with a copy of the
    written offer to provide the Corresponding Source.  This
    alternative is allowed only occasionally and noncommercially, and
    only if you received the object code with such an offer, in accord
    with subsection 6b.

    d) Convey the object code by offering access from a designated
    place (gratis or for a charge), and offer equivalent access to the
    Corresponding Source in the same way through the same place at no
    further charge.  You need not require recipients to copy the
    Corresponding Source along with the object code.  If the place to
    copy the object code is a network server, the Corresponding Source
    may be on a different server (operated by you or a third party)
    that supports equivalent copying facilities, provided you maintain
    clear directions next to the object code saying where to find the
    Corresponding Source.  Regardless of what server hosts the
    Corresponding Source, you remain obligated to ensure that it is
    available for as long as needed to satisfy these requirements.

    e) Convey the object code using peer-to-peer transmission, provided
    you inform other peers where the object code and Corresponding
    Source of the work are being offered to the general public at no
    charge under subsection 6d.

  A separable portion of the object code, whose source code is excluded
from the Corresponding Source as a System Library, need not be
included in conveying the object code work.

  A "User Product" is either (1) a "consumer product", which means any
tangible personal property which is normally used for personal, family,
or household purposes, or (2) anything designed or sold for incorporation
into a dwelling.  In determining whether a product is a consumer product,
doubtful cases shall be resolved in favor of coverage.  For a particular
product received by a particular user, "normally used" refers to a
typical or common use of that class of product, regardless of the status
of the particular user or of the way in which the particular user
actually uses, or expects or is expected to use, the product.  A product
is a consumer product regardless of whether the product has substantial
commercial, industrial or non-consumer uses, unless such uses represent
the only significant mode of use of the product.

  "Installation Information" for a User Product means any methods,
procedures, authorization keys, or other information required to install
and execute modified versions of a covered work in that User Product from
a modified version of its Corresponding Source.  The information must
suffice to ensure that the continued functioning of the modified object
code is in no case prevented or interfered with solely because
modification has been made.

  If you convey an object code work under this section in, or with, or
specifically for use in, a User Product, and the conveying occurs as
part of a transaction in which the right of possession and use of the
User Product is transferred to the recipient in perpetuity or for a
fixed term (regardless of how the transaction is characterized), the
Corresponding Source conveyed under this section must be accompanied
by the Installation Information.  But this requirement does not apply
if neither you nor any third party retains the ability to install
modified object code on the User Product (for example, the work has
been installed in ROM).

  The requirement to provide Installation Information does not include a
requirement to continue to provide support service, warranty, or updates
for a work that has been modified or installed by the recipient, or for
the User Product in which it has been modified or installed.  Access to a
network may be denied when the modification itself materially and
adversely affects the operation of the network or violates the rules and
protocols for communication across the network.

  Corresponding Source conveyed, and Installation Information provided,
in accord with this section must be in a format that is publicly
documented (and with an implementation available to the public in
source code form), and must require no special password or key for
unpacking, reading or copying.

  7. Additional Terms.

  "Additional permissions" are terms that supplement the terms of this
License by making exceptions from one or more of its conditions.
Additional permissions that are applicable to the entire Program shall
be treated as though they were included in this License, to the extent
that they are valid under applicable law.  If additional permissions
apply only to part of the Program, that part may be used separately
under those permissions, but the entire Program remains governed by
this License without regard to the additional permissions.

  When you convey a copy of a covered work, you may at your option
remove any additional permissions from that copy, or from any part of
it.  (Additional permissions may be written to require their own
removal in certain cases when you modify the work.)  You may place
additional permissions on material, added by you to a covered work,
for which you have or can give appropriate copyright permission.

  Notwithstanding any other provision of this License, for material you
add to a covered work, you may (if authorized by the copyright holders of
that material) supplement the terms of this License with terms:

    a) Disclaiming warranty or limiting liability differently from the
    terms of sections 15 and 16 of this License; or

    b) Requiring preservation of specified reasonable legal notices or
    author attributions in that material or in the Appropriate Legal
    Notices displayed by works containing it; or

    c) Prohibiting misrepresentation of the origin of that material, or
    requiring that modified versions of such material be marked in
    reasonable ways as different from the original version; or

    d) Limiting the use for publicity purposes of names of licensors or
    authors of the material; or

    e) Declining to grant rights under trademark law for use of some
    trade names, trademarks, or service marks; or

    f) Requiring indemnification of licensors and authors of that
    material by anyone who conveys the material (or modified versions of
    it) with contractual assumptions of liability to the recipient, for
    any liability that these contractual assumptions directly impose on
    those licensors and authors.

  All other non-permissive additional terms are considered "further
restrictions" within the meaning of section 10.  If the Program as you
received it, or any part of it, contains a notice stating that it is
governed by this License along with a term that is a further
restriction, you may remove that term.  If a license document contains
a further restriction but permits relicensing or conveying under this
License, you may add to a covered work material governed by the terms
of that license document, provided that the further restriction does
not survive such relicensing or conveying.

  If you add terms to a covered work in accord with this section, you
must place, in the relevant source files, a statement of the
additional terms that apply to those files, or a notice indicating
where to find the applicable terms.

  Additional terms, permissive or non-permissive, may be stated in the
form of a separately written license, or stated as exceptions;
the above requirements apply either way.

  8. Termination.

  You may not propagate or modify a covered work except as expressly
provided under this License.  Any attempt otherwise to propagate or
modify it is void, and will automatically terminate your rights under
this License (including any patent licenses granted under the third
paragraph of section 11).

  However, if you cease all violation of this License, then your
license from a particular copyright holder is reinstated (a)
provisionally, unless and until the copyright holder explicitly and
finally terminates your license, and (b) permanently, if the copyright
holder fails to notify you of the violation by some reasonable means
prior to 60 days after the cessation.

  Moreover, your license from a particular copyright holder is
reinstated permanently if the copyright holder notifies you of the
violation by some reasonable means, this is the first time you have
received notice of violation of this License (for any work) from that
copyright holder, and you cure the violation prior to 30 days after
your receipt of the notice.

  Termination of your rights under this section does not terminate the
licenses of parties who have received copies or rights from you under
this License.  If your rights have been terminated and not permanently
reinstated, you do not qualify to receive new licenses for the same
material under section 10.

  9. Acceptance Not Required for Having Copies.

  You are not required to accept this License in order to receive or
run a copy of the Program.  Ancillary propagation of a covered work
occurring solely as a consequence of using peer-to-peer transmission
to receive a copy likewise does not require acceptance.  However,
nothing other than this License grants you permission to propagate or
modify any covered work.  These actions infringe copyright if you do
not accept this License.  Therefore, by modifying or propagating a
covered work, you indicate your acceptance of this License to do so.

  10. Automatic Licensing of Downstream Recipients.

  Each time you convey a covered work, the recipient automatically
receives a license from the original licensors, to run, modify and
propagate that work, subject to this License.  You are not responsible
for enforcing compliance by third parties with this License.

  An "entity transaction" is a transaction transferring control of an
organization, or substantially all assets of one, or subdividing an
organization, or merging organizations.  If propagation of a covered
work results from an entity transaction, each party to that
transaction who receives a copy of the work also receives whatever
licenses to the work the party's predecessor in interest had or could
give under the previous paragraph, plus a right to possession of the
Corresponding Source of the work from the predecessor in interest, if
the predecessor has it or can get it with reasonable efforts.

  You may not impose any further restrictions on the exercise of the
rights granted or affirmed under this License.  For example, you may
not impose a license fee, royalty, or other charge for exercise of
rights granted under this License, and you may not initiate litigation
(including a cross-claim or counterclaim in a lawsuit) alleging that
any patent claim is infringed by making, using, selling, offering for
sale, or importing the Program or any portion of it.

  11. Patents.

  A "contributor" is a copyright holder who authorizes use under this
License of the Program or a work on which the Program is based.  The
work thus licensed is called the contributor's "contributor version".

  A contributor's "essential patent claims" are all patent claims
owned or controlled by the contributor, whether already acquired or
hereafter acquired, that would be infringed by some manner, permitted
by this License, of making, using, or selling its contributor version,
but do not include claims that would be infringed only as a
consequence of further modification of the contributor version.  For
purposes of this definition, "control" includes the right to grant
patent sublicenses in a manner consistent with the requirements of
this License.

  Each contributor grants you a non-exclusive, worldwide, royalty-free
patent license under the contributor's essential patent claims, to
make, use, sell, offer for sale, import and otherwise run, modify and
propagate the contents of its contributor version.

  In the following three paragraphs, a "patent license" is any express
agreement or commitment, however denominated, not to enforce a patent
(such as an express permission to practice a patent or covenant not to
sue for patent infringement).  To "grant" such a patent license to a
party means to make such an agreement or commitment not to enforce a
patent against the party.

  If you convey a covered work, knowingly relying on a patent license,
and the Corresponding Source of the work is not available for anyone
to copy, free of charge and under the terms of this License, through a
publicly available network server or other readily accessible means,
then you must either (1) cause the Corresponding Source to be so
available, or (2) arrange to deprive yourself of the benefit of the
patent license for this particular work, or (3) arrange, in a manner
consistent with the requirements of this License, to extend the patent
license to downstream recipients.  "Knowingly relying" means you have
actual knowledge that, but for the patent license, your conveying the
covered work in a country, or your recipient's use of the covered work
in a country, would infringe one or more identifiable patents in that
country that you have reason to believe are valid.

  If, pursuant to or in connection with a single transaction or
arrangement, you convey, or propagate by procuring conveyance of, a
covered work, and grant a patent license to some of the parties
receiving the covered work authorizing them to use, propagate, modify
or convey a specific copy of the covered work, then the patent license
you grant is automatically extended to all recipients of the covered
work and works based on it.

  A patent license is "discriminatory" if it does not include within
the scope of its coverage, prohibits the exercise of, or is
conditioned on the non-exercise of one or more of the rights that are
specifically granted under this License.  You may not convey a covered
work if you are a party to an arrangement with a third party that is
in the business of distributing software, under which you make payment
to the third party based on the extent of your activity of conveying
the work, and under which the third party grants, to any of the
parties who would receive the covered work from you, a discriminatory
patent license (a) in connection with copies of the covered work
conveyed by you (or copies made from those copies), or (b) primarily
for and in connection with specific products or compilations that
contain the covered work, unless you entered into that arrangement,
or that patent license was granted, prior to 28 March 2007.

  Nothing in this License shall be construed as excluding or limiting
any implied license or other defenses to infringement that may
otherwise be available to you under applicable patent law.

  12. No Surrender of Others' Freedom.

  If conditions are imposed on you (whether by court order, agreement or
otherwise) that contradict the conditions of this License, they do not
excuse you from the conditions of this License.  If you cannot convey a
covered work so as to satisfy simultaneously your obligations under this
License and any other pertinent obligations, then as a consequence you may
not convey it at all.  For example, if you agree to terms that obligate you
to collect a royalty for further conveying from those to whom you convey
the Program, the only way you could satisfy both those terms and this
License would be to refrain entirely from conveying the Program.

  13. Use with the GNU Affero General Public License.

  Notwithstanding any other provision of this License, you have
permission to link or combine any covered work with a work licensed
under version 3 of the GNU Affero General Public License into a single
combined work, and to convey the resulting work.  The terms of this
License will continue to apply to the part which is the covered work,
but the special requirements of the GNU Affero General Public License,
section 13, concerning interaction through a network will apply to the
combination as such.

  14. Revised Versions of this License.

  The Free Software Foundation may publish revised and/or new versions of
the GNU General Public License from time to time.  Such new versions will
be similar in spirit to the present version, but may differ in detail to
address new problems or concerns.

  Each version is given a distinguishing version number.  If the
Program specifies that a certain numbered version of the GNU General
Public License "or any later version" applies to it, you have the
option of following the terms and conditions either of that numbered
version or of any later version published by the Free Software
Foundation.  If the Program does not specify a version number of the
GNU General Public License, you may choose any version ever published
by the Free Software Foundation.

  If the Program specifies that a proxy can decide which future
versions of the GNU General Public License can be used, that proxy's
public statement of acceptance of a version permanently authorizes you
to choose that version for the Program.

  Later license versions may give you additional or different
permissions.  However, no additional obligations are imposed on any
author or copyright holder as a result of your choosing to follow a
later version.

  15. Disclaimer of Warranty.

  THERE IS NO WARRANTY FOR THE PROGRAM, TO THE EXTENT PERMITTED BY
APPLICABLE LAW.  EXCEPT WHEN OTHERWISE STATED IN WRITING THE COPYRIGHT
HOLDERS AND/OR OTHER PARTIES PROVIDE THE PROGRAM "AS IS" WITHOUT WARRANTY
OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING, BUT NOT LIMITED TO,
THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
PURPOSE.  THE ENTIRE RISK AS TO THE QUALITY AND PERFORMANCE OF THE PROGRAM
IS WITH YOU.  SHOULD THE PROGRAM PROVE DEFECTIVE, YOU ASSUME THE COST OF
ALL NECESSARY SERVICING, REPAIR OR CORRECTION.

  16. Limitation of Liability.

  IN NO EVENT UNLESS REQUIRED BY APPLICABLE LAW OR AGREED TO IN WRITING
WILL ANY COPYRIGHT HOLDER, OR ANY OTHER PARTY WHO MODIFIES AND/OR CONVEYS
THE PROGRAM AS PERMITTED ABOVE, BE LIABLE TO YOU FOR DAMAGES, INCLUDING ANY
GENERAL, SPECIAL, INCIDENTAL OR CONSEQUENTIAL DAMAGES ARISING OUT OF THE
USE OR INABILITY TO USE THE PROGRAM (INCLUDING BUT NOT LIMITED TO LOSS OF
DATA OR DATA BEING RENDERED INACCURATE OR LOSSES SUSTAINED BY YOU OR THIRD
PARTIES OR A FAILURE OF THE PROGRAM TO OPERATE WITH ANY OTHER PROGRAMS),
EVEN IF SUCH HOLDER OR OTHER PARTY HAS BEEN ADVISED OF THE POSSIBILITY OF
SUCH DAMAGES.

  17. Interpretation of Sections 15 and 16.

  If the disclaimer of warranty and limitation of liability provided
above cannot be given local legal effect according to their terms,
reviewing courts shall apply local law that most closely approximates
an absolute waiver of all civil liability in connection with the
Program, unless a warranty or assumption of liability accompanies a
copy of the Program in return for a fee.

                     END OF TERMS AND CONDITIONS

            How to Apply These Terms to Your New Programs

  If you develop a new program, and you want it to be of the greatest
possible use to the public, the best way to achieve this is to make it
free software which everyone can redistribute and change under these terms.

  To do so, attach the following notices to the program.  It is safest
to attach them to the start of each source file to most effectively
state the exclusion of warranty; and each file should have at least
the "copyright" line and a pointer to where the full notice is found.

    <one line to give the program's name and a brief idea of what it does.>
    Copyright (C) <year>  <name of author>

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.

Also add information on how to contact you by electronic and paper mail.

  If the program does terminal interaction, make it output a short
notice like this when it starts in an interactive mode:

    <program>  Copyright (C) <year>  <name of author>
    This program comes with ABSOLUTELY NO WARRANTY; for details type `show w'.
    This is free software, and you are welcome to redistribute it
    under certain conditions; type `show c' for details.

The hypothetical commands `show w' and `show c' should show the appropriate
parts of the General Public License.  Of course, your program's commands
might be different; for a GUI interface, you would use an "about box".

  You should also get your employer (if you work as a programmer) or school,
if any, to sign a "copyright disclaimer" for the program, if necessary.
For more information on this, and how to apply and follow the GNU GPL, see
<http://www.gnu.org/licenses/>.

  The GNU General Public License does not permit incorporating your program
into proprietary programs.  If your program is a subroutine library, you
may consider it more useful to permit linking proprietary applications with
the library.  If this is what you want to do, use the GNU Lesser General
Public License instead of this License.  But first, please read
<http://www.gnu.org/philosophy/why-not-lgpl.html>.

----------------------------------------------------------------------

                             MIT License

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
~~~~

### GNU Library General Public License, version 2 (LAME)

The complete `COPYING` file of LAME 3.100, verbatim, followed by LAME's `LICENSE` note.

`lame-3.100/COPYING` (sha256 `bfe4a52dc4645385f356a8e83cc54216a293e3b6f1cb4f79f5fc0277abf937fd`):

~~~~text
		  GNU LIBRARY GENERAL PUBLIC LICENSE
		       Version 2, June 1991

 Copyright (C) 1991 Free Software Foundation, Inc.
    		    59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 Everyone is permitted to copy and distribute verbatim copies
 of this license document, but changing it is not allowed.

[This is the first released version of the library GPL.  It is
 numbered 2 because it goes with version 2 of the ordinary GPL.]

			    Preamble

  The licenses for most software are designed to take away your
freedom to share and change it.  By contrast, the GNU General Public
Licenses are intended to guarantee your freedom to share and change
free software--to make sure the software is free for all its users.

  This license, the Library General Public License, applies to some
specially designated Free Software Foundation software, and to any
other libraries whose authors decide to use it.  You can use it for
your libraries, too.

  When we speak of free software, we are referring to freedom, not
price.  Our General Public Licenses are designed to make sure that you
have the freedom to distribute copies of free software (and charge for
this service if you wish), that you receive source code or can get it
if you want it, that you can change the software or use pieces of it
in new free programs; and that you know you can do these things.

  To protect your rights, we need to make restrictions that forbid
anyone to deny you these rights or to ask you to surrender the rights.
These restrictions translate to certain responsibilities for you if
you distribute copies of the library, or if you modify it.

  For example, if you distribute copies of the library, whether gratis
or for a fee, you must give the recipients all the rights that we gave
you.  You must make sure that they, too, receive or can get the source
code.  If you link a program with the library, you must provide
complete object files to the recipients so that they can relink them
with the library, after making changes to the library and recompiling
it.  And you must show them these terms so they know their rights.

  Our method of protecting your rights has two steps: (1) copyright
the library, and (2) offer you this license which gives you legal
permission to copy, distribute and/or modify the library.

  Also, for each distributor's protection, we want to make certain
that everyone understands that there is no warranty for this free
library.  If the library is modified by someone else and passed on, we
want its recipients to know that what they have is not the original
version, so that any problems introduced by others will not reflect on
the original authors' reputations.

  Finally, any free program is threatened constantly by software
patents.  We wish to avoid the danger that companies distributing free
software will individually obtain patent licenses, thus in effect
transforming the program into proprietary software.  To prevent this,
we have made it clear that any patent must be licensed for everyone's
free use or not licensed at all.

  Most GNU software, including some libraries, is covered by the ordinary
GNU General Public License, which was designed for utility programs.  This
license, the GNU Library General Public License, applies to certain
designated libraries.  This license is quite different from the ordinary
one; be sure to read it in full, and don't assume that anything in it is
the same as in the ordinary license.

  The reason we have a separate public license for some libraries is that
they blur the distinction we usually make between modifying or adding to a
program and simply using it.  Linking a program with a library, without
changing the library, is in some sense simply using the library, and is
analogous to running a utility program or application program.  However, in
a textual and legal sense, the linked executable is a combined work, a
derivative of the original library, and the ordinary General Public License
treats it as such.

  Because of this blurred distinction, using the ordinary General
Public License for libraries did not effectively promote software
sharing, because most developers did not use the libraries.  We
concluded that weaker conditions might promote sharing better.

  However, unrestricted linking of non-free programs would deprive the
users of those programs of all benefit from the free status of the
libraries themselves.  This Library General Public License is intended to
permit developers of non-free programs to use free libraries, while
preserving your freedom as a user of such programs to change the free
libraries that are incorporated in them.  (We have not seen how to achieve
this as regards changes in header files, but we have achieved it as regards
changes in the actual functions of the Library.)  The hope is that this
will lead to faster development of free libraries.

  The precise terms and conditions for copying, distribution and
modification follow.  Pay close attention to the difference between a
"work based on the library" and a "work that uses the library".  The
former contains code derived from the library, while the latter only
works together with the library.

  Note that it is possible for a library to be covered by the ordinary
General Public License rather than by this special one.

		  GNU LIBRARY GENERAL PUBLIC LICENSE
   TERMS AND CONDITIONS FOR COPYING, DISTRIBUTION AND MODIFICATION

  0. This License Agreement applies to any software library which
contains a notice placed by the copyright holder or other authorized
party saying it may be distributed under the terms of this Library
General Public License (also called "this License").  Each licensee is
addressed as "you".

  A "library" means a collection of software functions and/or data
prepared so as to be conveniently linked with application programs
(which use some of those functions and data) to form executables.

  The "Library", below, refers to any such software library or work
which has been distributed under these terms.  A "work based on the
Library" means either the Library or any derivative work under
copyright law: that is to say, a work containing the Library or a
portion of it, either verbatim or with modifications and/or translated
straightforwardly into another language.  (Hereinafter, translation is
included without limitation in the term "modification".)

  "Source code" for a work means the preferred form of the work for
making modifications to it.  For a library, complete source code means
all the source code for all modules it contains, plus any associated
interface definition files, plus the scripts used to control compilation
and installation of the library.

  Activities other than copying, distribution and modification are not
covered by this License; they are outside its scope.  The act of
running a program using the Library is not restricted, and output from
such a program is covered only if its contents constitute a work based
on the Library (independent of the use of the Library in a tool for
writing it).  Whether that is true depends on what the Library does
and what the program that uses the Library does.
  
  1. You may copy and distribute verbatim copies of the Library's
complete source code as you receive it, in any medium, provided that
you conspicuously and appropriately publish on each copy an
appropriate copyright notice and disclaimer of warranty; keep intact
all the notices that refer to this License and to the absence of any
warranty; and distribute a copy of this License along with the
Library.

  You may charge a fee for the physical act of transferring a copy,
and you may at your option offer warranty protection in exchange for a
fee.

  2. You may modify your copy or copies of the Library or any portion
of it, thus forming a work based on the Library, and copy and
distribute such modifications or work under the terms of Section 1
above, provided that you also meet all of these conditions:

    a) The modified work must itself be a software library.

    b) You must cause the files modified to carry prominent notices
    stating that you changed the files and the date of any change.

    c) You must cause the whole of the work to be licensed at no
    charge to all third parties under the terms of this License.

    d) If a facility in the modified Library refers to a function or a
    table of data to be supplied by an application program that uses
    the facility, other than as an argument passed when the facility
    is invoked, then you must make a good faith effort to ensure that,
    in the event an application does not supply such function or
    table, the facility still operates, and performs whatever part of
    its purpose remains meaningful.

    (For example, a function in a library to compute square roots has
    a purpose that is entirely well-defined independent of the
    application.  Therefore, Subsection 2d requires that any
    application-supplied function or table used by this function must
    be optional: if the application does not supply it, the square
    root function must still compute square roots.)

These requirements apply to the modified work as a whole.  If
identifiable sections of that work are not derived from the Library,
and can be reasonably considered independent and separate works in
themselves, then this License, and its terms, do not apply to those
sections when you distribute them as separate works.  But when you
distribute the same sections as part of a whole which is a work based
on the Library, the distribution of the whole must be on the terms of
this License, whose permissions for other licensees extend to the
entire whole, and thus to each and every part regardless of who wrote
it.

Thus, it is not the intent of this section to claim rights or contest
your rights to work written entirely by you; rather, the intent is to
exercise the right to control the distribution of derivative or
collective works based on the Library.

In addition, mere aggregation of another work not based on the Library
with the Library (or with a work based on the Library) on a volume of
a storage or distribution medium does not bring the other work under
the scope of this License.

  3. You may opt to apply the terms of the ordinary GNU General Public
License instead of this License to a given copy of the Library.  To do
this, you must alter all the notices that refer to this License, so
that they refer to the ordinary GNU General Public License, version 2,
instead of to this License.  (If a newer version than version 2 of the
ordinary GNU General Public License has appeared, then you can specify
that version instead if you wish.)  Do not make any other change in
these notices.

  Once this change is made in a given copy, it is irreversible for
that copy, so the ordinary GNU General Public License applies to all
subsequent copies and derivative works made from that copy.

  This option is useful when you wish to copy part of the code of
the Library into a program that is not a library.

  4. You may copy and distribute the Library (or a portion or
derivative of it, under Section 2) in object code or executable form
under the terms of Sections 1 and 2 above provided that you accompany
it with the complete corresponding machine-readable source code, which
must be distributed under the terms of Sections 1 and 2 above on a
medium customarily used for software interchange.

  If distribution of object code is made by offering access to copy
from a designated place, then offering equivalent access to copy the
source code from the same place satisfies the requirement to
distribute the source code, even though third parties are not
compelled to copy the source along with the object code.

  5. A program that contains no derivative of any portion of the
Library, but is designed to work with the Library by being compiled or
linked with it, is called a "work that uses the Library".  Such a
work, in isolation, is not a derivative work of the Library, and
therefore falls outside the scope of this License.

  However, linking a "work that uses the Library" with the Library
creates an executable that is a derivative of the Library (because it
contains portions of the Library), rather than a "work that uses the
library".  The executable is therefore covered by this License.
Section 6 states terms for distribution of such executables.

  When a "work that uses the Library" uses material from a header file
that is part of the Library, the object code for the work may be a
derivative work of the Library even though the source code is not.
Whether this is true is especially significant if the work can be
linked without the Library, or if the work is itself a library.  The
threshold for this to be true is not precisely defined by law.

  If such an object file uses only numerical parameters, data
structure layouts and accessors, and small macros and small inline
functions (ten lines or less in length), then the use of the object
file is unrestricted, regardless of whether it is legally a derivative
work.  (Executables containing this object code plus portions of the
Library will still fall under Section 6.)

  Otherwise, if the work is a derivative of the Library, you may
distribute the object code for the work under the terms of Section 6.
Any executables containing that work also fall under Section 6,
whether or not they are linked directly with the Library itself.

  6. As an exception to the Sections above, you may also compile or
link a "work that uses the Library" with the Library to produce a
work containing portions of the Library, and distribute that work
under terms of your choice, provided that the terms permit
modification of the work for the customer's own use and reverse
engineering for debugging such modifications.

  You must give prominent notice with each copy of the work that the
Library is used in it and that the Library and its use are covered by
this License.  You must supply a copy of this License.  If the work
during execution displays copyright notices, you must include the
copyright notice for the Library among them, as well as a reference
directing the user to the copy of this License.  Also, you must do one
of these things:

    a) Accompany the work with the complete corresponding
    machine-readable source code for the Library including whatever
    changes were used in the work (which must be distributed under
    Sections 1 and 2 above); and, if the work is an executable linked
    with the Library, with the complete machine-readable "work that
    uses the Library", as object code and/or source code, so that the
    user can modify the Library and then relink to produce a modified
    executable containing the modified Library.  (It is understood
    that the user who changes the contents of definitions files in the
    Library will not necessarily be able to recompile the application
    to use the modified definitions.)

    b) Accompany the work with a written offer, valid for at
    least three years, to give the same user the materials
    specified in Subsection 6a, above, for a charge no more
    than the cost of performing this distribution.

    c) If distribution of the work is made by offering access to copy
    from a designated place, offer equivalent access to copy the above
    specified materials from the same place.

    d) Verify that the user has already received a copy of these
    materials or that you have already sent this user a copy.

  For an executable, the required form of the "work that uses the
Library" must include any data and utility programs needed for
reproducing the executable from it.  However, as a special exception,
the source code distributed need not include anything that is normally
distributed (in either source or binary form) with the major
components (compiler, kernel, and so on) of the operating system on
which the executable runs, unless that component itself accompanies
the executable.

  It may happen that this requirement contradicts the license
restrictions of other proprietary libraries that do not normally
accompany the operating system.  Such a contradiction means you cannot
use both them and the Library together in an executable that you
distribute.

  7. You may place library facilities that are a work based on the
Library side-by-side in a single library together with other library
facilities not covered by this License, and distribute such a combined
library, provided that the separate distribution of the work based on
the Library and of the other library facilities is otherwise
permitted, and provided that you do these two things:

    a) Accompany the combined library with a copy of the same work
    based on the Library, uncombined with any other library
    facilities.  This must be distributed under the terms of the
    Sections above.

    b) Give prominent notice with the combined library of the fact
    that part of it is a work based on the Library, and explaining
    where to find the accompanying uncombined form of the same work.

  8. You may not copy, modify, sublicense, link with, or distribute
the Library except as expressly provided under this License.  Any
attempt otherwise to copy, modify, sublicense, link with, or
distribute the Library is void, and will automatically terminate your
rights under this License.  However, parties who have received copies,
or rights, from you under this License will not have their licenses
terminated so long as such parties remain in full compliance.

  9. You are not required to accept this License, since you have not
signed it.  However, nothing else grants you permission to modify or
distribute the Library or its derivative works.  These actions are
prohibited by law if you do not accept this License.  Therefore, by
modifying or distributing the Library (or any work based on the
Library), you indicate your acceptance of this License to do so, and
all its terms and conditions for copying, distributing or modifying
the Library or works based on it.

  10. Each time you redistribute the Library (or any work based on the
Library), the recipient automatically receives a license from the
original licensor to copy, distribute, link with or modify the Library
subject to these terms and conditions.  You may not impose any further
restrictions on the recipients' exercise of the rights granted herein.
You are not responsible for enforcing compliance by third parties to
this License.

  11. If, as a consequence of a court judgment or allegation of patent
infringement or for any other reason (not limited to patent issues),
conditions are imposed on you (whether by court order, agreement or
otherwise) that contradict the conditions of this License, they do not
excuse you from the conditions of this License.  If you cannot
distribute so as to satisfy simultaneously your obligations under this
License and any other pertinent obligations, then as a consequence you
may not distribute the Library at all.  For example, if a patent
license would not permit royalty-free redistribution of the Library by
all those who receive copies directly or indirectly through you, then
the only way you could satisfy both it and this License would be to
refrain entirely from distribution of the Library.

If any portion of this section is held invalid or unenforceable under any
particular circumstance, the balance of the section is intended to apply,
and the section as a whole is intended to apply in other circumstances.

It is not the purpose of this section to induce you to infringe any
patents or other property right claims or to contest validity of any
such claims; this section has the sole purpose of protecting the
integrity of the free software distribution system which is
implemented by public license practices.  Many people have made
generous contributions to the wide range of software distributed
through that system in reliance on consistent application of that
system; it is up to the author/donor to decide if he or she is willing
to distribute software through any other system and a licensee cannot
impose that choice.

This section is intended to make thoroughly clear what is believed to
be a consequence of the rest of this License.

  12. If the distribution and/or use of the Library is restricted in
certain countries either by patents or by copyrighted interfaces, the
original copyright holder who places the Library under this License may add
an explicit geographical distribution limitation excluding those countries,
so that distribution is permitted only in or among countries not thus
excluded.  In such case, this License incorporates the limitation as if
written in the body of this License.

  13. The Free Software Foundation may publish revised and/or new
versions of the Library General Public License from time to time.
Such new versions will be similar in spirit to the present version,
but may differ in detail to address new problems or concerns.

Each version is given a distinguishing version number.  If the Library
specifies a version number of this License which applies to it and
"any later version", you have the option of following the terms and
conditions either of that version or of any later version published by
the Free Software Foundation.  If the Library does not specify a
license version number, you may choose any version ever published by
the Free Software Foundation.

  14. If you wish to incorporate parts of the Library into other free
programs whose distribution conditions are incompatible with these,
write to the author to ask for permission.  For software which is
copyrighted by the Free Software Foundation, write to the Free
Software Foundation; we sometimes make exceptions for this.  Our
decision will be guided by the two goals of preserving the free status
of all derivatives of our free software and of promoting the sharing
and reuse of software generally.

			    NO WARRANTY

  15. BECAUSE THE LIBRARY IS LICENSED FREE OF CHARGE, THERE IS NO
WARRANTY FOR THE LIBRARY, TO THE EXTENT PERMITTED BY APPLICABLE LAW.
EXCEPT WHEN OTHERWISE STATED IN WRITING THE COPYRIGHT HOLDERS AND/OR
OTHER PARTIES PROVIDE THE LIBRARY "AS IS" WITHOUT WARRANTY OF ANY
KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
PURPOSE.  THE ENTIRE RISK AS TO THE QUALITY AND PERFORMANCE OF THE
LIBRARY IS WITH YOU.  SHOULD THE LIBRARY PROVE DEFECTIVE, YOU ASSUME
THE COST OF ALL NECESSARY SERVICING, REPAIR OR CORRECTION.

  16. IN NO EVENT UNLESS REQUIRED BY APPLICABLE LAW OR AGREED TO IN
WRITING WILL ANY COPYRIGHT HOLDER, OR ANY OTHER PARTY WHO MAY MODIFY
AND/OR REDISTRIBUTE THE LIBRARY AS PERMITTED ABOVE, BE LIABLE TO YOU
FOR DAMAGES, INCLUDING ANY GENERAL, SPECIAL, INCIDENTAL OR
CONSEQUENTIAL DAMAGES ARISING OUT OF THE USE OR INABILITY TO USE THE
LIBRARY (INCLUDING BUT NOT LIMITED TO LOSS OF DATA OR DATA BEING
RENDERED INACCURATE OR LOSSES SUSTAINED BY YOU OR THIRD PARTIES OR A
FAILURE OF THE LIBRARY TO OPERATE WITH ANY OTHER SOFTWARE), EVEN IF
SUCH HOLDER OR OTHER PARTY HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
DAMAGES.

		     END OF TERMS AND CONDITIONS

           How to Apply These Terms to Your New Libraries

  If you develop a new library, and you want it to be of the greatest
possible use to the public, we recommend making it free software that
everyone can redistribute and change.  You can do so by permitting
redistribution under these terms (or, alternatively, under the terms of the
ordinary General Public License).

  To apply these terms, attach the following notices to the library.  It is
safest to attach them to the start of each source file to most effectively
convey the exclusion of warranty; and each file should have at least the
"copyright" line and a pointer to where the full notice is found.

    <one line to give the library's name and a brief idea of what it does.>
    Copyright (C) <year>  <name of author>

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Library General Public
    License as published by the Free Software Foundation; either
    version 2 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Library General Public License for more details.

    You should have received a copy of the GNU Library General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA

Also add information on how to contact you by electronic and paper mail.

You should also get your employer (if you work as a programmer) or your
school, if any, to sign a "copyright disclaimer" for the library, if
necessary.  Here is a sample; alter the names:

  Yoyodyne, Inc., hereby disclaims all copyright interest in the
  library `Frob' (a library for tweaking knobs) written by James Random Hacker.

  <signature of Ty Coon>, 1 April 1990
  Ty Coon, President of Vice

That's all there is to it!
~~~~

`lame-3.100/LICENSE` (sha256 `7a40cbd8818c57e5285e83c772a459a996d1662c824a879836b97b473c07cae4`):

~~~~text
Can I use LAME in my commercial program?  

Yes, you can, under the restrictions of the LGPL (see COPYING
in this folder). The easiest way to do this is to:

1. Link to LAME as separate library (libmp3lame.a on unix or 
   lame_enc.dll or libmp3lame.dll on windows)

2. Fully acknowledge that you are using LAME, and give a link
   to our web site, www.mp3dev.org

3. If you make modifications to LAME, you *must* release these
   modifications back to the LAME project, under the LGPL.
~~~~
