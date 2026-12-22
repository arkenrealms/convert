#pragma once
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// YAML 1.2 (.yaml, .yml) <-> the ordered data model. Reading builds the tree from the event
// stream of the pinned libyaml parser; writing is a first-party deterministic block-style
// emitter. Memory-only and bounded; see NOTES.md for the exact profile.
namespace arken::fmt::yaml {
inline constexpr std::string_view revision = "arken-fmt-yaml-v1-r1";
using Value = arken::file_conversion::v1::models::Value;

enum class Error : std::uint32_t {
    none, source_limit, invalid_encoding, syntax_error, nesting_limit, item_limit, model_limit,
    directive_limit, undefined_alias, recursive_alias, invalid_merge, duplicate_key, complex_key,
    invalid_tagged_value, unsupported_tag, document_missing, invalid_options, allocation_failed,
    invalid_text, invalid_value, output_limit
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // the expanded tree, containers included
    std::uint64_t maximumItems = 1'000'000; // nodes in the stream; nodes after alias expansion; merged entries
    std::uint32_t maximumDepth = arken::file_conversion::v1::models::maximumValueDepth;
    std::uint32_t maximumDirectives = 64;   // %TAG/%YAML lines in one directive block
};
struct DecodeOptions {
    std::uint64_t document = 0;  // zero-based index in the stream
    bool allDocuments = false;   // an array holding every document
    bool yaml11Booleans = false; // plain yes/no/on/off are booleans
    bool mergeKeys = true;       // plain "<<" merges the referenced mapping(s)
    bool timestamps = false;     // plain YAML 1.1 timestamps become timestamps instead of text
    bool rejectUnknownTags = false;
};
// What a reader dropped or changed in the selected document(s).
struct DecodeCounts {
    std::uint64_t documents = 0; // in the whole stream
    std::uint64_t comments = 0;  // in the whole stream
    std::uint64_t aliases = 0, merges = 0, nonStringKeys = 0, unknownTags = 0, approximatedNumbers = 0;
};
struct DecodeResult {
    Error error = Error::none;
    std::uint64_t line = 0;     // 1-based source line of a failure, 0 when unknown
    std::string_view detail;    // static parser text for syntax_error
    Value value;
    DecodeCounts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    std::uint32_t indent = 2;  // 2..8 spaces per level
    bool stream = false;       // a top-level array becomes one document per element
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t binaryValues = 0; // written as !!binary
    std::uint64_t timesAsText = 0;  // times without a date have no YAML timestamp form
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(const Value&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::yaml

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_yaml_register(arken::file_conversion::v1::registry::Registry&);
