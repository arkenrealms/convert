#include "arken_fmt_icns_v1/icns.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace icns = arken::fmt::icns;
icns::Limits Bounded(const registry::Limits& limits) {
    icns::Limits bounded;
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumOutputBytes = std::min(bounded.maximumOutputBytes, limits.maximumOutputBytes);
    bounded.maximumModelBytes = std::min(bounded.maximumModelBytes, limits.maximumModelBytes);
    bounded.maximumElements = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumElements, limits.maximumItems));
    return bounded;
}
std::string Message(icns::Error error, std::string_view detail) {
    std::string text(icns::ErrorMessage(error));
    if (!detail.empty()) { text += ' '; text += detail; }
    return text;
}
std::string Describe(const icns::Element& element) {
    std::string text = icns::TypeName(element.type);
    text += ' '; text += icns::CodingName(element);
    if (element.width) text += ' ' + std::to_string(element.width) + 'x' + std::to_string(element.height);
    return text;
}
registry::Report MakeReport(const icns::DecodeResult& decoded) {
    const auto& directory = decoded.directory;
    const auto& chosen = directory.elements[directory.renditions[decoded.selected]];
    std::uint64_t jpeg2000 = 0, metadata = 0, nested = 0, unknown = 0, mismatched = 0;
    for (const auto& element : directory.elements) {
        jpeg2000 += element.coding == icns::Coding::jpeg2000;
        metadata += element.role == icns::Role::metadata;
        nested += element.role == icns::Role::nestedFamily;
        unknown += element.role == icns::Role::unknown;
        mismatched += element.sizeMismatch;
    }
    registry::Report report = {{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"renditions", std::to_string(directory.renditions.size())}, {"selected_rendition", std::to_string(decoded.selected)},
        {"selected_type", icns::TypeName(chosen.type)}, {"selected_coding", std::string(icns::CodingName(chosen))},
        {"mask_type", decoded.maskType ? icns::TypeName(decoded.maskType) : "none"},
        {"source_bits_per_channel", std::to_string(decoded.image.sourceBitsPerChannel)},
        {"png_cicp_applied", decoded.cicpApplied ? "true" : "false"},
        {"other_renditions_dropped", std::to_string(directory.renditions.size() - 1)},
        {"jpeg2000_renditions", std::to_string(jpeg2000)}, {"jpeg2000_skipped_before_selected", std::to_string(decoded.jpeg2000Skipped)},
        {"metadata_elements_skipped", std::to_string(metadata)}, {"nested_families_skipped", std::to_string(nested)},
        {"unknown_elements_skipped", std::to_string(unknown)}, {"png_size_mismatches", std::to_string(mismatched)},
        {"ignored_payload_bytes", std::to_string(decoded.ignoredPayloadBytes)}, {"trailing_bytes_ignored", std::to_string(directory.trailingBytes)}};
    for (const auto& element : directory.elements) report.push_back({"element", Describe(element)});
    return report;
}
void Put(std::vector<std::byte>& out, std::string_view type, const std::vector<unsigned char>& payload) {
    for (const char c : type) out.push_back(static_cast<std::byte>(c));
    const auto length = static_cast<std::uint32_t>(payload.size() + 8);
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(std::byte((length >> shift) & 0xff));
    for (const auto b : payload) out.push_back(std::byte{b});
}
std::vector<std::byte> Family(const std::vector<std::byte>& elements) {
    std::vector<std::byte> bytes;
    Put(bytes, "icns", {});
    const auto length = static_cast<std::uint32_t>(elements.size() + 8);
    for (int i = 0; i < 4; ++i) bytes[4 + static_cast<std::size_t>(i)] = std::byte((length >> (24 - 8 * i)) & 0xff);
    bytes.insert(bytes.end(), elements.begin(), elements.end());
    return bytes;
}
}

void arken_fmt_icns_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "icns"; info.name = "Apple icon image"; info.family = "image";
    info.extensions = {"icns"}; info.mediaType = "image/icns";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 8 && bytes[0] == std::byte{'i'} && bytes[1] == std::byte{'c'}
            && bytes[2] == std::byte{'n'} && bytes[3] == std::byte{'s'};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "icns"; decoder.model = std::string(registry::kind::image);
    decoder.options = {{"rendition", "integer:0..1023", "",
        "Zero-based rendition, largest first; the largest one that is not JPEG 2000 when absent."}};
    decoder.notes = "One rendition: PNG, ARGB and 24-bit run-length, 8/4-bit indexed and 1-bit elements with their masks. "
                    "JPEG 2000 renditions are skipped and reported, or rejected when nothing else is present.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        std::optional<std::uint32_t> rendition;
        if (options.has("rendition")) {
            std::int64_t index = 0;
            if (!options.integer("rendition", 0, 1023, index))
                return registry::DecodeFailure("invalid_options", "rendition must be a whole number from 0 to 1023.");
            rendition = static_cast<std::uint32_t>(index);
        }
        auto decoded = icns::Decode(source, rendition, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(icns::ErrorCode(decoded.error)), Message(decoded.error, decoded.detail));
        registry::Decoded result;
        result.report = MakeReport(decoded);
        result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "icns"; encoder.model = std::string(registry::kind::image);
    encoder.notes = "One PNG element, exact RGBA. The image must be 16, 32, 64, 128, 256, 512 or 1024 pixels square; it is never resized.";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        auto encoded = icns::Encode(registry::ModelAs<arken::image::v1::Image>(model), Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(icns::ErrorCode(encoded.error)), Message(encoded.error, encoded.detail));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = {{"element_type", icns::TypeName(encoded.type)}};
        return result;
    };
    target.addEncoder(std::move(encoder));

    // 16 x 16 run-length colour (red, then green, then blue planes) with a ramp as its mask.
    // 0xff repeats its byte 130 times and 0xfb 126 times: one plane of 256.
    const std::vector<unsigned char> colour = {0xff, 0xc0, 0xfb, 0x60, 0xff, 0x40, 0xfb, 0x20, 0xff, 0x10, 0xfb, 0x08};
    std::vector<unsigned char> mask;
    for (unsigned i = 0; i < 256; ++i) mask.push_back(static_cast<unsigned char>(i));
    std::vector<std::byte> elements;
    Put(elements, "is32", colour); Put(elements, "s8mk", mask);
    target.addSample({"icns", "rgb24-mask8", Family(elements)});

    // 16 x 16 indexed colour with the 1-bit bitmap and mask it was drawn for.
    std::vector<unsigned char> indexed, bitmap(64, 0xf0);
    for (unsigned i = 0; i < 256; ++i) indexed.push_back(static_cast<unsigned char>(i));
    elements.clear();
    Put(elements, "ics#", bitmap); Put(elements, "ics8", indexed);
    target.addSample({"icns", "indexed8-mask1", Family(elements)});

    // PNG element written by this capsule.
    arken::image::v1::Image image;
    image.width = image.height = 16;
    for (unsigned i = 0; i < 256; ++i)
        for (const unsigned value : {i, 255 - i, i % 16 * 17, i < 128 ? 255u : i}) image.rgba8.push_back(static_cast<std::uint8_t>(value));
    auto encoded = icns::Encode(image);
    if (encoded) target.addSample({"icns", "png", std::move(encoded.bytes)});
}
