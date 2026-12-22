#pragma once
#include "arken_file_conversion_v1/models/font.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Font containers: sfnt (TrueType and OpenType/CFF), font collections (TTC/OTC) and WOFF 1.0.
// Only the container is rewritten; the bytes of every table are preserved, except the
// head.checkSumAdjustment field, which is recomputed. Memory-only, bounded.
namespace arken::fmt::woff {
inline constexpr std::string_view revision = "arken-fmt-woff-v1-r1";
using Bytes = std::span<const std::byte>;
using FontCollection = arken::file_conversion::v1::models::FontCollection;

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, collection_source, woff_source, woff2_source, unsupported_flavour,
    unsupported_version, invalid_header, table_limit, face_limit, model_limit, output_limit, allocation_failed,
    invalid_tag, duplicate_table, table_out_of_bounds, overlapping_tables, misaligned_table, checksum_mismatch,
    missing_table, outline_mismatch, invalid_table, invalid_face, no_faces, multiple_faces, flavour_mismatch,
    size_mismatch, extraneous_data, invalid_compressed_length, corrupt_compressed_table, decompressed_length_mismatch,
    compression_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // all faces as standalone sfnts
    std::uint32_t maximumTables = 1024;                     // per face
    std::uint32_t maximumFaces = 256;                       // per collection
};
struct ReadOptions {
    bool repair = false;               // accept wrong checksums and flavour, unaligned or unowned WOFF data; all rewritten
    bool allowIncomplete = false;      // accept faces without some required tables (head is always needed)
    std::optional<std::uint32_t> face; // collections: only this zero-based face
};
struct Statistics {
    std::uint32_t sourceFaces = 0, faces = 0, tables = 0;
    std::uint32_t glyphs = 0;                 // of the first face read
    std::uint32_t sfntVersion = 0;            // of the first face read
    std::uint32_t sharedTables = 0;           // collection tables stored once for several faces
    std::uint32_t checksumsCorrected = 0;     // directory checksums rewritten (repair, or head summed with its adjustment)
    std::uint32_t adjustmentsCorrected = 0;   // head.checkSumAdjustment values that did not match the file
    std::uint32_t searchFieldsCorrected = 0;  // searchRange/entrySelector/rangeShift
    std::uint32_t unsortedDirectories = 0;
    std::uint32_t misalignedTables = 0;       // moved to 4-byte boundaries (WOFF: repair)
    std::uint32_t versionsCorrected = 0;      // sfnt version changed to match the outlines (repair)
    std::uint32_t signedFaces = 0;            // faces carrying a DSIG table (copied, never verified)
    std::uint32_t compressedTables = 0;       // WOFF tables stored compressed
    std::uint64_t unreferencedBytes = 0;      // bytes that no table owns, other than zero padding: dropped
    std::uint64_t collectionSignatureBytes = 0, metadataBytes = 0, privateBytes = 0; // dropped
    std::string missingTables;                // comma separated, allowIncomplete only
};
struct DecodeResult {
    Error error = Error::none;
    std::string table; // the table concerned, when it is a registered tag
    FontCollection fonts;
    Statistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::string table;
    std::vector<std::byte> bytes;
    Statistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
enum class Flavour { truetype, cff };

// One face with either outline flavour. Faces are returned in canonical form.
[[nodiscard]] DecodeResult DecodeSfnt(Bytes, const ReadOptions& = {}, const Limits& = {}) noexcept;
// Every face of a TTC/OTC (version 1 or 2), or only options.face.
[[nodiscard]] DecodeResult DecodeCollection(Bytes, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeWoff(Bytes, const ReadOptions& = {}, const Limits& = {}) noexcept;

// The encoders validate each face again; wrong checksums in the model are recomputed and counted.
[[nodiscard]] EncodeResult EncodeSfnt(const FontCollection&, Flavour, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeCollection(const FontCollection&, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeWoff(const FontCollection&, const ReadOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string ErrorMessage(Error, std::string_view table = {});
} // namespace arken::fmt::woff

// Registers ttf, otf, ttc and woff with their decoders, encoders and samples.
void arken_fmt_woff_register(arken::file_conversion::v1::registry::Registry&);
