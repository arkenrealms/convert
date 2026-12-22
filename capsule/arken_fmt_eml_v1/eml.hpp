#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Internet email messages (RFC 5322 + MIME, .eml) and mbox mailboxes (.mbox). Memory-only,
// bounded, deterministic. Nothing is decrypted, verified, fetched or executed.
namespace arken::fmt::eml {
inline constexpr std::string_view revision = "arken-fmt-eml-v1-r1";
using Bytes = std::span<const std::byte>;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // decoded parts plus the text model built from them
    std::uint64_t maximumParts = 10'000;            // MIME parts of one message, containers included
    std::uint64_t maximumMessages = 1'000'000;      // messages of one mbox
    std::uint64_t maximumBlocks = 1'000'000;        // document blocks
    std::uint32_t maximumDepth = 32;                // nested multipart containers
    std::uint32_t maximumHeaderBytes = 1024 * 1024; // header block of one part
    std::uint32_t maximumHeaders = 10'000;          // header fields of one part
    std::uint32_t maximumParameters = 256;          // parameters of one header field
};
struct Options {
    // Accept what the strict profile rejects: undecodable charsets (non-ASCII bytes become
    // U+FFFD), damaged transfer encodings, a missing closing boundary. Every repair is counted
    // and the report says lossy_output=true.
    bool lossy = false;
    bool preferHtml = false; // document only: show the HTML alternative instead of the plain one
};
struct DocumentResult {
    std::optional<arken::file_conversion::v1::registry::Failure> failure;
    arken::document::v1::Document document;
    arken::file_conversion::v1::registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct ArchiveResult {
    std::optional<arken::file_conversion::v1::registry::Failure> failure;
    arken::file_conversion::v1::models::Archive archive;
    arken::file_conversion::v1::registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
// Subject heading, header table, body, attachment table.
[[nodiscard]] DocumentResult ReadDocument(Bytes, const Options& = {}, const Limits& = {});
// headers.txt, body.txt and/or body.html, then every other part as a file.
[[nodiscard]] ArchiveResult ReadArchive(Bytes, const Options& = {}, const Limits& = {});
// One numbered .eml entry per message. unescapeFrom removes one '>' from ">From " lines.
[[nodiscard]] ArchiveResult ReadMbox(Bytes, bool unescapeFrom = true, const Limits& = {});
[[nodiscard]] bool LooksLikeMessage(Bytes) noexcept;
[[nodiscard]] bool LooksLikeMbox(Bytes) noexcept;
} // namespace arken::fmt::eml

// Registers the formats "eml" and "mbox", their decoders and samples.
void arken_fmt_eml_register(arken::file_conversion::v1::registry::Registry&);
