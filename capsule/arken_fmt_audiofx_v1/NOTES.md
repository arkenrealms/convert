# arken_fmt_audiofx_v1

Audio processing filter (see `capsule/arken_file_conversion_v1/FORMAT_CAPSULES.md`). It registers
one `Filter` for model kind `audio` and **no format**, hence no `Sample`; its registry route is
tested over the samples of `arken_fmt_au_v1` (a test dependency only). First-party code, no
third-party sources.

## Options

| option | values | default | effect |
| --- | --- | --- | --- |
| `sample_rate` | 8000..384000 | source rate | band-limited resampling |
| `channels` | 1..8 | source channels | channel mapping, table below |
| `bit_depth` | 8, 16, 24, 32 | source depth | scaling by a power of two, rounded when narrower |
| `dither` | `none`, `tpdf` | `none` | triangular dither before rounding |
| `downmix` | `normalized`, `unity` | `normalized` | gain of the 5.1/7.1 to stereo matrix |

The filter runs when any of them is present. Order: mix, resample, scale, dither, round half to
even, saturate. All of it is double precision and samples are rounded exactly once. When nothing
is requested that changes the audio, the samples, depth and mask are returned untouched.

`downmix` is an addition to the assigned option set. The literal BS.775 sum reaches 2.41 (5.1) or
3.12 (7.1) times full scale, so the default scales the matrix until it cannot clip, as FFmpeg does
for integer output; `unity` gives the unscaled coefficients and counts what saturates.

## Resampler

Linear-phase Kaiser-windowed sinc, evaluated at the exact rational position `n * from / to` in
integer arithmetic. With r = the lower of the two rates:

| property | documented (asserted) | measured |
| --- | --- | --- |
| passband 0 .. 0.4535 r (20.0 kHz at 44.1 kHz) | ripple <= 0.0001 dB | 0.000005 dB |
| transition band | 0.4535 r .. 0.5 r, -6 dB at 0.47675 r | -6.02 dB |
| images and aliases from 0.5 r | <= -115 dB | -125.5 dB |
| latency | 0; output frame 0 is input frame 0 | kernel symmetric about the impulse |
| length | `round(frames * to / from)`, halves up | exact |

- Design: 125 dB, beta 12.82, 88 periods of r on each side (178 or more taps). Each coefficient
  row sums to one, so DC gain is exactly 1.
- Ratios with few phases use a table of exact rows; others (44100 to 44101) use a grid of 1024
  rows per period of r with cubic interpolation. The mode depends only on the two rates and the
  impulse and sweep tests cover both.
- Input beyond the ends of the file is silence, so audio that starts or ends abruptly shows the
  filter's (inaudible, band-limited) ringing within 88 periods of the ends.
- Full-scale material can overshoot after filtering; it saturates and is counted.
- Speed: about 5 million stereo 44.1 to 48 kHz frames per second on one shared core. The worst
  case, an arbitrary ratio over 60 million mono frames, took 24 s on a heavily loaded host.

## Channels

| from | to | mapping | output mask |
| --- | --- | --- | --- |
| n | n | identity | unchanged |
| 1 | 2..8 | mono to front left and front right at unity, other speakers silent | none for 2, else 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F |
| 2 | 1 | 0.5 L + 0.5 R | none |
| 6 (5.1) | 2 | L + 0.7071 C + 0.7071 Ls, times 0.4142 when normalized | none |
| 8 (7.1) | 2 | L + 0.7071 C + 0.7071 Lb + 0.7071 Ls, times 0.3204 when normalized | none |

- The LFE channel does not enter the downmix (BS.775 makes it optional): `lfe_channel_dropped`.
- BS.775 defines no 7.1 matrix; both surround pairs get its surround coefficient.
- 5.1 admits masks 0x3F and 0x60F, 7.1 admits 0x63F. Without a declared mask (or with mask 0)
  WAVE order is assumed and reported (`channel_layout_assumed`). AIFF carries no mask, and its own
  6-channel convention (L Lc C R Rc S) would be misread.
- Stereo to mono admits an undeclared mask or any left/right pair (0x3, 0x30, 0xC0, 0x600).

## Bit depth and dither

Widening is an exact shift. Narrowing rounds half to even; values that round past the top of the
range (16-bit 32640 and above to 8 bits) saturate and are counted like any other clipping. Sources
may have 4 to 32 bits.

`tpdf` adds triangular noise of +/- 1 output step (RMS 0.41) from a counter-based generator with a
fixed seed: it depends only on channel and frame, so output is reproducible and channels are
uncorrelated. It is skipped (`dither: not_needed`) when every result is exact (widening, or stereo to
mono into a wider depth). Silent speakers
created by a mono mapping stay silent. No noise shaping.

## Report

`resampled_from/to` and `resampler_passband_hz`, `channels_from/to`, `source_channel_mask_replaced`,
`channel_layout_assumed`, `lfe_channel_dropped`, `downmix`, `bit_depth_from/to`, `dither`, always
`clipped_samples` and `audio_processing_exact`. The registry marks every filtered conversion lossy;
`audio_processing_exact: true` says that this one lost nothing.

## Limits and rejections

| code | when |
| --- | --- |
| `invalid_options` | any value outside the table |
| `unsupported_channel_mapping` | any other channel change (5.1 to mono, stereo to 5.1, ...) |
| `unsupported_channel_layout` | a declared mask that the mapping does not cover (7.1 wide, ...) |
| `sample_limit` | source or result above `maximumModelBytes / 4` samples, checked before allocating |
| `sample_limit` | result above 4 Mi samples and more than 96 times the source length (a tiny file declaring 1 Hz would otherwise cost a minute of filtering); sources of 4000 Hz and up never reach this |
| `sample_rate_limit` | rate 0, or resampling a source above 768000 Hz |
| `channel_limit` | 0 or more than 64 source channels |
| `audio_too_short` | the result would round to zero frames |
| `unsupported_bit_depth`, `invalid_audio` | inconsistent source model |

Working memory beyond source and result is below 50 MiB (coefficients 8 MiB, one input block).

## Evidence

- `audiofx_tests`: frame counts, identity, depth values against independent integer arithmetic,
  every matrix coefficient, dither statistics and pinned sequence, impulse responses (4 ratios),
  stepped sine sweeps and alias tones (12 ratios), channel independence and block seams, limits at
  their boundary, 1500 random settings, truncation at every prefix and 2000 mutations of an AU
  file through the registry route.
- `oracle_tests`: FFmpeg 6.1 swresample (Kaiser, 512 taps, double). Eight ratios: tones and
  band-limited noise agree to 137 dB or better (asserted 120); white noise to 28 dB (asserted 25)
  because the transition bands differ in shape, not position. Channel matrices agree to 161 dB or
  better. Without `ffmpeg` on the host it prints SKIPPED and passes.
- Corpus (`oracle_tests --corpus <dir>`, not committed): 87 WAV, MP3, Ogg, FLAC,
  Opus and M4A files from jiaaro/pydub, pdx-cs-sound/wavs, bastibe/python-soundfile and
  quodlibet/mutagen. FFmpeg cannot read 12 (deliberately damaged or empty); the other 75 gave 267
  resampling comparisons: SNR 25.4 dB minimum and 72.4 dB median on the raw audio, whose content
  inside the transition band is treated differently by design, and 82.3 dB minimum and 145.9 dB
  median (asserted 80) once content above 0.44 r is removed. The
  comparisons below 125 dB are all near-silent files, limited by the 32-bit sample grid. No defect
  was found.
- The same tests pass under AddressSanitizer and UndefinedBehaviorSanitizer

## Known gaps

1. Other mappings (5.1/7.1 to mono, stereo to surround, quad, 7.1 to 5.1) are rejected.
2. No noise-shaped dither, loudness or gain control, trimming, or selectable filter phase.
3. An encoder that declares an option of the same name (`channels`, `sample_rate`) shares its
   value with this filter, because registry options have one flat namespace.
