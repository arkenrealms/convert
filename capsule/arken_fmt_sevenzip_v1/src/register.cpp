#include "arken_fmt_sevenzip_v1/sevenzip.hpp"
#include <string>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace sevenzip = arken::fmt::sevenzip;

sevenzip::Limits Bounded(const registry::Limits& limits) {
    sevenzip::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumEntries = limits.maximumItems;
    return bounded;
}
void Count(registry::Report& report, const char* name, std::uint64_t value) {
    if (value) report.push_back({name, std::to_string(value)});
}
std::vector<std::byte> SampleBytes() {
    models::Archive archive;
    models::ArchiveEntry directory;
    directory.path = "docs"; directory.kind = models::ArchiveEntryKind::directory; directory.mode = 0755;
    directory.hasModified = true; directory.modifiedUnixSeconds = 1700000000;
    models::ArchiveEntry file;
    file.path = "docs/hello.txt"; file.mode = 0644; file.hasModified = true; file.modifiedUnixSeconds = 1700000001;
    for (const char c : std::string_view("Hello, 7z.\n")) file.data.push_back(static_cast<std::byte>(c));
    models::ArchiveEntry empty;
    empty.path = "docs/empty"; empty.mode = 0600;
    models::ArchiveEntry link;
    link.path = "latest"; link.kind = models::ArchiveEntryKind::symlink; link.linkTarget = "docs/hello.txt"; link.mode = 0777;
    archive.entries = {std::move(directory), std::move(file), std::move(empty), std::move(link)};
    return sevenzip::Write(archive).bytes;
}
}

void arken_fmt_sevenzip_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "sevenzip"; info.name = "7z archive"; info.family = "archive";
    info.extensions = {"7z"}; info.mediaType = "application/x-7z-compressed";
    info.sniff = [](registry::Bytes bytes) { return sevenzip::LooksLikeSevenZip(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "sevenzip"; decoder.model = std::string(registry::kind::archive);
    decoder.notes = "Solid and non-solid 7z archives with LZMA, LZMA2, PPMd or stored data and the BCJ, BCJ2, Delta, ARM, ARM64, "
        "PowerPC, SPARC, IA-64 and RISC-V filters; every checksum is verified. Encrypted archives, Deflate, BZip2 and other "
        "methods, anti-items, split volumes, unsafe or duplicate paths are rejected. Creation and access times, Windows "
        "attributes and sub-second times are dropped and counted; devices and FIFOs are skipped and counted.";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        auto read = sevenzip::Read(source, Bounded(limits));
        registry::Decoded result;
        if (!read) { result.failure = sevenzip::MakeFailure(read.error, read.entry, read.method); return result; }
        const auto& s = read.statistics;
        auto& report = result.report;
        report.push_back({"files", std::to_string(s.files)});
        report.push_back({"directories", std::to_string(s.directories)});
        report.push_back({"symlinks", std::to_string(s.symlinks)});
        if (!s.methods.empty()) report.push_back({"methods", s.methods});
        Count(report, "special_entries_skipped", s.specialEntriesSkipped);
        Count(report, "reparse_points_as_files", s.reparsePointsAsFiles);
        Count(report, "entries_without_checksum", s.entriesWithoutChecksum);
        Count(report, "windows_attributes_dropped", s.windowsAttributesDropped);
        Count(report, "creation_times_dropped", s.creationTimesDropped);
        Count(report, "access_times_dropped", s.accessTimesDropped);
        Count(report, "subsecond_times_rounded", s.subsecondTimesRounded);
        Count(report, "header_properties_dropped", s.propertiesDropped);
        Count(report, "unnamed_entries", s.unnamedEntries);
        Count(report, "trailing_bytes_ignored", s.trailingBytesIgnored);
        result.model = registry::MakeModel(registry::kind::archive, std::move(read.archive));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "sevenzip"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:0..9", "5", "Compression level: 0 is fastest, 9 is smallest."}};
    encoder.notes = "Deterministic: one solid LZMA2 stream (dictionary at most 32 MiB) with a plain header holding names, kinds, "
        "modes, modification times and CRC-32. An unknown mode is written as 0644, 0755 or 0777.";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        std::int64_t level = 5;
        registry::Encoded result;
        if (!options.integer("level", 0, 9, level)) { result.failure = sevenzip::MakeFailure(sevenzip::Error::invalid_level); return result; }
        const auto& archive = registry::ModelAs<models::Archive>(model);
        auto written = sevenzip::Write(archive, static_cast<int>(level), Bounded(limits));
        if (!written) { result.failure = sevenzip::MakeFailure(written.error, written.entry); return result; }
        result.bytes = std::move(written.bytes);
        result.report.push_back({"entries_written", std::to_string(archive.entries.size())});
        return result;
    };
    target.addEncoder(std::move(encoder));
    target.addSample({"sevenzip", "directory-files-symlink", SampleBytes()});
}
