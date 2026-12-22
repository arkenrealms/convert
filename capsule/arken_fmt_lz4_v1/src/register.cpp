#include "arken_fmt_lz4_v1/lz4.hpp"
#include "arken_fmt_tar_v1/tar.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace lz = arken::fmt::lz4;
namespace tar = arken::fmt::tar;

lz::Limits Bounded(const registry::Limits& limits) {
    lz::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumFrames = limits.maximumItems;
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool expandTar = true;
    if (!options.boolean("expand_tar", expandTar)) return registry::DecodeFailure("invalid_options", "Option 'expand_tar' must be true or false.");
    auto stream = lz::Decompress(source, Bounded(limits));
    if (!stream) return registry::DecodeFailure(std::string(lz::ErrorCode(stream.error)), std::string(lz::ErrorMessage(stream.error)));
    auto expanded = tar::StreamToArchive(std::move(stream.bytes), {}, std::nullopt, expandTar, tar::LimitsFrom(limits));
    registry::Decoded result;
    if (!expanded) {
        result.failure = tar::MakeFailure(expanded.error, expanded.entry);
        return result;
    }
    auto& report = result.report;
    report.push_back({"payload", expanded.tarPayload ? "tar" : "file"});
    report.push_back({"frames", std::to_string(stream.frames)});
    if (expanded.tarPayload) tar::AppendReport(report, expanded.statistics);
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    add("legacy_frames", stream.legacyFrames);
    add("frames_without_checksum", stream.uncheckedFrames);
    add("skippable_frames_dropped", stream.skippableFrames);
    add("skippable_bytes_dropped", stream.skippableBytes);
    add("zero_padding_bytes", stream.zeroPaddingBytes);
    add("legacy_size_trailers", stream.legacySizeTrailers);
    add("trailing_bytes_ignored", stream.trailingBytesIgnored);
    result.model = registry::MakeModel(registry::kind::archive, std::move(expanded.archive));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t level = 1;
    std::string container = "auto", blockSize = "4096", blockMode = "independent";
    lz::CompressOptions compress;
    if (!options.integer("level", 1, 12, level)) return registry::EncodeFailure("invalid_options", "Option 'level' must be an integer from 1 to 12.");
    if (!options.choice("container", {"auto", "tar"}, container)) return registry::EncodeFailure("invalid_options", "Option 'container' must be auto or tar.");
    if (!options.choice("block_size_kib", {"64", "256", "1024", "4096"}, blockSize))
        return registry::EncodeFailure("invalid_options", "Option 'block_size_kib' must be 64, 256, 1024 or 4096.");
    if (!options.choice("block_mode", {"independent", "linked"}, blockMode))
        return registry::EncodeFailure("invalid_options", "Option 'block_mode' must be independent or linked.");
    if (!options.boolean("block_checksum", compress.blockChecksums))
        return registry::EncodeFailure("invalid_options", "Option 'block_checksum' must be true or false.");
    compress.level = static_cast<int>(level);
    compress.blockKiB = blockSize == "64" ? 64u : blockSize == "256" ? 256u : blockSize == "1024" ? 1024u : 4096u;
    compress.linkedBlocks = blockMode == "linked";
    auto inner = tar::LimitsFrom(limits);
    inner.maximumOutputBytes = limits.maximumModelBytes; // the uncompressed tar is intermediate data
    const auto stream = tar::ArchiveToStream(registry::ModelAs<models::Archive>(model), container == "tar", inner);
    registry::Encoded result;
    if (!stream) {
        result.failure = tar::MakeFailure(stream.error, stream.entry);
        return result;
    }
    auto encoded = lz::Compress(stream.payload, compress, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(lz::ErrorCode(encoded.error)), std::string(lz::ErrorMessage(encoded.error)));
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"payload_written", stream.tarPayload ? "tar" : "file"});
    if (!stream.tarPayload && stream.fileName != "data") result.report.push_back({"entry_name_dropped", "true"}); // frames store no name
    if (stream.metadataDropped) result.report.push_back({"entry_metadata_dropped", "true"});
    return result;
}
std::vector<std::byte> ToBytes(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
}

void arken_fmt_lz4_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "lz4"; info.name = "LZ4 frame"; info.family = "archive";
    info.extensions = {"lz4", "tar.lz4"}; info.mediaType = "application/x-lz4";
    info.sniff = [](registry::Bytes bytes) { return lz::LooksLikeLz4(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "lz4"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"expand_tar", "boolean", "true", "Expand a tar payload into its entries; false keeps the tar as one file."}};
    decoder.notes = "LZ4 frame format 1.x (linked and independent blocks, concatenated frames) and legacy frames; header, block and content "
        "checksums and the declared size verified. A tar payload is expanded under the tar format's rules, anything else becomes one file "
        "named 'data'. Skippable frames are dropped and counted. Dictionaries, raw blocks and data after the last frame are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "lz4"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:1..12", "1", "Compression level: 1 is fastest, 12 is smallest."},
        {"block_size_kib", "choice:64|256|1024|4096", "4096", "Maximum block size; smaller blocks need less memory to read."},
        {"block_mode", "choice:independent|linked", "independent", "linked lets blocks refer to earlier ones, which compresses small blocks better."},
        {"block_checksum", "boolean", "false", "Add a checksum to every block besides the content checksum."},
        {"container", "choice:auto|tar", "auto", "auto compresses a one-file archive directly and anything else as tar; tar always writes a .tar.lz4."}};
    encoder.notes = "Deterministic single frame with content size and content checksum. A one-file archive is written as the bare compressed "
        "file (its name, mode and time are not carried unless container=tar); everything else as a compressed tar.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    target.addSample({"lz4", "single-file", lz::Compress(ToBytes("Hello, lz4. Hello, lz4. Hello, lz4.\n")).bytes});
    models::Archive archive;
    for (const char* path : {"a.txt", "b.txt"}) {
        models::ArchiveEntry entry;
        entry.path = path; entry.mode = 0644; entry.data = ToBytes(path);
        archive.entries.push_back(std::move(entry));
    }
    target.addSample({"lz4", "tar-payload", lz::Compress(tar::TarWrite(archive).bytes).bytes});
    // `lz4 -l`: a legacy frame holding one literal-only block.
    target.addSample({"lz4", "legacy", ToBytes(std::string_view("\x02\x21\x4c\x18\x08\0\0\0\x70legacy\n", 16))});
}
