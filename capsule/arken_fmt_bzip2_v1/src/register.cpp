#include "arken_fmt_bzip2_v1/bzip2.hpp"
#include "arken_fmt_tar_v1/tar.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace bz = arken::fmt::bzip2;
namespace tar = arken::fmt::tar;

bz::Limits Bounded(const registry::Limits& limits) {
    bz::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumStreams = limits.maximumItems;
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool expandTar = true;
    bz::DecompressOptions decompress;
    if (!options.boolean("expand_tar", expandTar)) return registry::DecodeFailure("invalid_options", "Option 'expand_tar' must be true or false.");
    if (!options.boolean("ignore_trailing_data", decompress.ignoreTrailingData))
        return registry::DecodeFailure("invalid_options", "Option 'ignore_trailing_data' must be true or false.");
    auto stream = bz::Decompress(source, decompress, Bounded(limits));
    if (!stream) return registry::DecodeFailure(std::string(bz::ErrorCode(stream.error)), std::string(bz::ErrorMessage(stream.error)));
    auto expanded = tar::StreamToArchive(std::move(stream.bytes), {}, std::nullopt, expandTar, tar::LimitsFrom(limits));
    registry::Decoded result;
    if (!expanded) { result.failure = tar::MakeFailure(expanded.error, expanded.entry); return result; }
    auto& report = result.report;
    report.push_back({"payload", expanded.tarPayload ? "tar" : "file"});
    report.push_back({"streams", std::to_string(stream.streams)});
    if (expanded.tarPayload) tar::AppendReport(report, expanded.statistics);
    if (stream.zeroPaddingBytes) report.push_back({"zero_padding_bytes", std::to_string(stream.zeroPaddingBytes)});
    if (stream.trailingBytesIgnored) report.push_back({"compressed_trailing_bytes_ignored", std::to_string(stream.trailingBytesIgnored)});
    result.model = registry::MakeModel(registry::kind::archive, std::move(expanded.archive));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t level = 9;
    std::string container = "auto";
    if (!options.integer("level", 1, 9, level)) return registry::EncodeFailure("invalid_options", "Option 'level' must be an integer from 1 to 9.");
    if (!options.choice("container", {"auto", "tar"}, container)) return registry::EncodeFailure("invalid_options", "Option 'container' must be auto or tar.");
    const auto& archive = registry::ModelAs<models::Archive>(model);
    auto inner = tar::LimitsFrom(limits);
    inner.maximumOutputBytes = limits.maximumModelBytes; // the uncompressed tar is intermediate data
    const auto stream = tar::ArchiveToStream(archive, container == "tar", inner);
    registry::Encoded result;
    if (!stream) { result.failure = tar::MakeFailure(stream.error, stream.entry); return result; }
    auto encoded = bz::Compress(stream.payload, static_cast<int>(level), Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(bz::ErrorCode(encoded.error)), std::string(bz::ErrorMessage(encoded.error)));
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"payload_written", stream.tarPayload ? "tar" : "file"});
    // bzip2 has no name field; "data" is the model's own placeholder, so nothing is lost with it.
    if (!stream.tarPayload && stream.fileName != "data") result.report.push_back({"file_name_dropped", "true"});
    if (stream.metadataDropped) result.report.push_back({"entry_metadata_dropped", "true"});
    return result;
}
std::vector<std::byte> ToBytes(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
}

void arken_fmt_bzip2_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "bzip2"; info.name = "bzip2"; info.family = "archive";
    info.extensions = {"bz2", "tbz2", "tbz", "tar.bz2"}; info.mediaType = "application/x-bzip2";
    info.sniff = [](registry::Bytes bytes) { return bz::LooksLikeBzip2(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "bzip2"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"expand_tar", "boolean", "true", "Expand a tar payload into its entries; false keeps the tar as one file."},
        {"ignore_trailing_data", "boolean", "false", "Drop (and count) data after the last bzip2 stream, as the bzip2 tool does, instead of rejecting the file."}};
    decoder.notes = "bzip2 files with any number of streams, all block sizes, randomised blocks included; every block and stream checksum "
        "verified. A tar payload is expanded under the tar format's rules, anything else becomes one file named 'data' (bzip2 stores no "
        "name). Data after the last stream is rejected by default (zero padding is counted). The obsolete bzip 1 format is rejected.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "bzip2"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:1..9", "9", "Block size in units of 100,000 bytes: 1 uses the least memory, 9 is usually smallest."},
        {"container", "choice:auto|tar", "auto", "auto compresses a one-file archive directly and anything else as tar; tar always writes a .tar.bz2."}};
    encoder.notes = "Deterministic single stream, byte-identical to the bzip2 1.0.x command. A one-file archive is written as the bare "
        "compressed file (its name, mode, time and directory are not carried unless container=tar); everything else as a compressed tar.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    target.addSample({"bzip2", "single-file", bz::Compress(ToBytes("Hello, bzip2.\n")).bytes});
    models::Archive archive;
    for (const char* path : {"a.txt", "b.txt"}) {
        models::ArchiveEntry entry;
        entry.path = path; entry.mode = 0644; entry.data = ToBytes(path);
        archive.entries.push_back(std::move(entry));
    }
    target.addSample({"bzip2", "tar-payload", bz::Compress(tar::TarWrite(archive).bytes).bytes});
}
