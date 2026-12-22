#include "arken_fmt_mpa_v1/mpa.hpp"
extern "C" {
#include "minimp3_l12.h"
}
#include <algorithm>
#include <array>
#include <memory>
#include <new>

namespace arken::fmt::mpa {
namespace {
using Bytes = std::span<const std::byte>;
std::uint32_t U8(Bytes b, std::size_t p) noexcept { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t Le32(Bytes b, std::size_t p) noexcept {
    return U8(b, p) | (U8(b, p + 1) << 8) | (U8(b, p + 2) << 16) | (U8(b, p + 3) << 24);
}
bool Is(Bytes b, std::size_t p, std::string_view text) noexcept {
    if (p > b.size() || b.size() - p < text.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (U8(b, p + i) != static_cast<unsigned char>(text[i])) return false;
    return true;
}
DecodeResult Fail(Error error, std::uint64_t offset = 0) {
    DecodeResult result;
    result.error = error;
    result.byteOffset = offset;
    return result;
}

// ---- Frame header (ISO/IEC 11172-3 2.4.1.3, 13818-3 2.4.2.3) ----
struct Header {
    std::uint32_t layer = 0, version = 0; // version 1 = MPEG-1, 2 = MPEG-2 LSF
    std::uint32_t kbps = 0, sampleRate = 0, channels = 0, samples = 0, frameBytes = 0;
    std::uint32_t modeExtension = 0, emphasis = 0;
    Mode mode = Mode::stereo;
    bool protectedByCrc = false;
};
enum class HeaderStatus { ok, not_a_frame, layer3, mpeg25, free_format };
HeaderStatus ParseHeader(Bytes b, std::size_t p, Header& h) noexcept {
    if (p > b.size() || b.size() - p < 4) return HeaderStatus::not_a_frame;
    const auto b1 = U8(b, p + 1), b2 = U8(b, p + 2), b3 = U8(b, p + 3);
    if (U8(b, p) != 0xFF || (b1 & 0xE0) != 0xE0) return HeaderStatus::not_a_frame;
    const auto version = (b1 >> 3) & 3, layer = (b1 >> 1) & 3, bitrate = b2 >> 4, rate = (b2 >> 2) & 3;
    if (version == 1 || layer == 0 || bitrate == 15 || rate == 3) return HeaderStatus::not_a_frame;
    if (layer == 1) return HeaderStatus::layer3;
    if (version == 0) return HeaderStatus::mpeg25;
    static constexpr std::uint16_t rates[3] = {44100, 48000, 32000};
    static constexpr std::uint16_t bitrates[2][2][15] = { // [MPEG-1, MPEG-2][Layer I, Layer II]
        {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
         {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384}},
        {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
         {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
    h.version = version == 3 ? 1 : 2;
    h.layer = layer == 3 ? 1 : 2;
    h.protectedByCrc = (b1 & 1) == 0;
    h.kbps = bitrates[h.version - 1][h.layer - 1][bitrate];
    h.sampleRate = rates[rate] / h.version;
    h.mode = static_cast<Mode>(b3 >> 6);
    h.modeExtension = (b3 >> 4) & 3;
    h.emphasis = b3 & 3;
    h.channels = h.mode == Mode::mono ? 1 : 2;
    h.samples = h.layer == 1 ? 384 : 1152;
    if (h.kbps == 0) return HeaderStatus::free_format;
    const std::uint32_t padding = (b2 >> 1) & 1;
    h.frameBytes = h.layer == 1 ? (12000 * h.kbps / h.sampleRate + padding) * 4
                                : 144000 * h.kbps / h.sampleRate + padding;
    return HeaderStatus::ok;
}
bool SameStream(const Header& a, const Header& b) noexcept {
    return a.layer == b.layer && a.version == b.version && a.sampleRate == b.sampleRate && a.channels == b.channels;
}

// ---- Bit allocation walk ----
// Reads what the CRC covers and adds up the bits the frame's audio needs, independently of
// minimp3: a frame that allocates more bits than it holds is rejected before decoding, and
// data after the audio is noticed. Values are bits for three consecutive samples of one
// subband: 5, 7 and 10 are the grouped 3-, 5- and 9-level quantizers.
using Row = std::array<std::uint8_t, 16>;
constexpr Row rowHigh{0, 5, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42, 45, 48};
constexpr Row rowMiddle{0, 5, 7, 9, 10, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 48};
constexpr Row rowUpper{0, 5, 7, 9, 10, 12, 15, 48};
constexpr Row rowTop{0, 5, 7, 48};
constexpr Row rowLow{0, 5, 7, 10, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42, 45};
constexpr Row rowHalfRate{0, 5, 7, 9, 10, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42};
struct Allocation { const Row* row; std::uint32_t width; };
Allocation Layer2Allocation(const Header& h, bool lowRate, std::uint32_t band) noexcept {
    if (h.version == 2) {
        if (band < 4) return {&rowHalfRate, 4};
        return {&rowLow, band < 11 ? 3u : 2u};
    }
    if (lowRate) return {&rowLow, band < 2 ? 4u : 3u};
    if (band < 3) return {&rowHigh, 4};
    if (band < 11) return {&rowMiddle, 4};
    if (band < 23) return {&rowUpper, 3};
    return {&rowTop, 2};
}
struct FrameFacts {
    bool valid = false;      // allocation is legal and fits the frame
    bool crcMatches = true;
    bool ancillary = false;  // a non-zero bit follows the audio
};
class BitReader {
public:
    BitReader(Bytes frame, std::uint32_t position) noexcept : frame_(frame), position_(position) {}
    // At most 8 bits. Past the end: zero, and ok() turns false.
    std::uint32_t read(std::uint32_t count) noexcept {
        if (count > frame_.size() * 8 - position_) {
            ok_ = false;
            return 0;
        }
        std::uint32_t value = 0;
        for (; count; --count, ++position_) value = (value << 1) | ((U8(frame_, position_ >> 3) >> (7 - (position_ & 7))) & 1);
        return value;
    }
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::uint32_t position() const noexcept { return position_; }
private:
    Bytes frame_;
    std::uint32_t position_;
    bool ok_ = true;
};
// CRC-16 (polynomial 0x8005, initial 0xFFFF, MSB first) over header bytes 2-3 and the
// protected audio bits [48, end).
bool CrcMatches(Bytes frame, std::uint32_t end) noexcept {
    std::uint32_t crc = 0xFFFF;
    const auto feed = [&](std::uint32_t position) {
        const std::uint32_t bit = (U8(frame, position >> 3) >> (7 - (position & 7))) & 1;
        const bool top = ((crc >> 15) & 1) != bit;
        crc = (crc << 1) & 0xFFFF;
        if (top) crc ^= 0x8005;
    };
    for (std::uint32_t i = 16; i < 32; ++i) feed(i);
    for (std::uint32_t i = 48; i < end; ++i) feed(i);
    return crc == ((U8(frame, 4) << 8) | U8(frame, 5));
}
FrameFacts Examine(Bytes frame, const Header& h) noexcept {
    FrameFacts facts;
    BitReader bits(frame, h.protectedByCrc ? 48 : 32);
    const std::uint32_t perChannel = h.kbps / h.channels;
    const bool lowRate = perChannel < 56;
    std::uint32_t bands = 32;
    if (h.layer == 2) {
        if (h.version == 2) bands = 30;
        else if (lowRate) bands = h.sampleRate == 32000 ? 12 : 8;
        else bands = perChannel >= 96 && h.sampleRate != 48000 ? 30 : 27;
    }
    const std::uint32_t bound = h.mode == Mode::jointStereo ? std::min(bands, h.modeExtension * 4 + 4) : bands;
    std::uint64_t audioBits = 0; // scale factors and samples
    std::uint32_t used[2][32] = {};
    for (std::uint32_t band = 0; band < bands; ++band) {
        const bool shared = band >= bound; // intensity stereo: one allocation and one set of samples
        std::uint32_t cost = 0;
        for (std::uint32_t channel = 0; channel < h.channels; ++channel) {
            if (channel == 0 || !shared) {
                if (h.layer == 1) {
                    const auto code = bits.read(4);
                    if (code == 15) return facts; // forbidden
                    cost = code ? (code + 1) * 12 : 0;
                } else {
                    const auto allocation = Layer2Allocation(h, lowRate, band);
                    cost = (*allocation.row)[bits.read(allocation.width)] * 12u;
                }
                audioBits += cost;
            }
            used[channel][band] = cost;
        }
    }
    if (h.layer == 1) {
        for (std::uint32_t band = 0; band < bands; ++band)
            for (std::uint32_t channel = 0; channel < h.channels; ++channel)
                if (used[channel][band]) audioBits += 6;
    } else {
        static constexpr std::uint8_t scaleFactorBits[4] = {18, 12, 6, 12};
        for (std::uint32_t band = 0; band < bands; ++band)
            for (std::uint32_t channel = 0; channel < h.channels; ++channel)
                if (used[channel][band]) audioBits += scaleFactorBits[bits.read(2)];
    }
    const std::uint64_t end = bits.position() + audioBits;
    if (!bits.ok() || end > frame.size() * 8) return facts;
    facts.valid = true;
    if (h.protectedByCrc) facts.crcMatches = CrcMatches(frame, bits.position());
    auto at = static_cast<std::size_t>(end >> 3);
    if ((end & 7) && (U8(frame, at++) & (0xFFu >> (end & 7)))) facts.ancillary = true;
    for (; at < frame.size() && !facts.ancillary; ++at) facts.ancillary = U8(frame, at) != 0;
    return facts;
}

// ---- Tags and synchronisation ----
// Whole size of an ID3v2 tag whose 10-byte header is at p, or 0 when a size byte is invalid.
std::uint64_t Id3v2Size(Bytes b, std::size_t p) noexcept {
    std::uint64_t size = 0;
    for (std::size_t i = 6; i < 10; ++i) {
        if (U8(b, p + i) & 0x80) return 0;
        size = (size << 7) | U8(b, p + i);
    }
    return 10 + size + ((U8(b, p + 5) & 0x10) ? 10 : 0);
}
constexpr std::uint64_t maximumApeTagBytes = 0x7FFFFFFF;
Error SkipLeadingTags(Bytes b, std::size_t& p, const Limits& limits, Report& report, std::uint32_t& tags) noexcept {
    for (;;) {
        std::uint64_t whole = 0;
        if (Is(b, p, "ID3")) {
            if (b.size() - p < 10) return Error::truncated;
            whole = Id3v2Size(b, p);
            if (!whole) return Error::invalid_tag;
            ++report.id3v2Tags;
        } else if (Is(b, p, "APETAGEX")) {
            if (b.size() - p < 32) return Error::truncated;
            const std::uint64_t size = Le32(b, p + 12); // items and footer, without the header
            if (size < 32 || size > maximumApeTagBytes || !(Le32(b, p + 20) & 0x20000000u)) return Error::invalid_tag;
            whole = 32 + size;
            ++report.apeTags;
        } else {
            return Error::none;
        }
        if (++tags > limits.maximumTags) return Error::tag_limit;
        if (whole > b.size() - p) return Error::truncated;
        p += static_cast<std::size_t>(whole);
        report.tagBytes += whole;
    }
}
Error SkipTrailingTags(Bytes b, std::size_t p, std::size_t& end, const Limits& limits, Report& report, std::uint32_t& tags) noexcept {
    for (;;) {
        std::uint64_t whole = 0;
        if (end - p >= 128 && Is(b, end - 128, "TAG")) {
            whole = 128;
            ++report.id3v1Tags;
        } else if (end - p >= 32 && Is(b, end - 32, "APETAGEX")) {
            const std::uint64_t size = Le32(b, end - 20); // items and footer
            if (size < 32 || (Le32(b, end - 12) & 0x20000000u)) return Error::invalid_tag;
            whole = size + ((Le32(b, end - 12) & 0x80000000u) ? 32 : 0);
            ++report.apeTags;
        } else if (end - p >= 20 && Is(b, end - 10, "3DI")) { // ID3v2.4 appended with a footer
            whole = Id3v2Size(b, end - 10);
            ++report.id3v2Tags;
            if (whole < 20) return Error::invalid_tag;
        } else {
            return Error::none;
        }
        if (++tags > limits.maximumTags) return Error::tag_limit;
        if (whole > end - p) return Error::invalid_tag;
        end -= static_cast<std::size_t>(whole);
        report.tagBytes += whole;
    }
}
bool ContainerMagic(Bytes b, std::size_t p) noexcept {
    using namespace std::string_view_literals;
    for (const auto magic : {"RIFF"sv, "RF64"sv, "FORM"sv, "OggS"sv, "fLaC"sv, "\x00\x00\x01\xBA"sv, "\x00\x00\x01\xC0"sv, "\x1A\x45\xDF\xA3"sv})
        if (Is(b, p, magic)) return true;
    return Is(b, p + 4, "ftyp");
}
// At a position other than the expected one a header alone proves nothing: three consecutive
// consistent frames are needed, or two when they end exactly at the end of the audio.
bool ConfirmedSync(Bytes b, std::size_t p) noexcept {
    Header first;
    if (ParseHeader(b, p, first) != HeaderStatus::ok) return false;
    std::size_t q = p;
    for (int count = 1;; ++count) {
        Header h;
        if (ParseHeader(b, q, h) != HeaderStatus::ok || !SameStream(first, h) || h.frameBytes > b.size() - q) return false;
        q += h.frameBytes;
        if (count == 3 || (count == 2 && q == b.size())) return true;
    }
}
Error HeaderError(HeaderStatus status) noexcept {
    switch (status) {
        case HeaderStatus::layer3: return Error::unsupported_layer;
        case HeaderStatus::mpeg25: return Error::unsupported_version;
        case HeaderStatus::free_format: return Error::free_format;
        case HeaderStatus::ok: case HeaderStatus::not_a_frame: break;
    }
    return Error::lost_sync;
}
} // namespace

DecodeResult Decode(Bytes source, const Settings& settings, const Limits& limits) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        DecodeResult result;
        auto& report = result.report;
        std::size_t start = 0, end = source.size();
        std::uint32_t tags = 0;
        if (const auto error = SkipLeadingTags(source, start, limits, report, tags); error != Error::none) return Fail(error, start);
        if (const auto error = SkipTrailingTags(source, start, end, limits, report, tags); error != Error::none) return Fail(error, end);
        const Bytes b = source.first(end);

        // First frame: at the expected position, else searched for within a bound.
        Header first;
        const auto status = ParseHeader(b, start, first);
        if (status == HeaderStatus::not_a_frame) {
            if (ContainerMagic(b, start)) return Fail(Error::unsupported_container, start);
            const std::size_t window = std::min<std::size_t>(b.size() - start, std::size_t{limits.maximumLeadingBytes} + 1);
            std::size_t skip = 1;
            while (skip < window && !ConfirmedSync(b, start + skip)) ++skip;
            if (skip >= window) return Fail(Error::no_frames, start);
            report.leadingBytes = skip;
            start += skip;
            (void)ParseHeader(b, start, first); // ConfirmedSync proved it
        } else if (status != HeaderStatus::ok) {
            return Fail(HeaderError(status), start);
        }
        report.layer = first.layer;
        report.version = first.version;
        report.mode = first.mode;
        report.minimumBitrateKbps = report.maximumBitrateKbps = first.kbps;

        // Every remaining byte belongs to a consecutive frame, or is final zero padding.
        std::size_t q = start;
        while (q < b.size()) {
            Header h;
            const auto found = ParseHeader(b, q, h);
            const bool cutHeader = found == HeaderStatus::not_a_frame && b.size() - q < 4 && U8(b, q) == 0xFF;
            if (found != HeaderStatus::ok && !cutHeader) {
                if (found == HeaderStatus::not_a_frame
                    && std::all_of(b.begin() + static_cast<std::ptrdiff_t>(q), b.end(), [](std::byte v) { return v == std::byte{0}; })) {
                    report.trailingZeroBytes = b.size() - q;
                    break;
                }
                return Fail(found == HeaderStatus::layer3 ? Error::layer_change : HeaderError(found), q);
            }
            if (!cutHeader) {
                if (h.layer != first.layer) return Fail(Error::layer_change, q);
                if (h.version != first.version || h.sampleRate != first.sampleRate) return Fail(Error::sample_rate_change, q);
                if (h.channels != first.channels) return Fail(Error::channel_change, q);
            }
            if (cutHeader || h.frameBytes > b.size() - q) {
                if (!settings.allowTruncatedTail || report.mpegFrames == 0) return Fail(Error::truncated, q);
                report.truncatedTailBytes = b.size() - q;
                break;
            }
            if (report.mpegFrames >= limits.maximumFrames) return Fail(Error::frame_limit, q);
            if ((report.mpegFrames + 1) * h.samples * h.channels > limits.maximumTotalSamples) return Fail(Error::sample_limit, q);
            const auto facts = Examine(b.subspan(q, h.frameBytes), h);
            if (!facts.valid) return Fail(Error::corrupt_frame, q);
            if (!facts.crcMatches) {
                if (settings.verifyCrc) return Fail(Error::crc_mismatch, q);
                ++report.crcMismatches;
            }
            ++report.mpegFrames;
            report.minimumBitrateKbps = std::min(report.minimumBitrateKbps, h.kbps);
            report.maximumBitrateKbps = std::max(report.maximumBitrateKbps, h.kbps);
            report.protectedFrames += h.protectedByCrc;
            report.dualChannelFrames += h.mode == Mode::dualChannel;
            report.emphasisFrames += h.emphasis != 0;
            report.ancillaryFrames += facts.ancillary;
            q += h.frameBytes;
        }

        auto& audio = result.audio;
        audio.sampleRate = first.sampleRate;
        audio.channels = first.channels;
        audio.bitsPerSample = 16;
        audio.frames = report.mpegFrames * first.samples;
        audio.samples.reserve(static_cast<std::size_t>(audio.frames * first.channels));
        auto decoder = std::make_unique<mp3dec_t>();
        mp3dec_init(decoder.get());
        std::array<mp3d_sample_t, MINIMP3_MAX_SAMPLES_PER_FRAME> pcm{};
        const std::size_t perFrame = std::size_t{first.samples} * first.channels;
        q = start;
        for (std::uint64_t i = 0; i < report.mpegFrames; ++i) {
            Header h;
            (void)ParseHeader(b, q, h);
            mp3dec_frame_info_t info{};
            const int decoded = mp3dec_decode_frame(decoder.get(), reinterpret_cast<const std::uint8_t*>(b.data() + q),
                static_cast<int>(h.frameBytes), pcm.data(), &info);
            if (decoded != static_cast<int>(first.samples) || info.frame_bytes != static_cast<int>(h.frameBytes)
                || info.channels != static_cast<int>(first.channels))
                return Fail(Error::codec_failed, q);
            audio.samples.insert(audio.samples.end(), pcm.begin(), pcm.begin() + static_cast<std::ptrdiff_t>(perFrame));
            q += h.frameBytes;
        }
        return result;
    } catch (const std::bad_alloc&) {
        return Fail(Error::allocation_failed);
    } catch (...) {
        return Fail(Error::codec_failed);
    }
}

bool Sniff(Bytes b, std::uint32_t layer) noexcept {
    std::size_t p = 0;
    for (int tag = 0; tag < 4 && b.size() - p >= 10 && Is(b, p, "ID3"); ++tag) {
        const auto size = Id3v2Size(b, p);
        if (!size || size > b.size() - p) return false;
        p += static_cast<std::size_t>(size);
    }
    // One header is too weak a signature: a UTF-16 byte order mark (FF FE) reads as Layer I.
    Header first, second;
    if (ParseHeader(b, p, first) != HeaderStatus::ok || first.layer != layer) return false;
    if (first.frameBytes == b.size() - p) return true;
    if (first.frameBytes > b.size() - p) return false;
    const auto next = p + first.frameBytes;
    if (ParseHeader(b, next, second) == HeaderStatus::ok) return SameStream(first, second);
    return b.size() - next == 128 && Is(b, next, "TAG");
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::no_frames: return "no_frames";
        case Error::truncated: return "truncated";
        case Error::invalid_tag: return "invalid_tag";
        case Error::tag_limit: return "tag_limit";
        case Error::unsupported_container: return "unsupported_container";
        case Error::unsupported_layer: return "unsupported_layer";
        case Error::unsupported_version: return "unsupported_version";
        case Error::free_format: return "unsupported_free_format";
        case Error::layer_change: return "layer_change";
        case Error::sample_rate_change: return "sample_rate_change";
        case Error::channel_change: return "channel_change";
        case Error::lost_sync: return "lost_sync";
        case Error::crc_mismatch: return "crc_mismatch";
        case Error::corrupt_frame: return "corrupt_frame";
        case Error::frame_limit: return "frame_limit";
        case Error::sample_limit: return "sample_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "MPEG audio decoded.";
        case Error::source_limit: return "The MPEG audio file is larger than this conversion admits.";
        case Error::no_frames: return "No MPEG audio Layer I or Layer II frames were found at the start of the file.";
        case Error::truncated: return "The file ends inside a frame or tag. Set allow_truncated_tail to true to drop an incomplete last frame.";
        case Error::invalid_tag: return "An ID3 or APE tag in the file is malformed.";
        case Error::tag_limit: return "The file carries more ID3 and APE tags than this conversion admits.";
        case Error::unsupported_container: return "The audio is wrapped in another container; only a raw MPEG audio stream is supported.";
        case Error::unsupported_layer: return "The file is MPEG audio Layer III; convert it as mp3.";
        case Error::unsupported_version: return "MPEG-2.5 is only defined for Layer III; this Layer I or II stream is not supported.";
        case Error::free_format: return "Free-format MPEG audio streams (no declared bitrate) are not supported.";
        case Error::layer_change: return "The MPEG audio layer changes inside the file.";
        case Error::sample_rate_change: return "The sample rate changes inside the file.";
        case Error::channel_change: return "The file switches between mono and two channels.";
        case Error::lost_sync: return "Data that is not an MPEG audio frame follows a frame; the file is damaged or has trailing data.";
        case Error::crc_mismatch: return "A protected frame does not match its CRC. Set verify_crc to false to decode it anyway.";
        case Error::corrupt_frame: return "A frame allocates more audio data than it holds or uses a forbidden allocation.";
        case Error::frame_limit: return "The file has more MPEG audio frames than this conversion admits.";
        case Error::sample_limit: return "The audio is longer than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::codec_failed: return "The MPEG audio decoder rejected a frame.";
    }
    return "MPEG audio conversion failed.";
}
} // namespace arken::fmt::mpa
