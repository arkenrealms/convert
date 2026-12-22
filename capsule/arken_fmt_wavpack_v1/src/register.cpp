#include "arken_fmt_wavpack_v1/wavpack.hpp"
#include "samples.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace wavpack = arken::fmt::wavpack;
wavpack::Limits Bounded(const registry::Limits& limits) {
    wavpack::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    return bounded;
}
std::string Flag(bool value) { return value ? "true" : "false"; }
bool Is(registry::Bytes bytes, std::string_view text) {
    if (bytes.size() < text.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (bytes[i] != std::byte(static_cast<unsigned char>(text[i]))) return false;
    return true;
}
void AddSample(registry::Registry& target, std::string name, std::span<const std::uint8_t> bytes) {
    registry::Sample sample;
    sample.format = "wavpack"; sample.name = std::move(name);
    for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
}

void arken_fmt_wavpack_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "wavpack"; info.name = "WavPack audio"; info.family = "audio";
    info.extensions = {"wv"}; info.mediaType = "audio/x-wavpack";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 32 && Is(bytes, "wvpk") && bytes[9] == std::byte{4};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "wavpack"; decoder.model = std::string(registry::kind::audio);
    decoder.notes = "WavPack 4 and 5: lossless integer PCM up to 32-bit and 32 channels, and hybrid lossy files (lossy_source). "
        "Block checksums, audio CRCs and a stored MD5 are verified. APEv2 and ID3 tags and stored WAV headers are skipped and counted. "
        "Floating-point, DSD, correction (.wvc) and pre-4.0 files are rejected; a hybrid file is read without its correction file.";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto decoded = wavpack::Decode(source, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(wavpack::ErrorCode(decoded.error)), std::string(wavpack::ErrorMessage(decoded.error)));
        const auto& r = decoded.report;
        registry::Decoded result;
        result.report = {{"sample_rate", std::to_string(decoded.audio.sampleRate)}, {"channels", std::to_string(decoded.audio.channels)},
            {"bits_per_sample", std::to_string(decoded.audio.bitsPerSample)}, {"frames", std::to_string(decoded.audio.frames)},
            {"lossy_source", Flag(r.lossy)},
            {"md5", r.md5 == wavpack::Md5::verified ? "verified" : r.md5 == wavpack::Md5::not_comparable ? "not_comparable" : "absent"},
            {"tags_skipped", std::to_string(r.id3v1Tags + r.id3v2Tags + r.apeTags)}, {"tag_bytes_dropped", std::to_string(r.tagBytes)},
            {"wrapper_bytes_dropped", std::to_string(r.wrapperBytes)},
            {"channel_identities_dropped", std::to_string(r.channelIdentities)},
            {"unknown_metadata_dropped", std::to_string(r.unknownMetadata)},
            {"trailing_bytes_ignored", std::to_string(r.trailingBytes)}, {"length_undeclared", Flag(r.unknownLength)}};
        result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "wavpack"; encoder.model = std::string(registry::kind::audio);
    encoder.notes = "Lossless WavPack 5 at the source bit depth (4-32) and channel mask, default compression mode, MD5 stored, no tags. "
        "Audio without samples is rejected: the format cannot store it.";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        auto encoded = wavpack::Encode(registry::ModelAs<arken::audio::v1::Audio>(model), Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(wavpack::ErrorCode(encoded.error)), std::string(wavpack::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        if (encoded.channelMaskDropped) result.report.push_back({"channel_mask_dropped", "true"});
        return result;
    };
    target.addEncoder(std::move(encoder));

    AddSample(target, "lossless-pcm16-stereo", wavpack::detail::kLosslessStereo);
    AddSample(target, "hybrid-lossy-pcm16-mono", wavpack::detail::kHybridMono);
}
