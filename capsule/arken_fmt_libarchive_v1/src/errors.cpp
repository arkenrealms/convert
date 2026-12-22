#include "arken_fmt_libarchive_v1/libarchive.hpp"

namespace arken::fmt::libarchive {
std::string_view FormatId(Format format) noexcept {
    switch (format) {
        case Format::rar: return "rar";
        case Format::cab: return "cab";
        case Format::lha: return "lha";
        case Format::cpio: return "cpio";
        case Format::ar: return "ar";
        case Format::iso: return "iso";
    }
    return "unknown";
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::model_limit: return "model_limit";
        case Error::entry_size_limit: return "entry_size_limit";
        case Error::entry_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::wrong_format: return "wrong_format";
        case Error::unsupported_variant: return "unsupported_variant";
        case Error::unsupported_compression: return "unsupported_compression";
        case Error::unsupported_filter: return "unsupported_filter";
        case Error::dictionary_limit: return "dictionary_limit";
        case Error::encrypted: return "encrypted";
        case Error::multi_volume: return "multi_volume";
        case Error::solid_archive: return "solid_archive";
        case Error::unsupported_entry_type: return "unsupported_entry_type";
        case Error::truncated: return "truncated";
        case Error::corrupt: return "corrupt";
        case Error::invalid_header: return "invalid_header";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::size_mismatch: return "size_mismatch";
        case Error::broken_hard_link: return "broken_hard_link";
        case Error::invalid_link_target: return "invalid_link_target";
        case Error::unsafe_path: return "unsafe_path";
        case Error::dot_segment_path: return "dot_segment_path";
        case Error::invalid_path_encoding: return "invalid_path_encoding";
        case Error::path_limit: return "path_limit";
        case Error::duplicate_path: return "duplicate_path";
        case Error::path_conflict: return "path_conflict";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The archive was read.";
        case Error::source_limit: return "The archive is larger than this conversion admits.";
        case Error::model_limit: return "The archive expands to more data than this conversion admits.";
        case Error::entry_size_limit: return "A file in the archive expands to more data than this conversion admits.";
        case Error::entry_limit: return "The archive holds more entries than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::wrong_format: return "The file does not start with this format's signature.";
        case Error::unsupported_variant: return "The archive uses a variant or feature of the format that is not supported.";
        case Error::unsupported_compression: return "A file is stored with a compression method that is not supported.";
        case Error::unsupported_filter: return "A file uses a RAR filter program that is not supported.";
        case Error::dictionary_limit: return "A file needs a larger decompression dictionary than this conversion admits.";
        case Error::encrypted: return "The archive or a file in it is encrypted; password-protected archives are not supported.";
        case Error::multi_volume: return "The file is one part of a multi-volume archive, which is not supported.";
        case Error::solid_archive: return "Solid RAR 4 archives are not supported.";
        case Error::unsupported_entry_type: return "The archive holds an entry type that is not supported.";
        case Error::truncated: return "The archive is truncated.";
        case Error::corrupt: return "The archive data is corrupt.";
        case Error::invalid_header: return "An archive header is malformed.";
        case Error::checksum_mismatch: return "A checksum stored in the archive does not match.";
        case Error::size_mismatch: return "A file expands to a different size than the archive declares.";
        case Error::broken_hard_link: return "A hard link or file reference names an entry that does not precede it in the archive.";
        case Error::invalid_link_target: return "A symbolic link target is empty, too long, not UTF-8 or contains NUL.";
        case Error::unsafe_path: return "An entry path is absolute, contains '..', an empty segment, a backslash, a control character or a drive prefix.";
        case Error::dot_segment_path: return "An entry path contains a '.' segment (such as the './' prefix written by archiving '.'); archive the names without it.";
        case Error::invalid_path_encoding: return "An entry path is not valid UTF-8 (or UTF-16 where the format uses it).";
        case Error::path_limit: return "An entry path is longer or deeper than this conversion admits.";
        case Error::duplicate_path: return "Two entries have the same path.";
        case Error::path_conflict: return "An entry lies beneath a path that is a file or a symbolic link.";
    }
    return "The archive could not be read.";
}
arken::file_conversion::v1::registry::Failure MakeFailure(Error error, std::uint64_t entry) {
    std::string message(ErrorMessage(error));
    if (entry) message += " (entry " + std::to_string(entry) + ")";
    return {std::string(ErrorCode(error)), std::move(message)};
}
void AppendReport(arken::file_conversion::v1::registry::Report& report, const ReadStatistics& s) {
    if (!s.variant.empty()) report.push_back({"variant", std::string(s.variant)});
    report.push_back({"files", std::to_string(s.files)});
    report.push_back({"directories", std::to_string(s.directories)});
    report.push_back({"symlinks", std::to_string(s.symlinks)});
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    add("hard_links_copied", s.hardLinksCopied);
    add("special_entries_skipped", s.specialEntriesSkipped);
    add("root_entries_skipped", s.rootEntriesSkipped);
    add("symbol_tables_skipped", s.symbolTablesSkipped);
    add("junctions_as_symlinks", s.junctionsAsSymlinks);
    add("comments_dropped", s.commentsDropped);
    add("alternate_streams_dropped", s.streamsDropped);
    add("service_records_dropped", s.serviceRecordsDropped);
    add("ownership_dropped", s.ownershipDropped);
    add("attributes_dropped", s.attributesDropped);
    add("subsecond_times_rounded", s.subsecondTimesRounded);
    add("trailing_bytes_ignored", s.trailingBytesIgnored);
    const auto flag = [&](const char* name, bool value) {
        if (value) report.push_back({name, "true"});
    };
    flag("end_marker_missing", s.endMarkerMissing);
    flag("local_times_read_as_utc", s.localTimesReadAsUtc);
    flag("udf_file_system_ignored", s.udfIgnored);
    flag("boot_record_dropped", s.bootRecordDropped);
}
Limits LimitsFrom(const arken::file_conversion::v1::registry::Limits& limits) noexcept {
    Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumEntryBytes = limits.maximumModelBytes;
    bounded.maximumEntries = limits.maximumItems;
    return bounded;
}
} // namespace arken::fmt::libarchive
