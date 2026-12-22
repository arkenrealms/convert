#include "arken_fmt_psd_v1/psd.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace psd = arken::fmt::psd;

registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::string alpha = "first";
    if (!options.choice("alpha", {"first", "transparency", "ignore"}, alpha))
        return registry::DecodeFailure("invalid_options", "Option 'alpha' must be first, transparency or ignore.");
    psd::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumPixels = limits.maximumModelBytes / 4;
    auto decoded = psd::Decode(source, alpha == "first" ? psd::AlphaPolicy::first
        : alpha == "transparency" ? psd::AlphaPolicy::transparency : psd::AlphaPolicy::ignore, bounded);
    if (!decoded)
        return registry::DecodeFailure(std::string(psd::ErrorCode(decoded.error)), std::string(psd::ErrorMessage(decoded.error)));
    const auto& info = decoded.info;
    registry::Decoded result;
    auto& report = result.report;
    const auto count = [&](const char* name, std::uint64_t value) { report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name) { report.push_back({name, "true"}); };
    count("width", decoded.image.width);
    count("height", decoded.image.height);
    report.push_back({"document", info.version == 2 ? "psb" : "psd"});
    report.push_back({"colour_mode", std::string(psd::ModeName(info.mode))});
    count("channels", info.channels);
    count("bits_per_channel", info.bitsPerChannel);
    report.push_back({"compression", info.compression ? "rle" : "raw"});
    report.push_back({"alpha", info.alpha == psd::AlphaSource::mergedTransparency ? "merged_transparency"
        : info.alpha == psd::AlphaSource::extraChannel ? "first_extra_channel"
        : info.alpha == psd::AlphaSource::paletteIndex ? "palette_index" : "none"});
    // The composite is read; the layers behind it are not carried.
    if (info.layerCountKnown) count("layers_not_carried", info.layers);
    else report.push_back({"layers_not_carried", "unknown"});
    count("channels_dropped", info.droppedChannels);
    if (info.spotChannels) count("spot_channels_dropped", info.spotChannels);
    if (info.transparentIndexIgnored) flag("transparency_index_ignored");
    if (info.metadataBlocks) count("metadata_blocks_dropped", info.metadataBlocks);
    if (info.paths) count("paths_dropped", info.paths);
    if (info.pixelAspectIgnored) flag("pixel_aspect_ratio_ignored");
    if (info.profile != psd::ProfileUse::absent)
        report.push_back({"icc_profile", info.profile == psd::ProfileUse::applied ? "applied"
            : info.profile == psd::ProfileUse::unusable ? "unusable" : "not_applicable"});
    if (info.mode == psd::Mode::cmyk && info.profile != psd::ProfileUse::applied) flag("cmyk_approximated");
    if (info.mode == psd::Mode::duotone) flag("duotone_read_as_gray");
    if (info.mode == psd::Mode::lab) flag("lab_converted_to_srgb");
    if (info.bitsPerChannel > 8) flag("bit_depth_reduced_to_8");
    if (info.clippedSamples) count("samples_clipped", info.clippedSamples);
    if (info.unmattedPixels) count("white_matte_removed_pixels", info.unmattedPixels);
    if (!info.compositeDeclared) report.push_back({"composite_declared", "false"});
    if (info.trailingBytes) count("trailing_bytes_ignored", info.trailingBytes);
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}

// Smallest useful documents, written out field by field.
class Writer {
public:
    std::vector<std::byte> bytes;
    Writer& be(std::uint64_t value, unsigned width) {
        while (width--) bytes.push_back(width < 8 ? std::byte((value >> (8 * width)) & 0xff) : std::byte{0});
        return *this;
    }
    Writer& list(std::initializer_list<unsigned> values) {
        for (const auto v : values) bytes.push_back(std::byte(v));
        return *this;
    }
};
Writer Header(unsigned version, unsigned channels, unsigned height, unsigned width, unsigned depth, unsigned mode) {
    Writer w;
    w.list({'8', 'B', 'P', 'S'}).be(version, 2).be(0, 6).be(channels, 2).be(height, 4).be(width, 4).be(depth, 2).be(mode, 2);
    return w;
}
void Add(registry::Registry& target, const char* format, const char* name, Writer w) {
    registry::Sample sample;
    sample.format = format;
    sample.name = name;
    sample.bytes = std::move(w.bytes);
    target.addSample(std::move(sample));
}
}

void arken_fmt_psd_register(registry::Registry& target) {
    for (const unsigned version : {1u, 2u}) {
        registry::FormatInfo info;
        info.id = version == 1 ? "psd" : "psb";
        info.name = version == 1 ? "Adobe Photoshop document" : "Adobe Photoshop large document";
        info.family = "image";
        info.extensions = {info.id};
        info.mediaType = "image/vnd.adobe.photoshop";
        info.sniff = [version](registry::Bytes b) {
            return b.size() >= 6 && b[0] == std::byte{'8'} && b[1] == std::byte{'B'} && b[2] == std::byte{'P'}
                && b[3] == std::byte{'S'} && b[4] == std::byte{0} && b[5] == std::byte(version);
        };
        registry::Decoder decoder;
        decoder.format = info.id;
        decoder.model = std::string(registry::kind::image);
        decoder.options = {{"alpha", "choice:first|transparency|ignore", "first",
            "Which stored channel becomes the alpha: the merged transparency or else the first extra channel, the merged transparency only, or none."}};
        decoder.notes = "Flattened composite only, never layers: bitmap, grayscale, indexed, RGB, CMYK, duotone (as gray) and Lab; "
            "1, 8, 16 and 32 bits reduced to 8; raw or RLE; ICC profiles applied. Multichannel documents, ZIP composites and "
            "documents saved without a composite are rejected.";
        decoder.run = Run;
        target.addFormat(std::move(info));
        target.addDecoder(std::move(decoder));
    }
    // 2x2 RGB, raw: red, green / blue, white.
    Add(target, "psd", "rgb8-raw", Header(1, 3, 2, 2, 8, 3).be(0, 12).be(0, 2)
        .list({255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255}));
    // 3x2 RGBA, PackBits, layer count -1: the fourth channel is the composite's transparency.
    Add(target, "psd", "rgba8-rle", Header(1, 4, 2, 3, 8, 3).be(0, 8).be(6, 4).be(2, 4).be(0xffff, 2).be(1, 2)
        .be(0x0002000200020002, 8).be(0x0002000200040002, 8)
        .list({254, 255, 254, 255, 254, 127, 254, 0, 254, 127, 254, 0, 2, 255, 128, 0, 254, 255}));
    // 2x1 CMYK, 16-bit: no ink, full cyan.
    Add(target, "psd", "cmyk16-raw", Header(1, 4, 1, 2, 16, 4).be(0, 12).be(0, 2)
        .be(0xffff0000, 4).be(0xffffffff, 4).be(0xffffffff, 4).be(0xffffffff, 4));
    // 9x2 one-bit PSB with four-byte row counts.
    Add(target, "psb", "bitmap-rle", Header(2, 1, 2, 9, 1, 0).be(0, 16).be(1, 2).be(3, 4).be(2, 4)
        .list({1, 0xaa, 0x80, 255, 0}));
}
