#include "arken_fmt_amr_v1/amr.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace amr = arken::fmt::amr;
amr::Limits Bounded(const registry::Limits& limits) {
    amr::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumTotalSamples = limits.maximumModelBytes / 4; // canonical samples are int32
    bounded.maximumFrames = limits.maximumItems;
    return bounded;
}
bool StartsWith(registry::Bytes bytes, std::string_view text) {
    return bytes.size() >= text.size() && std::equal(text.begin(), text.end(), bytes.begin(),
        [](char a, std::byte b) { return std::byte(static_cast<unsigned char>(a)) == b; });
}
registry::Decoded Decode(amr::Band band, registry::Bytes source, const registry::Limits& limits) {
    // Real '.amr' files often hold wideband speech: the magic line decides, the report says so.
    auto decoded = amr::Decode(band, source, Bounded(limits));
    const bool other = decoded.error == amr::Error::wrong_band;
    if (other) {
        band = band == amr::Band::narrow ? amr::Band::wide : amr::Band::narrow;
        decoded = amr::Decode(band, source, Bounded(limits));
    }
    if (!decoded) return registry::DecodeFailure(std::string(amr::ErrorCode(decoded.error)), std::string(amr::ErrorMessage(decoded.error)));
    const auto& stats = decoded.stats;
    std::string modes;
    for (std::uint32_t mode = 0; mode < stats.speechFrames.size(); ++mode) {
        if (stats.speechFrames[mode] == 0) continue;
        if (!modes.empty()) modes += ", ";
        modes += std::string(amr::ModeName(band, mode)) + " kbps: " + std::to_string(stats.speechFrames[mode]);
    }
    registry::Decoded result;
    result.report = {{"codec", band == amr::Band::narrow ? "AMR-NB" : "AMR-WB"},
        {"sample_rate", std::to_string(decoded.audio.sampleRate)}, {"channels", "1"}, {"bits_per_sample", "16"},
        {"frames", std::to_string(decoded.audio.frames)}, {"speech_frames_by_mode", modes},
        {"comfort_noise_frames", std::to_string(stats.sidFrames)}, {"no_data_frames", std::to_string(stats.noDataFrames)}};
    if (other) result.report.push_back({"content_is_other_amr_codec", "true"});
    if (stats.lostFrames) result.report.push_back({"lost_frames_concealed", std::to_string(stats.lostFrames)});
    if (stats.badQualityFrames) result.report.push_back({"bad_quality_frames_concealed", std::to_string(stats.badQualityFrames)});
    if (stats.paddingBitsSet) result.report.push_back({"frame_headers_with_reserved_bits_ignored", std::to_string(stats.paddingBitsSet)});
    result.model = registry::MakeModel(registry::kind::audio, std::move(decoded.audio));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::string name(amr::ModeName(amr::Band::narrow, amr::defaultMode));
    if (!options.choice("mode", {"4.75", "5.15", "5.9", "6.7", "7.4", "7.95", "10.2", "12.2"}, name))
        return registry::EncodeFailure(std::string(amr::ErrorCode(amr::Error::invalid_mode)), std::string(amr::ErrorMessage(amr::Error::invalid_mode)));
    std::uint32_t mode = 0;
    while (amr::ModeName(amr::Band::narrow, mode) != name) ++mode; // name is one of the eight
    const auto& audio = registry::ModelAs<arken::audio::v1::Audio>(model);
    auto encoded = amr::EncodeNarrowband(audio, mode, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(amr::ErrorCode(encoded.error)), std::string(amr::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"mode_kbps", name}, {"speech_frames", std::to_string(encoded.frames)},
        {"silence_padding_samples", std::to_string(encoded.paddedSamples)}, {"codec_delay_samples", "40"}};
    if (audio.channelMask) result.report.push_back({"channel_mask_dropped", "true"});
    return result;
}
void AddSample(registry::Registry& target, const char* format, const char* name, std::string_view magic, std::span<const unsigned char> frames) {
    registry::Sample sample;
    sample.format = format;
    sample.name = name;
    for (const char c : magic) sample.bytes.push_back(static_cast<std::byte>(c));
    for (const auto b : frames) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
}

void arken_fmt_amr_register(registry::Registry& target) {
    registry::FormatInfo narrow;
    narrow.id = "amr"; narrow.name = "AMR narrowband speech"; narrow.family = "audio";
    narrow.extensions = {"amr"}; narrow.mediaType = "audio/amr";
    narrow.sniff = [](registry::Bytes bytes) { return StartsWith(bytes, "#!AMR\n") || StartsWith(bytes, "#!AMR_MC1.0\n"); };
    target.addFormat(std::move(narrow));
    registry::FormatInfo wide;
    wide.id = "awb"; wide.name = "AMR wideband speech"; wide.family = "audio";
    wide.extensions = {"awb"}; wide.mediaType = "audio/amr-wb";
    wide.sniff = [](registry::Bytes bytes) { return StartsWith(bytes, "#!AMR-WB\n") || StartsWith(bytes, "#!AMR-WB_MC1.0\n"); };
    target.addFormat(std::move(wide));

    for (const auto band : {amr::Band::narrow, amr::Band::wide}) {
        registry::Decoder decoder;
        decoder.format = band == amr::Band::narrow ? "amr" : "awb";
        decoder.model = std::string(registry::kind::audio);
        decoder.notes = std::string(band == amr::Band::narrow
            ? "RFC 4867 single-channel '#!AMR' files: all eight AMR-NB modes, comfort noise and NO_DATA, decoded to 8 kHz mono 16-bit PCM."
            : "RFC 4867 single-channel '#!AMR-WB' files: all nine AMR-WB modes, comfort noise, SPEECH_LOST and NO_DATA, decoded to 16 kHz mono 16-bit PCM.")
            + " Frames marked bad are concealed and counted. A file holding the other AMR codec is decoded and reported."
              " Multichannel (MC1.0) files, reserved frame types and headerless streams are rejected.";
        decoder.run = [band](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Decode(band, source, limits); };
        target.addDecoder(std::move(decoder));
    }

    registry::Encoder encoder;
    encoder.format = "amr"; encoder.model = std::string(registry::kind::audio); encoder.lossy = true;
    encoder.options = {{"mode", "choice:4.75|5.15|5.9|6.7|7.4|7.95|10.2|12.2", "12.2", "AMR-NB codec mode in kbps"}};
    encoder.notes = "AMR-NB at one fixed mode, discontinuous transmission off. Requires 8000 Hz mono 16-bit audio (options sample_rate, channels). The last 20 ms frame is completed with silence.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    // Four speech frames, then comfort noise and NO_DATA (discontinuous transmission).
    static constexpr unsigned char narrowFrames[] = {
        0x24, 0x9d, 0xa5, 0x61, 0x3a, 0xf0, 0xe6, 0x19, 0xbd, 0x6e, 0x84, 0x71, 0x7a, 0x4a, 0xc3, 0x36, 0x45, 0x9d, 0x09, 0x00,
        0x24, 0x21, 0xd3, 0x60, 0x1e, 0x05, 0x98, 0x65, 0x6e, 0xc6, 0x3a, 0xb3, 0x8b, 0xfe, 0x7d, 0xeb, 0x82, 0xcb, 0x13, 0x00,
        0x24, 0xc0, 0xd3, 0x60, 0x1b, 0xf2, 0x66, 0x6b, 0x65, 0x81, 0x59, 0x24, 0xe7, 0x00, 0xc0, 0x49, 0x68, 0x9b, 0x42, 0x50,
        0x24, 0x21, 0xb9, 0x9f, 0xfe, 0x65, 0x78, 0x64, 0x0e, 0xd3, 0x8e, 0x1b, 0x59, 0xbb, 0xa6, 0xe4, 0x94, 0x2b, 0xd2, 0x20,
        0x44, 0x23, 0x80, 0xc2, 0x92, 0x22, 0x7c, 0x7c, 0x44, 0x2d, 0xd0, 0x72, 0x92, 0x52};
    static constexpr unsigned char wideFrames[] = {
        0x14, 0x8f, 0xa5, 0x0b, 0xb2, 0x66, 0x92, 0xed, 0xbd, 0xa6, 0x0e, 0xf8, 0xe6, 0x93, 0xef, 0xf7, 0xc2, 0x52, 0xb2, 0xc3,
        0xfa, 0x83, 0xdb, 0x32, 0x13, 0x93, 0x2b, 0x0e, 0x77, 0xd9, 0x52, 0x7a, 0x80, 0x14, 0x9d, 0xa3, 0x1f, 0xf1, 0x45, 0x10,
        0xed, 0xbd, 0xa5, 0xde, 0x49, 0xfe, 0xbb, 0xd7, 0xb9, 0xe9, 0x57, 0x94, 0xd5, 0xbf, 0x1a, 0x5d, 0xc6, 0x50, 0xb4, 0x2f,
        0x84, 0x38, 0x34, 0x9d, 0x61, 0x88, 0x14, 0x9f, 0xa1, 0x0c, 0x29, 0xf8, 0x46, 0xbd, 0x3c, 0x21, 0x48, 0x40, 0xb6, 0xdb,
        0xef, 0x6b, 0x98, 0x23, 0xe6, 0x13, 0xa5, 0x2a, 0x24, 0xa2, 0x01, 0xd2, 0x4b, 0xa8, 0x6c, 0x3f, 0x87, 0xea, 0x10, 0x14,
        0x97, 0x9e, 0xf7, 0x75, 0x16, 0x62, 0x9d, 0xbc, 0x25, 0x19, 0xd0, 0xee, 0xa3, 0xdf, 0xd8, 0x35, 0x86, 0x0c, 0xa8, 0xcd,
        0xbc, 0x3d, 0x8d, 0x10, 0x8b, 0xd1, 0x9d, 0x68, 0x49, 0x79, 0x62, 0x68, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x7c, 0x7c,
        0x4c, 0xc3, 0x78, 0x39, 0xb2, 0x32};
    AddSample(target, "amr", "nb-7.4-dtx", "#!AMR\n", narrowFrames);
    AddSample(target, "awb", "wb-12.65-dtx", "#!AMR-WB\n", wideFrames);
}
