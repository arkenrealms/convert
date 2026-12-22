#include "arken_fmt_lz4_v1/lz4.hpp"

namespace arken::fmt::lz4 {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::expansion_limit: return "model_limit"; // the same budget and code as every archive capsule
        case Error::frame_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_lz4: return "not_lz4";
        case Error::truncated: return "truncated";
        case Error::unsupported_version: return "unsupported_version";
        case Error::reserved_flags: return "reserved_flags";
        case Error::unsupported_block_size: return "unsupported_block_size";
        case Error::header_checksum_mismatch: return "header_checksum_mismatch";
        case Error::unsupported_dictionary: return "unsupported_dictionary";
        case Error::invalid_block: return "invalid_block";
        case Error::block_checksum_mismatch: return "block_checksum_mismatch";
        case Error::content_checksum_mismatch: return "content_checksum_mismatch";
        case Error::size_mismatch: return "size_mismatch";
        case Error::no_data_frame: return "no_data_frame";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The LZ4 stream was converted.";
        case Error::source_limit: return "The LZ4 file is larger than this conversion admits.";
        case Error::output_limit: return "The LZ4 output is larger than this conversion admits.";
        case Error::expansion_limit: return "The LZ4 file expands to more data than this conversion admits.";
        case Error::frame_limit: return "The LZ4 file holds more frames than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_lz4: return "The file is not an LZ4 frame stream (raw LZ4 blocks and application-specific wrappers are not supported).";
        case Error::truncated: return "The LZ4 file is truncated.";
        case Error::unsupported_version: return "The LZ4 frame uses a format version other than 1.";
        case Error::reserved_flags: return "The LZ4 frame header sets reserved bits.";
        case Error::unsupported_block_size: return "The LZ4 frame declares a reserved maximum block size.";
        case Error::header_checksum_mismatch: return "The LZ4 frame header checksum does not match.";
        case Error::unsupported_dictionary: return "The LZ4 frame needs an external dictionary, which is not supported.";
        case Error::invalid_block: return "An LZ4 block is corrupt, or was compressed with an external dictionary, which is not supported.";
        case Error::block_checksum_mismatch: return "An LZ4 block checksum does not match.";
        case Error::content_checksum_mismatch: return "The LZ4 content checksum does not match.";
        case Error::size_mismatch: return "The LZ4 content length does not match the size declared by its frame.";
        case Error::no_data_frame: return "The file holds only skippable LZ4 frames and no data.";
        case Error::trailing_data: return "The file has data after the last LZ4 frame.";
        case Error::invalid_option: return "The LZ4 level must be 1 to 12 and the block size 64, 256, 1024 or 4096 KiB.";
    }
    return "The LZ4 conversion failed.";
}
} // namespace arken::fmt::lz4
