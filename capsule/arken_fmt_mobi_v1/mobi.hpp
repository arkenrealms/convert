#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Kindle and Mobipocket e-books (.mobi, .prc, .azw, .azw3): a PalmDB container whose first
// record holds the PalmDOC and MOBI headers, compressed text records, and (KF8) index
// tables that describe how the XHTML files are put back together. Decode only.
// Memory-only and bounded; encrypted (DRM) books are a typed rejection.
namespace arken::fmt::mobi {
inline constexpr std::string_view revision = "arken-fmt-mobi-v1-r1";

enum class Error : std::uint32_t {
    none,
    source_limit,
    truncated,               // Record table or a record reaches past the end of the file.
    wrong_magic,             // Not a PalmDB with a BOOKMOBI or TEXtREAd type.
    unsupported_topaz,       // Topaz (.azw1, .tpz).
    unsupported_kfx,         // KFX (KFX container or DRMION).
    unsupported_ereader,     // eReader/PeanutPress and other PalmDB books.
    unsupported_replica,     // Print Replica (a PDF inside a MOBI container).
    invalid_container,       // PalmDB record offsets out of order.
    invalid_header,          // PalmDOC, MOBI or EXTH header inconsistent.
    drm,                     // Any encryption type other than 0.
    unsupported_compression,
    unsupported_encoding,    // Neither CP1252 nor UTF-8.
    corrupt_text,            // Invalid LZ77 or HUFF/CDIC data, or less text than declared.
    invalid_index,           // KF8 FDST, skeleton or fragment tables inconsistent.
    text_limit,
    item_limit,
    nesting_limit,
    no_text,                 // Nothing but images or empty markup.
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;       // Decompressed text of one book part.
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;     // Text plus a fixed charge per run and block.
    std::uint64_t maximumItems = 1'000'000;                     // Blocks plus table rows and cells; also index entries.
    std::uint32_t maximumNesting = 256;                         // Open lists, items, quotations, tables, ...
    std::uint64_t maximumPhrases = 1'000'000;                   // CDIC phrases.
    std::uint32_t maximumPhraseDepth = 32;                      // CDIC phrases referring to phrases.
    std::uint64_t maximumPhraseBytes = 64ull * 1024 * 1024;     // Expanded CDIC phrases together.
    std::uint64_t maximumMoveBytes = 1024ull * 1024 * 1024;     // Bytes shifted or searched while inserting KF8 fragments.
};
struct DecodeResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    arken::file_conversion::v1::registry::Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// Plausibility only: the PalmDB type, and whether the first header is KF8 (version 8).
[[nodiscard]] bool LooksLikeMobi(std::span<const std::byte>) noexcept;
[[nodiscard]] bool LooksLikeKf8(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::mobi

// Registers the formats "mobi" and "azw3", their decoders and samples.
void arken_fmt_mobi_register(arken::file_conversion::v1::registry::Registry&);
