#include "arken_fmt_ora_v1/ora.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace ora = arken::fmt::ora;
struct SampleText {
    std::string_view format, name, hex;
};
// Written by tests/make_samples.py (Python zipfile and Pillow).
constexpr SampleText samples[] = {
#include "samples.inc"
};
ora::Limits Bounded(const registry::Limits& limits) {
    ora::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumPixels = std::min<std::uint64_t>(bounded.maximumPixels, limits.maximumModelBytes / 4);
    // A 16-bit PNG of the largest admitted image, with room for metadata.
    bounded.maximumMemberBytes = std::min<std::uint64_t>(bounded.maximumMemberBytes, bounded.maximumPixels * 9 + 16ull * 1024 * 1024);
    bounded.maximumCompositedPixels = std::min<std::uint64_t>(bounded.maximumCompositedPixels, bounded.maximumPixels * 128);
    bounded.maximumLayers = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumLayers, limits.maximumItems));
    return bounded;
}
std::string Flag(bool value) { return value ? "true" : "false"; }
void Add(registry::Registry& target, std::string id, std::string name, std::string mediaType, bool (*sniff)(registry::Bytes) noexcept,
         ora::DecodeResult (*decode)(registry::Bytes, const ora::Limits&) noexcept, std::string notes) {
    registry::FormatInfo info;
    info.id = id;
    info.name = std::move(name);
    info.family = "image";
    info.extensions = {id};
    info.mediaType = std::move(mediaType);
    info.sniff = sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    const bool krita = id == "kra";
    decoder.format = std::move(id);
    decoder.model = std::string(registry::kind::image);
    decoder.notes = std::move(notes);
    decoder.run = [decode, krita](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto decoded = decode(source, Bounded(limits));
        registry::Decoded result;
        if (!decoded) {
            result.failure = std::move(decoded.failure);
            return result;
        }
        const auto number = [](std::uint64_t value) { return std::to_string(value); };
        result.report = {{"width", number(decoded.image.width)}, {"height", number(decoded.image.height)},
            {"canvas_width", number(decoded.canvasWidth)}, {"canvas_height", number(decoded.canvasHeight)},
            {"image_source", decoded.source == ora::Source::layers ? "layers" : "mergedimage.png"},
            {"layers_flattened", number(decoded.layers)}, {"layer_groups_flattened", number(decoded.groups)},
            {"hidden_layers_or_groups", number(decoded.hidden)},
            {"source_bits_per_channel", number(decoded.image.sourceBitsPerChannel)},
            {"package_members", number(decoded.members)}, {"package_members_read", number(decoded.membersRead)}};
        if (decoded.mergedImageMismatch) result.report.push_back({"merged_image_differs_from_canvas", "true"});
        if (decoded.grayProfileApplied) result.report.push_back({"gray_profile_applied", "true"});
        if (krita) {
            result.report.push_back({"animated_layers", number(decoded.animatedLayers)});
            result.report.push_back({"legacy_mimetype", Flag(decoded.legacyMimetype)});
        } else result.report.push_back({"extension_elements_ignored", number(decoded.extensionElements)});
        result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
        return result;
    };
    target.addDecoder(std::move(decoder));
}
}

void arken_fmt_ora_register(registry::Registry& target) {
    Add(target, "ora", "OpenRaster", "image/openraster", ora::SniffOra, ora::DecodeOra,
        "The flattened image (mergedimage.png); layers are not carried. A file without one, or with one that is not the size of the canvas, "
        "is composited from its PNG layers with offsets, opacity, visibility and groups; any blending mode but svg:src-over is then rejected. "
        "Encrypted and ZIP64 packages are rejected.");
    Add(target, "kra", "Krita", "application/x-krita", ora::SniffKra, ora::DecodeKra,
        "The flattened image that Krita stores (mergedimage.png, 8-bit rendering of the current frame); layers are not carried. "
        "Files saved without it are rejected, as are encrypted and ZIP64 packages.");
    for (const auto& source : samples) {
        registry::Sample sample;
        sample.format = source.format;
        sample.name = source.name;
        const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        for (std::size_t i = 0; i + 1 < source.hex.size(); i += 2)
            sample.bytes.push_back(static_cast<std::byte>(digit(source.hex[i]) * 16 + digit(source.hex[i + 1])));
        target.addSample(std::move(sample));
    }
}
