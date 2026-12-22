#include "arken_fmt_pnm_v1/pnm.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pnm = arken::fmt::pnm;
using pnm::Format;

pnm::Limits Bounded(const registry::Limits& limits) {
    pnm::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // RGBA8
    bounded.maximumFrames = std::min(bounded.maximumFrames, limits.maximumItems);
    return bounded;
}
bool ReadTransfer(const registry::Options& options, std::string& name, pnm::Transfer& out) {
    if (!options.choice("transfer", {"srgb", "linear"}, name)) return false;
    out = name == "linear" ? pnm::Transfer::linear : pnm::Transfer::srgb;
    return true;
}
constexpr std::string_view transferMessage = "transfer must be srgb or linear.";

registry::Decoded Read(Format format, registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::string transferName = "srgb";
    auto transfer = pnm::Transfer::srgb;
    if (format == Format::pfm && !ReadTransfer(options, transferName, transfer))
        return registry::DecodeFailure("invalid_options", std::string(transferMessage));
    auto decoded = pnm::Decode(source, format, transfer, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(pnm::ErrorCode(decoded.error)), std::string(pnm::ErrorMessage(decoded.error)));
    const auto& details = decoded.details;
    registry::Decoded result;
    auto& report = result.report;
    report = {{"netpbm_variant", details.magic}, {"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)}};
    if (format == Format::pfm) {
        char text[32];
        const auto end = arken::number_text::ToChars(text, text + sizeof text, details.scale, std::chars_format::general, 9).ptr;
        report.push_back({"pfm_scale", std::string(text, end)});
        if (details.scale != 1 && details.scale != -1) report.push_back({"pfm_scale_not_applied", "true"});
        report.push_back({"transfer", transferName});
        report.push_back({"clamped_samples", std::to_string(details.clampedSamples)});
        report.push_back({"not_a_number_samples", std::to_string(details.notANumberSamples)});
    } else {
        report.push_back({"maxval", std::to_string(details.maxval)});
    }
    if (!details.tupleType.empty()) report.push_back({"tuple_type", details.tupleType});
    if (details.tupleTypeAssumed) report.push_back({"tuple_type_assumed", "true"});
    report.push_back({"frames", std::to_string(details.frames)});
    if (details.frames > 1) report.push_back({"frames_dropped", std::to_string(details.frames - 1)});
    if (details.comments) report.push_back({"comments_dropped", std::to_string(details.comments)});
    if (details.trailingBytes) report.push_back({"trailing_bytes_ignored", std::to_string(details.trailingBytes)});
    if (details.delimiterInferred) report.push_back({"header_end_inferred", "true"});
    // Up to maxval 255 every source level keeps its own 8-bit level.
    if (format == Format::pfm || details.maxval > 255) report.push_back({"rounded_to_8_bits", "true"});
    if (format == Format::pfm || details.maxval > 255 || details.frames > 1) report.push_back({"lossy_output", "true"});
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
registry::Encoded Write(Format format, const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    pnm::EncodeOptions encode;
    std::string transferName = "srgb";
    if (format == Format::pfm) {
        if (!ReadTransfer(options, transferName, encode.transfer))
            return registry::EncodeFailure("invalid_options", std::string(transferMessage));
    } else if (format != Format::pam && !options.boolean("ascii", encode.ascii)) {
        return registry::EncodeFailure("invalid_options", "ascii must be true or false.");
    }
    auto encoded = pnm::Encode(registry::ModelAs<arken::image::v1::Image>(model), format, encode, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(pnm::ErrorCode(encoded.error)), std::string(pnm::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"written_variant", encoded.magic}};
    if (!encoded.tupleType.empty()) result.report.push_back({"written_tuple_type", encoded.tupleType});
    return result;
}

struct Entry {
    Format format;
    std::string_view id, name, mediaType, reads, writes;
};
constexpr std::string_view classicReads =
    "P1 to P6, plain and binary, comments, maxval 1 to 65535 rounded to 8 bits; the magic number decides, whichever of "
    "pbm, pgm, ppm and pnm is named. A binary file with several pictures yields the first and reports the count. "
    "Samples above maxval are rejected.";
constexpr Entry entries[] = {
    {Format::pbm, "pbm", "Netpbm bitmap (PBM)", "image/x-portable-bitmap", classicReads,
        "P4, or P1 with ascii. Only pure black and white opaque images; anything else is rejected."},
    {Format::pgm, "pgm", "Netpbm graymap (PGM)", "image/x-portable-graymap", classicReads,
        "P5, or P2 with ascii, maxval 255. Only opaque gray images; anything else is rejected."},
    {Format::ppm, "ppm", "Netpbm pixmap (PPM)", "image/x-portable-pixmap", classicReads,
        "P6, or P3 with ascii, maxval 255. Transparent images are rejected; pam holds them."},
    {Format::pnm, "pnm", "Netpbm anymap (PNM)", "image/x-portable-anymap", classicReads,
        "The smallest of PBM, PGM and PPM that holds the image exactly. Transparent images are rejected; pam holds them."},
    {Format::pam, "pam", "Netpbm arbitrary map (PAM)", "image/x-portable-arbitrarymap",
        "P7 with tuple type BLACKANDWHITE, GRAYSCALE or RGB, each with or without _ALPHA (assumed from DEPTH when absent), "
        "maxval 1 to 65535 rounded to 8 bits. Several pictures yield the first. Other tuple types are rejected.",
        "P7 with the smallest tuple type that holds the image exactly, alpha included; maxval 1 for black and white, otherwise 255."},
    {Format::pfm, "pfm", "Portable float map (PFM)", "image/x-portable-floatmap",
        "Pf and PF in either byte order. Values are clamped to 0..1 (counted) and rendered to 8-bit sRGB, which is lossy; "
        "the magnitude of the scale line is reported, not applied. PF4 and half-float PHM are rejected.",
        "Pf for gray and PF for colour, little-endian, scale -1.0. Transparent images are rejected; pam holds them."},
};
void AddSample(registry::Registry& target, std::string_view format, std::string name, std::string_view header,
               std::initializer_list<std::uint8_t> raster = {}) {
    registry::Sample sample;
    sample.format = std::string(format);
    sample.name = std::move(name);
    for (const char c : header) sample.bytes.push_back(static_cast<std::byte>(c));
    for (const auto b : raster) sample.bytes.push_back(std::byte{b});
    target.addSample(std::move(sample));
}
} // namespace

void arken_fmt_pnm_register(registry::Registry& target) {
    const registry::OptionSpec transferIn{"transfer", "choice:srgb|linear", "srgb",
        "How PFM values become 8-bit samples: srgb takes them as linear light and applies the sRGB curve; linear multiplies by 255."};
    const registry::OptionSpec transferOut{"transfer", "choice:srgb|linear", "srgb",
        "How 8-bit samples become PFM values: srgb undoes the sRGB curve, giving linear light; linear divides by 255."};
    const registry::OptionSpec ascii{"ascii", "boolean", "false", "Write the plain (ASCII) form instead of the binary one."};
    for (const auto& entry : entries) {
        const auto format = entry.format;
        registry::FormatInfo info;
        info.id = std::string(entry.id);
        info.name = std::string(entry.name);
        info.family = "image";
        info.extensions = {std::string(entry.id)};
        info.mediaType = std::string(entry.mediaType);
        // pnm has no signature of its own: content is reported as pbm, pgm or ppm.
        if (format != Format::pnm) info.sniff = [format](registry::Bytes bytes) { return pnm::Sniff(bytes, format); };
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = std::string(entry.id);
        decoder.model = std::string(registry::kind::image);
        if (format == Format::pfm) decoder.options = {transferIn};
        decoder.notes = std::string(entry.reads);
        decoder.run = [format](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
            return Read(format, source, options, limits);
        };
        target.addDecoder(std::move(decoder));

        registry::Encoder encoder;
        encoder.format = std::string(entry.id);
        encoder.model = std::string(registry::kind::image);
        if (format == Format::pfm) encoder.options = {transferOut};
        else if (format != Format::pam) encoder.options = {ascii};
        encoder.notes = std::string(entry.writes);
        encoder.run = [format](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
            return Write(format, model, options, limits);
        };
        target.addEncoder(std::move(encoder));
    }

    AddSample(target, "pbm", "binary-10x2", "P4\n# comment\n10 2\n", {0xa5, 0x40, 0x0f, 0x80});
    AddSample(target, "pbm", "plain-4x2", "P1\n4 2\n0101\n1 0 1 0\n");
    AddSample(target, "pgm", "binary-3x2", "P5\n3 2\n255\n", {0, 64, 128, 192, 254, 255});
    AddSample(target, "pgm", "plain-maxval15", "P2\n3 1\n15\n0 7 15\n");
    AddSample(target, "pgm", "binary-16bit", "P5 2 1 65535\n", {0x12, 0x34, 0xff, 0xff});
    AddSample(target, "ppm", "binary-2x1", "P6\n2 1\n255\n", {255, 0, 0, 10, 20, 30});
    AddSample(target, "ppm", "plain-2x1", "P3\n2 1 # comment\n255\n1 2 3\n250 251 252\n");
    AddSample(target, "ppm", "two-pictures", "P6\n1 1\n255\nabcP6\n1 1\n255\ndef");
    AddSample(target, "pnm", "gray", "P5\n2 1\n255\n", {17, 200});
    AddSample(target, "pnm", "bitmap", "P4\n8 1\n", {0x3c});
    AddSample(target, "pam", "rgb-alpha", "P7\nWIDTH 2\nHEIGHT 1\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",
        {255, 0, 0, 255, 1, 2, 3, 128});
    AddSample(target, "pam", "black-and-white", "P7\nWIDTH 3\nHEIGHT 1\nDEPTH 1\nMAXVAL 1\nTUPLTYPE BLACKANDWHITE\nENDHDR\n", {0, 1, 0});
    AddSample(target, "pam", "gray-alpha-16bit", "P7\n# comment\nWIDTH 1\nHEIGHT 1\nDEPTH 2\nMAXVAL 65535\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n",
        {0x80, 0x00, 0x40, 0x00});
    AddSample(target, "pfm", "gray-little-endian", "Pf\n2 1\n-1.0\n", {0, 0, 0x80, 0x3e, 0, 0, 0, 0x40}); // 0.25, 2.0
    AddSample(target, "pfm", "colour-big-endian", "PF\n1 2\n1.0\n",
        {0x3f, 0x80, 0, 0, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3e, 0x80, 0, 0, 0x3f, 0x80, 0, 0});
}
