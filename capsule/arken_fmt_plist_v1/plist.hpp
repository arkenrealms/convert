#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Apple property lists over the ordered data value model: XML property lists and binary
// property lists (bplist00). Memory-only, bounded, deterministic, no third-party code.
namespace arken::fmt::plist {
inline constexpr std::string_view revision = "arken-fmt-plist-v1-r1";
using Value = arken::file_conversion::v1::models::Value;
using Member = arken::file_conversion::v1::models::Member;
using ValueKind = arken::file_conversion::v1::models::ValueKind;

// ERROR(identifier, message). The identifier is also the stable failure code.
#define ARKEN_FMT_PLIST_ERRORS(ERROR) \
    ERROR(source_limit, "The property list is larger than this conversion admits.") \
    ERROR(truncated, "The property list is truncated.") \
    ERROR(not_a_property_list, "The file is neither an XML nor a binary property list.") \
    ERROR(unsupported_variant, "Old-style (OpenStep text) and JSON property lists are not supported; only XML and binary ones are.") \
    ERROR(unsupported_version, "Only binary property lists of version bplist00 or bplist01 are supported.") \
    ERROR(unsupported_encoding, "The XML property list declares a text encoding other than UTF-8, UTF-16, UTF-32, US-ASCII or ISO-8859-1.") \
    ERROR(invalid_text, "The property list contains malformed text.") \
    ERROR(syntax_error, "The property list is not well-formed XML.") \
    ERROR(unknown_element, "The property list contains an element that property lists do not define.") \
    ERROR(unexpected_element, "An element appears where the property list structure does not allow it.") \
    ERROR(unexpected_text, "Text appears between property list elements.") \
    ERROR(unsupported_entity, "Only the five predefined XML entities and character references are supported.") \
    ERROR(empty_document, "The property list holds no value.") \
    ERROR(multiple_roots, "The property list holds more than one top-level value.") \
    ERROR(trailing_content, "Unexpected content follows the end of the property list.") \
    ERROR(missing_key, "A dictionary value has no key.") \
    ERROR(missing_value, "A dictionary key has no value.") \
    ERROR(duplicate_name, "A dictionary repeats a key; the duplicate_keys option can keep the first or the last one.") \
    ERROR(invalid_integer, "An integer is malformed.") \
    ERROR(integer_range, "An integer does not fit in 64 bits.") \
    ERROR(invalid_real, "A real number is malformed.") \
    ERROR(real_range, "A real number is outside the range of a double.") \
    ERROR(invalid_date, "A date is malformed.") \
    ERROR(date_range, "A date is outside the years 0000 to 9999.") \
    ERROR(invalid_base64, "A data element is not valid base64.") \
    ERROR(invalid_trailer, "The binary property list trailer is inconsistent with the file.") \
    ERROR(invalid_offset, "A binary property list object lies outside the object area.") \
    ERROR(invalid_reference, "A binary property list refers to an object that does not exist.") \
    ERROR(invalid_object, "A binary property list object is malformed.") \
    ERROR(unsupported_object, "The binary property list uses an object type that property lists do not define.") \
    ERROR(cyclic_reference, "A binary property list container contains itself.") \
    ERROR(non_text_key, "A dictionary key is not a string.") \
    ERROR(lone_surrogate, "A UTF-16 string contains half a surrogate pair; lone_surrogates=replace substitutes U+FFFD.") \
    ERROR(depth_limit, "The values are nested more deeply than this conversion admits.") \
    ERROR(item_limit, "The property list holds more values than this conversion admits.") \
    ERROR(model_limit, "The decoded property list needs more memory than this conversion admits.") \
    ERROR(output_limit, "The property list output is larger than this conversion admits.") \
    ERROR(null_value, "A property list has no null value; the null_values option can omit it or write an empty string.") \
    ERROR(control_character, "XML cannot carry control characters; use format=binary, or control_characters=raw as Apple's writer does.") \
    ERROR(invalid_model, "The values to write are inconsistent.") \
    ERROR(allocation_failed, "The conversion ran out of memory.")

enum class Error : std::uint32_t {
    none,
#define ARKEN_FMT_PLIST_ENUM(id, message) id,
    ARKEN_FMT_PLIST_ERRORS(ARKEN_FMT_PLIST_ENUM)
#undef ARKEN_FMT_PLIST_ENUM
};
enum class Flavour : std::uint8_t { xml, binary };
// What to do when a dictionary repeats a key. first/last keep one value at the position of the
// first occurrence and count the others.
enum class DuplicateNames : std::uint8_t { reject, keepFirst, keepLast };
// keep: a binary property list has a null object; an XML one does not, so there it is a failure.
enum class NullValues : std::uint8_t { keep, omit, emptyText };

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // value nodes at their allocated capacity, plus text and bytes
    std::uint64_t maximumNodes = 1'000'000;                 // every value, containers included; shared objects count each time
    std::uint32_t maximumDepth = arken::file_conversion::v1::models::maximumValueDepth; // containers; clamped to 256
};
struct ReadOptions {
    DuplicateNames duplicateNames = DuplicateNames::reject;
    bool replaceLoneSurrogates = false; // binary UTF-16 strings; false: typed failure
};
struct ReadStatistics {
    Flavour flavour = Flavour::xml;
    std::string_view encoding;             // xml only
    std::uint64_t values = 0;              // nodes
    std::uint32_t depth = 0;               // deepest container nesting
    std::uint64_t duplicateNames = 0;      // members dropped by keepFirst/keepLast
    // XML
    std::uint64_t comments = 0;            // skipped, never carried
    std::uint64_t instructions = 0;        // processing instructions skipped
    std::uint64_t attributes = 0;          // skipped, other than <plist version>
    bool internalSubset = false;           // a DTD inside the DOCTYPE was skipped
    std::uint64_t controlCharacters = 0;   // outside XML 1.0 but accepted, as by Apple's reader
    std::uint64_t realsRounded = 0;        // more than 17 significant digits
    std::uint64_t realsUnderflowed = 0;    // nonzero literals that became zero
    std::uint64_t paddingRepaired = 0;     // base64 with missing or excess padding, all digits kept
    std::uint64_t datesCompleted = 0;      // shortened forms such as 2026-01-31Z
    std::uint64_t datesRounded = 0;        // both flavours: finer than a nanosecond
    // Binary
    std::uint64_t sets = 0;                // held as arrays
    std::uint64_t uids = 0;                // held as {"CF$UID": n}
    std::uint64_t mislabelledStrings = 0;  // UTF-8 stored as an ASCII string, read as UTF-8
    std::uint64_t loneSurrogates = 0;      // replaced by U+FFFD
    std::uint64_t unreferencedObjects = 0; // never reached from the top object
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t line = 0, column = 0;  // XML: 1-based position of the failure, 0 when it has none
    std::optional<std::uint64_t> offset; // binary: byte offset of the failure
    Value value;                         // null on failure
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteOptions {
    Flavour flavour = Flavour::xml;
    NullValues nullValues = NullValues::keep;
    bool sortKeys = false;             // by code point, at every level
    bool rawControlCharacters = false; // XML: write U+0001..U+001F as they are instead of failing
};
struct WriteResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t objects = 0;          // binary only: size of the object table
    std::uint64_t uids = 0;             // binary only: {"CF$UID": n} written as UID objects
    std::uint64_t nullsOmitted = 0, nullsAsText = 0;
    std::uint64_t dateFractions = 0;    // XML only: fractions of a second dropped
    std::uint64_t datesRounded = 0;     // binary only: finer than the double it is stored in
    std::uint64_t datesAssumedUtc = 0;  // the model held a date or time without an offset
    std::uint64_t timestampsAsText = 0; // bare times and others that are not a point in time
    std::uint64_t controlCharacters = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Detects the flavour from the content.
[[nodiscard]] ReadResult Read(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult Write(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::plist

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_plist_register(arken::file_conversion::v1::registry::Registry&);
