#include "arken_fmt_alac_v1/alac.hpp"
#include "layout.hpp"
#include <algorithm>
#include <cstring>
#include <new>
// Apple's codec; its bit utilities define short macros, so it comes last.
#include <ALACDecoder.h>
#include <ALACBitUtilities.h>

namespace arken::fmt::alac {
namespace {
std::uint32_t Byte(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t Word(Bytes b, std::size_t p) { return (Byte(b, p) << 24) | (Byte(b, p + 1) << 16) | (Byte(b, p + 2) << 8) | Byte(b, p + 3); }
std::uint64_t Rescale(std::uint64_t value, std::uint64_t to, std::uint64_t from) {
    if (from == 0) return 0;
    if (to == from) return value;
    __extension__ using Wide = unsigned __int128;
    const Wide scaled = (Wide(value) * to + from / 2) / from;
    return scaled > ~std::uint64_t(0) ? ~std::uint64_t(0) : static_cast<std::uint64_t>(scaled);
}
std::uint32_t Codec(const mp4::SampleEntry& entry) { return entry.originalCodec ? entry.originalCodec : entry.codec; }
struct Segment { std::uint64_t start, count; };

struct Failed { Error error; mp4::Error container = mp4::Error::none; std::uint64_t packet = 0; };

const mp4::Track& Select(const mp4::Movie& movie, std::uint32_t wanted, DecodeResult& result) {
    for (std::uint32_t i = 0;; ++i) {
        const auto* track = mp4::AudioTrack(movie, wanted ? wanted - 1 : i);
        if (!track) {
            if (wanted || i == 0) throw Failed{Error::container, mp4::Error::no_audio_track};
            throw Failed{Error::unsupported_codec};
        }
        const auto* entry = track->entry();
        // Remember the first codec for the message.
        if (entry && result.codec.empty()) result.codec = mp4::TagText(Codec(*entry));
        if (entry && Codec(*entry) == mp4::Tag("alac")) {
            result.codec = "alac";
            result.report.audioTrack = wanted ? wanted : i + 1;
            return *track;
        }
        if (wanted) {
            if (!entry) throw Failed{Error::container, track->tableError == mp4::Error::none ? mp4::Error::no_samples : track->tableError};
            throw Failed{Error::unsupported_codec};
        }
    }
}

Config Validate(const mp4::SampleEntry& entry, const Limits& limits) {
    if (entry.codecConfig.empty()) throw Failed{Error::missing_config};
    auto config = ParseConfig(entry.codecConfig);
    if (!config) throw Failed{Error::invalid_config};
    if (config->channels == 0) config->channels = entry.channels;
    if (config->sampleRate == 0) config->sampleRate = entry.sampleRate;
    if (config->compatibleVersion != 0) throw Failed{Error::unsupported_version};
    if (config->bitDepth != 16 && config->bitDepth != 20 && config->bitDepth != 24 && config->bitDepth != 32) throw Failed{Error::unsupported_bit_depth};
    if (config->channels == 0 || config->channels > std::min(limits.maximumChannels, 8u)) throw Failed{Error::channel_limit};
    if (config->sampleRate == 0 || config->sampleRate > limits.maximumSampleRate) throw Failed{Error::sample_rate_limit};
    // Rice parameters longer than 16 bits do not fit the bitstream; encoders write 14. FFmpeg writes 0 at
    // compression level 0, where every packet is uncompressed; the codec refuses a compressed one then.
    if (config->frameLength == 0 || config->kb > 16) throw Failed{Error::invalid_config};
    if (config->frameLength > limits.maximumFrameLength || config->frameLength > (1u << 20)) throw Failed{Error::frame_size_limit};
    return *config;
}

void Run(Bytes source, const mp4::Movie& movie, const DecodeOptions& options, const Limits& limits, DecodeResult& result) {
    const auto& track = Select(movie, options.audioTrack, result);
    const auto& entry = *track.entry();
    if (entry.encrypted) throw Failed{Error::container, mp4::Error::encrypted};
    const auto config = Validate(entry, limits);
    if (track.tableError != mp4::Error::none) throw Failed{Error::container, track.tableError};
    if (entry.externalData) throw Failed{Error::container, mp4::Error::external_data};
    if (track.tableSkipped || track.sampleCount == 0) throw Failed{Error::no_samples};
    for (const auto& edit : track.edits)
        if (edit.mediaTime >= 0 && edit.rate != 0x10000) throw Failed{Error::unsupported_edit_list};
    // Joined recordings repeat the description; only a different configuration is a change.
    for (std::uint32_t last = 0; const auto& run : track.runs) {
        if (run.description == last) continue;
        last = run.description;
        if (run.description >= track.entries.size()) throw Failed{Error::multiple_descriptions};
        const auto& other = track.entries[run.description];
        if (other.codec != entry.codec || other.encrypted || other.externalData || other.codecConfig != entry.codecConfig) throw Failed{Error::multiple_descriptions};
    }

    const std::uint32_t channels = config.channels, bits = config.bitDepth;
    auto& report = result.report;
    // Where each stream channel goes in the model.
    std::array<std::uint32_t, 8> place = {0, 1, 2, 3, 4, 5, 6, 7};
    std::optional<std::uint32_t> mask;
    const auto& layout = internal::kLayouts[channels - 1];
    if (config.layoutTag != 0 && config.layoutTag != layout.tag) {
        // "Discrete in order" is a statement that there are no positions, not a loss.
        report.channelLayoutIgnored = config.layoutTag != (internal::kDiscreteInOrder | channels);
    } else if (channels > 2) {
        report.channelLayoutAssumed = config.layoutTag == 0;
        report.channelsReordered = true;
        mask = internal::Mask(layout);
        for (std::uint32_t i = 0; i < channels; ++i) place[i] = internal::WaveIndex(*mask, layout.speakers[i]);
    }

    ALACDecoder decoder;
    {
        alignas(ALACSpecificConfig) std::array<std::uint8_t, sizeof(ALACSpecificConfig)> cookie{};
        static_assert(sizeof(ALACSpecificConfig) == 24);
        const std::uint32_t words[6] = {config.frameLength, (bits << 16) | (config.pb << 8) | config.mb,
            (config.kb << 24) | (channels << 16) | config.maxRun, config.maxFrameBytes, config.averageBitrate, config.sampleRate};
        for (std::size_t i = 0; i < cookie.size(); ++i) cookie[i] = static_cast<std::uint8_t>(words[i / 4] >> (24 - 8 * (i % 4)));
        const auto status = decoder.Init(cookie.data(), static_cast<std::uint32_t>(cookie.size()));
        if (status != 0) throw Failed{status == kALAC_MemFullError ? Error::allocation_failed : Error::codec_failed};
    }
    // Native 16-bit, packed little-endian 24-bit (20-bit left-aligned) or native 32-bit samples.
    std::vector<std::int32_t> scratch(std::size_t(config.frameLength) * channels);
    auto* const raw = reinterpret_cast<std::uint8_t*>(scratch.data());

    auto& samples = result.audio.samples;
    const auto capacity = limits.maximumTotalSamples / channels;
    const auto expected = std::min({capacity, Rescale(track.mediaDuration, config.sampleRate, track.timescale),
        track.sampleCount > capacity ? capacity : track.sampleCount * config.frameLength});
    samples.reserve(static_cast<std::size_t>(expected * channels));
    std::uint64_t frames = 0;
    // A sample table can point at the same bytes again and again, and packets padded with fill
    // elements need not hold any frames, so the sample limit alone does not bound the work.
    std::uint64_t consumed = 0;
    for (std::uint64_t i = 0; i < track.sampleCount; ++i) {
        const auto packet = mp4::SampleBytes(source, track, i);
        if (!packet) throw Failed{Error::container, mp4::Error::truncated};
        if (packet->empty() || packet->size() >= (1u << 28)) throw Failed{Error::corrupt_packet, mp4::Error::none, i + 1};
        consumed += packet->size();
        // Repeated packets are fine as long as they carry audio: no real one needs 16 bytes per sample.
        if (consumed > source.size() + frames * channels * 16) throw Failed{Error::sample_limit};
        BitBuffer buffer;
        // The decoder only reads through this pointer.
        BitBufferInit(&buffer, const_cast<std::uint8_t*>(reinterpret_cast<const std::uint8_t*>(packet->data())), static_cast<std::uint32_t>(packet->size()));
        std::uint32_t count = 0;
        if (decoder.Decode(&buffer, raw, config.frameLength, channels, &count) != 0 || count > config.frameLength)
            throw Failed{Error::corrupt_packet, mp4::Error::none, i + 1};
        // CoreAudio may close a file with a packet of no frames.
        if (count == 0) { ++report.emptyPackets; continue; }
        if (count > capacity - frames) throw Failed{Error::sample_limit};
        const auto base = samples.size();
        samples.resize(base + std::size_t(count) * channels);
        const std::uint8_t* in = raw;
        for (std::uint32_t f = 0; f < count; ++f)
            for (std::uint32_t c = 0; c < channels; ++c) {
                std::int32_t value = 0;
                if (bits == 16) {
                    std::int16_t narrow = 0;
                    std::memcpy(&narrow, in, 2);
                    value = narrow;
                    in += 2;
                } else if (bits == 32) {
                    std::memcpy(&value, in, 4);
                    in += 4;
                } else {
                    const auto packed = (std::uint32_t(in[2]) << 24) | (std::uint32_t(in[1]) << 16) | (std::uint32_t(in[0]) << 8);
                    value = static_cast<std::int32_t>(packed) >> (32 - bits); // C++20: arithmetic
                    in += 3;
                }
                samples[base + std::size_t(f) * channels + place[c]] = value;
            }
        frames += count;
    }
    report.packets = track.sampleCount;

    // Presentation: the edit list or iTunSMPB decides which frames are heard.
    std::vector<Segment> segments;
    std::uint64_t presented = 0;
    const auto trim = mp4::AudioTrimming(movie, track, config.sampleRate);
    if (!trim.complex) {
        report.emptyFrames = trim.emptyFrames;
        if (trim.start >= frames) throw Failed{Error::no_samples};
        const auto left = frames - trim.start;
        presented = trim.frames ? std::min(*trim.frames, left) : left;
        segments.push_back({trim.start, presented});
        report.leadingFramesTrimmed = trim.start;
        report.trailingFramesTrimmed = left - presented;
        report.editsApplied = trim.source == mp4::Trim::Source::none ? 0 : 1;
    } else {
        for (const auto& edit : track.edits) {
            const auto length = Rescale(edit.duration, config.sampleRate, movie.timescale);
            if (edit.mediaTime < 0) {
                report.emptyFrames += std::min(~std::uint64_t(0) - report.emptyFrames, length);
                continue;
            }
            ++report.editsApplied;
            const auto start = Rescale(static_cast<std::uint64_t>(edit.mediaTime), config.sampleRate, track.timescale);
            if (start >= frames) continue;
            const auto count = std::min(length, frames - start);
            if (count > capacity - presented) throw Failed{Error::unsupported_edit_list};
            segments.push_back({start, count});
            presented += count;
        }
    }
    if (presented == 0) throw Failed{Error::no_samples};
    if (segments.size() == 1) {
        const auto from = static_cast<std::ptrdiff_t>(segments[0].start * channels);
        const auto count = static_cast<std::ptrdiff_t>(presented * channels);
        if (from != 0) std::copy(samples.begin() + from, samples.begin() + from + count, samples.begin());
        samples.resize(static_cast<std::size_t>(count));
    } else {
        std::vector<std::int32_t> joined;
        joined.reserve(static_cast<std::size_t>(presented * channels));
        for (const auto& segment : segments) {
            const auto from = samples.begin() + static_cast<std::ptrdiff_t>(segment.start * channels);
            joined.insert(joined.end(), from, from + static_cast<std::ptrdiff_t>(segment.count * channels));
        }
        samples = std::move(joined);
    }
    auto& audio = result.audio;
    audio.sampleRate = config.sampleRate; audio.channels = channels; audio.bitsPerSample = bits;
    audio.frames = presented; audio.channelMask = mask;
    report.containerRateDiffers = entry.sampleRate != config.sampleRate;
}
} // namespace

std::optional<Config> ParseConfig(Bytes b) noexcept {
    // Older files wrap the configuration: 'frma' atom (12 bytes), then an 'alac' full atom header (12).
    if (b.size() >= 12 && Word(b, 4) == mp4::Tag("frma")) b = b.subspan(12);
    if (b.size() >= 12 && Word(b, 4) == mp4::Tag("alac")) b = b.subspan(12);
    if (b.size() < 24) return std::nullopt;
    Config c;
    c.frameLength = Word(b, 0);
    c.compatibleVersion = Byte(b, 4); c.bitDepth = Byte(b, 5); c.pb = Byte(b, 6); c.mb = Byte(b, 7);
    c.kb = Byte(b, 8); c.channels = Byte(b, 9); c.maxRun = (Byte(b, 10) << 8) | Byte(b, 11);
    c.maxFrameBytes = Word(b, 12); c.averageBitrate = Word(b, 16); c.sampleRate = Word(b, 20);
    if (b.size() >= 40 && Word(b, 28) == mp4::Tag("chan")) c.layoutTag = Word(b, 36);
    return c;
}

DecodeResult Decode(Bytes source, const mp4::Movie& movie, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](const Failed& failed) {
        result.error = failed.error; result.containerError = failed.container; result.packet = failed.packet;
        result.audio = {}; result.report = {};
    };
    try { Run(source, movie, options, limits, result); }
    catch (const Failed& failed) { fail(failed); }
    catch (const std::bad_alloc&) { fail({Error::allocation_failed}); }
    return result;
}
DecodeResult Decode(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    const auto parsed = mp4::Parse(source, limits.container, {.audioTablesOnly = true});
    if (parsed) return Decode(source, parsed.movie, options, limits);
    DecodeResult result;
    result.error = Error::container;
    result.containerError = parsed.error;
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "ok";
    case Error::container: return "container";
    case Error::unsupported_codec: return "unsupported_codec";
    case Error::missing_config: return "missing_codec_configuration";
    case Error::invalid_config: return "invalid_codec_configuration";
    case Error::unsupported_version: return "unsupported_version";
    case Error::unsupported_bit_depth: return "unsupported_bit_depth";
    case Error::channel_limit: return "channel_limit";
    case Error::sample_rate_limit: return "sample_rate_limit";
    case Error::frame_size_limit: return "frame_size_limit";
    case Error::corrupt_packet: return "corrupt_stream";
    case Error::sample_limit: return "sample_limit";
    case Error::no_samples: return "no_samples";
    case Error::unsupported_edit_list: return "unsupported_edit_list";
    case Error::multiple_descriptions: return "multiple_descriptions";
    case Error::invalid_audio: return "invalid_audio";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::container: return "The MP4 container could not be processed.";
    case Error::unsupported_codec: return "The audio is not Apple Lossless.";
    case Error::missing_config: return "The Apple Lossless track has no codec configuration.";
    case Error::invalid_config: return "The Apple Lossless codec configuration is damaged.";
    case Error::unsupported_version: return "The Apple Lossless track needs a newer codec version.";
    case Error::unsupported_bit_depth: return "Apple Lossless audio must have 16, 20, 24 or 32 bits per sample.";
    case Error::channel_limit: return "The audio has no channels, or more than the eight Apple Lossless supports.";
    case Error::sample_rate_limit: return "The audio sample rate is outside the admitted range.";
    case Error::frame_size_limit: return "The Apple Lossless packets are longer than this conversion admits.";
    case Error::corrupt_packet: return "An Apple Lossless packet is damaged or incomplete.";
    case Error::sample_limit: return "The decoded audio is larger than this conversion admits.";
    case Error::no_samples: return "The audio is empty.";
    case Error::unsupported_edit_list: return "The audio track has an edit that changes the playback rate or repeats too much audio.";
    case Error::multiple_descriptions: return "The audio track changes its format midway.";
    case Error::invalid_audio: return "The audio samples do not match their declared layout or bit depth.";
    case Error::output_limit: return "The encoded file would be larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::codec_failed: return "The Apple Lossless codec refused the configuration.";
    }
    return "Unknown Apple Lossless error.";
}
} // namespace arken::fmt::alac
