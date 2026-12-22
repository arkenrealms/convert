#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/models/archive.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Outlook message files (.msg, [MS-OXMSG]): MAPI properties stored in a compound file.
// Read-only, memory-only, bounded. Failures are typed: see NOTES.md for every code.
namespace arken::fmt::msg {
inline constexpr std::string_view revision = "arken-fmt-msg-v1-r1";
using Bytes = std::span<const std::byte>;
using Failure = arken::file_conversion::v1::registry::Failure;
using Report = arken::file_conversion::v1::registry::Report;

struct Limits {
    std::uint64_t maximumSourceBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // every stream read plus the text and blocks built from them
    std::uint64_t maximumItems = 1'000'000;                 // recipients, attachments and blocks
    std::uint32_t maximumEmbeddedDepth = 16;                // messages inside messages
};
// Which stored body becomes the text. automatic: the first that holds visible text of plain,
// HTML, RTF. An explicit choice that the message does not store is a typed failure.
enum class BodyChoice : std::uint8_t { automatic, plain, html, rtf };
struct DocumentOptions {
    BodyChoice body = BodyChoice::automatic;
};
struct ArchiveOptions {
    BodyChoice body = BodyChoice::automatic;
    bool allBodies = false; // also body.html (as stored) and body.rtf (decompressed) when present
};
struct DocumentResult {
    std::optional<Failure> failure;
    arken::document::v1::Document document;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct ArchiveResult {
    std::optional<Failure> failure;
    arken::file_conversion::v1::models::Archive archive;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct TextResult {
    std::optional<Failure> failure;
    std::string text;
    explicit operator bool() const noexcept { return !failure; }
};

// True for a compound file that holds a message property stream.
[[nodiscard]] bool IsMessage(Bytes) noexcept;
[[nodiscard]] DocumentResult ToDocument(Bytes, const DocumentOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] ArchiveResult ToArchive(Bytes, const ArchiveOptions& = {}, const Limits& = {}) noexcept;

// PidTagRtfCompressed ([MS-OXRTFCP]): LZFu or stored, checksum verified.
[[nodiscard]] TextResult DecompressRtf(Bytes, std::uint64_t maximumBytes) noexcept;
} // namespace arken::fmt::msg

// Registers the format, its document and archive decoders and its samples.
void arken_fmt_msg_register(arken::file_conversion::v1::registry::Registry&);
