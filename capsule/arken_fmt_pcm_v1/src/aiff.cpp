#include "core.hpp"

// AIFF-C variants the built-in codec rejects. Plain integer AIFF is only taken when its
// 80-bit sample rate is not a whole number (classic Mac OS rates such as 22254.5454 Hz).
namespace arken::fmt::pcm {
namespace {
using namespace detail;
struct Common {
    Layout layout;
    std::uint32_t frames = 0;
    bool rounded = false;
};

double ExtendedRate(Bytes b, std::size_t at) noexcept {
    const auto head = std::uint32_t(ReadWord(b, at, 2, true));
    const auto significand = ReadWord(b, at + 2, 8, true);
    const std::uint32_t exponent = head & 0x7FFFu;
    // Anything outside a plausible audio rate becomes 0, which WholeRate rejects.
    if ((head & 0x8000u) || exponent < 16383 - 2 || exponent > 16383 + 31) return 0.0;
    return std::ldexp(double(significand), int(exponent) - 16383 - 63);
}

std::optional<registry::Failure> ParseCommon(Bytes c, bool aifc, const Limits& limits, Common& out) {
    if (c.size() < (aifc ? 22u : 18u)) return registry::Failure{"invalid_header", "The AIFF common chunk is too short."};
    auto& layout = out.layout;
    layout.bigEndian = true;
    layout.channels = std::uint32_t(ReadWord(c, 0, 2, true));
    out.frames = std::uint32_t(ReadWord(c, 2, 4, true));
    const auto bits = std::uint32_t(ReadWord(c, 6, 2, true));
    const auto rate = WholeRate(ExtendedRate(c, 8), limits, out.rounded);
    if (!rate) return registry::Failure{"sample_rate_limit", "The AIFF sample rate is zero, invalid or above the supported maximum."};
    layout.sampleRate = *rate;
    if (auto failure = CheckShape(layout.channels, layout.sampleRate, limits)) return failure;
    const auto is = [&](const char (&id)[5]) { return aifc && Tag(c, 18, id); };
    const auto fixed = [&](Coding coding, std::uint32_t width) {
        layout.coding = coding;
        layout.width = width;
        layout.validBits = width * 8;
        return std::nullopt;
    };
    if (is("fl32") || is("FL32")) return fixed(Coding::ieeeFloat, 4);
    if (is("fl64") || is("FL64")) return fixed(Coding::ieeeFloat, 8);
    if (is("ulaw") || is("ULAW")) return fixed(Coding::mulaw, 1);
    if (is("alaw") || is("ALAW")) return fixed(Coding::alaw, 1);
    if (is("in16")) return fixed(Coding::integer, 2);
    if (is("in24")) return fixed(Coding::integer, 3);
    if (is("in32")) return fixed(Coding::integer, 4);
    if (is("42ni") || is("23ni")) { // byte-reversed names: little-endian in24 / in32
        layout.bigEndian = false;
        return fixed(Coding::integer, is("42ni") ? 3 : 4);
    }
    if (is("ima4")) {
        layout.coding = Coding::imaQt;
        layout.blockAlign = imaQtPacketBytes * layout.channels;
        return std::nullopt;
    }
    const bool little = is("sowt"), offset = is("raw ");
    if (aifc && !little && !offset && !is("NONE") && !is("twos")) {
        std::string name = "This AIFF-C compression type";
        if (is("MAC3") || is("MAC6")) name = "MACE";
        else if (is("GSM ") || is("agsm")) name = "GSM 6.10";
        else if (is("G722")) name = "G.722";
        else if (is("G726") || is("G721") || is("ADP4")) name = "G.721/G.726 ADPCM";
        else if (is("QDMC") || is("QDM2")) name = "QDesign Music";
        else if (is("alac")) name = "Apple Lossless";
        else if (is(".mp3")) name = "MP3";
        else if (is("DWVW")) name = "DWVW";
        return registry::Failure{"unsupported_codec", name + " is not supported by this decoder."};
    }
    if (!out.rounded) return registry::Failure{"handled_by_builtin", "Integer PCM AIFF is read by the built-in AIFF decoder."};
    if (bits < 1 || bits > 32 || (offset && bits > 8))
        return registry::Failure{"unsupported_bit_depth", "Integer PCM is supported at 1 to 32 bits per sample."};
    layout.coding = Coding::integer;
    layout.width = (bits + 7) / 8;
    layout.validBits = bits;
    layout.bigEndian = !little;
    layout.offsetBinary = offset;
    return std::nullopt;
}
DecodeResult Truncated() { return Fail("truncated", "The AIFF file is truncated."); }
} // namespace

DecodeResult DecodeAiffVariant(Bytes b, const DecodeOptions& options, const Limits& limits) {
    if (b.size() > limits.maximumSourceBytes) return Fail("source_limit", "The audio file is larger than this conversion admits.");
    if (b.size() < 12) return Truncated();
    const bool aifc = Tag(b, 8, "AIFC");
    if (!Tag(b, 0, "FORM") || (!aifc && !Tag(b, 8, "AIFF"))) return Fail("wrong_magic", "The file is not AIFF audio.");
    const std::uint64_t extent = ReadWord(b, 4, 4, true) + 8;
    if (extent > b.size()) return Truncated();
    std::uint64_t trailing = b.size() - extent;
    Common common;
    Bytes sound;
    bool haveCommon = false, haveSound = false;
    std::uint32_t chunks = 0, skipped = 0;
    for (std::size_t p = 12; p < extent;) {
        const std::uint64_t left = extent - p;
        if (left < 8) {
            if (!haveSound || !haveCommon) return Truncated();
            trailing += left;
            break;
        }
        if (++chunks > limits.maximumChunks) return Fail("metadata_limit", "The file has too many chunks.");
        const std::uint64_t size = ReadWord(b, p + 4, 4, true);
        if (size > left - 8) return Truncated();
        const auto body = b.subspan(p + 8, std::size_t(size));
        if (Tag(b, p, "COMM")) {
            if (haveCommon) return Fail("invalid_layout", "The file has more than one common chunk.");
            if (auto failure = ParseCommon(body, aifc, limits, common)) return Fail(failure->code, failure->message);
            haveCommon = true;
        } else if (Tag(b, p, "SSND")) {
            if (haveSound) return Fail("invalid_layout", "The file has more than one sound chunk.");
            if (size < 8) return Fail("invalid_header", "The AIFF sound chunk is too short.");
            const std::uint64_t offset = ReadWord(body, 0, 4, true);
            if (offset > size - 8) return Fail("invalid_header", "The AIFF sound offset is outside its chunk.");
            sound = body.subspan(std::size_t(8 + offset));
            haveSound = true;
        } else if (!Tag(b, p, "FVER")) {
            ++skipped;
        }
        const std::uint64_t padded = size + (size & 1);
        if (padded >= left - 8) break;
        p += 8 + std::size_t(padded);
    }
    if (!haveCommon) return Fail("invalid_layout", "The file has no common chunk.");
    if (!haveSound && common.frames != 0) return Fail("invalid_layout", "The file has no sound data chunk.");
    if (common.frames == 0 && (!sound.empty() || trailing != 0))
        return Fail("unfinalized_header", "The recording was never finalised: its frame count is zero.");
    auto& layout = common.layout;
    registry::Report report;
    if (common.rounded) report.push_back({"sample_rate_rounded", "true"});
    if (layout.coding == Coding::imaQt) {
        // Writers disagree on whether COMM counts packets or sample frames; accept both.
        const std::uint64_t packets = sound.size() / layout.blockAlign;
        if (sound.size() % layout.blockAlign) return Fail("partial_frame", "The audio data does not end on a whole ADPCM packet.");
        if (common.frames > packets) {
            if (common.frames > packets * imaQtPacketFrames) return Truncated();
            layout.declaredFrames = common.frames;
        } else if (common.frames < packets) {
            // libsndfile divides the packet count by the channel count once too often; the sound
            // chunk is whole, so keep all of it (reported as declared_frames_ignored).
            if (std::uint64_t(common.frames) * layout.channels == packets) layout.declaredFrames = common.frames;
            else return Fail("invalid_header", "The AIFF frame count does not match its sound data.");
        }
    } else {
        const std::uint64_t needed = std::uint64_t(common.frames) * layout.channels * layout.width;
        if (needed > sound.size()) return Truncated();
        if (needed < sound.size()) {
            report.push_back({"unused_sound_bytes_dropped", std::to_string(sound.size() - needed)});
            sound = sound.first(std::size_t(needed));
        }
    }
    if (skipped) report.push_back({"chunks_dropped", std::to_string(skipped)});
    if (trailing) report.push_back({"trailing_bytes_dropped", std::to_string(trailing)});
    return DecodeSamples(sound, layout, options, limits, std::move(report));
}
} // namespace arken::fmt::pcm
