#include "arken_fmt_zip_v1/zip.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace zip = arken::fmt::zip;

zip::Limits Bounded(const registry::Limits& limits) {
    zip::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumEntries = limits.maximumItems;
    return bounded;
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    std::string encoding = "standard";
    if (!options.choice("name_encoding", {"standard", "utf8"}, encoding))
        return registry::DecodeFailure("invalid_options", "Option 'name_encoding' must be standard or utf8.");
    zip::ReadOptions read;
    read.unflaggedNamesAreUtf8 = encoding == "utf8";
    auto archive = zip::ZipRead(source, read, Bounded(limits));
    registry::Decoded result;
    if (!archive) { result.failure = zip::MakeFailure(archive.error, archive.entry, archive.method); return result; }
    const auto& s = archive.statistics;
    result.report = {{"files", std::to_string(s.files)}, {"directories", std::to_string(s.directories)}, {"symlinks", std::to_string(s.symlinks)}};
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) result.report.push_back({name, std::to_string(value)});
    };
    add("cp437_names", s.cp437Names);
    add("local_times_assumed_utc", s.localTimesAssumedUtc);
    add("invalid_times_dropped", s.invalidTimesDropped);
    add("special_entries_skipped", s.specialEntriesSkipped);
    add("entry_comments_dropped", s.entryCommentsDropped);
    add("extra_fields_dropped", s.extraFieldsDropped);
    add("subsecond_times_rounded", s.subsecondTimesRounded);
    add("ownership_dropped", s.ownershipDropped);
    add("archive_comment_bytes_dropped", s.archiveCommentBytes);
    add("trailing_bytes_ignored", s.trailingBytes);
    add("prefix_bytes_ignored", s.prefixBytes);
    add("unreferenced_bytes_ignored", s.unreferencedBytes);
    result.model = registry::MakeModel(registry::kind::archive, std::move(archive.archive));
    return result;
}
registry::Encoded Encode(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    std::int64_t level = 6;
    if (!options.integer("level", 0, 9, level)) return registry::EncodeFailure("invalid_options", "Option 'level' must be an integer from 0 to 9.");
    zip::WriteOptions write;
    write.level = static_cast<int>(level);
    auto written = zip::ZipWrite(registry::ModelAs<models::Archive>(model), write, Bounded(limits));
    registry::Encoded result;
    if (!written) { result.failure = zip::MakeFailure(written.error, written.entry); return result; }
    result.bytes = std::move(written.bytes);
    result.report = {{"files_deflated", std::to_string(written.deflated)}, {"files_stored", std::to_string(written.stored)}};
    if (written.timesDropped) result.report.push_back({"times_dropped", std::to_string(written.timesDropped)});
    return result;
}
std::vector<std::byte> SampleBytes() {
    models::Archive archive;
    models::ArchiveEntry directory;
    directory.path = "docs"; directory.kind = models::ArchiveEntryKind::directory; directory.mode = 0755;
    models::ArchiveEntry file;
    file.path = "docs/hello.txt"; file.mode = 0644;
    for (int i = 0; i < 8; ++i)
        for (const char c : std::string_view("Hello, zip.\n")) file.data.push_back(static_cast<std::byte>(c));
    models::ArchiveEntry link;
    link.path = "latest"; link.kind = models::ArchiveEntryKind::symlink; link.linkTarget = "docs/hello.txt"; link.mode = 0777;
    archive.entries = {std::move(directory), std::move(file), std::move(link)};
    for (auto& entry : archive.entries) {
        entry.hasModified = true;
        entry.modifiedUnixSeconds = 1700000000;
    }
    return zip::ZipWrite(archive).bytes;
}
}

void arken_fmt_zip_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "zip"; info.name = "ZIP archive"; info.family = "archive";
    info.extensions = {"zip"}; info.mediaType = "application/zip";
    info.sniff = [](registry::Bytes bytes) {
        if (bytes.size() < 22 || bytes[0] != std::byte{'P'} || bytes[1] != std::byte{'K'}) return false;
        return (bytes[2] == std::byte{3} && bytes[3] == std::byte{4}) || (bytes[2] == std::byte{5} && bytes[3] == std::byte{6});
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "zip"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"name_encoding", "choice:standard|utf8", "standard",
        "How to read names without the UTF-8 flag: standard is CP437 (or the Unicode path field), utf8 is for tools that omit the flag."}};
    decoder.notes = "Stored and deflate entries, ZIP64, data descriptors, UTF-8 and CP437 names, extended, NTFS and DOS times (DOS times read as "
        "UTC), Unix modes and symlinks. Every size and CRC-32 is verified. Encrypted and split archives, other compression methods, overlapping or "
        "duplicate entries and unsafe paths are rejected; comments and owners are dropped and counted.";
    decoder.run = Decode;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "zip"; encoder.model = std::string(registry::kind::archive);
    encoder.options = {{"level", "integer:0..9", "6", "Compression level: 0 stores, 9 is smallest."}};
    encoder.notes = "Deterministic. Files are deflated, or stored when that is not smaller; ZIP64 only when needed; UTF-8 flag for non-ASCII names; "
        "exact times in the extended timestamp or NTFS field. An unknown mode is written as 0644/0755 and an unknown time as 1980-01-01.";
    encoder.run = Encode;
    target.addEncoder(std::move(encoder));
    target.addSample({"zip", "directory-file-symlink", SampleBytes()});
}
