# Vendored Apple Lossless codec

Upstream: https://github.com/macosforge/alac, commit `c38887c5c5e64a4b31108733bd79ca9b2496d987`
(2016-05-11), directory `codec/` plus the repository `LICENSE` (Apache-2.0). Upstream has no
releases. Left out: `codec/makefile`, `codec/APPLE_LICENSE.txt` (an older licence text; every
source file and the repository LICENSE say Apache-2.0) and `convert-utility/`.

Files not listed below are byte-identical to upstream. The listed files carry a "Modified" notice
after their licence header. The samples decoded from valid streams are unchanged except for
shifted 16- and 20-bit packets, and the bitstream written is unchanged except for 32-bit pairs; both
are described below.

| File | Change |
| --- | --- |
| `ALACBitUtilities.h/.c` | Reads past the end return zero bits, writes past the end are dropped, and both set `BitBuffer::overrun`. Upstream left bounds checks to the caller, and the callers had none. |
| `ALACDecoder.cpp` | The configuration (frame length, bit depth, Rice limit), partial-frame sample counts, shift-off flags and mix shift are validated; predictor buffers hold 32 extra items because the predictor touches up to 31 samples of a shorter packet; a packet is valid only when every channel and the end element were read (upstream filled missing channels with silence); shifted-off bytes are applied to 16- and 20-bit audio too (upstream dropped them; FFmpeg applies them). |
| `ag_dec.c` | Every bit load is bounded by the packet; the remaining size is computed from the current position (upstream used the whole packet size); shift counts stay in range. |
| `dp_dec.c` | A zero `denshift` no longer shifts by -1. |
| `ag_enc.c` | Byte-wise stores instead of unaligned 32-bit pointers; the output size is checked in the loop. |
| `ALACEncoder.cpp` | The output bound covers the worst case (12 bytes per sample; upstream's 5 can be exceeded before the escape check); no `printf`; 32-bit channel pairs are never stored uncompressed, because FFmpeg 6.1 refuses such packets (full-scale noise becomes about 30% larger than raw instead). |
| `EndianPortable.c` | Byte order from the compiler's predefined macros (upstream knew only x86); no stdio. |

The recipe compiles with `-fwrapv`: the predictors rely on two's complement wrap-around.
