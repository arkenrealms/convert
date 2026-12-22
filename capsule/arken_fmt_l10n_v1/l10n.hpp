#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Translation files over the table model: gettext PO/POT and MO, XLIFF 1.x/2.x, .NET RESX,
// Apple .strings, Android strings.xml and ARB. Memory-only and bounded.
//
// Every reader returns a table with this header row, in this order:
//   key, source, target, context, comment, plural_index, flags
// Writers find columns by header name (ASCII case-insensitive, any order), ignore and count
// unknown columns, and fail with "missing_column" when a required one is absent. NOTES.md
// documents what each column holds per format.
namespace arken::fmt::l10n {
inline constexpr std::string_view revision = "arken-fmt-l10n-v1-r1";
namespace registry = arken::file_conversion::v1::registry;
using Table = arken::document::v1::tabular::Table;
using registry::Bytes;
using registry::Decoded;
using registry::Encoded;

// Limits::maximumItems bounds rows; Limits::maximumModelBytes bounds text plus a fixed
// per-row overhead. Every failure is typed; no reader returns a partial table.
[[nodiscard]] Decoded ReadPo(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadMo(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadXliff(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadResx(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadStrings(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadAndroid(Bytes, const registry::Limits& = {}) noexcept;
[[nodiscard]] Decoded ReadArb(Bytes, const registry::Limits& = {}) noexcept;

struct WriteOptions {
    std::string language;               // PO "Language", XLIFF target language, ARB "@@locale"; empty: from the table
    std::string sourceLanguage = "en";  // XLIFF only
    bool xliff2 = false;                // XLIFF 2.0 instead of 1.2
    bool utf16 = false;                 // .strings: UTF-16LE with BOM instead of UTF-8
};
[[nodiscard]] Encoded WritePo(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] Encoded WriteXliff(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] Encoded WriteResx(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] Encoded WriteStrings(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] Encoded WriteAndroid(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;
[[nodiscard]] Encoded WriteArb(const Table&, const WriteOptions& = {}, const registry::Limits& = {}) noexcept;

// Content signatures over a bounded prefix.
[[nodiscard]] bool LooksLikePo(Bytes);
[[nodiscard]] bool LooksLikeMo(Bytes);
[[nodiscard]] bool LooksLikeXliff(Bytes);
[[nodiscard]] bool LooksLikeResx(Bytes);
[[nodiscard]] bool LooksLikeStrings(Bytes);
[[nodiscard]] bool LooksLikeAndroid(Bytes);
[[nodiscard]] bool LooksLikeArb(Bytes);
} // namespace arken::fmt::l10n

// Registers po, mo, xliff, resx, strings, androidxml and arb.
void arken_fmt_l10n_register(arken::file_conversion::v1::registry::Registry&);
