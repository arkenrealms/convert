#include "arken_fmt_woff_v1/woff.hpp"

namespace arken::fmt::woff {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::collection_source: return "font_collection";
        case Error::woff_source: return "woff_font";
        case Error::woff2_source: return "woff2_font";
        case Error::unsupported_flavour: return "unsupported_flavour";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_header: return "invalid_header";
        case Error::table_limit: return "table_limit";
        case Error::face_limit: return "face_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::invalid_tag: return "invalid_tag";
        case Error::duplicate_table: return "duplicate_table";
        case Error::table_out_of_bounds: return "table_out_of_bounds";
        case Error::overlapping_tables: return "overlapping_tables";
        case Error::misaligned_table: return "misaligned_table";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::missing_table: return "missing_table";
        case Error::outline_mismatch: return "outline_mismatch";
        case Error::invalid_table: return "invalid_table";
        case Error::invalid_face: return "invalid_face";
        case Error::no_faces: return "no_faces";
        case Error::multiple_faces: return "multiple_faces";
        case Error::flavour_mismatch: return "flavour_mismatch";
        case Error::size_mismatch: return "size_mismatch";
        case Error::extraneous_data: return "extraneous_data";
        case Error::invalid_compressed_length: return "invalid_compressed_length";
        case Error::corrupt_compressed_table: return "corrupt_compressed_table";
        case Error::decompressed_length_mismatch: return "decompressed_length_mismatch";
        case Error::compression_failed: return "compression_failed";
    }
    return "unknown";
}
std::string ErrorMessage(Error error, std::string_view table) {
    const std::string named = table.empty() ? "A font table" : "The '" + std::string(table) + "' table";
    switch (error) {
        case Error::none: return "Font converted.";
        case Error::source_limit: return "The font file is larger than this conversion admits.";
        case Error::truncated: return "The font file is truncated.";
        case Error::wrong_magic: return "The file is not a font of the selected format.";
        case Error::collection_source: return "The file is a font collection; convert it as ttc.";
        case Error::woff_source: return "The file is a WOFF font; convert it as woff.";
        case Error::woff2_source: return "The file is a WOFF2 font; convert it as woff2.";
        case Error::unsupported_flavour: return "The font does not hold TrueType or OpenType/CFF outlines in a supported sfnt.";
        case Error::unsupported_version: return "The font collection version is not supported.";
        case Error::invalid_header: return "The font header is inconsistent.";
        case Error::table_limit: return "The font has more tables than this conversion admits.";
        case Error::face_limit: return "The collection has more faces than this conversion admits.";
        case Error::model_limit: return "The unpacked font is larger than this conversion admits.";
        case Error::output_limit: return "The converted font is larger than this conversion admits.";
        case Error::allocation_failed: return "The font conversion ran out of memory.";
        case Error::invalid_tag: return "The font has a table whose tag is not printable text.";
        case Error::duplicate_table: return named + " is listed twice.";
        case Error::table_out_of_bounds: return (table.empty() ? "A font data block" : named) + " lies outside the file.";
        case Error::overlapping_tables: return named + " overlaps other font data.";
        case Error::misaligned_table: return named + " is not aligned to four bytes; set repair to realign it.";
        case Error::checksum_mismatch: return named + " does not match its checksum; set repair to accept its bytes and recompute it.";
        case Error::missing_table:
            return table == "head" ? "The required 'head' table is missing."
                : named + " is required and missing; set allow_incomplete to convert the font without it.";
        case Error::outline_mismatch: return "The outline tables do not match the declared font flavour; set repair to correct the declaration.";
        case Error::invalid_table: return named + " is malformed.";
        case Error::invalid_face: return "The collection does not have the selected face.";
        case Error::no_faces: return "There is no font face to write.";
        case Error::multiple_faces: return "This output holds one face; select one with the face option (0 for the first).";
        case Error::flavour_mismatch: return "TrueType outlines need ttf output and CFF outlines need otf output; outlines are not converted.";
        case Error::size_mismatch: return "The WOFF header declares the wrong unpacked font size.";
        case Error::extraneous_data: return "The WOFF file has data that no block owns; set repair to drop it.";
        case Error::invalid_compressed_length: return named + " declares a compressed size above its original size.";
        case Error::corrupt_compressed_table: return named + " has corrupt compressed data.";
        case Error::decompressed_length_mismatch: return named + " does not unpack to its declared size.";
        case Error::compression_failed: return named + " could not be compressed.";
    }
    return "The font conversion failed.";
}
} // namespace arken::fmt::woff
