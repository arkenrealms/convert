#include "arken_fmt_tar_v1/tar.hpp"

namespace arken::fmt::tar {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::model_limit: return "model_limit";
        case Error::entry_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_tar: return "not_tar";
        case Error::truncated: return "truncated";
        case Error::invalid_checksum: return "invalid_checksum";
        case Error::invalid_header: return "invalid_header";
        case Error::invalid_extended_header: return "invalid_extended_header";
        case Error::unsupported_global_header: return "unsupported_global_header";
        case Error::unsupported_entry_type: return "unsupported_entry_type";
        case Error::sparse_file: return "sparse_file";
        case Error::multi_volume: return "multi_volume";
        case Error::broken_hard_link: return "broken_hard_link";
        case Error::invalid_link_target: return "invalid_link_target";
        case Error::unsafe_path: return "unsafe_path";
        case Error::dot_segment_path: return "dot_segment_path";
        case Error::invalid_path_encoding: return "invalid_path_encoding";
        case Error::path_limit: return "path_limit";
        case Error::duplicate_path: return "duplicate_path";
        case Error::path_conflict: return "path_conflict";
        case Error::invalid_entry: return "invalid_entry";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The archive was converted.";
        case Error::source_limit: return "The archive is larger than this conversion admits.";
        case Error::output_limit: return "The tar output is larger than this conversion admits.";
        case Error::model_limit: return "The archive expands to more data than this conversion admits.";
        case Error::entry_limit: return "The archive holds more entries than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_tar: return "The file is not a tar archive.";
        case Error::truncated: return "The tar archive is truncated or has no end marker.";
        case Error::invalid_checksum: return "A tar header checksum does not match.";
        case Error::invalid_header: return "A tar header field is malformed.";
        case Error::invalid_extended_header: return "A pax extended header or GNU long name record is malformed or too large.";
        case Error::unsupported_global_header: return "A pax global header sets a path, link path, size or sparse map for every entry, which is not supported.";
        case Error::unsupported_entry_type: return "The tar archive holds an entry type that is not supported.";
        case Error::sparse_file: return "Sparse files in tar archives are not supported.";
        case Error::multi_volume: return "Multi-volume tar archives are not supported.";
        case Error::broken_hard_link: return "A hard link refers to an entry that does not precede it in the archive.";
        case Error::invalid_link_target: return "A symbolic link target is empty, too long, not UTF-8 or contains NUL.";
        case Error::unsafe_path: return "An entry path is absolute, contains '..', an empty segment, a backslash, a control character or a drive prefix.";
        case Error::dot_segment_path: return "An entry path contains a '.' segment (such as the './' prefix written by archiving '.'); archive the names without it.";
        case Error::invalid_path_encoding: return "An entry path is not valid UTF-8.";
        case Error::path_limit: return "An entry path is longer or deeper than this conversion admits.";
        case Error::duplicate_path: return "Two entries have the same path.";
        case Error::path_conflict: return "An entry lies beneath a path that is a file or a symbolic link.";
        case Error::invalid_entry: return "An archive entry is inconsistent with its kind.";
    }
    return "The archive conversion failed.";
}
arken::file_conversion::v1::registry::Failure MakeFailure(Error error, std::uint64_t entry) {
    std::string message(ErrorMessage(error));
    if (entry) message += " (entry " + std::to_string(entry) + ")";
    return {std::string(ErrorCode(error)), std::move(message)};
}
Error FromPathError(archive_rules::PathError error) noexcept {
    using archive_rules::PathError;
    switch (error) {
        case PathError::none: return Error::none;
        case PathError::dot_segment: return Error::dot_segment_path;
        case PathError::invalid_utf8: return Error::invalid_path_encoding;
        case PathError::too_long: return Error::path_limit;
        case PathError::empty: case PathError::absolute: case PathError::parent_segment: case PathError::backslash:
        case PathError::control_character: case PathError::drive_prefix: return Error::unsafe_path;
    }
    return Error::unsafe_path;
}
Error FromTreeError(archive_rules::TreeError error) noexcept {
    switch (error) {
        case archive_rules::TreeError::none: return Error::none;
        case archive_rules::TreeError::duplicate: return Error::duplicate_path;
        case archive_rules::TreeError::conflict: return Error::path_conflict;
    }
    return Error::path_conflict;
}
void AppendReport(arken::file_conversion::v1::registry::Report& report, const ReadStatistics& s) {
    report.push_back({"files", std::to_string(s.files)});
    report.push_back({"directories", std::to_string(s.directories)});
    report.push_back({"symlinks", std::to_string(s.symlinks)});
    const auto add = [&](const char* name, std::uint64_t value) {
        if (value) report.push_back({name, std::to_string(value)});
    };
    add("hard_links_copied", s.hardLinksCopied);
    add("special_entries_skipped", s.specialEntriesSkipped);
    add("metadata_entries_skipped", s.metadataEntriesSkipped);
    add("global_headers_ignored", s.globalHeadersIgnored);
    add("pax_records_dropped", s.paxRecordsDropped);
    add("ownership_dropped", s.ownershipDropped);
    add("subsecond_times_rounded", s.subsecondTimesRounded);
    add("trailing_bytes_ignored", s.trailingBytesIgnored);
}
Limits LimitsFrom(const arken::file_conversion::v1::registry::Limits& limits) noexcept {
    Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumEntries = limits.maximumItems;
    return bounded;
}
} // namespace arken::fmt::tar
