#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Binary serialisation formats over the ordered data tree: MessagePack, CBOR (RFC 8949)
// and BSON. Memory-only, bounded and deterministic; see NOTES.md for the profile.
//
// Types the tree has no kind for are carried as small objects that the matching writer
// turns back into the original type:
//   MessagePack  {$ext: type, data: bytes}
//   CBOR         {$tag: number, value: item}   {$simple: number}
//   BSON         {$oid}, {$binary, subType}, {$regularExpression: {pattern, options}}, {$timestamp: {t, i}},
//                {$code[, $scope]}, {$symbol}, {$dbPointer: {$ref, $id}}, {$minKey: 1}, {$maxKey: 1},
//                {$date: milliseconds} beyond year 9999, {$numberDecimal} by option
namespace arken::fmt::binser {
inline constexpr std::string_view revision = "arken-fmt-binser-v1-r1";
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using Bytes = std::span<const std::byte>;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000;                // values, map keys included when they are not text
    std::uint32_t maximumDepth = models::maximumValueDepth; // nested containers, tags and carrier objects
};
// Several top-level values in one file (MessagePack streams, CBOR sequences, mongodump files).
enum class Sequence : std::uint8_t { reject, automatic, array };
enum class Duplicates : std::uint8_t { reject, first, last };
enum class Tags : std::uint8_t { keep, drop, reject };
struct ReadOptions {
    Sequence sequence = Sequence::reject;
    Duplicates duplicates = Duplicates::reject;
    bool rejectNonTextKeys = false;  // otherwise they become text and are counted
    bool invalidTextAsBytes = false; // MessagePack only: pre-2013 "raw" strings that are not UTF-8
    Tags tags = Tags::keep;          // CBOR only: tags without a counterpart in the tree
    bool bignumsAsTags = false;      // CBOR only: {$tag, value} instead of decimal text beyond 64 bits
    bool decimalsAsObjects = false;  // BSON only: {$numberDecimal: text} instead of text
};
enum class Root : std::uint8_t { reject, wrap, sequence };
struct WriteOptions {
    bool extendedTypes = true;      // recognise this format's carrier objects
    bool smallestFloats = false;    // MessagePack: float 32 when exact
    bool epochTimestamps = false;   // CBOR: tag 1 instead of tag 0
    bool sourceKeyOrder = false;    // CBOR: keep the source order instead of the deterministic one
    Root root = Root::reject;       // BSON: what to do with a top level that is not an object
    bool int64Only = false;         // BSON: never narrow to int32
    bool unsignedAsDecimal = false; // BSON: integers above INT64_MAX as decimal128
};
struct ReadResult {
    std::optional<registry::Failure> failure;
    models::Value value;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct WriteResult {
    std::optional<registry::Failure> failure;
    std::vector<std::byte> bytes;
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] ReadResult ReadMsgpack(Bytes, const ReadOptions& = {}, const Limits& = {});
[[nodiscard]] ReadResult ReadCbor(Bytes, const ReadOptions& = {}, const Limits& = {});
[[nodiscard]] ReadResult ReadBson(Bytes, const ReadOptions& = {}, const Limits& = {});
[[nodiscard]] WriteResult WriteMsgpack(const models::Value&, const WriteOptions& = {}, const Limits& = {});
[[nodiscard]] WriteResult WriteCbor(const models::Value&, const WriteOptions& = {}, const Limits& = {});
[[nodiscard]] WriteResult WriteBson(const models::Value&, const WriteOptions& = {}, const Limits& = {});

// Structural checks without building a tree. None of the formats has a mandatory signature, so
// these ask for a container at the top and a walk that ends exactly at the end of the file.
[[nodiscard]] bool SniffMsgpack(Bytes);
[[nodiscard]] bool SniffCbor(Bytes);
[[nodiscard]] bool SniffBson(Bytes);
} // namespace arken::fmt::binser

// Registers msgpack, cbor and bson with their readers, writers and samples.
void arken_fmt_binser_register(arken::file_conversion::v1::registry::Registry&);
