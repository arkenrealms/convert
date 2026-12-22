#pragma once
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Bibliographic references: BibTeX/BibLaTeX, RIS, CSL-JSON, EndNote XML and MEDLINE (PubMed)
// over one shape of the "data" model: an array of CSL-JSON items (id, type, title, author as
// name objects, issued as date-parts, container-title, ...). Source fields without a CSL
// variable are kept in the item's "custom" object under "<format>:<field>". Memory-only, bounded.
namespace arken::fmt::biblio {
inline constexpr std::string_view revision = "arken-fmt-biblio-v1-r1";
using Bytes = std::span<const std::byte>;
using Value = arken::file_conversion::v1::models::Value;
using Failure = arken::file_conversion::v1::registry::Failure;
using Report = arken::file_conversion::v1::registry::Report;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // values, text and expanded macros
    std::uint64_t maximumItems = 1'000'000;                 // model values
    std::uint64_t maximumEntries = 200'000;                 // references
    std::uint64_t maximumFieldBytes = 8ull * 1024 * 1024;   // one field after macro expansion
    std::uint32_t maximumFieldsPerEntry = 1000;             // distinct fields of one BibTeX entry
    std::uint32_t maximumDepth = 64;                        // braces, JSON values, XML elements
};
struct ReadResult {
    std::optional<Failure> failure;
    Value items; // array of CSL-JSON items
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct WriteResult {
    std::optional<Failure> failure;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct BibtexReadOptions {
    bool keepCaseProtection = false; // {Braced} words become <span class="nocase">Braced</span>
};
struct BibtexWriteOptions {
    bool biblatex = false;   // BibLaTeX entry and field names (date, journaltitle, location, report, ...)
    bool ascii = true;       // TeX commands for non-ASCII characters that have one
    bool protectCase = true; // brace title words with capitals after the first letter
};
[[nodiscard]] ReadResult ReadBibtex(Bytes, const BibtexReadOptions& = {}, const Limits& = {});
[[nodiscard]] ReadResult ReadRis(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadCslJson(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadEndnoteXml(Bytes, const Limits& = {});
[[nodiscard]] ReadResult ReadMedline(Bytes, const Limits& = {});
// The writers accept any data model shaped like CSL-JSON: an array of items, one item, or an
// object holding the array as "references" or "items". It is validated and normalised first.
[[nodiscard]] WriteResult WriteBibtex(const Value&, const BibtexWriteOptions& = {}, const Limits& = {});
[[nodiscard]] WriteResult WriteRis(const Value&, const Limits& = {});
[[nodiscard]] WriteResult WriteCslJson(const Value&, const Limits& = {});
} // namespace arken::fmt::biblio

// Registers bibtex, ris, csljson, endnotexml and medline with the converter's registry.
void arken_fmt_biblio_register(arken::file_conversion::v1::registry::Registry&);
