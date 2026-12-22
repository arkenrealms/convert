#include "arken_fmt_tar_v1/tar.hpp"
#include "arken_fmt_zstd_v1/zstd.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace zs = arken::fmt::zstd;
namespace tar = arken::fmt::tar;

zs::Limits Bounded(const registry::Limits& limits) {
    zs::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumWindowBytes = limits.maximumModelBytes;
    bounded.maximumFrames = limits.maximumItems;
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool expandTar = true;
    if (!options.boolean("expand_tar", expandTar)) return registry::DecodeFailure("invalid_options", "Option 'expand_tar' must be true or false.");
    auto stream = zs::Decompress(source, Bounded(limits));
    if (!stream) return registry::DecodeFailure(std::string(zs::ErrorCode(stream.error)), std::string(zs::ErrorMessage(stream.error)));
    auto expanded = tar::StreamToArchive(std::move(stream.bytes), {}, std::nullopt, expandTar, tar::LimitsFrom(limits));
    registry::Decoded result;
    if (!expanded) { result.failure = tar::MakeFailure(expanded.error, expanded.entry); return result; }
    auto& report = result.report;
    report.push_back({"payload", expanded.tarPayload ? "tar" : "file"});
    report.push_back({"frames", std::to_string(stream.frames)});
    if (expanded.tarPayload) tar::AppendReport(report, expanded.statistics);
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    add("frames_without_checksum", stream.framesWithoutChecksum);
    add("skippable_frames_dropped", stream.skippableFrames);
    add("skippable_bytes_dropped", stream.skippableBytes);
    result.model = registry::MakeModel(registry::kind::archive, std::move(expanded.archive));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t level = 3;
    std::string container = "auto";
    if (!options.integer("level", 1, 19, level)) return registry::EncodeFailure("invalid_options", "Option 'level' must be an integer from 1 to 19.");
    if (!options.choice("container", {"auto", "tar"}, container)) return registry::EncodeFailure("invalid_options", "Option 'container' must be auto or tar.");
    auto inner = tar::LimitsFrom(limits);
    inner.maximumOutputBytes = limits.maximumModelBytes; // the uncompressed tar is intermediate data
    const auto& archive = registry::ModelAs<models::Archive>(model);
    const auto stream = tar::ArchiveToStream(archive, container == "tar", inner);
    registry::Encoded result;
    if (!stream) { result.failure = tar::MakeFailure(stream.error, stream.entry); return result; }
    zs::CompressOptions compress;
    compress.level = static_cast<int>(level);
    auto encoded = zs::Compress(stream.payload, compress, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(zs::ErrorCode(encoded.error)), std::string(zs::ErrorMessage(encoded.error)));
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"payload_written", stream.tarPayload ? "tar" : "file"});
    if (stream.metadataDropped) result.report.push_back({"entry_metadata_dropped", "true"});
    // A Zstandard frame has no name field; "data" is what a reader calls the file anyway.
    if (!stream.tarPayload && stream.fileName != "data") result.report.push_back({"file_name_dropped", "true"});
    return result;
}
std::vector<std::byte> ToBytes(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
}

void arken_fmt_zstd_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "zstd"; info.name = "Zstandard"; info.family = "archive";
    info.extensions = {"zst", "tzst", "tar.zst"}; info.mediaType = "application/zstd";
    info.sniff = zs::LooksLikeZstd;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "zstd"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"expand_tar", "boolean", "true", "Expand a tar payload into its entries; false keeps the tar as one file."}};
    decoder.notes = "RFC 8878 streams with any number of frames; content checksums verified, skippable frames dropped and counted. A tar payload "
        "is expanded under the tar format's rules, anything else becomes one file named 'data'. Dictionaries, formats older than 0.8, frames "
        "needing a window above the memory budget and data after the last frame are rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "zstd"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:1..19", "3", "Compression level: 1 is fastest, 19 is smallest."},
        {"container", "choice:auto|tar", "auto", "auto compresses a one-file archive directly and anything else as tar; tar always writes a .tar.zst."}};
    encoder.notes = "Deterministic single frame with content size and checksum. A one-file archive is written as the bare compressed file (its "
        "name, mode, time and directory are not carried unless container=tar); everything else as a compressed tar.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    target.addSample({"zstd", "single-file", zs::Compress(ToBytes("Hello, Zstandard.\n")).bytes});
    models::Archive archive;
    for (const char* path : {"a.txt", "b.txt"}) {
        models::ArchiveEntry entry;
        entry.path = path; entry.mode = 0644; entry.hasModified = true; entry.data = ToBytes(path);
        archive.entries.push_back(std::move(entry));
    }
    target.addSample({"zstd", "tar-payload", zs::Compress(tar::TarWrite(archive).bytes).bytes});
}
