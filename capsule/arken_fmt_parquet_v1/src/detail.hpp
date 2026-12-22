#pragma once
#include "arken_fmt_parquet_v1/parquet.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::parquet::detail {
using Bytes = std::span<const std::uint8_t>;

// Internal failure, caught only by Decode().
struct Stop {
    Error error;
    std::string detail;
};
[[noreturn]] void Raise(Error error, std::string detail = {});

inline std::uint32_t Le32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
inline std::uint64_t Le64(const std::uint8_t* p) noexcept { return Le32(p) | (std::uint64_t(Le32(p + 4)) << 32); }
// Unsigned LEB128 of at most ten bytes that advances `at`; false when truncated or over 64 bits.
[[nodiscard]] bool Varint(Bytes data, std::size_t& at, std::uint64_t& value) noexcept;
[[nodiscard]] inline std::int64_t ZigZag(std::uint64_t v) noexcept {
    return static_cast<std::int64_t>((v >> 1) ^ (~(v & 1) + 1));
}

enum class Physical : std::uint8_t { boolean, int32, int64, int96, float32, float64, byte_array, fixed };
enum class Repetition : std::uint8_t { required, optional, repeated };
enum class Logical : std::uint8_t {
    none, string, json, decimal, date, time, timestamp, integer, uuid, float16, interval,
    binary,  // BSON, GEOMETRY, GEOGRAPHY: documented binary payloads
    ignored  // unknown, or incompatible with the physical type
};
struct Annotation {
    Logical kind = Logical::none;
    std::int64_t scale = 0, precision = 0;
    unsigned fraction = 0; // decimal digits of the second: 3, 6 or 9
    bool utc = false;
    unsigned bits = 0;     // integer width
    bool isSigned = true;
};
struct SchemaElement {
    std::string_view name;
    std::optional<std::int32_t> type, typeLength, repetition, children, converted, scale, precision;
    Annotation logical; // from the logicalType union only
};
struct ColumnChunk {
    bool hasMetadata = false, external = false, encrypted = false;
    std::int32_t type = -1, codec = -1;
    std::uint32_t pathParts = 0;
    std::string_view path; // first part of path_in_schema
    std::int64_t values = -1, compressedBytes = -1, dataOffset = -1, dictionaryOffset = -1;
};
struct RowGroup {
    std::int64_t rows = -1;
    std::vector<ColumnChunk> chunks;
};
struct FileMetadata {
    std::vector<SchemaElement> schema;
    std::vector<RowGroup> rowGroups;
    std::int64_t rows = -1;
    std::uint64_t keyValues = 0;
    std::string_view createdBy;
    bool encrypted = false;
};
struct PageHeader {
    std::int32_t type = -1, uncompressed = -1, compressed = -1;
    std::optional<std::uint32_t> crc;
    bool hasBody = false; // the header structure that matches `type` was present
    std::int32_t values = -1, encoding = -1, definitionEncoding = -1;
    std::int32_t nulls = -1, rows = -1, definitionBytes = -1, repetitionBytes = -1;
    bool isCompressed = true;
};
[[nodiscard]] FileMetadata ParseMetadata(Bytes footer, const Limits&);
// Parses one page header at the start of `data` and returns its size through `size`.
[[nodiscard]] PageHeader ParsePageHeader(Bytes data, std::size_t& size);

// Total uncompressed bytes one conversion may produce.
class Budget {
public:
    explicit Budget(std::uint64_t maximum) noexcept : left_(maximum) {}
    void charge(std::uint64_t bytes) {
        if (bytes > left_) Raise(Error::expansion_limit);
        left_ -= bytes;
    }
private:
    std::uint64_t left_;
};

[[nodiscard]] std::string_view CodecName(std::int32_t codec) noexcept;
// Expands `input` to exactly `expected` bytes in `output`. Codec 1 is Snappy, 2 is GZIP.
void DecompressSnappy(Bytes input, std::size_t expected, std::vector<std::uint8_t>& output);
void DecompressGzip(Bytes input, std::size_t expected, std::vector<std::uint8_t>& output);
[[nodiscard]] std::uint32_t Crc32(Bytes) noexcept;

// Decoded values of one page: `count` cells of `width` bytes, or byte strings when width is 0.
// Values may point into the page buffer they were decoded from.
struct Values {
    std::size_t count = 0, width = 0;
    std::vector<std::uint8_t> storage;
    Bytes fixed;
    std::vector<Bytes> strings;
    [[nodiscard]] Bytes at(std::size_t i) const noexcept { return width ? fixed.subspan(i * width, width) : strings[i]; }
};
[[nodiscard]] std::string EncodingName(std::int32_t encoding);
[[nodiscard]] std::string_view PhysicalName(Physical) noexcept;
[[nodiscard]] std::size_t PhysicalWidth(Physical, std::size_t fixedLength) noexcept; // 0: byte array; boolean: 1
void DecodeValues(std::int32_t encoding, Physical, std::size_t fixedLength, Bytes data, std::size_t count, Values&, Budget&);
// RLE / bit-packed hybrid: appends exactly `count` values of `width` (0..32) bits.
void DecodeHybrid(Bytes data, unsigned width, std::size_t count, std::vector<std::uint32_t>& out);

struct Column {
    std::string label;       // sanitized name for messages
    std::string_view name;
    Physical type = Physical::boolean;
    std::size_t fixedLength = 0;
    bool optional = false;
    Annotation annotation;
    bool deferredBinary = false; // decide text or hexadecimal once every value is known
};
[[nodiscard]] bool ValidUtf8(Bytes) noexcept;
[[nodiscard]] bool PrintableUtf8(Bytes) noexcept;
[[nodiscard]] std::string Hex(Bytes);
[[nodiscard]] std::string Base64(Bytes);
void Render(const Column&, Bytes value, const Options&, std::uint64_t maximumCellBytes, TableCell&, ReadReport&);
} // namespace arken::fmt::parquet::detail
