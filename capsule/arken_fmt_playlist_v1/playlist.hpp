#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Playlists and cue sheets over the table model: M3U/M3U8, PLS, XSPF, WPL, ASX and CUE.
// Memory-only and bounded. Locations are data: they are never opened, resolved, decoded
// or normalised. See NOTES.md for the profile of each format.
//
// Table layout. The first row is always the header:
//   location | title | artist | album | duration_seconds                             every format
//   location | title | artist | album | duration_seconds | track | index_time | file   CUE
// duration_seconds is a plain decimal number, empty when unknown; index_time is mm:ss:ff
// (minutes, seconds, frames of 1/75 s). Writers find columns by header name (ASCII
// case-insensitive, any order) and require only `location`.
namespace arken::fmt::playlist {
inline constexpr std::string_view revision = "arken-fmt-playlist-v1-r1";
namespace registry = arken::file_conversion::v1::registry;
using Table = arken::document::v1::tabular::Table;

enum class Format : std::uint32_t { m3u, pls, xspf, wpl, asx, cue };
enum class Encoding : std::uint32_t { automatic, utf8, windows1252 };

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumEntries = 250'000;        // read: tracks; written: data rows
    std::uint64_t maximumFieldBytes = 64ull * 1024; // one location, title, ...
};
struct DecodeOptions {
    Encoding encoding = Encoding::automatic; // M3U, PLS and CUE only
    bool splitArtist = true;                 // M3U and PLS: "artist - title" display names
};
struct EncodeOptions {
    std::string playlistTitle; // every format but PLS, which has no place for it
    bool extended = true;      // M3U: false writes bare locations
};
// The model of a successful result is a kind::table holding a Table.
[[nodiscard]] registry::Decoded Decode(Format, std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] registry::Encoded Encode(Format, const Table&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
// Cheap signature check over a bounded prefix.
[[nodiscard]] bool Sniff(Format, std::span<const std::byte>) noexcept;
} // namespace arken::fmt::playlist

void arken_fmt_playlist_register(arken::file_conversion::v1::registry::Registry&);
