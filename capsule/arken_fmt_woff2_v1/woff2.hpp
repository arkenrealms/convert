#pragma once
#include "arken_format_contract_v1/models/font.hpp"
#include "arken_format_contract_v1/registry.hpp"

// WOFF2 (W3C Web Open Font Format 2.0): a compact table directory followed by one Brotli
// stream holding every sfnt table, with optional glyf/loca and hmtx transforms, for one font
// or a collection. Memory-only, bounded, deterministic.
namespace arken::fmt::woff2 {
inline constexpr std::string_view revision = "arken-fmt-woff2-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_header, trailing_data, unsupported_flavor,
    unsupported_transform, invalid_directory, invalid_collection, implausible_compression, corrupt_data,
    face_limit, table_limit, glyph_point_limit, model_limit, output_limit, allocation_failed,
    // sfnt structure (decoded faces and faces to encode)
    no_faces, invalid_sfnt, missing_table, invalid_head, invalid_maxp, invalid_loca, invalid_hmtx,
    invalid_quality, encode_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    // Uncompressed table data, rebuilt sfnt bytes, and the sum over all returned faces
    // (each is checked separately). Never above 1 GiB whatever is set here.
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint32_t maximumFaces = 1024;
    std::uint32_t maximumTables = 4096;              // table directory entries, and entries per face
    std::uint64_t maximumGlyphPoints = 32ull * 1024 * 1024; // simple-glyph points in one face to encode
};
using Font = arken::file_conversion::v1::models::FontCollection;

struct DecodeResult {
    Error error = Error::none;
    Font font;
    bool collection = false;            // the file is a WOFF2 collection (flavor 'ttcf')
    std::uint32_t tables = 0;           // table directory entries
    bool glyfTransformed = false;       // at least one glyf/loca pair used the transform
    bool hmtxTransformed = false;
    std::uint64_t metadataBytes = 0;    // compressed extended metadata block, never carried
    std::uint64_t privateBytes = 0;     // private data block, never carried
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    std::uint32_t quality = 11; // Brotli quality 0..11
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint32_t signaturesDropped = 0;  // DSIG tables: removed, as the specification requires
    std::uint32_t sharedTables = 0;       // collection tables stored once and referenced again
    std::uint64_t locaEntriesTrimmed = 0; // surplus loca entries beyond maxp.numGlyphs
    explicit operator bool() const noexcept { return error == Error::none; }
};

// Every face comes back as a complete standalone sfnt: tables sorted by tag, 4-byte aligned,
// checksums and head.checkSumAdjustment recomputed, structure validated.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// One face gives a plain WOFF2, several give a WOFF2 collection with identical tables shared.
// The result is decoded again and compared with the source tables before it is returned.
[[nodiscard]] EncodeResult Encode(const Font&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
// Structure of one sfnt face: directory bounds and tags, required tables, head/maxp/loca/hmtx
// consistency. This is the check applied to every decoded face and every face to encode.
[[nodiscard]] Error ValidateFace(std::span<const std::byte>, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::woff2

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_woff2_register(arken::file_conversion::v1::registry::Registry&);
