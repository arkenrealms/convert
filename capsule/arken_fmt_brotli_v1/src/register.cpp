#include "arken_fmt_brotli_v1/brotli.hpp"
#include "arken_format_contract_v1/models/archive.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace brotli = arken::fmt::brotli;

registry::Decoded Fail(brotli::Error error) {
    return registry::DecodeFailure(std::string(brotli::ErrorCode(error)), std::string(brotli::ErrorMessage(error)));
}
registry::Encoded EncodeFail(brotli::Error error) {
    return registry::EncodeFailure(std::string(brotli::ErrorCode(error)), std::string(brotli::ErrorMessage(error)));
}

registry::Decoded DecodeArchive(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool concatenated = false;
    if (!options.boolean("concatenated", concatenated))
        return registry::DecodeFailure("invalid_options", "Option 'concatenated' must be true or false.");
    if (limits.maximumItems == 0)
        return registry::DecodeFailure("item_limit", "This conversion admits no archive entries.");
    brotli::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumModelBytes;
    // Every RFC 7932 window (16 MiB at most) is admitted: small streams routinely declare it.
    bounded.maximumWindowBytes = std::max<std::uint64_t>(limits.maximumModelBytes, 16ull * 1024 * 1024);
    bounded.maximumStreams = limits.maximumItems;
    auto decoded = brotli::Decode(source, concatenated, bounded);
    if (!decoded) return Fail(decoded.error);
    registry::Decoded result;
    result.report = {{"compressed_bytes", std::to_string(source.size())},
        {"expanded_bytes", std::to_string(decoded.bytes.size())}, {"window_bits", std::to_string(decoded.windowBits)},
        {"large_window", decoded.largeWindow ? "true" : "false"}, {"streams", std::to_string(decoded.streams)},
        {"metadata_blocks_dropped", std::to_string(decoded.metadataBlocks)},
        {"metadata_bytes_dropped", std::to_string(decoded.metadataBytes)}};
    models::ArchiveEntry entry;
    entry.path = "data";
    entry.data = std::move(decoded.bytes);
    models::Archive archive;
    archive.entries.push_back(std::move(entry));
    result.model = registry::MakeModel(registry::kind::archive, std::move(archive));
    return result;
}

registry::Encoded EncodeArchive(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t quality = 9;
    if (!options.integer("quality", 0, 11, quality)) return EncodeFail(brotli::Error::invalid_quality);
    const auto& archive = registry::ModelAs<models::Archive>(model);
    if (archive.entries.size() != 1)
        return registry::EncodeFailure("single_file_required",
            "A Brotli stream holds exactly one file; this archive has " + std::to_string(archive.entries.size()) + " entries.");
    const auto& entry = archive.entries.front();
    if (entry.kind != models::ArchiveEntryKind::file)
        return registry::EncodeFailure("single_file_required",
            "A Brotli stream holds exactly one file; this archive's only entry is a directory or a symbolic link.");
    brotli::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    auto encoded = brotli::Encode(entry.data, static_cast<int>(quality), bounded);
    if (!encoded) return EncodeFail(encoded.error);
    registry::Encoded result;
    result.report = {{"quality", std::to_string(quality)}, {"window_bits", "22"}};
    if (entry.path != "data") result.report.push_back({"entry_name_dropped", "true"});
    if (entry.mode) result.report.push_back({"entry_mode_dropped", "true"});
    if (entry.hasModified) result.report.push_back({"entry_modified_dropped", "true"});
    result.bytes = std::move(encoded.bytes);
    return result;
}

void AddSample(registry::Registry& target, std::string name, std::initializer_list<unsigned> bytes) {
    registry::Sample sample;
    sample.format = "brotli";
    sample.name = std::move(name);
    for (const auto b : bytes) sample.bytes.push_back(std::byte(b));
    target.addSample(std::move(sample));
}
}

void arken_fmt_brotli_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "brotli"; info.name = "Brotli compressed stream"; info.family = "archive";
    info.extensions = {"br"}; info.mediaType = "application/brotli";
    // No sniff: a Brotli stream has no magic number, and most short byte strings look plausible.
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "brotli"; decoder.model = std::string(registry::kind::archive);
    decoder.notes = "RFC 7932 streams of every window size, and large-window streams (up to 2^30) within the memory limit, as one "
        "file entry named 'data'. Metadata blocks are skipped and counted. A tar payload is not expanded. The format "
        "carries no checksum. Trailing data, shared-dictionary (dcb) and framed files are rejected.";
    decoder.options = {{"concatenated", "boolean", "false", "Read several Brotli streams stored back to back as one file."}};
    decoder.run = DecodeArchive;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "brotli"; encoder.model = std::string(registry::kind::archive);
    encoder.notes = "One RFC 7932 stream with a 2^22 window from an archive that holds exactly one file. The entry name, mode and "
        "time are not carried. Qualities 10 and 11 are much slower.";
    encoder.options = {{"quality", "integer:0..11", "9", "Compression effort: 0 is fastest, 11 is smallest."}};
    encoder.run = EncodeArchive;
    target.addEncoder(std::move(encoder));

    // "Hello, Brotli! " eight times, written by the brotli 1.1.0 command-line tool at quality 11.
    AddSample(target, "text-quality11", {0x1b, 0x77, 0x00, 0xf8, 0x9d, 0xc9, 0xe3, 0xde, 0x3b, 0x8d, 0x9a, 0xda, 0xa9, 0xa8, 0xd9, 0xde,
        0x90, 0xd2, 0x16, 0x88, 0x50, 0x95, 0xc9, 0x65, 0x08, 0x0b, 0x5d, 0x24, 0x18, 0x02, 0x34, 0x86,
        0x72, 0x3b});
    // An empty file, window 2^16.
    AddSample(target, "empty", {0x06});
    // "Large window Brotli stream\n" in a large-window (2^26) stream.
    AddSample(target, "large-window", {0x11, 0x1a, 0x34, 0x00, 0x02, 0x4c, 0x61, 0x72, 0x67, 0x65, 0x20, 0x77, 0x69, 0x6e, 0x64, 0x6f,
        0x77, 0x20, 0x42, 0x72, 0x6f, 0x74, 0x6c, 0x69, 0x20, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x0a,
        0x03});
    // Window 2^16, a three-byte metadata block (skipped), then an uncompressed "data".
    AddSample(target, "metadata", {0x2c, 0x01, 0x61, 0x62, 0x63, 0x18, 0x00, 0x08, 0x64, 0x61, 0x74, 0x61, 0x03});
}
