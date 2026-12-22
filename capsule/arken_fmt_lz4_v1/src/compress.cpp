#include "arken_fmt_lz4_v1/lz4.hpp"
#include <algorithm>
#include <lz4frame.h>
#include <memory>

namespace arken::fmt::lz4 {
namespace {
struct FreeContext {
    void operator()(LZ4F_cctx* context) const noexcept { (void)LZ4F_freeCompressionContext(context); }
};
CompressResult Fail(Error error) {
    CompressResult failed;
    failed.error = error;
    return failed;
}
}

CompressResult Compress(std::span<const std::byte> source, const CompressOptions& options, const Limits& limits) noexcept {
    try {
        LZ4F_preferences_t preferences{};
        switch (options.blockKiB) {
            case 64: preferences.frameInfo.blockSizeID = LZ4F_max64KB; break;
            case 256: preferences.frameInfo.blockSizeID = LZ4F_max256KB; break;
            case 1024: preferences.frameInfo.blockSizeID = LZ4F_max1MB; break;
            case 4096: preferences.frameInfo.blockSizeID = LZ4F_max4MB; break;
            default: return Fail(Error::invalid_option);
        }
        if (options.level < 1 || options.level > 12) return Fail(Error::invalid_option);
        const std::size_t blockBytes = std::size_t{options.blockKiB} << 10;
        preferences.frameInfo.blockMode = options.linkedBlocks ? LZ4F_blockLinked : LZ4F_blockIndependent;
        preferences.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
        preferences.frameInfo.blockChecksumFlag = options.blockChecksums ? LZ4F_blockChecksumEnabled : LZ4F_noBlockChecksum;
        preferences.frameInfo.contentSize = source.size(); // 0 leaves the field out
        preferences.compressionLevel = options.level;
        preferences.autoFlush = 1;

        LZ4F_cctx* created = nullptr;
        if (LZ4F_isError(LZ4F_createCompressionContext(&created, LZ4F_VERSION))) return Fail(Error::allocation_failed);
        const std::unique_ptr<LZ4F_cctx, FreeContext> context(created);
        const std::size_t capacity = std::max<std::size_t>(LZ4F_compressBound(std::min(blockBytes, source.size()), &preferences), LZ4F_HEADER_SIZE_MAX);
        const auto buffer = std::make_unique_for_overwrite<std::byte[]>(capacity);
        CompressResult result;
        auto error = Error::none;
        const auto take = [&](std::size_t size) {
            if (LZ4F_isError(size)) error = Error::allocation_failed; // the only failure left with valid parameters
            else if (size > limits.maximumOutputBytes - result.bytes.size()) error = Error::output_limit;
            else result.bytes.insert(result.bytes.end(), buffer.get(), buffer.get() + size);
            return error == Error::none;
        };
        if (!take(LZ4F_compressBegin(context.get(), buffer.get(), capacity, &preferences))) return Fail(error);
        LZ4F_compressOptions_t stable{};
        stable.stableSrc = 1; // linked blocks refer to earlier source bytes in place
        for (std::size_t at = 0; at < source.size();) {
            const std::size_t size = std::min(source.size() - at, blockBytes);
            if (!take(LZ4F_compressUpdate(context.get(), buffer.get(), capacity, source.data() + at, size, &stable))) return Fail(error);
            at += size;
        }
        if (!take(LZ4F_compressEnd(context.get(), buffer.get(), capacity, &stable))) return Fail(error);
        return result;
    } catch (...) { return Fail(Error::allocation_failed); }
}
} // namespace arken::fmt::lz4
