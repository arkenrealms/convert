#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Structural PDF to PDF operations: select, reorder and rotate pages, remove metadata, and
// remove encryption that an empty user password opens. Page content is copied byte for byte
// behind its own filters; nothing is rendered or re-encoded. Memory-only and bounded.
// See NOTES.md for the profile.
namespace arken::fmt::pdfx {
inline constexpr std::string_view revision = "arken-fmt-pdfx-v1-r1";

struct PageRange {
    std::uint32_t first = 1;
    std::uint32_t last = 0; // 0: through the last page; below first: descending
};
struct Operations {
    std::vector<PageRange> pages; // empty: every page in order
    std::uint32_t rotate = 0;     // 0, 90, 180 or 270, clockwise, added to each written page
    bool removeMetadata = false;  // the Info dictionary and every XMP stream
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // decoded cross-reference and object streams
    std::uint64_t maximumObjects = 1'000'000;                  // read, and separately written
    std::uint32_t maximumPages = 100'000;                      // read, and separately written
    std::uint64_t maximumWorkBytes = 2048ull * 1024 * 1024;    // scanned bytes plus 16 per visited value
};
struct Statistics {
    std::string version;
    std::uint32_t sourcePages = 0, writtenPages = 0;
    std::uint64_t objects = 0;
    bool wholeDocument = false;    // every page in source order: document-level parts are kept
    bool encryptionRemoved = false, crossReferenceRebuilt = false;
    bool infoRemoved = false;
    std::uint64_t metadataStreamsRemoved = 0;
    std::uint64_t signaturesRemoved = 0;       // signature values; any rewrite invalidates them
    bool signaturePermissionsRemoved = false;  // catalog Perms and DSS
    // Page selections only.
    std::uint64_t linksRemoved = 0;            // link annotations to pages that were not kept
    std::uint64_t unresolvedLinksRemoved = 0;  // link annotations whose destination does not exist
    std::uint64_t actionsRemoved = 0;          // other go-to actions to pages that were not kept
    std::uint64_t pageReferencesRemoved = 0, formReferencesRemoved = 0, structureReferencesRemoved = 0;
    std::uint64_t outlineItemsDropped = 0, namedDestinationsDropped = 0, formFieldsDropped = 0;
    std::uint64_t attachmentsDropped = 0, documentScriptsDropped = 0, articleBeadListsDropped = 0;
    std::uint64_t catalogEntriesDropped = 0;   // everything else at document level
    bool structureTreeDropped = false, pageLabelsDropped = false, openActionDropped = false;
    // Defects of the source.
    std::uint64_t missingObjects = 0;          // references to absent (or null) objects, written as null
    std::uint64_t missingPages = 0;            // page tree branches or pages that are absent, cyclic or repeated
    std::uint64_t replacedPageValues = 0;      // unusable MediaBox, CropBox, Rotate or Resources
    std::uint64_t damagedEncryptedStreams = 0; // AES data that is not whole blocks
};
struct Result {
    std::string code;    // empty on success
    std::string message;
    std::vector<std::byte> bytes;
    Statistics statistics;
    explicit operator bool() const noexcept { return code.empty(); }
};
// "1-3,7,10-": items counted from 1, in output order, repeats allowed; "5-2" descends.
[[nodiscard]] bool ParsePages(std::string_view, std::vector<PageRange>&);
[[nodiscard]] Result Rewrite(std::span<const std::byte>, const Operations&, const Limits& = {}) noexcept;
} // namespace arken::fmt::pdfx

void arken_fmt_pdfx_register(arken::file_conversion::v1::registry::Registry&);
