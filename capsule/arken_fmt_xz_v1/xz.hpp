#pragma once
#include "arken_format_contract_v1/registry.hpp"

// .xz streams and legacy .lzma ("LZMA_Alone") files. Memory-only, bounded, never throws. The
// archive model side (tar payload detection) is arken_fmt_tar_v1/tar.hpp.
namespace arken::fmt::xz {
inline constexpr std::string_view revision = "arken-fmt-xz-v1-r1";

enum class Container : std::uint8_t { xz, lzma };
enum class Error : std::uint32_t {
    none, source_limit, output_limit, expansion_limit, stream_limit, memory_limit, allocation_failed,
    not_xz, not_lzma, truncated, unsupported_stream_flags, unsupported_check, unsupported_filter,
    unsupported_properties, corrupt_data, checksum_mismatch, invalid_padding, trailing_data,
    invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // total over all streams
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumStreams = 1'000'000;
    // Codec working memory (dictionary plus less than 1 MiB of state), on top of the expanded
    // bytes. Reading fails above it; writing uses a smaller dictionary to stay below it.
    std::uint64_t maximumCodecMemoryBytes = 513ull * 1024 * 1024;
};
struct DecompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;   // streams concatenated
    std::uint64_t streams = 0;
    std::uint64_t paddingBytes = 0; // .xz stream padding between and after streams
    // Which integrity checks the .xz streams carried; .lzma files never carry one.
    bool usedCrc32 = false, usedCrc64 = false, usedSha256 = false, usedNone = false;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecompressResult Decompress(Container, std::span<const std::byte>, const Limits& = {}) noexcept;

struct CompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint32_t dictionaryBytes = 0;
    bool dictionaryReduced = false; // below what the preset and source size ask for, to respect maximumCodecMemoryBytes
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One stream, one thread: .xz has one LZMA2 block with CRC64, .lzma an unknown size with an end
// marker. `preset` is 0..9. The same input, preset and limits give the same bytes.
[[nodiscard]] CompressResult Compress(Container, std::span<const std::byte>, int preset = 6, const Limits& = {}) noexcept;

// True when the bytes start like the container. .lzma has no magic number, so its header fields
// must hold the values real encoders write.
[[nodiscard]] bool LooksLike(Container, std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::xz

// Registers the formats "xz" and "lzma", their decoders/encoders and samples.
void arken_fmt_xz_register(arken::file_conversion::v1::registry::Registry&);
