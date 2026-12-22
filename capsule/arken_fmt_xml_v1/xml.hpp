#pragma once
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Generic XML 1.0: a bounded reader, a deterministic writer and a documented mapping to the
// "data" model. Memory-only. No DTD processing: an internal subset is rejected and an external
// one is never resolved, so entity expansion cannot happen. See NOTES.md for the mapping.
namespace arken::fmt::xml {
inline constexpr std::string_view revision = "arken-fmt-xml-v1-r1";
namespace models = arken::file_conversion::v1::models;
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none, source_limit, truncated, not_xml, malformed, mismatched_tag, duplicate_attribute, invalid_name,
    invalid_character, invalid_encoding, unsupported_encoding, encoding_mismatch, unsupported_version,
    dtd_internal_subset, undefined_entity, depth_limit, attribute_limit, name_limit, item_limit, model_limit,
    output_limit, name_collision, invalid_options, missing_root, unrepresentable_name,
    unrepresentable_character, unsupported_value, invalid_model
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024; // never more than 512 MiB
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // parsed document plus value tree
    std::uint64_t maximumItems = 1'000'000; // elements + attributes + text runs + comments + instructions
    std::uint32_t maximumDepth = 256;       // nested elements; also bounds the value tree
    std::uint32_t maximumAttributes = 1024; // per element
    std::uint32_t maximumNameBytes = 1024;
};
struct Failure {
    Error error = Error::none;
    std::uint64_t line = 0; // 1-based source line, 0 when it does not apply
};

struct ReadOptions {
    std::string attributePrefix = "@";
    std::string textKey = "#text";
    std::vector<std::string> alwaysArray; // element names (as written, with prefix)
    bool preserveWhitespace = false;      // keep whitespace-only text between elements
    bool preserveOrder = false;           // use #mixed when grouping repeated names would reorder children
};
struct WriteOptions {
    std::string attributePrefix = "@";
    std::string textKey = "#text";
    std::string root;            // wraps the whole tree when not empty
    std::string itemName = "item"; // element for items of arrays that have no name of their own
    bool encodeNames = false;    // write names XML cannot hold as _xHHHH_ instead of failing
    std::uint32_t indent = 2;    // 0 = one line
    bool declaration = true;
};
struct ReformatOptions {
    std::uint32_t indent = 2;
    bool declaration = true;
    bool dropComments = false;
};
// The member that keeps the order of mixed content. Not configurable.
inline constexpr std::string_view mixedKey = "#mixed";

struct Statistics {
    std::string encoding;     // of the source: UTF-8, UTF-16LE, UTF-16BE, US-ASCII, ISO-8859-1 or windows-1252
    std::string version;      // of the source
    std::uint64_t elements = 0, attributes = 0, comments = 0, instructions = 0, cdataSections = 0;
    std::uint64_t whitespaceDropped = 0;  // whitespace-only runs between tags treated as formatting
    std::uint64_t mixedElements = 0;
    std::uint64_t reorderedElements = 0;  // interleaved siblings grouped by name: their relative order is lost
    std::uint64_t undeclaredPrefixes = 0; // element or attribute names whose prefix no xmlns: declares
    bool doctype = false;
    // writer
    std::uint64_t typedScalars = 0;       // booleans, numbers and timestamps written as text
    std::uint64_t nulls = 0, emptyArrays = 0, emptyObjects = 0, base64Values = 0, unnamedArrays = 0, encodedNames = 0;
    std::uint64_t singleItemArrays = 0;   // written as one plain element: reads back as an array only with always_array
};
struct ReadResult {
    Failure failure;
    models::Value value;
    Statistics statistics;
    explicit operator bool() const noexcept { return failure.error == Error::none; }
};
struct WriteResult {
    Failure failure;
    std::vector<std::byte> bytes;
    Statistics statistics;
    explicit operator bool() const noexcept { return failure.error == Error::none; }
};
[[nodiscard]] ReadResult Decode(Bytes, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult Encode(const models::Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;
// Pretty-prints or minifies without the model: comments, processing instructions, CDATA sections,
// the document type name and external identifier, and sibling order are all kept.
[[nodiscard]] WriteResult Reformat(Bytes, const ReformatOptions& = {}, const Limits& = {}) noexcept;
// True for an XML declaration followed by a root element that no dedicated format claims.
[[nodiscard]] bool Sniff(Bytes) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string ErrorMessage(const Failure&);
} // namespace arken::fmt::xml

// Registers the format, its codecs, the xml -> xml transcoder and samples.
void arken_fmt_xml_register(arken::file_conversion::v1::registry::Registry&);
