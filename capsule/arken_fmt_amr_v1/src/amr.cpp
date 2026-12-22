#include "arken_fmt_amr_v1/amr.hpp"
#include "codec.hpp"
#include <algorithm>
#include <limits>
#include <new>

namespace arken::fmt::amr {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::string_view magicNarrow = "#!AMR\n", magicWide = "#!AMR-WB\n",
    magicNarrowMulti = "#!AMR_MC1.0\n", magicWideMulti = "#!AMR-WB_MC1.0\n";
constexpr std::uint8_t reserved = 0xff;
// Payload octets after the header, by frame type (RFC 4867 / 3GPP TS 26.101 and 26.201).
constexpr std::array<std::uint8_t, 16> payloadNarrow{12, 13, 15, 17, 19, 20, 26, 31, 5,
    reserved, reserved, reserved, reserved, reserved, reserved, 0};
constexpr std::array<std::uint8_t, 16> payloadWide{17, 23, 32, 36, 40, 46, 50, 58, 60, 5,
    reserved, reserved, reserved, reserved, 0, 0};
constexpr std::uint32_t typeNoData = 15, typeLost = 14;

bool StartsWith(Bytes b, std::string_view text) {
    return b.size() >= text.size() && std::equal(text.begin(), text.end(), b.begin(),
        [](char a, std::byte c) { return static_cast<unsigned char>(a) == std::to_integer<unsigned char>(c); });
}
bool IsPrefixOf(Bytes b, std::string_view text) { return b.size() < text.size() && StartsWith(b, text.substr(0, b.size())); }
struct Frame {
    std::uint32_t type;
    bool good;
    std::size_t payload;
};
Frame Header(std::byte value) {
    const auto header = std::to_integer<std::uint32_t>(value);
    return {(header >> 3) & 15, (header & 4) != 0, 0};
}
Error CheckMagic(Band band, Bytes source) {
    if (StartsWith(source, magicNarrowMulti) || StartsWith(source, magicWideMulti)) return Error::multichannel;
    const auto expected = band == Band::narrow ? magicNarrow : magicWide;
    if (StartsWith(source, expected)) return Error::none;
    if (StartsWith(source, band == Band::narrow ? magicWide : magicNarrow)) return Error::wrong_band;
    return IsPrefixOf(source, expected) ? Error::truncated : Error::wrong_magic;
}
// Walks every frame header. Nothing is allocated; the loop is bounded by the source size.
Error Scan(Band band, Bytes body, const Limits& limits, FrameStats& stats) {
    const auto& sizes = band == Band::narrow ? payloadNarrow : payloadWide;
    const std::uint32_t sid = band == Band::narrow ? 8 : 9;
    for (std::size_t at = 0; at < body.size();) {
        const auto frame = Header(body[at]);
        if ((std::to_integer<std::uint32_t>(body[at]) & 0x83) != 0) ++stats.paddingBitsSet;
        const std::size_t size = sizes[frame.type];
        if (size == reserved) return Error::reserved_frame_type;
        ++at;
        if (body.size() - at < size) return Error::truncated;
        at += size;
        if (++stats.frames > limits.maximumFrames) return Error::frame_limit;
        if (stats.frames > limits.maximumTotalSamples / FrameSamples(band)) return Error::sample_limit;
        if (frame.type < sid) ++stats.speechFrames[frame.type];
        else if (frame.type == sid) ++stats.sidFrames;
        else if (frame.type == typeLost) ++stats.lostFrames;
        else ++stats.noDataFrames;
        if (frame.type <= sid && !frame.good) ++stats.badQualityFrames;
    }
    return stats.frames == 0 ? Error::no_frames : Error::none;
}
template <std::size_t Samples, class Codec>
void DecodeFrames(Bytes body, const std::array<std::uint8_t, 16>& sizes, std::vector<std::int32_t>& samples) {
    Codec codec;
    std::array<std::uint8_t, 64> payload{};
    std::array<std::int16_t, Samples> pcm{};
    auto out = samples.begin();
    for (std::size_t at = 0; at < body.size();) {
        const auto frame = Header(body[at++]);
        const std::size_t size = sizes[frame.type];
        for (std::size_t i = 0; i < size; ++i) payload[i] = std::to_integer<std::uint8_t>(body[at + i]);
        at += size;
        codec.decode(frame.type, frame.good, std::span<const std::uint8_t>(payload).first(size), pcm);
        out = std::copy(pcm.begin(), pcm.end(), out);
    }
}
}

std::string_view ModeName(Band band, std::uint32_t mode) noexcept {
    static constexpr std::array<std::string_view, 8> narrow{"4.75", "5.15", "5.9", "6.7", "7.4", "7.95", "10.2", "12.2"};
    static constexpr std::array<std::string_view, 9> wide{"6.6", "8.85", "12.65", "14.25", "15.85", "18.25", "19.85", "23.05", "23.85"};
    if (band == Band::narrow) return mode < narrow.size() ? narrow[mode] : std::string_view{};
    return mode < wide.size() ? wide[mode] : std::string_view{};
}

DecodeResult Decode(Band band, Bytes source, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [](Error error) { DecodeResult r; r.error = error; return r; };
    try {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
        if (const auto error = CheckMagic(band, source); error != Error::none) return fail(error);
        const auto body = source.subspan((band == Band::narrow ? magicNarrow : magicWide).size());
        if (const auto error = Scan(band, body, limits, result.stats); error != Error::none) return fail(error);
        auto& audio = result.audio;
        audio.sampleRate = SampleRate(band);
        audio.channels = 1;
        audio.bitsPerSample = 16;
        audio.frames = result.stats.frames * FrameSamples(band);
        audio.samples.resize(static_cast<std::size_t>(audio.frames));
        if (band == Band::narrow) DecodeFrames<160, detail::NarrowbandDecoder>(body, payloadNarrow, audio.samples);
        else DecodeFrames<320, detail::WidebandDecoder>(body, payloadWide, audio.samples);
        return result;
    } catch (...) { return fail(Error::allocation_failed); } // only the allocator throws
}

EncodeResult EncodeNarrowband(const arken::audio::v1::Audio& audio, std::uint32_t mode, const Limits& limits) noexcept {
    const auto fail = [](Error error) { EncodeResult r; r.error = error; return r; };
    try {
        if (mode > 7) return fail(Error::invalid_mode);
        if (audio.sampleRate != 8000) return fail(Error::unsupported_sample_rate);
        if (audio.channels != 1) return fail(Error::unsupported_channels);
        if (audio.bitsPerSample != 16) return fail(Error::unsupported_bit_depth);
        if (audio.samples.size() != audio.frames) return fail(Error::invalid_audio);
        if (audio.samples.empty()) return fail(Error::no_frames);
        if (audio.samples.size() > limits.maximumTotalSamples) return fail(Error::sample_limit);
        const std::uint64_t total = audio.samples.size(), frames = total / 160 + (total % 160 != 0);
        if (frames > limits.maximumFrames) return fail(Error::frame_limit);
        const std::size_t frameBytes = payloadNarrow[mode] + 1u;
        if (magicNarrow.size() > limits.maximumOutputBytes ||
            frames > (limits.maximumOutputBytes - magicNarrow.size()) / frameBytes) return fail(Error::output_limit);
        for (const auto sample : audio.samples)
            if (sample < -32768 || sample > 32767) return fail(Error::invalid_audio);
        EncodeResult result;
        result.frames = frames;
        result.paddedSamples = static_cast<std::uint32_t>(frames * 160 - total);
        result.bytes.reserve(static_cast<std::size_t>(magicNarrow.size() + frames * frameBytes));
        for (const char c : magicNarrow) result.bytes.push_back(static_cast<std::byte>(c));
        detail::NarrowbandEncoder codec;
        std::array<std::int16_t, 160> speech{};
        std::array<std::uint8_t, 32> packed{};
        for (std::size_t at = 0; at < audio.samples.size(); at += 160) {
            const auto count = std::min<std::size_t>(160, audio.samples.size() - at);
            speech.fill(0);
            for (std::size_t i = 0; i < count; ++i) speech[i] = static_cast<std::int16_t>(audio.samples[at + i]);
            if (codec.encode(mode, speech, packed) != frameBytes) return fail(Error::codec_failed);
            for (std::size_t i = 0; i < frameBytes; ++i) result.bytes.push_back(std::byte{packed[i]});
        }
        return result;
    } catch (...) { return fail(Error::allocation_failed); } // only the allocator throws
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::wrong_magic: return "wrong_magic";
    case Error::wrong_band: return "wrong_band";
    case Error::multichannel: return "unsupported_multichannel";
    case Error::reserved_frame_type: return "reserved_frame_type";
    case Error::no_frames: return "no_frames";
    case Error::sample_limit: return "sample_limit";
    case Error::frame_limit: return "frame_limit";
    case Error::output_limit: return "output_limit";
    case Error::unsupported_sample_rate: return "unsupported_sample_rate";
    case Error::unsupported_channels: return "unsupported_channels";
    case Error::unsupported_bit_depth: return "unsupported_bit_depth";
    case Error::invalid_audio: return "invalid_audio";
    case Error::invalid_mode: return "invalid_options";
    case Error::allocation_failed: return "allocation_failed";
    case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::source_limit: return "The AMR file is larger than this conversion admits.";
    case Error::truncated: return "The AMR file ends inside its header or a speech frame.";
    case Error::wrong_magic: return "The file does not start with an AMR storage header.";
    case Error::wrong_band: return "The file holds the other AMR codec: '#!AMR' files are format amr (narrowband), '#!AMR-WB' files are format awb (wideband).";
    case Error::multichannel: return "Multichannel AMR storage files (MC1.0) are not supported; only single-channel files are read.";
    case Error::reserved_frame_type: return "The AMR file contains a reserved frame type, so its frames cannot be delimited.";
    case Error::no_frames: return "There is no audio: the file or the input holds no speech frames.";
    case Error::sample_limit: return "The decoded audio is longer than this conversion admits.";
    case Error::frame_limit: return "The audio has more 20 ms frames than this conversion admits.";
    case Error::output_limit: return "The AMR output would be larger than this conversion admits.";
    case Error::unsupported_sample_rate: return "AMR-NB output requires 8000 Hz audio; set the audio option sample_rate to 8000 (and channels to 1).";
    case Error::unsupported_channels: return "AMR-NB output requires mono audio; set the audio option channels to 1 (and sample_rate to 8000).";
    case Error::unsupported_bit_depth: return "AMR-NB output requires 16-bit audio; set the audio option bit_depth to 16 (with sample_rate 8000 and channels 1).";
    case Error::invalid_audio: return "The audio samples are inconsistent with their declared format.";
    case Error::invalid_mode: return "Option 'mode' must be one of 4.75, 5.15, 5.9, 6.7, 7.4, 7.95, 10.2 or 12.2.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::codec_failed: return "The AMR encoder failed.";
    }
    return "The AMR conversion failed.";
}
}
