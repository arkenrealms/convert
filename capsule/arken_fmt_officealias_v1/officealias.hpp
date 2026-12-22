#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Office file variants that carry the content of a built-in format under their own
// extension: macro-enabled and template OOXML packages, OpenDocument templates and flat
// (single XML file) OpenDocument. The built-in extractors of arken_document_extraction_v1
// do the reading; this capsule adapts the container in memory where they refuse it, and
// reports what the variant holds besides its content. Macros are never read or executed.
// Memory-only, bounded, deterministic.
namespace arken::fmt::officealias {
inline constexpr std::string_view revision = "arken-fmt-officealias-v1-r1";
namespace registry = arken::file_conversion::v1::registry;
using Bytes = std::span<const std::byte>;

enum class Application : std::uint8_t { word, excel, powerpoint };
enum class Container : std::uint8_t { ooxml, odf_template, flat_odf };
struct Variant {
    std::string_view id, name, mediaType;
    Application application;
    Container container;
    bool macroEnabled, isTemplate;
};
// Every format this capsule registers, in registration order.
[[nodiscard]] const std::array<Variant, 17>& Variants() noexcept;
[[nodiscard]] const Variant* FindVariant(std::string_view id) noexcept;

// What an OOXML package is and what the extractors leave out, from its ZIP directory and
// [Content_Types].xml only. No other member is opened.
struct PackageFacts {
    std::string packageType;              // "docm", "dotx", ..., "addin"; empty when the main part is of another kind
    std::uint64_t macroParts = 0;         // VBA project and data parts, Excel 4 macro sheets
    std::uint64_t vbaProjectBytes = 0;    // declared expanded size of the VBA project parts
    std::uint64_t headersFooters = 0, notes = 0, comments = 0, media = 0, charts = 0, embeddings = 0;
    std::uint64_t glossaries = 0;         // Word building blocks
    std::uint64_t slideLayouts = 0, slideMasters = 0;
};
struct Inspection {
    std::optional<registry::Failure> failure;
    PackageFacts facts;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] Inspection InspectPackage(Bytes, Application) noexcept;

struct Adapted {
    std::optional<registry::Failure> failure;
    std::vector<std::byte> bytes;
    std::uint64_t moduleSheets = 0; // Excel sheet entries without a part (Excel 95 module sheets), removed
    explicit operator bool() const noexcept { return !failure; }
};
// The same package as the extractors accept it: the main part's macro-enabled content type
// becomes the plain one, the VBA members leave the directory and workbook entries that name no
// part (Excel 95 module sheets, which the extractor refuses) are removed. Every other member keeps
// its bytes, headers and CRC, so the extractor's own checks still apply to all of them.
[[nodiscard]] Adapted AdaptMacroPackage(Bytes, Application) noexcept;

struct FlatFacts {
    std::string mediaType;                // office:mimetype as declared; empty when absent
    std::uint64_t macroModules = 0;       // embedded Basic or script modules, inline scripts and script fields, removed unread
    std::uint64_t binaryObjects = 0;      // office:binary-data elements (pictures, OLE objects), removed
    std::uint64_t binaryTextBytes = 0;    // their base64 text
    std::uint64_t headersFooters = 0;     // non-empty master-page headers and footers, not extracted
    std::uint64_t frames = 0, annotations = 0; // inside the body
    std::uint64_t repairedCells = 0;      // see Flattener::repairCell: typed cells LibreOffice reads but the extractor refuses
    std::uint64_t contentControls = 0;    // loext:content-control tags removed around their text, which stays
};
struct Wrapped {
    std::optional<registry::Failure> failure;
    std::vector<std::byte> bytes;         // a stored-ZIP OpenDocument package
    FlatFacts facts;
    explicit operator bool() const noexcept { return !failure; }
};
// bindKnownPrefixes declares the conventional OpenDocument prefixes the root leaves undeclared,
// for files that LibreOffice opens although they are not namespace-well-formed.
[[nodiscard]] Wrapped WrapFlat(Bytes, Application, bool bindKnownPrefixes = false) noexcept;

// Extension check on content: the exact variant for packages and OpenDocument templates,
// the root element and media type for flat files.
[[nodiscard]] bool Sniff(Bytes, const Variant&) noexcept;

// Full decode to the model of the variant's base format (document or table).
[[nodiscard]] registry::Decoded Decode(const Variant&, Bytes, const registry::Options&, const registry::Limits&);
[[nodiscard]] std::vector<registry::Sample> Samples();
}
