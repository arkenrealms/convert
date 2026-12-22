#pragma once
#include "arken_fmt_matroska_v1/matroska.hpp"
#include <cstring>
#include <vector>

namespace arken::fmt::matroska::detail {
using Bytes = std::span<const std::byte>;
inline std::uint8_t U8(Bytes b, std::size_t p) noexcept { return std::to_integer<std::uint8_t>(b[p]); }
inline std::uint32_t Le16(Bytes b, std::size_t p) noexcept { return std::uint32_t(U8(b, p)) | (std::uint32_t(U8(b, p + 1)) << 8); }
inline std::uint32_t Le32(Bytes b, std::size_t p) noexcept { return Le16(b, p) | (Le16(b, p + 2) << 16); }
inline std::uint32_t Be16(Bytes b, std::size_t p) noexcept { return (std::uint32_t(U8(b, p)) << 8) | U8(b, p + 1); }
inline std::uint32_t Be24(Bytes b, std::size_t p) noexcept { return (Be16(b, p) << 8) | U8(b, p + 2); }
inline std::uint32_t Be32(Bytes b, std::size_t p) noexcept { return (Be16(b, p) << 16) | Be16(b, p + 2); }

// One codec frame of the selected track, after lacing and content decoding.
struct Frame {
    std::uint64_t offset = 0; // into Track::data
    std::uint32_t size = 0;
    std::uint32_t block = 0;
};
struct Block {
    std::int64_t timestamp = 0;      // in units of the segment's timestamp scale
    std::int64_t discardNanoseconds = 0;
    std::uint64_t decoded = 0;       // sample frames this block decoded to
};
struct Track {
    std::string codecId;
    std::vector<std::byte> codecPrivate;
    double samplingFrequency = 8000.0;
    std::uint64_t channels = 1, bitDepth = 0;
    std::uint64_t codecDelay = 0;    // nanoseconds
    bool hasCodecDelay = false;
    Bytes data;                      // the source, or the expanded copy
    std::vector<Frame> frames;
    std::vector<Block> blocks;
};
struct Context {
    Track track;
    const Limits& limits;
    DecodeResult& result;
    std::uint64_t leading = 0;       // sample frames to remove at the start
    Bytes frame(const Frame& f) const { return track.data.subspan(std::size_t(f.offset), f.size); }
    Error fail(Error error, std::string detail = {}) {
        result.detail = std::move(detail);
        return error;
    }
    // Rejects unusable stream parameters before anything is decoded.
    Error start(std::uint64_t rate, std::uint64_t channels, std::uint32_t bits);
    // Grows the sample buffer by `frames` for `block`, within the budget.
    Error grow(std::uint32_t block, std::uint64_t frames, std::int32_t*& out);
};
// Typed rejection of codecs outside the profile, before any cluster is read.
Error CheckCodec(Context&);
// Selects the codec by codec id; fills result.audio with every decoded sample and the
// per-block counts. Trimming is the caller's.
Error DecodeTrack(Context&);
// ns * rate / 1e9 rounded to nearest, saturated to `cap`.
std::uint64_t SamplesOf(std::uint64_t nanoseconds, std::uint32_t rate, std::uint64_t cap) noexcept;
// Walks the codebooks of a Vorbis setup header and rejects those whose tables would be
// unreasonably large, before libvorbis allocates them.
bool VorbisSetupBounded(Bytes setup) noexcept;
// Inflates one zlib stream into the fixed buffer `output`; checks the Adler-32.
bool InflateZlib(Bytes input, std::vector<unsigned char>& source, std::vector<char>& output, std::size_t& produced);
} // namespace arken::fmt::matroska::detail
