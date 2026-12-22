#include "arken_fmt_zstd_v1/zstd.hpp"
#include <algorithm>
#include <memory>
#define ZSTD_STATIC_LINKING_ONLY // ZSTD_getFrameHeader, ZSTD_c_stableInBuffer; the library is pinned and linked statically
#include <zstd.h>
#include <zstd_errors.h>

namespace arken::fmt::zstd {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::size_t step = 1u << 17; // one maximum-size block
constexpr std::uint32_t legacyV01 = 0x1EB52FFDu, legacyFirst = 0xFD2FB522u, legacyLast = 0xFD2FB527u;

struct FreeDecoder { void operator()(ZSTD_DCtx* context) const noexcept { ZSTD_freeDCtx(context); } };
struct FreeEncoder { void operator()(ZSTD_CCtx* context) const noexcept { ZSTD_freeCCtx(context); } };

std::uint32_t Le32(Bytes b, std::size_t p) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::to_integer<std::uint32_t>(b[p + i]) << (8 * i);
    return value;
}
bool IsSkippable(std::uint32_t magic) { return (magic & ZSTD_MAGIC_SKIPPABLE_MASK) == ZSTD_MAGIC_SKIPPABLE_START; }

// One to three bytes after a complete frame: a cut-off frame start, or something else.
bool StartsMagic(Bytes rest) {
    const auto matches = [&](std::uint32_t magic, unsigned firstMask) {
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const auto value = std::to_integer<unsigned>(rest[i]) & (i ? 0xffu : firstMask);
            if (value != ((magic >> (8 * i)) & 0xff)) return false;
        }
        return true;
    };
    return matches(ZSTD_MAGICNUMBER, 0xff) || matches(ZSTD_MAGIC_SKIPPABLE_START, 0xf0);
}
Error FromLibrary(std::size_t code) {
    switch (ZSTD_getErrorCode(code)) {
        case ZSTD_error_memory_allocation: return Error::allocation_failed;
        case ZSTD_error_checksum_wrong: return Error::checksum_mismatch;
        case ZSTD_error_frameParameter_windowTooLarge: return Error::window_limit;
        case ZSTD_error_frameParameter_unsupported: return Error::reserved_flags;
        case ZSTD_error_dictionary_wrong: return Error::dictionary_required;
        default: return Error::invalid_data;
    }
}
// Doubles like vector does, but never beyond the budget, so a full budget is not held twice over.
void Append(std::vector<std::byte>& out, Bytes chunk, std::uint64_t maximum) {
    if (out.capacity() - out.size() < chunk.size()) {
        const std::uint64_t needed = out.size() + chunk.size();
        out.reserve(static_cast<std::size_t>(std::max(needed, std::min<std::uint64_t>(maximum, needed * 2))));
    }
    out.insert(out.end(), chunk.begin(), chunk.end());
}
Error ReadFrame(ZSTD_DCtx* context, Bytes source, std::size_t& at, std::byte* buffer, const Limits& limits, DecompressResult& result) {
    const auto rest = source.subspan(at);
    ZSTD_frameHeader header{};
    const auto parsed = ZSTD_getFrameHeader(&header, rest.data(), rest.size());
    if (ZSTD_isError(parsed)) return FromLibrary(parsed);
    if (parsed) return Error::truncated; // more header bytes are needed
    if (header.dictID) return Error::dictionary_required;
    // Everything the header declares is judged before the decoder allocates its window.
    const bool sized = header.frameContentSize != ZSTD_CONTENTSIZE_UNKNOWN;
    if (sized && header.frameContentSize > limits.maximumExpandedBytes - result.bytes.size()) return Error::expansion_limit;
    const std::uint64_t history = sized ? std::min<std::uint64_t>(header.windowSize, header.frameContentSize) : header.windowSize;
    if (history > limits.maximumWindowBytes) return Error::window_limit;

    for (const auto code : {ZSTD_DCtx_reset(context, ZSTD_reset_session_only), ZSTD_DCtx_setParameter(context, ZSTD_d_windowLogMax, ZSTD_dParam_getBounds(ZSTD_d_windowLogMax).upperBound)})
        if (ZSTD_isError(code)) return FromLibrary(code);
    ZSTD_inBuffer input{rest.data(), rest.size(), 0};
    for (std::size_t hint = 1; hint;) {
        ZSTD_outBuffer output{buffer, step, 0};
        const auto before = input.pos;
        hint = ZSTD_decompressStream(context, &output, &input);
        if (ZSTD_isError(hint)) return FromLibrary(hint);
        if (output.pos > limits.maximumExpandedBytes - result.bytes.size()) return Error::expansion_limit;
        Append(result.bytes, Bytes(buffer, output.pos), limits.maximumExpandedBytes);
        if (hint && !output.pos && input.pos == before) return input.pos == input.size ? Error::truncated : Error::invalid_data;
    }
    at += input.pos;
    ++result.frames;
    result.framesWithoutChecksum += !header.checksumFlag;
    return Error::none;
}
Error Run(Bytes source, const Limits& limits, DecompressResult& result) {
    if (source.size() > limits.maximumSourceBytes) return Error::source_limit;
    if (source.size() < 4) return Error::not_zstd;
    std::unique_ptr<ZSTD_DCtx, FreeDecoder> context;
    std::unique_ptr<std::byte[]> buffer;
    std::size_t at = 0;
    while (at < source.size()) {
        const auto rest = source.subspan(at);
        if (rest.size() < 4) return StartsMagic(rest) ? Error::truncated : Error::trailing_data;
        const auto magic = Le32(rest, 0);
        const bool skippable = IsSkippable(magic);
        if (!skippable && magic != ZSTD_MAGICNUMBER) {
            if (magic == legacyV01 || (magic >= legacyFirst && magic <= legacyLast)) return Error::legacy_format;
            if (at) return Error::trailing_data;
            return magic == ZSTD_MAGIC_DICTIONARY ? Error::dictionary_file : Error::not_zstd;
        }
        if (result.frames + result.skippableFrames >= limits.maximumFrames) return Error::frame_limit;
        if (skippable) {
            if (rest.size() < ZSTD_SKIPPABLEHEADERSIZE) return Error::truncated;
            const std::uint64_t size = Le32(rest, 4);
            if (size > rest.size() - ZSTD_SKIPPABLEHEADERSIZE) return Error::truncated;
            at += ZSTD_SKIPPABLEHEADERSIZE + static_cast<std::size_t>(size);
            ++result.skippableFrames;
            result.skippableBytes += size;
            continue;
        }
        if (!context) {
            context.reset(ZSTD_createDCtx());
            if (!context) return Error::allocation_failed;
            buffer = std::make_unique<std::byte[]>(step);
        }
        const auto error = ReadFrame(context.get(), source, at, buffer.get(), limits, result);
        if (error != Error::none) return error;
    }
    return result.frames ? Error::none : Error::no_data_frame;
}
}

DecompressResult Decompress(Bytes source, const Limits& limits) noexcept {
    DecompressResult result;
    Error error = Error::allocation_failed;
    try {
        error = Run(source, limits, result);
        if (error == Error::none) return result;
    } catch (...) { error = Error::allocation_failed; }
    result = DecompressResult{};
    result.error = error;
    return result;
}

CompressResult Compress(Bytes source, const CompressOptions& options, const Limits& limits) noexcept {
    const auto fail = [](Error error) {
        CompressResult failed;
        failed.error = error;
        return failed;
    };
    try {
        if (options.level < 1 || options.level > 19) return fail(Error::invalid_option);
        const std::unique_ptr<ZSTD_CCtx, FreeEncoder> context(ZSTD_createCCtx());
        if (!context) return fail(Error::allocation_failed);
        for (const auto code : {ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, options.level),
                 ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1), ZSTD_CCtx_setParameter(context.get(), ZSTD_c_contentSizeFlag, 1),
                 ZSTD_CCtx_setParameter(context.get(), ZSTD_c_stableInBuffer, 1), // the source is read in place, not copied
                 ZSTD_CCtx_setPledgedSrcSize(context.get(), source.size())})
            if (ZSTD_isError(code)) return fail(Error::allocation_failed);
        CompressResult result;
        const auto buffer = std::make_unique<std::byte[]>(step);
        ZSTD_inBuffer input{source.data(), source.size(), 0};
        for (std::size_t remaining = 1; remaining;) {
            ZSTD_outBuffer output{buffer.get(), step, 0};
            remaining = ZSTD_compressStream2(context.get(), &output, &input, ZSTD_e_end);
            if (ZSTD_isError(remaining)) return fail(Error::allocation_failed); // valid parameters leave only memory
            if (output.pos > limits.maximumOutputBytes - result.bytes.size()) return fail(Error::output_limit);
            Append(result.bytes, Bytes(buffer.get(), output.pos), limits.maximumOutputBytes);
        }
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}

bool LooksLikeZstd(Bytes source) noexcept {
    for (int skipped = 0; skipped < 64 && source.size() >= 4; ++skipped) {
        const auto magic = Le32(source, 0);
        if (magic == ZSTD_MAGICNUMBER) return true;
        if (!IsSkippable(magic) || source.size() < ZSTD_SKIPPABLEHEADERSIZE) return false;
        const std::uint64_t size = Le32(source, 4);
        if (size > source.size() - ZSTD_SKIPPABLEHEADERSIZE) return false;
        source = source.subspan(ZSTD_SKIPPABLEHEADERSIZE + static_cast<std::size_t>(size));
    }
    return false;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::expansion_limit: return "model_limit"; // the same budget and code as every archive capsule
        case Error::frame_limit: return "entry_limit";
        case Error::window_limit: return "window_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_zstd: return "not_zstd";
        case Error::truncated: return "truncated";
        case Error::legacy_format: return "legacy_format";
        case Error::dictionary_file: return "dictionary_file";
        case Error::dictionary_required: return "dictionary_required";
        case Error::reserved_flags: return "reserved_flags";
        case Error::invalid_data: return "invalid_data";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::no_data_frame: return "no_data_frame";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The Zstandard stream was converted.";
        case Error::source_limit: return "The Zstandard file is larger than this conversion admits.";
        case Error::output_limit: return "The Zstandard output is larger than this conversion admits.";
        case Error::expansion_limit: return "The Zstandard file expands to more data than this conversion admits.";
        case Error::frame_limit: return "The Zstandard file holds more frames than this conversion admits.";
        case Error::window_limit: return "The Zstandard frame needs a larger window than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_zstd: return "The file is not Zstandard data.";
        case Error::truncated: return "The Zstandard file is truncated.";
        case Error::legacy_format: return "The file uses a Zstandard format older than version 0.8, which is not supported.";
        case Error::dictionary_file: return "The file is a Zstandard dictionary, not compressed data.";
        case Error::dictionary_required: return "The Zstandard frame needs an external dictionary, which is not supported.";
        case Error::reserved_flags: return "The Zstandard frame header sets a reserved flag.";
        case Error::invalid_data: return "The compressed data is corrupt.";
        case Error::checksum_mismatch: return "The Zstandard content checksum does not match.";
        case Error::no_data_frame: return "The file holds only skippable frames and no compressed data.";
        case Error::trailing_data: return "The file has data after the last Zstandard frame.";
        case Error::invalid_option: return "The compression level must be 1 to 19.";
    }
    return "The Zstandard conversion failed.";
}
} // namespace arken::fmt::zstd
