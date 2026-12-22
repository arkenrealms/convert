#include "arken_fmt_au_v1/au.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace au = arken::fmt::au;
au::Limits Bounded(const registry::Limits& limits) {
    au::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    return bounded;
}
}

void arken_fmt_au_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "au"; info.name = "Sun/NeXT AU audio"; info.family = "audio";
    info.extensions = {"au", "snd"}; info.mediaType = "audio/basic";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 4 && bytes[0] == std::byte{'.'} && bytes[1] == std::byte{'s'}
            && bytes[2] == std::byte{'n'} && bytes[3] == std::byte{'d'};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "au"; decoder.model = std::string(registry::kind::audio);
    decoder.notes = "Linear PCM 8/16/24/32-bit, G.711 mu-law and A-law (to 16-bit) and IEEE float 32/64 (to float_bit_depth); "
        "any sample rate, up to 8 channels. Other encodings are rejected.";
    decoder.options = {{"float_bit_depth", "choice:16|24|32", "24",
        "Integer bit depth that floating-point samples convert to (full scale, rounded to nearest, clipped)."}};
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        auto bounded = Bounded(limits);
        std::string depth = "24";
        if (!options.choice("float_bit_depth", {"16", "24", "32"}, depth)) bounded.floatBitDepth = 0; // rejected by Decode
        else bounded.floatBitDepth = depth == "16" ? 16 : depth == "32" ? 32 : 24;
        auto decoded = au::Decode(source, bounded);
        if (!decoded) return registry::DecodeFailure(std::string(au::ErrorCode(decoded.error)), std::string(au::ErrorMessage(decoded.error)));
        registry::Decoded result;
        result.report = {{"sample_rate", std::to_string(decoded.audio.sampleRate)}, {"channels", std::to_string(decoded.audio.channels)},
            {"bits_per_sample", std::to_string(decoded.audio.bitsPerSample)}, {"frames", std::to_string(decoded.audio.frames)},
            {"annotation_bytes_dropped", std::to_string(decoded.annotationBytes)}};
        if (decoded.trailingBytes) result.report.push_back({"trailing_bytes_dropped", std::to_string(decoded.trailingBytes)});
        if (decoded.unknownLength) result.report.push_back({"unknown_length_header", "true"});
        if (decoded.floatSource) {
            result.report.push_back({"source_encoding", decoded.encoding == 6 ? "float32" : "float64"});
            result.report.push_back({"float_source", "true"});
            result.report.push_back({"clipped_samples", std::to_string(decoded.clippedSamples)});
            result.report.push_back({"nan_samples", std::to_string(decoded.nanSamples)});
        } else {
            if (decoded.encoding == 1 || decoded.encoding == 27) {
                result.report.push_back({"source_encoding", decoded.encoding == 1 ? "mulaw" : "alaw"});
                result.report.push_back({"lossy_source", "true"});
            }
            if (options.has("float_bit_depth")) result.report.push_back({"float_bit_depth_unused", "true"});
        }
        result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "au"; encoder.model = std::string(registry::kind::audio);
    encoder.notes = "Linear PCM at the source bit depth (8/16/24/32). Channel masks are not carried.";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        const auto& audio = registry::ModelAs<arken::audio::v1::Audio>(model);
        auto encoded = au::Encode(audio, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(au::ErrorCode(encoded.error)), std::string(au::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        if (audio.channelMask) result.report.push_back({"channel_mask_dropped", "true"});
        return result;
    };
    target.addEncoder(std::move(encoder));

    // 16-bit mono, 8000 Hz, four frames.
    registry::Sample sample;
    sample.format = "au"; sample.name = "pcm16-mono";
    const unsigned char bytes[] = {'.','s','n','d', 0,0,0,24, 0,0,0,8, 0,0,0,3, 0,0,0x1f,0x40, 0,0,0,1,
        0x00,0x00, 0x7f,0xff, 0x80,0x00, 0xff,0xff};
    for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
