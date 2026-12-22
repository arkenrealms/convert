#include "arken_fmt_tar_v1/tar.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace tar = arken::fmt::tar;

std::vector<std::byte> SampleBytes() {
    models::Archive archive;
    models::ArchiveEntry directory;
    directory.path = "docs"; directory.kind = models::ArchiveEntryKind::directory; directory.mode = 0755;
    models::ArchiveEntry file;
    file.path = "docs/hello.txt"; file.mode = 0644; file.hasModified = true; file.modifiedUnixSeconds = 1700000000;
    for (const char c : std::string_view("Hello, tar.\n")) file.data.push_back(static_cast<std::byte>(c));
    models::ArchiveEntry link;
    link.path = "latest"; link.kind = models::ArchiveEntryKind::symlink; link.linkTarget = "docs/hello.txt"; link.mode = 0777;
    archive.entries = {std::move(directory), std::move(file), std::move(link)};
    return tar::TarWrite(archive).bytes;
}
}

void arken_fmt_tar_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "tar"; info.name = "tar archive"; info.family = "archive";
    info.extensions = {"tar"}; info.mediaType = "application/x-tar";
    info.sniff = [](registry::Bytes bytes) { return tar::LooksLikeTar(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "tar"; decoder.model = std::string(registry::kind::archive);
    decoder.notes = "v7, ustar, star, GNU (long names, base-256 numbers) and pax tar. Hard links become copies; devices and FIFOs "
        "are skipped and counted; owners, extended attributes and sub-second times are dropped and counted. Sparse files, "
        "multi-volume archives, unsafe paths (parent traversal, absolute paths, internal dot segments, backslash) and duplicate paths are rejected.";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto read = tar::TarRead(source, tar::LimitsFrom(limits));
        registry::Decoded result;
        if (!read) { result.failure = tar::MakeFailure(read.error, read.entry); return result; }
        tar::AppendReport(result.report, read.statistics);
        result.model = registry::MakeModel(registry::kind::archive, std::move(read.archive));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "tar"; encoder.model = std::string(registry::kind::archive);
    encoder.notes = "Deterministic ustar with pax headers only for long or non-ASCII names, large sizes and times outside the ustar "
        "range. Owner and group are 0; an unknown time is written as 0 and an unknown mode as 0644/0755.";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        const auto& archive = registry::ModelAs<models::Archive>(model);
        auto written = tar::TarWrite(archive, tar::LimitsFrom(limits));
        registry::Encoded result;
        if (!written) { result.failure = tar::MakeFailure(written.error, written.entry); return result; }
        result.bytes = std::move(written.bytes);
        result.report.push_back({"entries_written", std::to_string(archive.entries.size())});
        if (written.paxHeaders) result.report.push_back({"pax_headers_written", std::to_string(written.paxHeaders)});
        return result;
    };
    target.addEncoder(std::move(encoder));
    target.addSample({"tar", "directory-file-symlink", SampleBytes()});
}
