#include "arken_fmt_gzip_v1/gzip.hpp"
#include "arken_fmt_tar_v1/tar.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace gz = arken::fmt::gzip;
namespace tar = arken::fmt::tar;

gz::Limits Bounded(const registry::Limits& limits) {
    gz::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumMembers = limits.maximumItems;
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool expandTar = true;
    if (!options.boolean("expand_tar", expandTar)) return registry::DecodeFailure("invalid_options", "Option 'expand_tar' must be true or false.");
    auto stream = gz::Decompress(source, Bounded(limits));
    if (!stream) return registry::DecodeFailure(std::string(gz::ErrorCode(stream.error)), std::string(gz::ErrorMessage(stream.error)));
    auto expanded = tar::StreamToArchive(std::move(stream.bytes), stream.name, stream.modified, expandTar, tar::LimitsFrom(limits));
    registry::Decoded result;
    if (!expanded) { result.failure = tar::MakeFailure(expanded.error, expanded.entry); return result; }
    auto& report = result.report;
    report.push_back({"payload", expanded.tarPayload ? "tar" : "file"});
    report.push_back({"members", std::to_string(stream.members)});
    if (expanded.tarPayload) tar::AppendReport(report, expanded.statistics);
    if (expanded.storedNameIgnored) report.push_back({"stored_name_ignored", "true"});
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    add("later_names_dropped", stream.laterNamesDropped);
    add("comments_dropped", stream.commentsDropped);
    add("extra_fields_dropped", stream.extraFieldsDropped);
    add("zero_padding_bytes", stream.zeroPaddingBytes);
    result.model = registry::MakeModel(registry::kind::archive, std::move(expanded.archive));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t level = 6;
    bool storeName = true;
    std::string container = "auto";
    if (!options.integer("level", 0, 9, level)) return registry::EncodeFailure("invalid_options", "Option 'level' must be an integer from 0 to 9.");
    if (!options.boolean("store_name", storeName)) return registry::EncodeFailure("invalid_options", "Option 'store_name' must be true or false.");
    if (!options.choice("container", {"auto", "tar"}, container)) return registry::EncodeFailure("invalid_options", "Option 'container' must be auto or tar.");
    auto inner = tar::LimitsFrom(limits);
    inner.maximumOutputBytes = limits.maximumModelBytes; // the uncompressed tar is intermediate data
    const auto stream = tar::ArchiveToStream(registry::ModelAs<models::Archive>(model), container == "tar", inner);
    registry::Encoded result;
    if (!stream) { result.failure = tar::MakeFailure(stream.error, stream.entry); return result; }
    gz::CompressOptions compress;
    compress.level = static_cast<int>(level);
    if (storeName) compress.name = stream.fileName; // empty for a tar payload
    auto encoded = gz::Compress(stream.payload, compress, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(gz::ErrorCode(encoded.error)), std::string(gz::ErrorMessage(encoded.error)));
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"payload_written", stream.tarPayload ? "tar" : "file"});
    if (stream.metadataDropped) result.report.push_back({"entry_metadata_dropped", "true"});
    return result;
}
std::vector<std::byte> ToBytes(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
}

void arken_fmt_gzip_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "gzip"; info.name = "gzip"; info.family = "archive";
    info.extensions = {"gz", "tgz", "tar.gz"}; info.mediaType = "application/gzip";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 3 && bytes[0] == std::byte{0x1f} && bytes[1] == std::byte{0x8b} && bytes[2] == std::byte{8};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "gzip"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"expand_tar", "boolean", "true", "Expand a tar payload into its entries; false keeps the tar as one file."}};
    decoder.notes = "RFC 1952 streams with any number of members; CRC-32, length and header checksum verified. A tar payload is expanded under "
        "the tar format's rules, anything else becomes one file named from the stored name or 'data'. Data after the last member is rejected "
        "(zero padding is counted).";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "gzip"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:0..9", "6", "Compression level: 0 stores, 9 is smallest."},
        {"store_name", "boolean", "true", "Store the file name in the header when the archive is a single file."},
        {"container", "choice:auto|tar", "auto", "auto compresses a one-file archive directly and anything else as tar; tar always writes a .tar.gz."}};
    encoder.notes = "Deterministic single member with time 0. A one-file archive is written as the bare compressed file (its mode, time and "
        "directory are not carried unless container=tar); everything else as a compressed tar.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));

    gz::CompressOptions named;
    named.name = "hello.txt";
    target.addSample({"gzip", "single-file", gz::Compress(ToBytes("Hello, gzip.\n"), named).bytes});
    models::Archive archive;
    for (const char* path : {"a.txt", "b.txt"}) {
        models::ArchiveEntry entry;
        entry.path = path; entry.mode = 0644; entry.data = ToBytes(path);
        archive.entries.push_back(std::move(entry));
    }
    target.addSample({"gzip", "tar-payload", gz::Compress(tar::TarWrite(archive).bytes).bytes});
}
