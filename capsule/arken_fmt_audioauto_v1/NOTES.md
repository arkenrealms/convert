# arken_fmt_audioauto_v1

Makes ordinary audio convert to codecs that take only some sample rates, without the caller
knowing the codec's rules (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`). It registers
second encoders for `opus`, `mp3`, `vorbis` and `amr`, **no format** and no `Sample`. The resampler is
`arken_fmt_audiofx_v1`, the codecs are `arken_audio_codecs_v1` and `arken_fmt_amr_v1`; there is no
codec, signal processing or third-party code here.

The registry tries encoders in registration order and built-in formats register first (and `amr`
before `audioauto`), so these run only after the format's own encoder has refused.

## When each one applies

| format | own encoder refuses | prepared as |
| --- | --- | --- |
| `opus` | any rate but 8, 12, 16, 24, 48 kHz | 48 kHz |
| `mp3` | a rate that is not an MP3 rate | the lowest MP3 rate not below it that takes the bitrate; from above 48 kHz: 44.1 kHz for multiples of 44.1 kHz, else 48 kHz |
| `mp3` | an MP3 rate below 32 kHz with a bitrate it does not define, which includes the **default** 192 kbps | the lowest whole multiple that takes it (22.05 and 11.025 to 44.1 kHz, 16 to 32, 24 to 48), else the lowest rate |
| `vorbis` | rates above 200 kHz | 176.4 kHz for multiples of 44.1 kHz, else 192 kHz |
| `amr` | anything but 8 kHz mono 16-bit | stereo mixed to mono, 8 kHz, 16-bit |

Which rate a codec takes with the given options is asked of the codec itself (one silent frame is
encoded), not kept in a second table. The lossless encoders (WAV, FLAC, AIFF, AU, ALAC, WavPack, CAF)
have no such restriction and are left alone; there is no AMR-WB encoder.

## Options

Exactly those of the format's own encoder. For `amr` they are taken from its registration; for the
others they are copied, and a test compares them with `formats.cpp`.

The audiofx filter runs before any encoder when its options are present, so `sample_rate`,
`channels` or `bit_depth` given by the caller has already been applied. If the codec cannot take that
value it is **not** overridden: the conversion fails with the own encoder's error. What the caller
left open is still filled in (`channels=1` alone converts 44.1 kHz stereo to 48 kHz mono Opus).
`dither` applies to the rounding done here. When none of `sample_rate`, `channels` and `bit_depth` is
given, the output is byte-identical to a conversion with the same values passed explicitly. When only
some are, the filter and this step each round (and dither) once, so the bytes can differ from a
request that names all of them.

## Report

`resampled_from`, `resampled_to`, `resampler_passband_hz`, `channels_from/to`, `bit_depth_from/to` (each
only when changed), `source_channel_mask_replaced`, `dither` (when requested), `clipped_samples`,
`audio_processing_exact`, the AMR encoder's own entries, `lossy_output: true`. When the
audiofx filter ran as well, the entries for its step come first, so `clipped_samples`, `dither` and
`audio_processing_exact` appear twice.

## Failures

A fallback's error is normally not seen, because the registry reports the first route's.

| code | when |
| --- | --- |
| `audio_preparation_not_needed` | the own encoder takes this form, or no rate in the table above would help (channel count, a bitrate those rates do not define or too low for the MP3 gapless tag) |
| `explicit_option_kept` | the caller chose the value that the codec cannot take |
| `invalid_options`, `sample_limit`, `output_limit`, `encode_failed`, and the codes of audiofx and amr | as named |

## Limits

Source and result samples: `maximumModelBytes / 4`, at most 64 Mi, checked before resampling; output
bytes: `maximumOutputBytes`, at most 512 MiB. This is above the 32 Mi samples the built-in formats admit
from a decoder, so that a source at that limit still fits once resampled; the same request with an
explicit `sample_rate` meets the own encoder's 32 Mi limit. The AMR frame and output limits are
checked by the AMR encoder, after the (bounded) resampling and before any encoding.

## Known gaps

1. 5.1 and 7.1 are refused, as by the own encoders; pass `channels=2` first (AMR also needs mono, which
   audiofx does not make from 5.1 or 7.1).
2. When the preparation fails for a reason of its own (length, or an MP3 bitrate that only rates lower
   than the ones considered take, such as 24 to 56 or 144 kbps from 96 kHz), the caller sees the own
   encoder's `resampling_required`.
3. A fallback decodes the source a second time, because the registry runs each route from the start.
