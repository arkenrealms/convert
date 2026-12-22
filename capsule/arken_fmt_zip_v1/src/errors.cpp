#include "arken_fmt_zip_v1/zip.hpp"

namespace arken::fmt::zip {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::model_limit: return "model_limit";
        case Error::entry_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_zip: return "not_zip";
        case Error::truncated: return "truncated";
        case Error::malformed_directory: return "malformed_directory";
        case Error::multi_volume: return "multi_volume";
        case Error::malformed_entry: return "malformed_entry";
        case Error::header_mismatch: return "header_mismatch";
        case Error::overlapping_entries: return "overlapping_entries";
        case Error::encrypted: return "encrypted";
        case Error::unsupported_method: return "unsupported_method";
        case Error::unsupported_feature: return "unsupported_feature";
        case Error::invalid_deflate_data: return "invalid_deflate_data";
        case Error::size_mismatch: return "size_mismatch";
        case Error::crc_mismatch: return "crc_mismatch";
        case Error::implausible_ratio: return "implausible_ratio";
        case Error::invalid_link_target: return "invalid_link_target";
        case Error::unsafe_path: return "unsafe_path";
        case Error::dot_segment_path: return "dot_segment_path";
        case Error::invalid_path_encoding: return "invalid_path_encoding";
        case Error::path_limit: return "path_limit";
        case Error::duplicate_path: return "duplicate_path";
        case Error::path_conflict: return "path_conflict";
        case Error::invalid_entry: return "invalid_entry";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The archive was converted.";
        case Error::source_limit: return "The ZIP archive is larger than this conversion admits.";
        case Error::output_limit: return "The ZIP output is larger than this conversion admits.";
        case Error::model_limit: return "The archive expands to more data than this conversion admits.";
        case Error::entry_limit: return "The archive holds more entries than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_zip: return "The file is not a ZIP archive.";
        case Error::truncated: return "The ZIP archive is truncated: its central directory is missing or incomplete.";
        case Error::malformed_directory: return "The ZIP central directory is inconsistent.";
        case Error::multi_volume: return "Split (multi-volume) ZIP archives are not supported.";
        case Error::malformed_entry: return "A ZIP entry record is malformed.";
        case Error::header_mismatch: return "A ZIP entry's local header or data descriptor disagrees with the central directory.";
        case Error::overlapping_entries: return "ZIP entries overlap each other or the central directory.";
        case Error::encrypted: return "The ZIP archive is encrypted; password-protected entries are not supported.";
        case Error::unsupported_method: return "A ZIP entry uses a compression method other than stored or deflate.";
        case Error::unsupported_feature: return "A ZIP entry holds compressed patch data, which is not supported.";
        case Error::invalid_deflate_data: return "The compressed data of a ZIP entry is corrupt.";
        case Error::size_mismatch: return "A ZIP entry does not expand to its declared size.";
        case Error::crc_mismatch: return "A ZIP entry's checksum does not match.";
        case Error::implausible_ratio: return "A ZIP entry declares a size that its compressed data cannot reach.";
        case Error::invalid_link_target: return "A symbolic link target is empty, too long, not UTF-8 or contains NUL.";
        case Error::unsafe_path: return "An entry path is absolute, contains '..', an empty segment, a backslash, a control character or a drive prefix.";
        case Error::dot_segment_path: return "An entry path contains a '.' segment.";
        case Error::invalid_path_encoding: return "An entry path is marked as UTF-8 but is not valid UTF-8.";
        case Error::path_limit: return "An entry path is longer or deeper than this conversion admits.";
        case Error::duplicate_path: return "Two entries have the same path.";
        case Error::path_conflict: return "An entry lies beneath a path that is a file or a symbolic link.";
        case Error::invalid_entry: return "An archive entry is inconsistent with its kind.";
        case Error::invalid_option: return "The compression level must be 0 to 9.";
    }
    return "The ZIP conversion failed.";
}
namespace {
std::string_view MethodName(unsigned method) {
    switch (method) {
        case 1: return "Shrink"; case 2: case 3: case 4: case 5: return "Reduce"; case 6: return "Implode";
        case 9: return "Deflate64"; case 10: return "PKWARE DCL Implode"; case 12: return "BZIP2"; case 14: return "LZMA";
        case 20: case 93: return "Zstandard"; case 95: return "XZ"; case 96: return "JPEG"; case 97: return "WavPack"; case 98: return "PPMd";
        default: return "unknown";
    }
}
}
arken::file_conversion::v1::registry::Failure MakeFailure(Error error, std::uint64_t entry, unsigned method) {
    std::string message(ErrorMessage(error));
    if (error == Error::unsupported_method) message += " (method " + std::to_string(method) + ", " + std::string(MethodName(method)) + ")";
    if (entry) message += " (entry " + std::to_string(entry) + ")";
    return {std::string(ErrorCode(error)), std::move(message)};
}
} // namespace arken::fmt::zip
