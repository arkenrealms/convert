# arken_fmt_aac_v1

**Licence and patents, read first.** This capsule compiles the Fraunhofer FDK AAC codec library 2.0.3 under the
"Software License for The Fraunhofer FDK AAC Codec Library for Android". Its copyright terms are permissive
(redistribution and modification in source and binary form, the licence text must accompany both, no licence
fee may be charged for it, and recipients of a binary must be able to get the complete source free of charge).
**It grants no patent licence**, expressly or by implication, and says the software may be used only for purposes
authorized by appropriate patent licences. It is not an OSI-approved licence. SPDX identifier `FDK-AAC`; the text is
`sdk/arken_sdk_dev/third_party/fdk_aac/NOTICE`. The sources are unmodified. If they are ever modified,
the licence requires a changed name and a notice.

AAC audio, model kind `audio`. Registers the format `aac` (`.aac`, `.adts`, `audio/aac`) with a decoder and an encoder,
AAC decoders for the ids `m4a`, `mp4`, `mov` and `threegp` of `arken_fmt_mp4_v1`, and an encoder for `m4a`.

## Library

Upstream publishes no GitHub release asset, so the library sources of tag v2.0.3
(mstorsjo/fdk-aac, commit `716f4394641d53f0d79c9ddac3fa93b03a49f278`) are vendored under
`sdk/arken_sdk_dev/third_party/fdk_aac` and pinned file by file in recipe `fdk-aac-2.0.3-v1`. Build settings: `-fwrapv` (the
fixed-point code relies on wrapping), `-ffp-contract=off`, no exceptions or RTTI, and `FIXMUL_X86_H` defined, which
leaves out the x86 inline assembly multiply and uses the library's portable one.

## Decoding (to 16-bit PCM)

- ADTS, MPEG-2 and MPEG-4, with and without checksum, 1 to 4 raw blocks per frame. ID3v2 tags before and between frames, ID3v1 and
  APEv2 tags and zero padding at the end are skipped.
- MP4 family: tracks `mp4a` with object type 0x40 or 0x66..0x68, plain or fragmented, `esds` also inside a QuickTime `wave` atom.
- AAC-LC, HE-AAC v1 (SBR) and v2 (parametric stereo), implicit and explicit signalling. In MP4 also ER AAC-LC, AAC-LD and AAC-ELD.
- Streams labelled AAC Main, SSR or LTP are decoded when they use only AAC-LC tools (many writers mislabel AAC-LC);
  reported as `profile_label_corrected`. If another tool appears the whole decode fails.
- 1 to 8 channels in WAVE order, with the speaker mask above two channels. Channel configuration 7 is read as 7.1 with side speakers,
  as FFmpeg writes and reads it (`assumed_side_speakers`); the standard says front-center speakers.
- The plain signal: limiter, loudness normalization, dynamic range compression and downmix are off.
- Trimming in MP4: edit list and `iTunSMPB` (`mp4::AudioTrimming`), several edits, and the `iTunSMPB` delay alone when its length no longer fits a
  cut file. Without any of them nothing is trimmed (`encoder_delay_unknown`), except that a stream carrying
  the `libfaac` signature loses FAAC's known 1024 frames, as in FFmpeg. ADTS stores no delay.
- The filter bank delay of the SBR decoder (962 frames for HE-AAC) is removed. FFmpeg's native decoder leaves it in, so
  HE-AAC output here is 962 frames earlier than FFmpeg's, with the same length.
- A mono HE-AAC stream without parametric stereo stays mono. FFmpeg doubles it when the configuration does not rule parametric stereo out.
- Options: `skip_damaged` (default false: any damage fails the decode; true: damaged frames are concealed, junk and a cut last
  frame are skipped, and both are counted), and `audio_track` in MP4.

## Encoding

AAC-LC, 1 or 2 channels, at 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200 or 96000 Hz. Samples deeper than 16 bits are
rounded (`rounded_to_16_bit`). Options: `bitrate_kbps` 8..1152 (default 128 stereo, 96 mono, lowered to the format's 6 bits per sample), or `vbr` 1..5.
A bitrate the library would change silently is refused. The encoder delay is 2048 frames. M4A stores delay and padding in the edit
list and `iTunSMPB`, so decoders give back the exact length; ADTS cannot, and the report says so. Encoders are marked lossy.

## Rejections

`wrong_magic`, `unsupported_adif`, `unsupported_latm`, `invalid_header`, `lost_sync`, `truncated`, `corrupt_stream` (names the frame), `format_change`
(rate, channels or profile change inside a stream), `unsupported_codec` (names the codec), `unsupported_profile` (names the object type),
`unsupported_channel_layout`, `missing_configuration`, `invalid_configuration`, `unsupported_edit_list`, `no_samples`, the MP4 capsule's own codes
(`encrypted`, `external_data`, `multiple_descriptions`, `invalid_sample_table`, ...). Encoder: `sample_rate_unsupported` (names the `sample_rate` option),
`channel_limit` (names `channels`), `bitrate_unavailable`, `invalid_options`, `invalid_audio`.

## Limits

256 MiB source, 512 MiB output, 64 Mi decoded samples before trimming, 2,000,000 frames or MP4 sample runs, 8 channels, 4096 configuration bytes, 32,768 bytes per frame. The registry
limits replace the first four. Every frame adds at least 120 samples, so the sample limit also bounds the work.

## Evidence

- `aac_tests`: every encoder rate and channel count in both containers with exact lengths and SNR above 30 dB, six source depths, five bitrates, all
  VBR modes, every rejection above that can be built by hand, limits at their boundary, every prefix of an ADTS and an M4A file, 16,000 seeded mutations, registry
  route, options and sniffing of each sample.
- `aac_oracle_tests` (needs ffmpeg/ffprobe; prints SKIPPED without them). Ours to ffmpeg: 9 rates, mono and stereo, CBR and VBR; duration within
  1 ms, SNR above 30 dB, and both decoders agree above 55 dB. ffmpeg to ours: 7 layouts, 2 rates, M4A, MOV, MP4, fragmented MP4 and ADTS; exact source length, speaker masks,
  above 55 dB against ffmpeg. HE-AAC v1 and v2, AAC-LD and AAC-ELD streams made with the library's encoder: equal length, checked against ffmpeg's decoder.
- ffmpeg 6.1 does not trim the padding of the last packet, so its output is up to 1023 frames longer than the edit list says. Ours has the exact length.
- Public corpus (not committed; `aac_oracle_tests --corpus <files...>`): mutagen, androidx/media, tinytag, music-metadata, Bento4,
  mp4parse-rust, mp4ff, mux.js, faad2, fdkaac, go-mp4, hls.js, mp4-rust, Symphonia, webcodecs, mp4parser, taglib, shaka-packager, shaka-player, lofty-rs, dhowden/tag, Chromium media tests.
  1063 files, most without AAC. 281 decoded: 280 also by ffmpeg (which refuses the other, a DRM test file), of which 224 have the same length, 54 differ only by that padding, and 2 are explained
  (`bt601.mov` is 3 frames longer because its edit list says so; one file has a media timescale of 48000 for 44100 Hz audio, where ffmpeg
  reads the edit list in samples). 255 agree with ffmpeg above 40 dB. The rest use noise substitution or SBR noise, which is random by
  design; the ones examined agree at about 50 dB or better below 3.5 kHz (one at 26 dB) with equal band energies.
  14 fail as `corrupt_stream`; ffmpeg reports errors in 13 of them. The other, `mono_cpe.adts`, puts a stereo element in a mono stream.
- AddressSanitizer and UndefinedBehaviorSanitizer (GCC 13): `aac_tests` is clean, and so were 1,320 mutated files based on HE-AAC v1 and v2,
  Main, 5.1, 7.1, 6.0 and AAC-ELD streams, except for the xHE-AAC finding below.

## Known gaps

1. Custom channel layouts (program config elements) are limited to those the library accepts. FFmpeg writes others for 5.1(side), 5.0(side), 6.1, 7.1(wide) and
   similar; they fail as `unsupported_channel_layout`.
2. LATM/LOAS and ADIF are rejected; so are the prediction tools of AAC Main and LTP.
3. A stream whose rate or channel layout changes is rejected.
4. No HE-AAC encoding and no multichannel encoding.
5. xHE-AAC (USAC) is rejected by name although the library decodes it (all 8 corpus files decoded in a trial). Its arithmetic decoder forms a
   pointer in front of a table (`ac_arith_coder.cpp`, `p = c_freq - 1`), which is undefined behaviour reachable from a file, and no
   independent decoder is available here to check the output. Fixing it means shipping a modified library, with the renaming the licence asks for.
6. The root `THIRD_PARTY_NOTICES.md` needs an entry for this library, and `docs/FORMATS.md` must be regenerated, when the capsule is integrated.
