#include "core.hpp"

// Apple Core Audio Format: an 8-byte file header, then chunks of a four-character type and a
// signed 64-bit big-endian size. Chunk payload fields are big-endian.
namespace arken::fmt::pcm {
namespace {
using namespace detail;
constexpr std::uint32_t layoutUseDescriptions = 0, layoutUseBitmap = 0x10000;
constexpr std::uint32_t representableMask = 0x3FFFF; // CoreAudio's bitmap equals WAVE's for these 18 speakers

DecodeResult Truncated() { return Fail("truncated", "The CAF file is truncated."); }

// Sets the WAVE mask only when it states exactly the file's channel order.
bool ParseLayout(Bytes chunk, Layout& layout) {
    if (chunk.size() < 12) return false;
    const auto tag = std::uint32_t(ReadWord(chunk, 0, 4, true));
    std::uint32_t mask = 0;
    if (tag == layoutUseBitmap) {
        mask = std::uint32_t(ReadWord(chunk, 4, 4, true));
        if (mask & ~representableMask) return false;
    } else if (tag == layoutUseDescriptions) {
        const auto count = ReadWord(chunk, 8, 4, true);
        if (count != layout.channels || (chunk.size() - 12) / 20 < count) return false;
        for (std::size_t i = 0; i < count; ++i) {
            const auto label = ReadWord(chunk, 12 + i * 20, 4, true);
            if (label == 0 || label > 18) return false;
            const std::uint32_t bit = 1u << (label - 1);
            if (bit <= mask) return false; // repeated, or not in WAVE order
            mask |= bit;
        }
    } else {
        // Predefined layouts whose channel order is WAVE order.
        switch (tag) {
        case (100u << 16) | 1: mask = 0x4; break;     // Mono
        case (101u << 16) | 2: mask = 0x3; break;     // Stereo
        case (108u << 16) | 4: mask = 0x33; break;    // Quadraphonic: L R Ls Rs
        case (113u << 16) | 3: mask = 0x7; break;     // MPEG 3.0 A: L R C
        case (115u << 16) | 4: mask = 0x107; break;   // MPEG 4.0 A: L R C Cs
        case (117u << 16) | 5: mask = 0x37; break;    // MPEG 5.0 A: L R C Ls Rs
        case (121u << 16) | 6: mask = 0x3F; break;    // MPEG 5.1 A: L R C LFE Ls Rs
        case (125u << 16) | 7: mask = 0x13F; break;   // MPEG 6.1 A: L R C LFE Ls Rs Cs
        case (126u << 16) | 8: mask = 0xFF; break;    // MPEG 7.1 A: L R C LFE Ls Rs Lc Rc
        default: return false;
        }
        // Mono and stereo are what a missing mask already means.
        if (tag == ((100u << 16) | 1) || tag == ((101u << 16) | 2)) return std::uint32_t(std::popcount(mask)) == layout.channels;
    }
    if (std::uint32_t(std::popcount(mask)) != layout.channels) return false;
    layout.channelMask = mask;
    return true;
}

std::optional<registry::Failure> ParseDescription(Bytes d, const Limits& limits, Layout& layout, bool& rounded) {
    if (d.size() < 32) return registry::Failure{"invalid_header", "The CAF description chunk is too short."};
    const auto rate = WholeRate(ReadFloat(d, 0, 8, true), limits, rounded);
    if (!rate) return registry::Failure{"sample_rate_limit", "The CAF sample rate is zero, invalid or above the supported maximum."};
    const auto flags = std::uint32_t(ReadWord(d, 12, 4, true));
    const auto packetBytes = ReadWord(d, 16, 4, true), packetFrames = ReadWord(d, 20, 4, true);
    const auto channels = ReadWord(d, 24, 4, true), bits = ReadWord(d, 28, 4, true);
    if (auto failure = CheckShape(channels, *rate, limits)) return failure;
    layout.sampleRate = *rate;
    layout.channels = std::uint32_t(channels);
    layout.bigEndian = true;
    const auto invalid = [] { return registry::Failure{"invalid_header", "The CAF packet description does not match its format."}; };
    if (Tag(d, 8, "ulaw") || Tag(d, 8, "alaw")) {
        layout.coding = Tag(d, 8, "ulaw") ? Coding::mulaw : Coding::alaw;
        layout.width = 1;
        if (packetFrames != 1 || packetBytes != channels) return invalid();
        return std::nullopt;
    }
    if (Tag(d, 8, "ima4")) {
        layout.coding = Coding::imaQt;
        layout.blockAlign = std::uint32_t(channels) * imaQtPacketBytes;
        if (packetFrames != imaQtPacketFrames || packetBytes != layout.blockAlign) return invalid();
        return std::nullopt;
    }
    if (!Tag(d, 8, "lpcm")) {
        std::string name = "This CAF codec";
        if (Tag(d, 8, "alac")) name = "Apple Lossless (ALAC)";
        else if (Tag(d, 8, "aac ") || Tag(d, 8, "aach") || Tag(d, 8, "aacp") || Tag(d, 8, "aacl") || Tag(d, 8, "aace") || Tag(d, 8, "aacg")) name = "AAC";
        else if (Tag(d, 8, ".mp1") || Tag(d, 8, ".mp2") || Tag(d, 8, ".mp3")) name = "MPEG audio";
        else if (Tag(d, 8, "opus")) name = "Opus";
        else if (Tag(d, 8, "flac")) name = "FLAC";
        else if (Tag(d, 8, "ilbc")) name = "iLBC";
        else if (Tag(d, 8, "samr")) name = "AMR";
        else if (Tag(d, 8, "ac-3") || Tag(d, 8, "ec-3")) name = "Dolby Digital";
        else if (Tag(d, 8, "MAC3") || Tag(d, 8, "MAC6")) name = "MACE";
        return registry::Failure{"unsupported_codec", name + " inside CAF is not supported by this decoder."};
    }
    if (flags & ~3u) return registry::Failure{"unsupported_variant", "The CAF linear PCM flags are not recognised."};
    layout.bigEndian = (flags & 2u) == 0;
    if (packetFrames != 1 || packetBytes == 0 || packetBytes % channels) return invalid();
    const auto width = packetBytes / channels;
    if (flags & 1u) {
        if (bits != 32 && bits != 64) return registry::Failure{"unsupported_bit_depth", "Floating-point CAF audio must be 32 or 64-bit."};
        if (width != bits / 8) return invalid();
        layout.coding = Coding::ieeeFloat;
    } else {
        if (bits < 1 || bits > 32) return registry::Failure{"unsupported_bit_depth", "Integer PCM is supported at 1 to 32 bits per sample."};
        if (width != (bits + 7) / 8) return invalid();
        layout.coding = Coding::integer;
        layout.validBits = std::uint32_t(bits);
    }
    layout.width = std::uint32_t(width);
    return std::nullopt;
}
} // namespace

bool SniffCaf(Bytes b) noexcept {
    return Tag(b, 0, "caff") && b.size() >= 6 && ReadWord(b, 4, 2, true) == 1;
}

DecodeResult DecodeCaf(Bytes b, const DecodeOptions& options, const Limits& limits) {
    if (b.size() > limits.maximumSourceBytes) return Fail("source_limit", "The audio file is larger than this conversion admits.");
    if (b.size() < 8) return Truncated();
    if (!Tag(b, 0, "caff")) return Fail("wrong_magic", "The file is not Core Audio Format audio.");
    if (ReadWord(b, 4, 2, true) != 1) return Fail("unsupported_variant", "Only CAF version 1 is supported.");
    registry::Report report;
    Layout layout;
    Bytes data, channelLayout;
    bool haveDescription = false, haveData = false, haveLayout = false, rounded = false;
    std::optional<std::uint64_t> validFrames;
    std::uint64_t priming = 0, trailing = 0;
    std::uint32_t chunks = 0, skipped = 0;
    for (std::size_t p = 8; p < b.size();) {
        const std::uint64_t left = b.size() - p;
        if (left < 12) {
            if (!haveData) return Truncated();
            trailing = left;
            break;
        }
        if (++chunks > limits.maximumChunks) return Fail("metadata_limit", "The file has too many chunks.");
        const bool isData = Tag(b, p, "data");
        std::uint64_t size = ReadWord(b, p + 4, 8, true);
        const std::uint64_t room = left - 12;
        if (isData && size == ~std::uint64_t(0)) { // -1: the final chunk of an unfinalised or streamed file
            size = room;
            report.push_back({"unknown_length_header", "true"});
        }
        if (size >> 63) return Fail("invalid_header", "A CAF chunk size is negative.");
        if (size > room) return Truncated();
        const auto body = b.subspan(p + 12, std::size_t(size));
        if (!haveDescription) {
            if (!Tag(b, p, "desc")) return Fail("invalid_layout", "The CAF file does not start with a description chunk.");
            if (auto failure = ParseDescription(body, limits, layout, rounded)) return Fail(failure->code, failure->message);
            haveDescription = true;
        } else if (Tag(b, p, "desc")) {
            return Fail("invalid_layout", "The file has more than one description chunk.");
        } else if (isData) {
            if (haveData) return Fail("invalid_layout", "The file has more than one data chunk.");
            if (size < 4) return Fail("invalid_header", "The CAF data chunk is too short.");
            data = body.subspan(4); // after the edit count
            haveData = true;
        } else if (Tag(b, p, "chan")) {
            if (haveLayout) return Fail("invalid_layout", "The file has more than one channel layout chunk.");
            channelLayout = body;
            haveLayout = true;
        } else if (Tag(b, p, "pakt")) {
            if (size >= 24) {
                const auto valid = ReadWord(body, 8, 8, true);
                priming = ReadWord(body, 16, 4, true);
                if (!(valid >> 63)) validFrames = valid;
            }
        } else if (!Tag(b, p, "free")) {
            ++skipped;
        }
        p += 12 + std::size_t(size);
    }
    if (!haveDescription) return Fail("invalid_layout", "The file has no description chunk.");
    if (!haveData) return Fail("invalid_layout", "The file has no audio data chunk.");
    if (haveLayout && !ParseLayout(channelLayout, layout)) report.push_back({"channel_layout_dropped", "true"});
    if (layout.coding == Coding::imaQt) layout.declaredFrames = validFrames;
    if (priming != 0) report.push_back({"priming_frames_kept", std::to_string(priming)});
    if (rounded) report.push_back({"sample_rate_rounded", "true"});
    if (skipped) report.push_back({"chunks_dropped", std::to_string(skipped)});
    if (trailing) report.push_back({"trailing_bytes_dropped", std::to_string(trailing)});
    return DecodeSamples(data, layout, options, limits, std::move(report));
}

EncodeResult EncodeCaf(const Audio& audio, const Limits& limits) {
    if (auto failure = CheckAudio(audio, limits)) return EncodeFail(failure->code, failure->message);
    const std::uint32_t width = (audio.bitsPerSample + 7) / 8;
    const std::uint64_t dataBytes = std::uint64_t(audio.samples.size()) * width;
    const bool masked = audio.channelMask && (*audio.channelMask & ~representableMask) == 0
        && std::uint32_t(std::popcount(*audio.channelMask)) == audio.channels;
    const std::uint64_t total = 8 + 12 + 32 + (masked ? 24 : 0) + 16 + dataBytes;
    if (total > limits.maximumOutputBytes) return EncodeFail("output_limit", "The CAF output is larger than this conversion admits.");
    EncodeResult result;
    result.bytes.reserve(std::size_t(total));
    Sink sink{result.bytes};
    sink.tag("caff"); sink.word(1, 2, true); sink.word(0, 2, true);
    sink.tag("desc"); sink.word(32, 8, true);
    sink.word(std::bit_cast<std::uint64_t>(double(audio.sampleRate)), 8, true);
    sink.tag("lpcm"); sink.word(2, 4, true); // little-endian integer
    sink.word(std::uint64_t(width) * audio.channels, 4, true); sink.word(1, 4, true);
    // Whole-byte depths only: CAF has no flag that states how a 20-bit sample is aligned.
    sink.word(audio.channels, 4, true); sink.word(width * 8, 4, true);
    if (masked) {
        sink.tag("chan"); sink.word(12, 8, true);
        sink.word(layoutUseBitmap, 4, true); sink.word(*audio.channelMask, 4, true); sink.word(0, 4, true);
    }
    sink.tag("data"); sink.word(4 + dataBytes, 8, true); sink.word(0, 4, true);
    PutSamples(sink, audio, false, false);
    if (audio.channelMask && !masked) result.report.push_back({"channel_mask_dropped", "true"});
    if (audio.bitsPerSample % 8) result.report.push_back({"stored_bits_per_sample", std::to_string(width * 8)});
    return result;
}
} // namespace arken::fmt::pcm
