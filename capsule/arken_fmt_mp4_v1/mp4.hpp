#pragma once
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// ISO base media file format (ISO/IEC 14496-12) and QuickTime File Format container:
// MP4, M4A, M4B, MOV, 3GP. Memory-only, bounded, no global state.
//
// Codec capsules use it like this:
//   auto parsed = mp4::Parse(source, limits, {.audioTablesOnly = true});
//   if (!parsed) return parsed.error;
//   const mp4::Track* track = mp4::AudioTrack(parsed.movie);          // first audio track
//   if (!track || track->tableError != mp4::Error::none) ...;
//   const mp4::SampleEntry* entry = track->entry();                    // entry->codec, entry->codecConfig
//   for (std::uint64_t i = 0; i < track->sampleCount; ++i)
//       auto packet = mp4::SampleBytes(source, *track, i);             // span into source, or nullopt
//   const auto trim = mp4::AudioTrimming(parsed.movie, *track, rate);  // encoder delay / valid length
namespace arken::fmt::mp4 {
inline constexpr std::string_view revision = "arken-fmt-mp4-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    source_limit,          // source exceeds maximumSourceBytes
    truncated,             // a box or a sample extends past the end of the file
    not_iso_media,         // the first box is not one an ISO/QuickTime file starts with
    invalid_box,           // inconsistent size or fields in a box that is needed
    box_limit,             // more boxes than maximumBoxes
    track_limit,           // more tracks than maximumTracks
    no_movie,              // no moov box (for example a lone DASH/HLS media segment)
    compressed_movie,      // QuickTime compressed movie resource (cmov)
    sample_limit,          // sample table larger than the limits
    invalid_sample_table,  // stts/stsc/stsz/stco/trun disagree with each other
    no_audio_track,
    no_samples,
    external_data,         // sample data lives in another file (data reference)
    encrypted,             // enca/encv protected sample entry
    unsupported_codec,     // not uncompressed PCM
    unsupported_float,     // fl32, fl64, fpcm, float lpcm: rejected, never quantized
    unsupported_pcm,       // PCM layout outside the profile (planar, odd widths)
    multiple_descriptions, // samples of one track use several sample descriptions
    unsupported_edit_list, // edit with a playback rate other than 1
    channel_limit,
    sample_rate_limit,
    invalid_option,        // muxer argument outside its documented range
    output_limit,
    allocation_failed
};
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;

struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;
    std::uint32_t maximumBoxes = 1'000'000;         // boxes examined
    std::uint32_t maximumTracks = 256;
    std::uint32_t maximumSampleRuns = 2'000'000;    // SampleRun records over all tracks (about 56 bytes each)
    std::uint64_t maximumSamples = 1ull << 32;      // logical samples of one track
    std::uint32_t maximumConfigBytes = 1024 * 1024; // sample entry bytes copied, over all tracks
    std::uint32_t maximumDescriptions = 64;         // stsd entries of one track
    std::uint32_t maximumEdits = 4096;              // elst entries of one track
    std::uint32_t maximumChannels = 8;              // PCM decoding only
    std::uint32_t maximumSampleRate = 768000;       // PCM decoding only
    std::uint64_t maximumTotalSamples = 64ull * 1024 * 1024; // PCM decoding: frames * channels
};

// Four-character codes are big-endian integers: Tag("mp4a").
[[nodiscard]] constexpr std::uint32_t Tag(const char (&text)[5]) noexcept {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(text[i]);
    return value;
}
// Printable form; bytes outside 0x20..0x7e become \xNN.
[[nodiscard]] std::string TagText(std::uint32_t tag);

enum class TrackKind : std::uint32_t { audio, video, other };

// A child box of a sample entry. payload excludes the box header and includes the
// version/flags word of full boxes (esds, dfLa, alac, chan, pcmC).
struct ConfigBox {
    std::uint32_t type = 0;
    bool insideWave = false; // found inside a QuickTime siDecompressionParam ('wave') atom
    std::vector<std::byte> payload;
};
struct SampleEntry {
    std::uint32_t codec = 0;       // sample entry fourcc: mp4a, alac, sowt, Opus, fLaC, avc1, enca...
    bool encrypted = false;        // enca/encv or a sinf box
    std::uint32_t originalCodec = 0; // sinf/frma of a protected entry
    bool externalData = false;     // the data reference points outside this file
    // Sound entries (kind audio).
    std::uint32_t entryVersion = 0; // QuickTime sound description version 0, 1, 2 (ISO AudioSampleEntryV1 reports 0)
    std::uint32_t channels = 0;
    std::uint32_t sampleRate = 0;   // srat, version 2 or 16.16 field; the media timescale when the field is 0
    bool sampleRateRounded = false; // the declared rate has a fraction
    std::uint32_t bitsPerSample = 0; // as declared (many AAC writers put 16)
    std::uint32_t samplesPerPacket = 0, bytesPerPacket = 0, bytesPerFrame = 0, bytesPerSample = 0; // version 1
    std::uint32_t formatFlags = 0;  // version 2 'lpcm' CoreAudio flags
    bool littleEndian = false;      // enda atom = 1
    // Video entries.
    std::uint32_t width = 0, height = 0;
    // Normalized codec configuration, without box or version/flags header:
    //   mp4a  DecoderSpecificInfo of the esds descriptor (AudioSpecificConfig when objectType is 0x40)
    //   alac  ALACSpecificConfig magic cookie (24 bytes, possibly followed by a channel layout)
    //   Opus  dOps content;  fLaC  dfLa metadata blocks (each with its 4-byte header)
    //   avc1, hvc1, ...  avcC / hvcC content.   Empty for PCM and when the box is missing.
    std::vector<std::byte> codecConfig;
    std::uint32_t objectType = 0;   // esds objectTypeIndication: 0x40 AAC, 0x66..0x68 MPEG-2 AAC, 0x69/0x6b MP3
    std::uint32_t maximumBitrate = 0, averageBitrate = 0; // esds
    std::vector<ConfigBox> boxes;   // every child box, wave children flattened
    [[nodiscard]] const ConfigBox* box(std::uint32_t type) const noexcept {
        for (const auto& candidate : boxes)
            if (candidate.type == type) return &candidate;
        return nullptr;
    }
};
struct Edit {
    std::uint64_t duration = 0;  // movie timescale; 0 in a fragmented file means "to the end"
    std::int64_t mediaTime = 0;  // media timescale; -1 is an empty edit
    std::uint32_t rate = 0x10000; // 16.16
};
// `count` consecutive samples of equal size and duration stored back to back. Constant
// layouts (PCM) collapse to few runs; compressed audio has about one run per packet.
struct SampleRun {
    std::uint64_t first = 0;       // index of the first sample
    std::uint64_t offset = 0;      // file offset of the first sample
    std::uint64_t decodeTime = 0;  // of the first sample, media timescale
    std::uint32_t count = 0;
    std::uint32_t size = 0;        // bytes per sample
    std::uint32_t duration = 0;    // media timescale, per sample
    std::int32_t compositionOffset = 0;
    std::uint32_t description = 0; // index into Track::entries
    bool sync = true;
};
struct Sample {
    std::uint64_t offset = 0;
    std::uint32_t size = 0;
    std::uint32_t duration = 0;
    std::uint64_t decodeTime = 0;
    std::int32_t compositionOffset = 0;
    std::uint32_t description = 0;
    bool sync = true;
};
struct Track {
    std::uint32_t id = 0;
    TrackKind kind = TrackKind::other;
    std::uint32_t handler = 0;    // 'soun', 'vide', 'text', 'tmcd', ...
    bool enabled = true;          // tkhd flag 1
    std::uint32_t timescale = 0;  // media timescale (mdhd)
    std::uint64_t duration = 0;   // mdhd duration as declared
    std::string language;         // ISO 639-2 letters, empty for Macintosh language codes
    std::vector<SampleEntry> entries;
    std::vector<Edit> edits;
    // Sample table. When tableError is set the runs are empty and the track cannot be read;
    // the rest of the movie stays usable.
    Error tableError = Error::none;
    bool tableSkipped = false;    // ParseOptions::audioTablesOnly
    std::vector<SampleRun> runs;
    std::uint64_t sampleCount = 0;
    std::uint64_t mediaDuration = 0; // sum of all sample durations (gaps between fragments excluded)
    [[nodiscard]] const SampleEntry* entry() const noexcept { return entries.empty() ? nullptr : &entries.front(); }
};
// iTunSMPB: encoder delay, padding and exact length in audio samples.
struct Gapless {
    std::uint32_t delay = 0;
    std::uint32_t padding = 0;
    std::uint64_t length = 0;
};
struct Movie {
    std::uint32_t majorBrand = 0; // 0 when there is no ftyp (old QuickTime)
    std::uint32_t minorVersion = 0;
    std::vector<std::uint32_t> compatibleBrands;
    bool quickTime = false;       // 'qt  ' brand or no ftyp
    std::uint32_t timescale = 0;  // mvhd
    std::uint64_t duration = 0;   // mvhd, movie timescale
    std::vector<Track> tracks;
    bool fragmented = false;      // mvex present
    std::uint32_t fragments = 0;  // moof boxes
    std::uint32_t orphanFragments = 0; // traf boxes for unknown track ids, ignored
    std::uint32_t tags = 0;       // ilst items, classic QuickTime user data text, 3GPP asset boxes and Nero chapters, not carried by any model
    std::uint32_t pictures = 0;   // covr images among them
    std::optional<Gapless> gapless; // iTunSMPB
};
struct ParseOptions {
    bool audioTablesOnly = false; // do not expand sample tables of video and other tracks
};
struct ParseResult {
    Error error = Error::none;
    std::uint64_t offset = 0; // best-effort source offset of the failure
    Movie movie;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ParseResult Parse(Bytes source, const Limits& = {}, const ParseOptions& = {}) noexcept;

// The ordinal-th audio track (0 based), or nullptr.
[[nodiscard]] const Track* AudioTrack(const Movie&, std::uint32_t ordinal = 0) noexcept;
// O(log runs). nullopt when index >= sampleCount.
[[nodiscard]] std::optional<Sample> SampleAt(const Track&, std::uint64_t index) noexcept;
// The bytes of one sample inside `source`, which must be the span given to Parse.
[[nodiscard]] std::optional<Bytes> SampleBytes(Bytes source, const Track&, std::uint64_t index) noexcept;

// Which decoded frames are presented, at `sampleRate` (the decoder's output rate).
// `start` frames are skipped, then `frames` are kept (nullopt: everything that is left).
// The edit list decides when the track has one; iTunSMPB supplies the exact length when it
// agrees with the edit list, and both values when there is none. An edit whose length is less than
// one movie tick away from the end of the media means "to the end of the media", and the end
// of the media is Track::mediaDuration, which excludes padding the last stts entry declares.
struct Trim {
    enum class Source : std::uint32_t { none, edit_list, itunes };
    Source source = Source::none;
    std::uint64_t start = 0;
    std::optional<std::uint64_t> frames;
    std::uint64_t emptyFrames = 0; // leading empty edits: a presentation delay, never inserted as silence
    bool complex = false;          // several non-empty edits: only the first is described here, use Edits()
};
[[nodiscard]] Trim AudioTrimming(const Movie&, const Track&, std::uint32_t sampleRate) noexcept;

// --- Uncompressed audio -------------------------------------------------------------

struct PcmReport {
    std::uint64_t leadingFramesTrimmed = 0, trailingFramesTrimmed = 0; // single edit
    std::uint32_t editsApplied = 0;    // non-empty edits
    std::uint64_t emptyFrames = 0;     // empty edits: presentation delay, not written as silence
    std::uint64_t timelineGapFrames = 0; // holes between fragments (tfdt jumps): the audio is joined, no silence is written
    bool channelsReordered = false;    // a declared layout was brought into WAVE order
    bool channelLayoutIgnored = false; // a declared layout has no WAVE equivalent
    bool companded = false;            // ulaw/alaw expanded to 16 bits
    bool sampleRateRounded = false;
    bool sampleSizeCorrected = false;  // ipcm: pcmC contradicted the sample table, which won
};
struct PcmResult {
    Error error = Error::none;
    arken::audio::v1::Audio audio;
    PcmReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// True for uncompressed or companded codecs DecodePcm knows about (including the float
// ones it rejects): the caller can tell "not mine" from "mine but unsupported".
[[nodiscard]] bool IsPcm(const SampleEntry&) noexcept;
// sowt, twos, "raw ", NONE (8, 16, 24, 32 bit), in24, in32, 42ni, 23ni, lpcm (version 2, 8..32
// bits, packed or in a wider container), ipcm (pcmC), ulaw and alaw.
[[nodiscard]] PcmResult DecodePcm(Bytes source, const Movie&, const Track&, const Limits& = {}) noexcept;

// --- Audio muxer --------------------------------------------------------------------

struct Packet {
    Bytes bytes;
    std::uint32_t duration = 0; // timescale units
};
struct MuxTrack {
    std::uint32_t sampleEntry = Tag("mp4a");
    std::uint32_t configType = Tag("esds"); // 0: no configuration box
    std::vector<std::byte> config;          // box payload, including version/flags for full boxes
    std::uint32_t channels = 2;
    std::uint32_t bitsPerSample = 16;
    std::uint32_t sampleRate = 0;           // rates above 65535 are stored as 0 (the codec config has the rate)
    std::uint32_t timescale = 0;            // normally the sample rate
    // Timescale units inside the packets' total duration that players must skip.
    std::uint32_t encoderDelay = 0;
    std::uint32_t padding = 0;
    std::string language = "und";
};
struct MuxResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// ftyp (M4A, compatible M4A/mp42/isom), moov with one sound track, mdat. The movie timescale
// equals the media timescale, so the edit list is exact. An edit list is written when the
// delay or padding is not zero, and iTunSMPB too when timescale == sampleRate.
// Creation and modification times are zero; the output depends only on the arguments.
[[nodiscard]] MuxResult MuxM4a(const MuxTrack&, std::span<const Packet>, const Limits& = {}) noexcept;
// esds payload (with version/flags) around a DecoderSpecificInfo; objectType 0x40 is AAC.
[[nodiscard]] std::vector<std::byte> MakeEsds(Bytes decoderSpecificInfo, std::uint32_t averageBitrate,
    std::uint32_t maximumBitrate, std::uint32_t bufferBytes = 0, std::uint8_t objectType = 0x40);
} // namespace arken::fmt::mp4

// Registers m4a, mp4, mov and threegp, the PCM audio decoders and samples.
void arken_fmt_mp4_register(arken::file_conversion::v1::registry::Registry&);
