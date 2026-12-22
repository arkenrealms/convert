#include "arken_fmt_pcm_v1/pcm.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pcm = arken::fmt::pcm;

pcm::Limits Bounded(const registry::Limits& limits) {
    pcm::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    return bounded;
}
registry::OptionSpec FloatOption() {
    return {"float_bit_depth", "choice:16|24|32", "24",
            "Integer bit depth that floating-point samples convert to (full scale, rounded to nearest, clipped)."};
}
std::optional<registry::Failure> ReadDecodeOptions(const registry::Options& options, pcm::DecodeOptions& out) {
    std::string depth = "24";
    if (!options.choice("float_bit_depth", {"16", "24", "32"}, depth))
        return registry::Failure{"invalid_options", "float_bit_depth must be 16, 24 or 32."};
    out.floatBitDepth = depth == "16" ? 16 : depth == "32" ? 32 : 24;
    return std::nullopt;
}
registry::Decoded ToDecoded(pcm::DecodeResult decoded, const registry::Options& options) {
    if (!decoded) return registry::DecodeFailure(decoded.failure->code, decoded.failure->message);
    registry::Decoded result;
    result.report = std::move(decoded.report);
    if (options.has("float_bit_depth")) {
        bool isFloat = false;
        for (const auto& entry : result.report) isFloat = isFloat || entry.first == "float_source";
        if (!isFloat) result.report.push_back({"float_bit_depth_unused", "true"});
    }
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}
registry::Encoded ToEncoded(pcm::EncodeResult encoded) {
    if (!encoded) return registry::EncodeFailure(encoded.failure->code, encoded.failure->message);
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = std::move(encoded.report);
    return result;
}
using DecodeFunction = pcm::DecodeResult (*)(pcm::Bytes, const pcm::DecodeOptions&, const pcm::Limits&);
using EncodeFunction = pcm::EncodeResult (*)(const pcm::Audio&, const pcm::Limits&);

void AddDecoder(registry::Registry& target, const char* format, DecodeFunction decode, const char* notes) {
    registry::Decoder decoder;
    decoder.format = format;
    decoder.model = std::string(registry::kind::audio);
    decoder.options = {FloatOption()};
    decoder.notes = notes;
    decoder.run = [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        pcm::DecodeOptions parsed;
        if (const auto failure = ReadDecodeOptions(options, parsed)) return registry::DecodeFailure(failure->code, failure->message);
        return ToDecoded(decode(source, parsed, Bounded(limits)), options);
    };
    target.addDecoder(std::move(decoder));
}
void AddEncoder(registry::Registry& target, const char* format, EncodeFunction encode, const char* notes) {
    registry::Encoder encoder;
    encoder.format = format;
    encoder.model = std::string(registry::kind::audio);
    encoder.notes = notes;
    encoder.run = [encode](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        return ToEncoded(encode(registry::ModelAs<pcm::Audio>(model), Bounded(limits)));
    };
    target.addEncoder(std::move(encoder));
}
void AddFormat(registry::Registry& target, const char* id, const char* name, std::vector<std::string> extensions,
               const char* mediaType, std::function<bool(registry::Bytes)> sniff) {
    registry::FormatInfo info;
    info.id = id;
    info.name = name;
    info.family = "audio";
    info.extensions = std::move(extensions);
    info.mediaType = mediaType;
    info.sniff = std::move(sniff);
    target.addFormat(std::move(info));
}

registry::Decoded RunRaw(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    const auto invalid = [](const char* message) { return registry::DecodeFailure("invalid_options", message); };
    pcm::DecodeOptions parsed;
    if (const auto failure = ReadDecodeOptions(options, parsed)) return registry::DecodeFailure(failure->code, failure->message);
    std::string encoding = "integer", endian = "little";
    if (!options.choice("encoding", {"integer", "float32", "float64", "mulaw", "alaw"}, encoding))
        return invalid("encoding must be integer, float32, float64, mulaw or alaw.");
    if (!options.has("sample_rate") || !options.has("channels"))
        return registry::DecodeFailure("missing_options", "Raw PCM has no header: sample_rate and channels are required.");
    const bool integer = encoding == "integer", companded = encoding == "mulaw" || encoding == "alaw";
    if (integer && (!options.has("bit_depth") || !options.has("signed")))
        return registry::DecodeFailure("missing_options", "Raw integer PCM has no header: bit_depth and signed are required.");
    if (!companded && !options.has("endian"))
        return registry::DecodeFailure("missing_options", "Raw PCM has no header: endian is required.");
    if (!integer && (options.has("bit_depth") || options.has("signed")))
        return invalid("bit_depth and signed describe integer samples only; use float_bit_depth for float sources.");
    if (companded && options.has("endian")) return invalid("endian does not apply to 8-bit mu-law or A-law samples.");
    std::int64_t rate = 0, channels = 0;
    if (!options.integer("sample_rate", 1, pcm::Limits{}.maximumSampleRate, rate)) return invalid("sample_rate must be 1 to 768000.");
    if (!options.integer("channels", 1, pcm::Limits{}.maximumChannels, channels)) return invalid("channels must be 1 to 8.");
    std::string depth = "16";
    if (!options.choice("bit_depth", {"8", "16", "24", "32"}, depth)) return invalid("bit_depth must be 8, 16, 24 or 32.");
    if (!options.choice("endian", {"little", "big"}, endian)) return invalid("endian must be little or big.");
    pcm::RawLayout layout;
    if (!options.boolean("signed", layout.isSigned)) return invalid("signed must be true or false.");
    layout.sampleRate = std::uint32_t(rate);
    layout.channels = std::uint32_t(channels);
    layout.bitDepth = depth == "8" ? 8 : depth == "16" ? 16 : depth == "24" ? 24 : 32;
    layout.bigEndian = endian == "big";
    layout.encoding = integer                 ? pcm::RawEncoding::integer
                      : encoding == "float32" ? pcm::RawEncoding::float32
                      : encoding == "float64" ? pcm::RawEncoding::float64
                      : encoding == "mulaw"   ? pcm::RawEncoding::mulaw
                                              : pcm::RawEncoding::alaw;
    return ToDecoded(pcm::DecodeRaw(source, layout, parsed, Bounded(limits)), options);
}

std::vector<std::byte> SampleBytes(std::initializer_list<std::string_view> parts) {
    std::vector<std::byte> bytes;
    for (const auto part : parts)
        for (const char c : part) bytes.push_back(std::byte(std::uint8_t(c)));
    return bytes;
}
} // namespace

void arken_fmt_pcm_register(registry::Registry& target) {
    using namespace std::string_view_literals;
    AddFormat(target, "w64", "Sony Wave64 audio", {"w64"}, "audio/x-w64", pcm::SniffW64);
    AddFormat(target, "rf64", "RF64/BW64 audio (64-bit WAV)", {"rf64"}, "audio/x-rf64", pcm::SniffRf64);
    AddFormat(target, "caf", "Apple Core Audio Format", {"caf"}, "audio/x-caf", pcm::SniffCaf);
    AddFormat(target, "raw", "Headerless PCM audio", {"raw", "pcm"}, "audio/x-raw", {});

    AddDecoder(target, "wav", pcm::DecodeWavVariant,
               "WAV variants beyond integer PCM: IEEE float 32/64, mu-law, A-law, Microsoft ADPCM, IMA ADPCM (4-bit), RIFX, "
               "streamed headers with unknown sizes, and RF64/BW64 content. Up to 8 channels. Other codec tags are rejected by name.");
    AddDecoder(target, "aiff", pcm::DecodeAiffVariant,
               "AIFF-C fl32, fl64, ulaw, alaw, ima4, in16, in24, in32, 42ni, 23ni, and integer AIFF with a fractional sample rate "
               "(rounded and reported). Up to 8 channels. Other compression types are rejected.");
    AddDecoder(target, "w64", pcm::DecodeW64,
               "Integer PCM, IEEE float 32/64, mu-law, A-law, Microsoft and IMA ADPCM. Up to 8 channels.");
    AddDecoder(target, "rf64", pcm::DecodeRf64,
               "RF64 and BW64 with a leading ds64 chunk: integer PCM, IEEE float 32/64, mu-law, A-law, Microsoft and IMA ADPCM. "
               "Up to 8 channels; ADM metadata (axml, chna) is counted as dropped.");
    AddDecoder(target, "caf", pcm::DecodeCaf,
               "Linear PCM (integer 1..32-bit, float 32/64, either byte order), mu-law, A-law and IMA 4:1. Up to 8 channels. "
               "ALAC, AAC and other codecs are rejected as unsupported_codec.");
    registry::Decoder raw;
    raw.format = "raw";
    raw.model = std::string(registry::kind::audio);
    raw.options = {{"sample_rate", "integer:1..768000", "", "Required: sample rate of the headerless source in Hz."},
                   {"channels", "integer:1..8", "", "Required: interleaved channel count of the headerless source."},
                   {"bit_depth", "choice:8|16|24|32", "", "Required for integer samples: bits per sample."},
                   {"endian", "choice:little|big", "", "Required except for mulaw and alaw: byte order of the samples."},
                   {"signed", "boolean", "", "Required for integer samples: two's complement (true) or offset binary (false)."},
                   {"encoding", "choice:integer|float32|float64|mulaw|alaw", "integer", "How the headerless samples are stored."},
                   FloatOption()};
    raw.notes = "Headerless interleaved PCM described entirely by options; never detected automatically.";
    raw.run = RunRaw;
    target.addDecoder(std::move(raw));

    AddEncoder(target, "w64", pcm::EncodeW64, "Integer linear PCM at the source bit depth (4..32); keeps the channel mask.");
    AddEncoder(target, "rf64", pcm::EncodeRf64, "RF64 with ds64, integer linear PCM at the source bit depth (4..32); keeps the channel mask.");
    AddEncoder(target, "caf", pcm::EncodeCaf,
               "Little-endian integer linear PCM. Depths that are not whole bytes are stored left-justified in the next whole byte "
               "(reported). The channel mask is kept when CoreAudio's bitmap can state it.");
    registry::Encoder rawOut;
    rawOut.format = "raw";
    rawOut.model = std::string(registry::kind::audio);
    // Named apart from the decoder's endian/signed so raw -> raw can change the layout.
    rawOut.options = {{"output_endian", "choice:little|big", "little", "Byte order of the headerless output."},
                      {"output_signed", "boolean", "true", "Two's complement (true) or offset binary (false) output samples."}};
    rawOut.notes = "Headerless interleaved integer PCM; the layout is stated in the report.";
    rawOut.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        std::string endian = "little";
        bool isSigned = true;
        if (!options.choice("output_endian", {"little", "big"}, endian))
            return registry::EncodeFailure("invalid_options", "output_endian must be little or big.");
        if (!options.boolean("output_signed", isSigned))
            return registry::EncodeFailure("invalid_options", "output_signed must be true or false.");
        return ToEncoded(pcm::EncodeRaw(registry::ModelAs<pcm::Audio>(model), endian == "big", isSigned, Bounded(limits)));
    };
    target.addEncoder(std::move(rawOut));

    // Samples: four mono frames 0, +max, -max-1, -1 (16-bit) or 0, 1.0, -1.0, 0.5 (float), 8000 Hz.
    constexpr auto pcm16 = "\x01\0\x01\0\x40\x1f\0\0\x80\x3e\0\0\x02\0\x10\0"sv;
    constexpr auto frames16 = "\0\0\xff\x7f\0\x80\xff\xff"sv;
    constexpr auto w64Tail = "\xf3\xac\xd3\x11\x8c\xd1\0\xc0\x4f\x8e\xdb\x8a"sv;
    target.addSample({"w64", "pcm16-mono", SampleBytes({"riff\x2e\x91\xcf\x11\xa5\xd6\x28\xdb\x04\xc1\0\0"sv, "\x70\0\0\0\0\0\0\0"sv,
        "wave"sv, w64Tail, "fmt "sv, w64Tail, "\x28\0\0\0\0\0\0\0"sv, pcm16, "data"sv, w64Tail, "\x20\0\0\0\0\0\0\0"sv, frames16})});
    target.addSample({"rf64", "pcm16-mono", SampleBytes({"RF64\xff\xff\xff\xffWAVE"sv, "ds64\x1c\0\0\0"sv,
        "\x50\0\0\0\0\0\0\0\x08\0\0\0\0\0\0\0\x04\0\0\0\0\0\0\0\0\0\0\0"sv, "fmt \x10\0\0\0"sv, pcm16, "data\xff\xff\xff\xff"sv, frames16})});
    target.addSample({"caf", "pcm16-mono", SampleBytes({"caff\0\x01\0\0"sv, "desc\0\0\0\0\0\0\0\x20"sv, "\x40\xbf\x40\0\0\0\0\0lpcm"sv,
        "\0\0\0\x02\0\0\0\x02\0\0\0\x01\0\0\0\x01\0\0\0\x10"sv, "data\0\0\0\0\0\0\0\x0c\0\0\0\0"sv, frames16})});
    target.addSample({"wav", "float32-mono", SampleBytes({"RIFF\x34\0\0\0WAVEfmt \x10\0\0\0"sv,
        "\x03\0\x01\0\x40\x1f\0\0\0\x7d\0\0\x04\0\x20\0"sv, "data\x10\0\0\0"sv, "\0\0\0\0\0\0\x80\x3f\0\0\x80\xbf\0\0\0\x3f"sv})});
    target.addSample({"aiff", "aifc-ulaw-mono", SampleBytes({"FORM\0\0\0\x38" "AIFC"sv, "COMM\0\0\0\x18\0\x01\0\0\0\x04\0\x08"sv,
        "\x40\x0b\xfa\0\0\0\0\0\0\0ulaw\0\0"sv, "SSND\0\0\0\x0c\0\0\0\0\0\0\0\0"sv, "\xff\x80\0\x7f"sv})});
}
