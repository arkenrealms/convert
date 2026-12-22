#include "arken_fmt_aac_v1/aac.hpp"
#include "arken_fmt_mp4_v1/mp4.hpp"
#include <aacdecoder_lib.h>
#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <new>

namespace arken::fmt::aac {
namespace {
constexpr std::uint32_t kMaximumChannels = 8;
constexpr std::uint32_t kMaximumFrameLength = 4096;
constexpr std::size_t kMaximumPacket = 32768;
constexpr std::uint32_t kMinimumFrameLength = 120; // shortest AAC frame (ELD)
constexpr std::array<std::uint32_t, 13> kRates = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

struct Stop { Error error; std::string message; };
[[noreturn]] void Reject(Error error, std::string message = {}) { throw Stop{error, std::move(message)}; }

std::uint32_t Octet(Bytes b, std::size_t at) { return std::to_integer<std::uint32_t>(b[at]); }
bool Starts(Bytes b, std::string_view text) {
    if (b.size() < text.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (Octet(b, i) != static_cast<unsigned char>(text[i])) return false;
    return true;
}
std::uint64_t Rescale(std::uint64_t value, std::uint64_t to, std::uint64_t from) { // rounds to nearest, saturates
    if (from == 0) return 0;
    const auto whole = value / from, rest = value % from; // to, from < 2^32
    if (whole != 0 && to > (~std::uint64_t(0) >> 1) / whole) return ~std::uint64_t(0) >> 1;
    return whole * to + (rest * to + from / 2) / from;
}

std::string ObjectName(std::uint32_t type) {
    switch (type) {
    case 1: return "AAC Main";
    case 3: return "AAC SSR";
    case 4: return "AAC LTP";
    case 6: return "AAC Scalable";
    case 20: return "ER AAC Scalable";
    case 22: return "ER BSAC";
    case 32: case 33: case 34: return "MPEG audio in MP4";
    case 36: return "MPEG-4 ALS";
    case 42: return "xHE-AAC (USAC)";
    default: return "Audio object type " + std::to_string(type);
    }
}

// --- decoder ------------------------------------------------------------------------

struct Closer { void operator()(AAC_DECODER_INSTANCE* handle) const noexcept { aacDecoder_Close(handle); } };

// Maps the library's channel description to WAVE speaker bits; empty when a position has none.
std::vector<std::uint32_t> SpeakerBits(const CStreamInfo& info) {
    const auto channels = static_cast<std::size_t>(info.numChannels);
    std::vector<std::uint32_t> bits(channels, 0);
    if (!info.pChannelType || !info.pChannelIndices) return {};
    std::uint32_t front = 0, side = 0, back = 0;
    for (std::size_t c = 0; c < channels; ++c) {
        if (info.pChannelType[c] == ACT_FRONT) ++front;
        if (info.pChannelType[c] == ACT_SIDE) ++side;
        if (info.pChannelType[c] == ACT_BACK) ++back;
    }
    constexpr std::uint32_t FL = 1, FR = 2, FC = 4, LFE = 8, BL = 16, BR = 32, FLC = 64, FRC = 128, BC = 256, SL = 512, SR = 1024;
    const std::array<std::vector<std::uint32_t>, 6> fronts = {{{}, {FC}, {FL, FR}, {FC, FL, FR}, {FLC, FRC, FL, FR}, {FC, FLC, FRC, FL, FR}}};
    const std::array<std::vector<std::uint32_t>, 4> backs = {{{}, {BC}, {BL, BR}, {BL, BR, BC}}};
    if (front > 5 || side > 2 || side == 1 || back > 3) return {};
    std::uint32_t mask = 0;
    for (std::size_t c = 0; c < channels; ++c) {
        const std::uint32_t index = info.pChannelIndices[c];
        std::uint32_t bit = 0;
        switch (info.pChannelType[c]) {
        case ACT_FRONT: if (index < front) { bit = fronts[front][index]; } break;
        case ACT_SIDE: if (index < 2) { bit = index ? SR : SL; } break;
        case ACT_BACK: if (index < back) { bit = backs[back][index]; } break;
        case ACT_LFE: if (index == 0) { bit = LFE; } break;
        default: break;
        }
        if (bit == 0 || (mask & bit)) return {};
        mask |= bit;
        bits[c] = bit;
    }
    return bits;
}

// FAAC writes its name into a fill element of the first frame ("libfaac 1.x") and has a delay of
// 1024 frames that its users never store in the container. The text is not byte aligned.
constexpr std::uint32_t kFaacDelay = 1024;
bool WrittenByFaac(Bytes b) {
    constexpr std::uint64_t name = 0x6c6962666161630aull >> 8; // "libfaac"
    constexpr std::uint64_t mask = (std::uint64_t(1) << 56) - 1;
    std::uint64_t window = 0;
    for (std::size_t i = 0; i < std::min<std::size_t>(b.size(), 64); ++i)
        for (int bit = 7; bit >= 0; --bit) {
            window = ((window << 1) | ((Octet(b, i) >> bit) & 1)) & mask;
            if (window == name) return true;
        }
    return false;
}

class Decoder {
public:
    Decoder(TRANSPORT_TYPE transport, const DecodeOptions& options, const Limits& limits, DecodeResult& result)
        : handle_(aacDecoder_Open(transport, 1)), skip_(options.skipDamaged), limits_(limits), result_(result),
          buffer_(std::size_t(kMaximumChannels) * kMaximumFrameLength) {
        if (!handle_) Reject(Error::allocation_failed);
        // The plain decoded signal: no limiter, loudness normalization, dynamic range
        // compression or downmix, and concealment without extra delay.
        const std::pair<AACDEC_PARAM, INT> settings[] = {{AAC_PCM_LIMITER_ENABLE, 0}, {AAC_CONCEAL_METHOD, 1},
            {AAC_PCM_OUTPUT_CHANNEL_MAPPING, 1}, {AAC_PCM_MIN_OUTPUT_CHANNELS, -1}, {AAC_PCM_MAX_OUTPUT_CHANNELS, -1},
            {AAC_DRC_BOOST_FACTOR, 0}, {AAC_DRC_ATTENUATION_FACTOR, 0}, {AAC_DRC_REFERENCE_LEVEL, -1},
            {AAC_DRC_HEAVY_COMPRESSION, 0}, {AAC_UNIDRC_SET_EFFECT, -1}};
        for (const auto& [name, value] : settings)
            if (aacDecoder_SetParam(handle_.get(), name, value) != AAC_DEC_OK) Reject(Error::codec_failed);
    }
    // A stream labelled AAC Main, SSR or LTP is decoded as AAC-LC as long as it uses only the tools
    // of AAC-LC (many writers mislabel plain AAC-LC). The library reports every other tool as an error,
    // so nothing is decoded wrongly.
    void relabelled(std::uint32_t objectType) {
        relabelled_ = objectType;
        result_.report.relabelledProfile = true;
    }
    // Channel configuration 0: the layout is in a program config element.
    void customLayout() { customLayout_ = true; }
    void configure(Bytes config) {
        std::vector<UCHAR> copy(config.size());
        for (std::size_t i = 0; i < copy.size(); ++i) copy[i] = static_cast<UCHAR>(Octet(config, i));
        UCHAR* pointer = copy.data();
        const auto length = static_cast<UINT>(copy.size());
        if (const auto status = aacDecoder_ConfigRaw(handle_.get(), &pointer, &length); status != AAC_DEC_OK)
            Reject(status == AAC_DEC_UNSUPPORTED_AOT ? Error::unsupported_profile
                : customLayout_ || status == AAC_DEC_UNSUPPORTED_CHANNELCONFIG ? Error::unsupported_channel_layout : Error::invalid_configuration);
    }
    // One transport frame holding `blocks` access units.
    void packet(Bytes bytes, std::uint32_t blocks) {
        if (packets_ == 0 && WrittenByFaac(bytes)) result_.report.faacDelay = true;
        const auto index = packets_;
        packets_ += blocks;
        std::uint32_t decoded = 0;
        if (feed(bytes))
            while (decoded < blocks && decode(0)) ++decoded;
        if (decoded == blocks) return;
        if (channels_ == 0 && index == 0 && (customLayout_ || status_ == AAC_DEC_UNSUPPORTED_CHANNELCONFIG)) Reject(Error::unsupported_channel_layout);
        if (relabelled_ != 0)
            Reject(Error::unsupported_profile, ObjectName(relabelled_) + " tools that AAC-LC does not have are used, which is not supported.");
        if (!skip_)
            Reject(Error::corrupt_stream, "AAC frame " + std::to_string(index + decoded + 1) + " is damaged. Set skip_damaged to true to conceal damaged frames.");
        result_.report.damagedPackets += blocks - decoded;
        aacDecoder_SetParam(handle_.get(), AAC_TPDEC_CLEAR_BUFFER, 1);
        // Before the first good frame there is no output format yet and nothing to conceal.
        for (; decoded < blocks && channels_ != 0; ++decoded)
            if (!decode(AACDEC_CONCEAL)) silence();
    }
    // Drains the decoder's own delay (SBR filter banks) and removes it at the front, so the
    // output is aligned with the coded frames.
    void finish() {
        if (channels_ == 0 || samples().empty()) Reject(Error::no_samples);
        // The library doubles a mono HE-AAC signal even when no parametric stereo ever arrives.
        const bool doubled = channels_ == 2 && result_.report.coreChannels == 1 && !(flags_ & (AC_PS_PRESENT | AC_MPS_PRESENT));
        const std::uint64_t coded = samples().size() / channels_;
        std::uint64_t delay = delay_;
        if (delay != 0) {
            for (int i = 0; i < 8 && samples().size() / channels_ < coded + delay; ++i)
                if (!decode(AACDEC_FLUSH, true)) silence(true);
            if (samples().size() / channels_ < coded + delay) Reject(Error::codec_failed);
            samples().erase(samples().begin(), samples().begin() + static_cast<std::ptrdiff_t>(delay * channels_));
            samples().resize(static_cast<std::size_t>(coded * channels_));
        }
        if (doubled) {
            for (std::size_t i = 0; i < coded; ++i) samples()[i] = samples()[2 * i];
            samples().resize(static_cast<std::size_t>(coded));
            channels_ = 1;
            result_.report.monoPartsDuplicated = false;
        }
        auto& audio = result_.audio;
        audio.sampleRate = rate_;
        audio.channels = channels_;
        audio.bitsPerSample = 16;
        audio.frames = coded;
        result_.report.packets = packets_;
        layout();
    }
    void profile(std::uint32_t objectType) {
        auto& name = result_.report.profile;
        switch (objectType) {
        case 17: name = "ER AAC-LC"; break;
        case 23: name = "AAC-LD"; break;
        case 39: name = "AAC-ELD"; break;
        default: name = (flags_ & AC_PS_PRESENT) ? "HE-AAC v2" : (flags_ & AC_SBR_PRESENT) ? "HE-AAC" : "AAC-LC"; break;
        }
    }

private:
    std::vector<std::int32_t>& samples() { return result_.audio.samples; }
    bool feed(Bytes bytes) {
        // The library's input buffer. Checked before the copy: overlapping MP4 samples can name the same bytes many times.
        if (bytes.empty() || bytes.size() > kMaximumPacket) return false;
        // The library takes a non-const pointer but only reads.
        copy_.assign(reinterpret_cast<const UCHAR*>(bytes.data()), reinterpret_cast<const UCHAR*>(bytes.data()) + bytes.size());
        UCHAR* pointer = copy_.data();
        const auto size = static_cast<UINT>(copy_.size());
        UINT left = size;
        return aacDecoder_Fill(handle_.get(), &pointer, &size, &left) == AAC_DEC_OK && left == 0;
    }
    bool decode(UINT flags, bool draining = false) {
        const auto status = aacDecoder_DecodeFrame(handle_.get(), buffer_.data(), static_cast<INT>(buffer_.size()), flags);
        status_ = status;
        const auto concealing = (flags & AACDEC_CONCEAL) != 0;
        if (status != AAC_DEC_OK && !(concealing && IS_OUTPUT_VALID(status))) return false;
        const auto* info = aacDecoder_GetStreamInfo(handle_.get());
        if (!info || info->frameSize <= 0 || info->sampleRate <= 0 || info->numChannels <= 0) return false;
        const auto frames = static_cast<std::uint32_t>(info->frameSize), channels = static_cast<std::uint32_t>(info->numChannels);
        if (channels > kMaximumChannels) Reject(Error::channel_limit);
        if (frames > kMaximumFrameLength || frames < kMinimumFrameLength) Reject(Error::codec_failed);
        const auto rate = static_cast<std::uint32_t>(info->sampleRate);
        if (channels_ == 0) {
            rate_ = rate;
            channels_ = channels;
            bits_ = SpeakerBits(*info);
            // Channel configuration 7 means two front-center speakers, but FFmpeg and other writers use it
            // for ordinary 7.1 and put the side pair in the second place. Readers agree on the latter.
            if (info->channelConfig == 7 && channels == 8 && !bits_.empty()) {
                for (auto& bit : bits_) bit = bit == 64 ? 1 : bit == 128 ? 2 : bit == 1 ? 512 : bit == 2 ? 1024 : bit;
                result_.report.assumedSideSpeakers = true;
            }
        } else if (rate != rate_) {
            Reject(Error::format_change);
        } else if (channels != channels_) {
            // Parametric stereo may start or stop inside a mono stream.
            if (channels > 2 || channels_ > 2 || info->aacNumChannels != 1) Reject(Error::format_change);
            result_.report.monoPartsDuplicated = true;
            if (channels_ == 1) widen();
        }
        const std::uint64_t added = std::uint64_t(frames) * channels_;
        if (!draining && samples().size() + added > limits_.maximumTotalSamples) Reject(Error::sample_limit);
        if (samples().capacity() < samples().size() + added)
            samples().reserve(std::max<std::size_t>(samples().size() + added, samples().size() + samples().size() / 2));
        if (channels == channels_) samples().insert(samples().end(), buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(added));
        else
            for (std::uint32_t i = 0; i < frames; ++i) samples().insert(samples().end(), 2, buffer_[i]);
        frameLength_ = frames;
        if (!draining && !concealing) {
            flags_ |= info->flags;
            delay_ = std::min<std::uint32_t>(info->outputDelay, 16384);
            result_.report.coreSampleRate = static_cast<std::uint32_t>(std::max(info->aacSampleRate, 0));
            result_.report.coreChannels = static_cast<std::uint32_t>(std::max(info->aacNumChannels, 0));
        }
        return true;
    }
    void silence(bool draining = false) {
        const std::uint64_t added = std::uint64_t(frameLength_) * channels_;
        if (!draining && samples().size() + added > limits_.maximumTotalSamples) Reject(Error::sample_limit);
        samples().insert(samples().end(), static_cast<std::size_t>(added), 0);
    }
    void widen() { // one to two channels
        if (samples().size() * 2 > limits_.maximumTotalSamples) Reject(Error::sample_limit);
        std::vector<std::int32_t> wide;
        wide.reserve(samples().size() * 2);
        for (const auto s : samples()) wide.insert(wide.end(), 2, s);
        samples() = std::move(wide);
        channels_ = 2;
        bits_.clear();
    }
    void layout() {
        if (channels_ <= 2 || bits_.size() != channels_) return;
        std::vector<std::uint32_t> order(channels_);
        for (std::uint32_t c = 0; c < channels_; ++c) order[c] = c;
        std::sort(order.begin(), order.end(), [&](auto a, auto b) { return bits_[a] < bits_[b]; });
        std::uint32_t mask = 0;
        for (const auto bit : bits_) mask |= bit;
        result_.audio.channelMask = mask;
        if (std::is_sorted(order.begin(), order.end())) return;
        std::array<std::int32_t, kMaximumChannels> frame{};
        for (std::size_t at = 0; at + channels_ <= samples().size(); at += channels_) {
            for (std::uint32_t c = 0; c < channels_; ++c) frame[c] = samples()[at + order[c]];
            for (std::uint32_t c = 0; c < channels_; ++c) samples()[at + c] = frame[c];
        }
    }

    std::unique_ptr<AAC_DECODER_INSTANCE, Closer> handle_;
    bool skip_;
    const Limits& limits_;
    DecodeResult& result_;
    std::vector<INT_PCM> buffer_;
    std::vector<UCHAR> copy_;
    std::uint32_t rate_ = 0, channels_ = 0, frameLength_ = 0, delay_ = 0, flags_ = 0;
    std::uint32_t relabelled_ = 0;
    bool customLayout_ = false;
    AAC_DECODER_ERROR status_ = AAC_DEC_OK;
    std::uint64_t packets_ = 0;
    std::vector<std::uint32_t> bits_;
};

// Keeps `count` frames from `start` on, which must be inside the audio.
void Cut(DecodeResult& result, std::uint64_t start, std::uint64_t count) {
    auto& audio = result.audio;
    result.report.leadingFramesTrimmed = start;
    result.report.trailingFramesTrimmed = audio.frames - start - count;
    audio.samples.resize(static_cast<std::size_t>((start + count) * audio.channels));
    audio.samples.erase(audio.samples.begin(), audio.samples.begin() + static_cast<std::ptrdiff_t>(start * audio.channels));
    audio.frames = count;
}

// --- ADTS ---------------------------------------------------------------------------

struct Header {
    std::uint32_t profile = 0, rateIndex = 0, channelConfig = 0, length = 0, blocks = 0;
    [[nodiscard]] bool sameFormat(const Header& o) const {
        return profile == o.profile && rateIndex == o.rateIndex && channelConfig == o.channelConfig;
    }
};
enum class Parsed { ok, not_adts, invalid, cut };
Parsed ParseHeader(Bytes b, Header& out) {
    if (b.size() < 2 || Octet(b, 0) != 0xff || (Octet(b, 1) & 0xf6) != 0xf0) return Parsed::not_adts;
    if (b.size() < 7) return Parsed::cut;
    const bool crc = (Octet(b, 1) & 1) == 0;
    out.profile = Octet(b, 2) >> 6;
    out.rateIndex = (Octet(b, 2) >> 2) & 15;
    out.channelConfig = ((Octet(b, 2) & 1) << 2) | (Octet(b, 3) >> 6);
    out.length = ((Octet(b, 3) & 3) << 11) | (Octet(b, 4) << 3) | (Octet(b, 5) >> 5);
    out.blocks = (Octet(b, 6) & 3) + 1;
    if (out.rateIndex >= kRates.size() || out.length <= (crc ? 9u : 7u)) return Parsed::invalid;
    return Parsed::ok;
}
// Size of an ID3v2 tag at the start, 0 when there is none; may exceed b.size().
std::uint64_t Id3v2(Bytes b) {
    if (b.size() < 10 || !Starts(b, "ID3") || Octet(b, 3) == 0xff || Octet(b, 4) == 0xff) return 0;
    std::uint64_t size = 0;
    for (std::size_t i = 6; i < 10; ++i) {
        if (Octet(b, i) & 0x80) return 0;
        size = (size << 7) | Octet(b, i);
    }
    return size + ((Octet(b, 5) & 0x10) ? 20 : 10);
}
// Whether the rest of the file is an ID3v1 or APEv2 tag, or both, or zero padding.
std::uint32_t TrailingTags(Bytes b) {
    std::uint32_t tags = 0;
    if (b.size() >= 32 && Starts(b, "APETAGEX")) {
        std::uint64_t size = 0;
        for (std::size_t i = 0; i < 4; ++i) size |= std::uint64_t(Octet(b, 12 + i)) << (8 * i);
        const bool isHeader = (Octet(b, 23) & 0x20) != 0;
        if (size < 32 || size + (isHeader ? 32 : 0) > b.size()) return 0;
        b = b.subspan(static_cast<std::size_t>(size + (isHeader ? 32 : 0)));
        ++tags;
    }
    if (b.size() == 128 && Starts(b, "TAG")) return tags + 1;
    return b.empty() ? tags : 0;
}
bool Zeros(Bytes b) { return std::all_of(b.begin(), b.end(), [](std::byte v) { return v == std::byte{0}; }); }

void DecodeAdtsChecked(Bytes source, const DecodeOptions& options, const Limits& limits, DecodeResult& result) {
    if (source.size() > limits.maximumSourceBytes) Reject(Error::source_limit);
    auto& report = result.report;
    report.container = "ADTS";
    report.encoderDelayUnknown = true; // ADTS has no field for it
    Decoder decoder(TT_MP4_ADTS, options, limits, result);
    Header format, header;
    bool started = false;
    std::uint64_t items = 0;
    for (std::size_t at = 0; at < source.size();) {
        const auto rest = source.subspan(at);
        if (++items > limits.maximumItems) Reject(Error::sample_limit);
        // With skipDamaged a tag that does not fit is junk like any other.
        if (const auto tag = Id3v2(rest); tag != 0 && (tag <= rest.size() || !options.skipDamaged)) {
            if (tag > rest.size()) Reject(Error::truncated);
            at += static_cast<std::size_t>(tag);
            ++report.tagsDropped;
            continue;
        }
        const auto parsed = ParseHeader(rest, header);
        if (!started && !options.skipDamaged && parsed != Parsed::ok) {
            if (Starts(rest, "ADIF")) Reject(Error::unsupported_adif);
            if (rest.size() >= 2 && Octet(rest, 0) == 0x56 && (Octet(rest, 1) & 0xe0) == 0xe0) Reject(Error::unsupported_latm);
            if (parsed == Parsed::cut) Reject(Error::truncated);
            Reject(parsed == Parsed::invalid ? Error::invalid_header : Error::wrong_magic);
        }
        if (parsed == Parsed::ok && header.length <= rest.size()) {
            const auto next = rest.subspan(header.length);
            Header following;
            // While resynchronizing, a frame counts only when another one (or the end) follows it.
            const bool confirmed = !options.skipDamaged || next.empty()
                || (ParseHeader(next, following) == Parsed::ok && following.sameFormat(header)) || Id3v2(next) != 0 || TrailingTags(next) != 0
                || (started && header.sameFormat(format));
            if (confirmed) {
                if (!started) {
                    if (header.profile != 1) {
                        // The header checksum would no longer match.
                        if (!(Octet(rest, 1) & 1)) Reject(Error::unsupported_profile, ObjectName(header.profile + 1) + " is not supported.");
                        decoder.relabelled(header.profile + 1);
                    }
                    if (header.channelConfig == 0) decoder.customLayout();
                    format = header;
                    started = true;
                }
                else if (!header.sameFormat(format)) Reject(Error::format_change);
                if (header.profile == 1) decoder.packet(rest.first(header.length), header.blocks);
                else {
                    if (!(Octet(rest, 1) & 1)) Reject(Error::unsupported_profile, ObjectName(header.profile + 1) + " is not supported.");
                    std::vector<std::byte> copy(rest.begin(), rest.begin() + header.length);
                    copy[2] = (copy[2] & std::byte{0x3f}) | std::byte{0x40};
                    decoder.packet(copy, header.blocks);
                }
                at += header.length;
                continue;
            }
        }
        if (started) {
            if (const auto tags = TrailingTags(rest); tags != 0) { report.tagsDropped += tags; break; }
            if (Zeros(rest)) break; // padding
        }
        if (!options.skipDamaged) {
            if (parsed == Parsed::cut || parsed == Parsed::ok) Reject(Error::truncated);
            Reject(parsed == Parsed::invalid ? Error::invalid_header : Error::lost_sync);
        }
        // Move to the next possible sync word.
        std::size_t next = at + 1;
        while (next < source.size() && Octet(source, next) != 0xff && !(Octet(source, next) == 'I' && Starts(source.subspan(next), "ID3"))) ++next;
        report.skippedBytes += next - at;
        at = next;
        --items; // bounded by the source size, cheap
    }
    if (!started) Reject(Error::wrong_magic);
    decoder.finish();
    decoder.profile(2);
    if (report.faacDelay && result.audio.frames > kFaacDelay) {
        Cut(result, kFaacDelay, result.audio.frames - kFaacDelay);
        report.encoderDelayUnknown = false;
    } else report.faacDelay = false;
}

// --- MP4 ----------------------------------------------------------------------------

// Leading fields of AudioSpecificConfig. The library parses the rest.
struct Config { std::uint32_t objectType = 0, core = 0, channelConfig = 0; bool valid = false; };
Config ParseConfig(Bytes b) {
    std::size_t bit = 0;
    bool overrun = false;
    const auto take = [&](unsigned count) {
        std::uint32_t value = 0;
        for (; count; --count, ++bit) {
            if (bit / 8 >= b.size()) { overrun = true; return 0u; }
            value = (value << 1) | ((Octet(b, bit / 8) >> (7 - bit % 8)) & 1);
        }
        return value;
    };
    const auto object = [&] { const auto v = take(5); return v == 31 ? 32 + take(6) : v; };
    const auto rate = [&] { if (take(4) == 15) take(24); };
    Config config;
    config.objectType = config.core = object();
    rate();
    config.channelConfig = take(4);
    if (config.objectType == 5 || config.objectType == 29) { rate(); config.core = object(); }
    config.valid = !overrun;
    return config;
}
void Trim(DecodeResult& result, const mp4::Movie& movie, const mp4::Track& track, const Limits& limits) {
    auto& audio = result.audio;
    auto& report = result.report;
    for (const auto& edit : track.edits)
        if (edit.mediaTime >= 0 && edit.rate != 0x10000) Reject(Error::unsupported_edit_list);
    const auto trim = mp4::AudioTrimming(movie, track, audio.sampleRate);
    report.startDelayFrames = trim.emptyFrames;
    if (!trim.complex) {
        report.encoderDelayUnknown = trim.source == mp4::Trim::Source::none;
        report.editsApplied = trim.source == mp4::Trim::Source::none ? 0 : 1;
        auto start = trim.start;
        if (trim.source == mp4::Trim::Source::none && movie.gapless && movie.gapless->delay < audio.frames && mp4::AudioTrack(movie) == &track) {
            // A cut file: the tagged length is gone, the delay is still right.
            start = movie.gapless->delay;
            report.encoderDelayUnknown = false;
        }
        if (start == 0 && report.faacDelay && audio.frames > kFaacDelay) {
            start = kFaacDelay;
            report.encoderDelayUnknown = false;
        } else report.faacDelay = false;
        if (start >= audio.frames) Reject(Error::no_samples);
        const auto left = audio.frames - start;
        const auto kept = trim.frames ? std::min(*trim.frames, left) : left;
        if (kept == 0) Reject(Error::no_samples);
        Cut(result, start, kept);
        return;
    }
    report.faacDelay = false;
    report.startDelayFrames = 0;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> segments;
    std::uint64_t presented = 0;
    for (const auto& edit : track.edits) {
        if (edit.mediaTime < 0) {
            const auto empty = Rescale(edit.duration, audio.sampleRate, movie.timescale);
            report.startDelayFrames += std::min(~std::uint64_t(0) - report.startDelayFrames, empty);
            continue;
        }
        ++report.editsApplied;
        const auto start = Rescale(static_cast<std::uint64_t>(edit.mediaTime), audio.sampleRate, track.timescale);
        if (start >= audio.frames) continue;
        const auto left = audio.frames - start;
        const auto count = edit.duration == 0 && movie.fragmented ? left // to the end
            : std::min(Rescale(edit.duration, audio.sampleRate, movie.timescale), left);
        presented += count;
        if (presented > limits.maximumTotalSamples / audio.channels) Reject(Error::unsupported_edit_list);
        segments.push_back({start, count});
    }
    if (presented == 0) Reject(Error::no_samples);
    std::vector<std::int32_t> out;
    out.reserve(static_cast<std::size_t>(presented * audio.channels));
    for (const auto& [start, count] : segments) {
        const auto first = audio.samples.begin() + static_cast<std::ptrdiff_t>(start * audio.channels);
        out.insert(out.end(), first, first + static_cast<std::ptrdiff_t>(count * audio.channels));
    }
    audio.samples = std::move(out);
    audio.frames = presented;
}

void DecodeMp4Checked(Bytes source, const DecodeOptions& options, const Limits& limits, DecodeResult& result) {
    const auto container = [&](mp4::Error error) {
        result.code = mp4::ErrorCode(error);
        Reject(Error::container_error, std::string(mp4::ErrorMessage(error)));
    };
    mp4::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumSampleRuns = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumSampleRuns, limits.maximumItems));
    bounded.maximumSamples = std::min(bounded.maximumSamples, limits.maximumTotalSamples / kMinimumFrameLength);
    const auto parsed = mp4::Parse(source, bounded, {.audioTablesOnly = true});
    if (!parsed) container(parsed.error);
    const auto& movie = parsed.movie;
    auto& report = result.report;
    report.container = movie.majorBrand ? mp4::TagText(movie.majorBrand) : "none";
    report.tagsDropped = movie.tags;
    report.tracks = static_cast<std::uint32_t>(movie.tracks.size());
    for (const auto& t : movie.tracks) {
        if (t.kind == mp4::TrackKind::audio) ++report.audioTracks;
        if (t.kind == mp4::TrackKind::video) ++report.videoTracks;
    }
    if (options.audioTrack == 0) Reject(Error::invalid_option, "audio_track counts from 1.");
    const auto* track = mp4::AudioTrack(movie, options.audioTrack - 1);
    if (!track) container(mp4::Error::no_audio_track);
    const auto* entry = track->entry();
    if (!entry) container(track->tableError != mp4::Error::none ? track->tableError : mp4::Error::no_samples);
    if (entry->encrypted) container(mp4::Error::encrypted);
    if (entry->codec != mp4::Tag("mp4a"))
        Reject(Error::unsupported_codec, "The audio track is '" + mp4::TagText(entry->codec) + "', not AAC.");
    const auto type = entry->objectType;
    if (type != 0 && type != 0x40 && type != 0x66 && type != 0x67 && type != 0x68)
        Reject(Error::unsupported_codec, type == 0x69 || type == 0x6b ? "The audio track is MP3 in MP4, not AAC."
                                                                    : "The audio track is not AAC (MPEG-4 object type " + std::to_string(type) + ").");
    if (entry->externalData) container(mp4::Error::external_data);
    if (track->tableError != mp4::Error::none) container(track->tableError);
    if (track->sampleCount == 0) container(mp4::Error::no_samples);
    for (const auto& run : track->runs)
        if (run.description != 0) container(mp4::Error::multiple_descriptions);
    if (entry->codecConfig.empty()) Reject(Error::missing_configuration);
    if (entry->codecConfig.size() > 4096) Reject(Error::invalid_configuration);
    const auto config = ParseConfig(entry->codecConfig);
    if (!config.valid) Reject(Error::invalid_configuration);
    const auto admitted = [](std::uint32_t object) { return object == 2 || object == 17 || object == 23 || object == 39; };
    const bool relabel = config.objectType == config.core && (config.core == 1 || config.core == 3 || config.core == 4);
    if (!admitted(config.core) && !relabel) Reject(Error::unsupported_profile, ObjectName(config.core) + " is not supported.");

    Decoder decoder(TT_MP4_RAW, options, limits, result);
    auto specific = entry->codecConfig;
    if (relabel) { // the object type is the first five bits
        decoder.relabelled(config.core);
        specific[0] = (specific[0] & std::byte{0x07}) | std::byte{2 << 3};
    }
    if (config.channelConfig == 0) decoder.customLayout();
    decoder.configure(specific);
    for (const auto& run : track->runs)
        for (std::uint32_t i = 0; i < run.count; ++i) {
            const auto bytes = mp4::SampleBytes(source, *track, run.first + i);
            if (!bytes) Reject(Error::truncated);
            decoder.packet(*bytes, 1);
        }
    decoder.finish();
    decoder.profile(config.core);
    Trim(result, movie, *track, limits);
}

template <class F> DecodeResult Guard(F&& run) noexcept {
    DecodeResult result;
    try {
        try {
            run(result);
        } catch (const Stop& stop) {
            result.error = stop.error;
            if (stop.error != Error::container_error) result.code = ErrorCode(stop.error);
            result.message = stop.message.empty() ? std::string(ErrorMessage(stop.error)) : stop.message;
            result.audio = {};
        }
    } catch (...) {
        result.audio = {};
        result.error = Error::allocation_failed;
        result.code.clear();
        result.message.clear();
    }
    return result;
}
} // namespace

DecodeResult DecodeAdts(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return Guard([&](DecodeResult& result) { DecodeAdtsChecked(source, options, limits, result); });
}
DecodeResult DecodeMp4(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return Guard([&](DecodeResult& result) { DecodeMp4Checked(source, options, limits, result); });
}
bool SniffAdts(Bytes source) noexcept {
    for (int tags = 0; tags < 16; ++tags) {
        const auto tag = Id3v2(source);
        if (tag == 0) break;
        if (tag >= source.size()) return false;
        source = source.subspan(static_cast<std::size_t>(tag));
    }
    Header first, second;
    if (ParseHeader(source, first) != Parsed::ok || first.length > source.size()) return false;
    const auto next = source.subspan(first.length);
    return next.empty() || Id3v2(next) != 0 || TrailingTags(next) != 0
        || (ParseHeader(next, second) == Parsed::ok && first.sameFormat(second));
}
} // namespace arken::fmt::aac
