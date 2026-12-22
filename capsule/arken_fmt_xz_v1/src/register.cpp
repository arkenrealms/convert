#include "arken_fmt_xz_v1/xz.hpp"
#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace xz = arken::fmt::xz;
namespace tar = arken::fmt::tar;
using xz::Container;

xz::Limits Bounded(const registry::Limits& limits) {
    xz::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = limits.maximumModelBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumStreams = limits.maximumItems;
    // The dictionary holds model bytes, so the model budget bounds it too. Below 16 MiB the
    // default preset (8 MiB dictionary) would become unreadable whatever the file's size.
    bounded.maximumCodecMemoryBytes = std::max<std::uint64_t>(std::min<std::uint64_t>(limits.maximumModelBytes, std::uint64_t{1} << 40), 16u << 20) + (1u << 20);
    return bounded;
}
std::string Checks(const xz::DecompressResult& stream) {
    std::string out;
    for (const auto& [used, name] : {std::pair{stream.usedCrc32, "crc32"}, std::pair{stream.usedCrc64, "crc64"},
             std::pair{stream.usedSha256, "sha256"}, std::pair{stream.usedNone, "none"}})
        if (used) out += (out.empty() ? "" : ",") + std::string(name);
    return out;
}
registry::Decoded Decode(Container container, registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool expandTar = true;
    if (!options.boolean("expand_tar", expandTar)) return registry::DecodeFailure("invalid_options", "Option 'expand_tar' must be true or false.");
    auto stream = xz::Decompress(container, source, Bounded(limits));
    if (!stream) return registry::DecodeFailure(std::string(xz::ErrorCode(stream.error)), std::string(xz::ErrorMessage(stream.error)));
    auto expanded = tar::StreamToArchive(std::move(stream.bytes), {}, std::nullopt, expandTar, tar::LimitsFrom(limits));
    registry::Decoded result;
    if (!expanded) { result.failure = tar::MakeFailure(expanded.error, expanded.entry); return result; }
    auto& report = result.report;
    report.push_back({"payload", expanded.tarPayload ? "tar" : "file"});
    if (container == Container::xz) report.push_back({"streams", std::to_string(stream.streams)});
    report.push_back({"integrity_check", Checks(stream)});
    if (stream.paddingBytes) report.push_back({"stream_padding_bytes", std::to_string(stream.paddingBytes)});
    if (expanded.tarPayload) tar::AppendReport(report, expanded.statistics);
    result.model = registry::MakeModel(registry::kind::archive, std::move(expanded.archive));
    return result;
}
registry::Encoded Encode(Container container, const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t preset = 6;
    std::string payload = "auto";
    if (!options.integer("preset", 0, 9, preset)) return registry::EncodeFailure("invalid_options", "Option 'preset' must be an integer from 0 to 9.");
    if (!options.choice("container", {"auto", "tar"}, payload)) return registry::EncodeFailure("invalid_options", "Option 'container' must be auto or tar.");
    auto inner = tar::LimitsFrom(limits);
    inner.maximumOutputBytes = limits.maximumModelBytes; // the uncompressed tar is intermediate data
    const auto stream = tar::ArchiveToStream(registry::ModelAs<models::Archive>(model), payload == "tar", inner);
    registry::Encoded result;
    if (!stream) { result.failure = tar::MakeFailure(stream.error, stream.entry); return result; }
    auto encoded = xz::Compress(container, stream.payload, static_cast<int>(preset), Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(xz::ErrorCode(encoded.error)), std::string(xz::ErrorMessage(encoded.error)));
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"payload_written", stream.tarPayload ? "tar" : "file"});
    result.report.push_back({"dictionary_bytes", std::to_string(encoded.dictionaryBytes)});
    if (encoded.dictionaryReduced) result.report.push_back({"dictionary_reduced", "true"});
    if (!stream.tarPayload) result.report.push_back({"entry_name_dropped", "true"}); // neither container stores a name
    if (stream.metadataDropped) result.report.push_back({"entry_metadata_dropped", "true"});
    return result;
}
std::vector<std::byte> ToBytes(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
void AddFormat(registry::Registry& target, Container container, std::string id, std::string name,
               std::vector<std::string> extensions, std::string mediaType, std::string readNotes, std::string writeNotes) {
    registry::FormatInfo info;
    info.id = id; info.name = std::move(name); info.family = "archive";
    info.extensions = std::move(extensions); info.mediaType = std::move(mediaType);
    info.sniff = [container](registry::Bytes bytes) { return xz::LooksLike(container, bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = id; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"expand_tar", "boolean", "true", "Expand a tar payload into its entries; false keeps the tar as one file."}};
    decoder.notes = std::move(readNotes);
    decoder.run = [container](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        return Decode(container, source, options, limits);
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = id; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"preset", "integer:0..9", "6", "Compression preset: 0 is fastest, 9 is smallest."},
        {"container", "choice:auto|tar", "auto", "auto compresses a one-file archive directly and anything else as tar; tar always writes a compressed tar."}};
    encoder.notes = std::move(writeNotes);
    encoder.run = [container](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        return Encode(container, model, options, limits);
    };
    target.addEncoder(std::move(encoder));

    target.addSample({id, "single-file", xz::Compress(container, ToBytes("Hello, " + id + ".\n")).bytes});
    models::Archive archive;
    for (const char* path : {"a.txt", "b.txt"}) {
        models::ArchiveEntry entry;
        entry.path = path; entry.mode = 0644; entry.data = ToBytes(path);
        archive.entries.push_back(std::move(entry));
    }
    target.addSample({id, "tar-payload", xz::Compress(container, tar::TarWrite(archive).bytes).bytes});
}
}

void arken_fmt_xz_register(registry::Registry& target) {
    const std::string single = " A one-file archive is written as the bare compressed file (its name, mode and time are not carried unless "
        "container=tar); everything else as a compressed tar.";
    AddFormat(target, Container::xz, "xz", "XZ", {"xz", "txz", "tar.xz"}, "application/x-xz",
        "Any number of streams and blocks with stream padding; CRC32, CRC64 and SHA-256 verified; LZMA2 with the x86, ARM, ARM-Thumb, ARM64, "
        "PowerPC, IA-64, SPARC and RISC-V branch filters and delta. A tar payload is expanded under the tar format's rules, anything else "
        "becomes one file named 'data'. Reserved checks, unknown filters, trailing data and dictionaries above the memory budget are rejected.",
        "Deterministic single-threaded stream with one LZMA2 block and CRC64." + single);
    AddFormat(target, Container::lzma, "lzma", "LZMA (legacy .lzma)", {"lzma"}, "application/x-lzma",
        "Legacy LZMA_Alone files with a known or unknown size and an optional end marker. The format carries no integrity check, so only "
        "structural damage is detected. A tar payload is expanded, anything else becomes one file named 'data'. Literal properties with "
        "lc + lp above 4 and trailing data are rejected.",
        "Deterministic LZMA_Alone file with unknown size and an end marker." + single);
}
