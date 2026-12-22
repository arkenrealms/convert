#include "core.hpp"

// The WAVE family: RIFF, RIFX (big-endian), RF64/BW64 (64-bit sizes in ds64) and Sony Wave64
// share the fmt/fact/data chunk contents and differ only in chunk framing.
namespace arken::fmt::pcm {
namespace {
using namespace detail;
enum class Frame { riff, rifx, rf64, w64 };
constexpr std::uint32_t unknown32 = 0xFFFFFFFFu;
constexpr std::uint64_t unknownW64 = 0x7FFFFFFFFFFFFFFFull;

constexpr std::uint8_t w64Riff[16] = {'r', 'i', 'f', 'f', 0x2E, 0x91, 0xCF, 0x11, 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00};
constexpr std::uint8_t w64Tail[12] = {0xF3, 0xAC, 0xD3, 0x11, 0x8C, 0xD1, 0x00, 0xC0, 0x4F, 0x8E, 0xDB, 0x8A};
// {xxxxxxxx-0000-0010-8000-00AA00389B71} after the 32-bit format code, and its B-format twin.
constexpr std::uint8_t subtypeTail[12] = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
constexpr std::uint8_t ambisonicTail[12] = {0x21, 0x07, 0xD3, 0x11, 0x86, 0x44, 0xC8, 0xC1, 0xCA, 0x00, 0x00, 0x00};
constexpr std::pair<std::int32_t, std::int32_t> msDefaults[7] = {{256, 0},   {512, -256}, {0, 0},      {192, 64},
                                                                 {240, 0},   {460, -208}, {392, -232}};

bool Same(Bytes b, std::size_t at, const std::uint8_t* expected, std::size_t size) noexcept {
    return at <= b.size() && b.size() - at >= size && std::memcmp(b.data() + at, expected, size) == 0;
}
bool W64Id(Bytes b, std::size_t at, const char (&id)[5]) noexcept {
    return Tag(b, at, id) && Same(b, at + 4, w64Tail, sizeof w64Tail);
}

std::string CodecName(std::uint32_t tag) {
    const char* name = nullptr;
    switch (tag) {
    case 0x0010: name = "OKI ADPCM"; break;
    case 0x0031: name = "GSM 6.10"; break;
    case 0x0040: case 0x0045: case 0x0064: name = "G.726/G.721 ADPCM"; break;
    case 0x0050: name = "MPEG Layer I/II"; break;
    case 0x0055: name = "MP3"; break;
    case 0x0022: name = "TrueSpeech"; break;
    case 0x0092: case 0x2000: name = "AC-3"; break;
    case 0x2001: name = "DTS"; break;
    case 0x00FF: case 0x1610: case 0x706D: name = "AAC"; break;
    case 0x0160: case 0x0161: case 0x0162: case 0x0163: name = "Windows Media Audio"; break;
    case 0x0270: name = "ATRAC3"; break;
    case 0xF1AC: name = "FLAC"; break;
    default: return "WAVE codec tag " + std::to_string(tag);
    }
    return std::string(name) + " (WAVE codec tag " + std::to_string(tag) + ")";
}

// Parses a fmt chunk body into `layout`. The data chunk is not needed.
std::optional<registry::Failure> ParseFormat(Bytes f, bool big, const Limits& limits, Layout& layout,
                                             registry::Report& report, bool& integer) {
    const auto invalid = [](const char* what) { return registry::Failure{"invalid_header", what}; };
    if (f.size() < 16) return invalid("The WAVE format chunk is too short.");
    const auto u16 = [&](std::size_t at) { return std::uint32_t(ReadWord(f, at, 2, big)); };
    const auto u32 = [&](std::size_t at) { return std::uint32_t(ReadWord(f, at, 4, big)); };
    std::uint32_t tag = u16(0);
    layout.channels = u16(2);
    layout.sampleRate = u32(4);
    layout.blockAlign = u16(12);
    layout.bigEndian = big;
    const std::uint32_t bits = u16(14);
    layout.validBits = bits;
    const std::size_t extra = f.size() >= 18 ? u16(16) : 0;
    if (extra > 0 && extra > f.size() - 18) return invalid("The WAVE format extension is longer than its chunk.");
    const bool extensible = tag == 0xFFFE;
    if (extensible) {
        if (extra < 22) return invalid("The extensible WAVE format chunk is too short.");
        layout.validBits = u16(18);
        layout.channelMask = u32(20);
        tag = u32(24);
        if (Same(f, 28, ambisonicTail, sizeof ambisonicTail)) report.push_back({"ambisonic_b_format", "true"});
        else if (big ? u16(28) != 0 || u16(30) != 0x0010 || !Same(f, 32, subtypeTail + 4, 8)
                     : !Same(f, 28, subtypeTail, sizeof subtypeTail))
            return registry::Failure{"unsupported_codec", "The extensible WAVE subformat is not a known codec."};
        if (tag == 2 || tag == 0x11)
            return registry::Failure{"unsupported_codec", "ADPCM inside an extensible WAVE format is not supported."};
        // 0 is written by some software for "all container bits".
        if (layout.validBits == 0) layout.validBits = bits;
        if (layout.validBits > bits) return invalid("The significant bits exceed the WAVE container width.");
    }
    if (auto failure = CheckShape(layout.channels, layout.sampleRate, limits)) return failure;
    const auto packed = [&](std::uint32_t width) { return layout.blockAlign == layout.channels * width; };
    integer = false;
    switch (tag) {
    case 1:
        integer = true;
        layout.coding = Coding::integer;
        if (bits < 1 || bits > 32)
            return registry::Failure{"unsupported_bit_depth", "Integer PCM is supported at 1 to 32 bits per sample."};
        layout.width = (bits + 7) / 8;
        layout.offsetBinary = layout.width == 1;
        if (!packed(layout.width)) return invalid("The WAVE block size does not match its sample width.");
        return std::nullopt;
    case 3:
        layout.coding = Coding::ieeeFloat;
        if (bits != 32 && bits != 64)
            return registry::Failure{"unsupported_bit_depth", "Floating-point WAVE audio must be 32 or 64-bit."};
        layout.width = bits / 8;
        if (!packed(layout.width)) return invalid("The WAVE block size does not match its sample width.");
        return std::nullopt;
    case 6:
    case 7:
        layout.coding = tag == 6 ? Coding::alaw : Coding::mulaw;
        layout.width = 1;
        if (bits != 8) return registry::Failure{"unsupported_bit_depth", "G.711 audio must be 8 bits per sample."};
        if (!packed(1)) return invalid("The WAVE block size does not match its sample width.");
        return std::nullopt;
    case 2: {
        layout.coding = Coding::msAdpcm;
        if (big) return registry::Failure{"unsupported_codec", "ADPCM in big-endian RIFX is not supported."};
        if (bits != 4) return registry::Failure{"unsupported_bit_depth", "Microsoft ADPCM must be 4 bits per sample."};
        if (layout.channels > 2)
            return registry::Failure{"channel_limit", "Microsoft ADPCM is defined for one or two channels."};
        if (MsAdpcmFrames(layout.blockAlign, layout.channels) == 0) return invalid("The ADPCM block size is too small.");
        layout.coefficients.assign(std::begin(msDefaults), std::end(msDefaults));
        if (extra >= 4) {
            const std::uint32_t count = u16(20);
            if (count > 256 || (extra - 4) / 4 < count) return invalid("The ADPCM coefficient table is longer than its chunk.");
            // The standard's seven pairs always come first; a file may append its own.
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::pair<std::int32_t, std::int32_t> pair{std::int16_t(u16(22 + std::size_t(i) * 4)),
                                                                 std::int16_t(u16(24 + std::size_t(i) * 4))};
                if (i < 7 && pair != msDefaults[i]) return invalid("The ADPCM coefficient table is not the standard one.");
                if (i >= 7) layout.coefficients.push_back(pair);
            }
        }
        return std::nullopt;
    }
    case 0x11:
        layout.coding = Coding::imaWav;
        if (big) return registry::Failure{"unsupported_codec", "ADPCM in big-endian RIFX is not supported."};
        if (bits != 4) return registry::Failure{"unsupported_bit_depth", "IMA ADPCM is supported at 4 bits per sample."};
        if (ImaWavFrames(layout.blockAlign, layout.channels) <= 1 || layout.blockAlign % (4 * layout.channels))
            return invalid("The ADPCM block size does not hold whole sample groups.");
        return std::nullopt;
    default: return registry::Failure{"unsupported_codec", CodecName(tag) + " audio is not supported by this decoder."};
    }
}

struct Ds64 {
    std::uint64_t riff = 0, data = 0;
    Bytes table; // 12-byte entries: chunk id, 64-bit size
};

DecodeResult Truncated() { return Fail("truncated", "The audio file is truncated."); }

DecodeResult DecodeWave(Bytes b, Frame frame, const DecodeOptions& options, const Limits& limits) {
    const bool w64 = frame == Frame::w64, big = frame == Frame::rifx;
    const std::size_t header = w64 ? 24 : 8;
    std::size_t p = w64 ? 40 : 12;
    if (b.size() < p) return Truncated();
    std::uint64_t extent = 0; // end of the outer chunk
    bool streamed = false;    // the writer never finalised its sizes
    Ds64 wide;
    if (w64) {
        const auto declared = ReadWord(b, 16, 8, false);
        if (declared == unknownW64 || declared == ~std::uint64_t(0)) streamed = true;
        else if (declared < 40) return Fail("invalid_header", "The Wave64 file size field is invalid.");
        extent = declared;
    } else {
        const auto declared = std::uint32_t(ReadWord(b, 4, 4, big));
        extent = std::uint64_t(declared) + 8;
        if (frame == Frame::rf64) {
            if (!Tag(b, p, "ds64")) return Fail("invalid_layout", "The RF64 file does not start with a ds64 chunk.");
            if (b.size() < p + 8 + 28) return Truncated();
            const auto size = ReadWord(b, p + 4, 4, false);
            if (size < 28 || size > 28 + 12ull * limits.maximumChunks)
                return Fail("invalid_header", "The ds64 chunk size is invalid.");
            if (size > b.size() - p - 8) return Truncated();
            wide.riff = ReadWord(b, p + 8, 8, false);
            wide.data = ReadWord(b, p + 16, 8, false);
            const auto entries = ReadWord(b, p + 32, 4, false);
            if (entries > (size - 28) / 12) return Fail("invalid_header", "The ds64 table is longer than its chunk.");
            wide.table = b.subspan(p + 36, std::size_t(entries * 12));
            p += 8 + std::size_t(size + (size & 1));
            if (declared == unknown32) {
                if (wide.riff > ~std::uint64_t(0) - 8) return Fail("invalid_header", "The RF64 size is invalid.");
                extent = wide.riff + 8;
                if (wide.riff == 0) return Fail("unfinalized_header", "The recording was never finalised: its sizes are zero.");
            }
        } else if (declared == unknown32 || (declared >= 0x7FFFF000u && extent > b.size())) {
            streamed = true; // FFmpeg and SoX placeholders for non-seekable output
        } else if (declared == 0) {
            return Fail("unfinalized_header", "The recording was never finalised: its sizes are zero.");
        }
    }
    if (streamed) extent = b.size();
    if (extent > b.size()) return Truncated();

    registry::Report report;
    std::uint64_t trailing = b.size() - extent;
    Layout layout;
    Bytes data;
    bool haveFormat = false, haveData = false, integer = false;
    std::uint32_t chunks = 0, skipped = 0;
    std::optional<std::uint64_t> fact;
    while (p < extent) {
        const std::uint64_t left = extent - p;
        if (left < header) {
            if (!haveData) return Truncated();
            trailing += left;
            break;
        }
        if (++chunks > limits.maximumChunks) return Fail("metadata_limit", "The file has too many chunks.");
        const bool isData = w64 ? W64Id(b, p, "data") : Tag(b, p, "data");
        const bool isFormat = w64 ? W64Id(b, p, "fmt ") : Tag(b, p, "fmt ");
        const bool isFact = w64 ? W64Id(b, p, "fact") : Tag(b, p, "fact");
        std::uint64_t room = left - header;
        std::uint64_t size = 0;
        bool toEnd = false;
        if (w64) {
            const auto declared = ReadWord(b, p + 16, 8, false);
            if (isData && streamed && (declared == unknownW64 || declared == ~std::uint64_t(0) || declared == 0)) toEnd = true;
            else if (declared < header) return Fail("invalid_header", "A Wave64 chunk size is invalid.");
            size = toEnd ? room : declared - header;
        } else {
            size = ReadWord(b, p + 4, 4, big);
            if (frame == Frame::rf64 && size == unknown32) {
                bool found = isData;
                if (isData) size = wide.data;
                for (std::size_t i = 0; !found && i < wide.table.size(); i += 12)
                    if (std::memcmp(wide.table.data() + i, b.data() + p, 4) == 0) {
                        size = ReadWord(wide.table, i + 4, 8, false);
                        found = true;
                    }
                if (!found) return Fail("invalid_header", "A 64-bit chunk size is missing from the ds64 chunk.");
            } else if (isData && streamed && (size == unknown32 || (size >= 0x7FFFF000u && size > room))) {
                toEnd = true;
                size = room;
            }
        }
        if (isData && size > room && size <= b.size() - p - header) {
            // Some encoders understate the outer size; the data chunk itself is complete.
            room = size;
            extent = p + header + size;
            trailing = b.size() - extent;
            report.push_back({"container_size_corrected", "true"});
        }
        if (size > room) return Truncated();
        const auto body = b.subspan(p + header, std::size_t(size));
        if (isData) {
            if (haveData) return Fail("invalid_layout", "The file has more than one data chunk.");
            if (!haveFormat) return Fail("invalid_layout", "The data chunk comes before the format chunk.");
            haveData = true;
            data = body;
            if (toEnd) report.push_back({"unknown_length_header", "true"});
        } else if (isFormat) {
            if (haveFormat) return Fail("invalid_layout", "The file has more than one format chunk.");
            if (auto failure = ParseFormat(body, big, limits, layout, report, integer)) return Fail(failure->code, failure->message);
            // Plain integer RIFF belongs to the built-in codec, whose rejections stay
            // authoritative; only headers it can never read are taken here.
            if (frame == Frame::riff && integer && !streamed)
                return Fail("handled_by_builtin", "Integer PCM WAV is read by the built-in WAV decoder.");
            haveFormat = true;
        } else if (isFact) {
            if (w64 ? size >= 8 : size >= 4) fact = ReadWord(body, 0, w64 ? 8 : 4, big);
        } else {
            ++skipped;
        }
        const std::uint64_t unit = w64 ? 8 : 2;
        const std::uint64_t padded = size + (unit - size % unit) % unit; // size <= room, no overflow
        if (padded >= room) break; // the final pad bytes are often missing
        p += header + std::size_t(padded);
    }
    if (!haveFormat) return Fail("invalid_layout", "The file has no format chunk.");
    if (!haveData) return Fail("invalid_layout", "The file has no audio data chunk.");
    // Header sizes written before the audio and never patched: do not call that an empty file.
    if (data.empty() && trailing != 0)
        return Fail("unfinalized_header", "The recording was never finalised: its data size is zero.");
    // Streamed writers can be cut inside a sample frame; a finalised header cannot.
    if (streamed && layout.width != 0) {
        const std::size_t rest = data.size() % (std::size_t(layout.width) * layout.channels);
        if (rest != 0) return Truncated();
    }
    if (frame == Frame::rf64 && (!fact || *fact == unknown32)) {
        const auto samples = ReadWord(b, 12 + 8 + 16, 8, false);
        if (samples != 0) fact = samples;
    }
    if (w64 || frame == Frame::rf64) {
        // FFmpeg counts the alignment bytes in the 64-bit data size. Drop them when the
        // declared length or the sample frame size proves they are not audio.
        const std::size_t alignment = w64 ? 8 : 2;
        const std::size_t unit = layout.width != 0 ? std::size_t(layout.width) * layout.channels : layout.blockAlign;
        std::size_t extra = data.size() % unit;
        if (layout.width != 0 && fact && *fact <= data.size() / unit && data.size() - *fact * unit < alignment)
            extra = data.size() - std::size_t(*fact) * unit;
        bool zero = extra < alignment;
        for (std::size_t i = data.size() - extra; zero && i < data.size(); ++i) zero = data[i] == std::byte{0};
        if (extra != 0 && zero) {
            data = data.first(data.size() - extra);
            report.push_back({"alignment_bytes_dropped", std::to_string(extra)});
        }
    }
    layout.declaredFrames = fact;
    if (skipped) report.push_back({"chunks_dropped", std::to_string(skipped)});
    if (trailing) report.push_back({"trailing_bytes_dropped", std::to_string(trailing)});
    return DecodeSamples(data, layout, options, limits, std::move(report));
}

std::optional<DecodeResult> CheckSource(Bytes b, const Limits& limits) {
    if (b.size() > limits.maximumSourceBytes) return Fail("source_limit", "The audio file is larger than this conversion admits.");
    return std::nullopt;
}

// Shared by both writers: fmt chunk body.
struct Format {
    std::uint32_t width = 0, size = 16;
    std::uint64_t blockAlign = 0, dataBytes = 0;
};
Format FormatOf(const Audio& audio) {
    Format format;
    format.width = (audio.bitsPerSample + 7) / 8;
    if (audio.channelMask || audio.bitsPerSample % 8) format.size = 40;
    format.blockAlign = std::uint64_t(audio.channels) * format.width;
    format.dataBytes = audio.frames * format.blockAlign;
    return format;
}
void PutFormat(Sink& sink, const Audio& audio, const Format& format) {
    const bool extensible = format.size == 40;
    sink.word(extensible ? 0xFFFE : 1, 2);
    sink.word(audio.channels, 2);
    sink.word(audio.sampleRate, 4);
    sink.word(audio.sampleRate * format.blockAlign, 4);
    sink.word(format.blockAlign, 2);
    sink.word(format.width * 8, 2);
    if (!extensible) return;
    sink.word(22, 2);
    sink.word(audio.bitsPerSample, 2);
    sink.word(audio.channelMask.value_or(0), 4);
    sink.word(1, 4);
    for (const auto byte : subtypeTail) sink.word(byte, 1);
}
} // namespace

bool SniffRf64(Bytes b) noexcept { return (Tag(b, 0, "RF64") || Tag(b, 0, "BW64")) && Tag(b, 8, "WAVE"); }
bool SniffW64(Bytes b) noexcept { return Same(b, 0, w64Riff, sizeof w64Riff) && W64Id(b, 24, "wave"); }

DecodeResult DecodeWavVariant(Bytes b, const DecodeOptions& options, const Limits& limits) {
    if (auto failed = CheckSource(b, limits)) return std::move(*failed);
    if (SniffRf64(b)) return DecodeWave(b, Frame::rf64, options, limits);
    if (b.size() < 12) return Truncated();
    const bool rifx = Tag(b, 0, "RIFX");
    if ((!rifx && !Tag(b, 0, "RIFF")) || !Tag(b, 8, "WAVE")) return Fail("wrong_magic", "The file is not WAV audio.");
    return DecodeWave(b, rifx ? Frame::rifx : Frame::riff, options, limits);
}
DecodeResult DecodeRf64(Bytes b, const DecodeOptions& options, const Limits& limits) {
    if (auto failed = CheckSource(b, limits)) return std::move(*failed);
    if (b.size() < 12) return Truncated();
    if (!SniffRf64(b)) return Fail("wrong_magic", "The file is not RF64 or BW64 audio.");
    return DecodeWave(b, Frame::rf64, options, limits);
}
DecodeResult DecodeW64(Bytes b, const DecodeOptions& options, const Limits& limits) {
    if (auto failed = CheckSource(b, limits)) return std::move(*failed);
    if (b.size() < 40) return Truncated();
    if (!SniffW64(b)) return Fail("wrong_magic", "The file is not Sony Wave64 audio.");
    return DecodeWave(b, Frame::w64, options, limits);
}

EncodeResult EncodeRf64(const Audio& audio, const Limits& limits) {
    if (auto failure = CheckAudio(audio, limits)) return EncodeFail(failure->code, failure->message);
    const auto format = FormatOf(audio);
    if (audio.sampleRate * format.blockAlign > 0xFFFFFFFFull)
        return EncodeFail("invalid_audio", "The byte rate does not fit a WAVE header.");
    const std::uint64_t total = 12 + 36 + 8 + format.size + 8 + format.dataBytes + (format.dataBytes & 1);
    if (total > limits.maximumOutputBytes) return EncodeFail("output_limit", "The RF64 output is larger than this conversion admits.");
    EncodeResult result;
    result.bytes.reserve(std::size_t(total));
    Sink sink{result.bytes};
    sink.tag("RF64"); sink.word(unknown32, 4); sink.tag("WAVE");
    sink.tag("ds64"); sink.word(28, 4);
    sink.word(total - 8, 8); sink.word(format.dataBytes, 8); sink.word(audio.frames, 8); sink.word(0, 4);
    sink.tag("fmt "); sink.word(format.size, 4);
    PutFormat(sink, audio, format);
    sink.tag("data"); sink.word(unknown32, 4);
    PutSamples(sink, audio, false, format.width == 1);
    result.bytes.resize(std::size_t(total));
    return result;
}
EncodeResult EncodeW64(const Audio& audio, const Limits& limits) {
    if (auto failure = CheckAudio(audio, limits)) return EncodeFail(failure->code, failure->message);
    const auto format = FormatOf(audio);
    if (audio.sampleRate * format.blockAlign > 0xFFFFFFFFull)
        return EncodeFail("invalid_audio", "The byte rate does not fit a WAVE header.");
    // Chunks are 8-byte aligned: a 16 or 40-byte fmt body already is.
    const std::uint64_t total = 40 + 24 + format.size + 24 + (format.dataBytes + 7) / 8 * 8;
    if (total > limits.maximumOutputBytes) return EncodeFail("output_limit", "The Wave64 output is larger than this conversion admits.");
    EncodeResult result;
    result.bytes.reserve(std::size_t(total));
    Sink sink{result.bytes};
    const auto id = [&](const char (&name)[5]) {
        sink.tag(name);
        for (const auto byte : w64Tail) sink.word(byte, 1);
    };
    for (const auto byte : w64Riff) sink.word(byte, 1);
    sink.word(total, 8);
    id("wave");
    id("fmt "); sink.word(24 + format.size, 8);
    PutFormat(sink, audio, format);
    id("data"); sink.word(24 + format.dataBytes, 8);
    PutSamples(sink, audio, false, format.width == 1);
    result.bytes.resize(std::size_t(total));
    return result;
}
} // namespace arken::fmt::pcm
