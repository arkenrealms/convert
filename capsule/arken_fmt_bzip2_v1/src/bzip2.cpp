#include "arken_fmt_bzip2_v1/bzip2.hpp"
#include <algorithm>
#include <array>
#include <bzlib.h>
#include <cstdlib>
#include <memory>

// The library's internal-assertion hook in its BZ_NO_STDIO build. Every assertion guards an
// encoder or state-machine invariant that no input can break; there is no state to return to.
extern "C" void bz_internal_error(int);
extern "C" void bz_internal_error(int) { std::abort(); }

namespace arken::fmt::bzip2 {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::size_t inputStep = 1u << 30; // the library counts in 32-bit units
constexpr std::size_t outputStep = 1u << 16;

// Keeps the blocks the library frees and hands them out again, so a file with very many tiny
// streams does not allocate megabytes for each. Holds a handful of blocks at any time.
class Pool {
public:
    Pool() = default;
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool() {
        for (auto& block : blocks_) std::free(block.memory);
    }
    void attach(bz_stream& stream) {
        stream.bzalloc = [](void* self, int count, int size) -> void* { return static_cast<Pool*>(self)->take(count, size); };
        stream.bzfree = [](void* self, void* memory) { static_cast<Pool*>(self)->give(memory); };
        stream.opaque = this;
    }

private:
    struct Block {
        void* memory = nullptr;
        std::size_t size = 0;
        bool used = false;
    };
    void* take(int count, int size) {
        if (count <= 0 || size <= 0) return nullptr;
        const auto wanted = static_cast<std::size_t>(count) * static_cast<std::size_t>(size);
        Block* slot = nullptr;
        for (auto& block : blocks_) {
            if (block.used) continue;
            if (block.size >= wanted) { block.used = true; return block.memory; }
            slot = &block;
        }
        if (!slot) return nullptr;
        std::free(slot->memory);
        *slot = {};
        slot->memory = std::malloc(wanted);
        if (!slot->memory) return nullptr;
        slot->size = wanted;
        slot->used = true;
        return slot->memory;
    }
    void give(void* memory) {
        for (auto& block : blocks_)
            if (block.memory == memory) block.used = false;
    }
    std::array<Block, 8> blocks_{}; // the library holds at most four at once
};
struct Decompressor {
    bz_stream stream{};
    bool ready = false;
    explicit Decompressor(Pool& pool) {
        pool.attach(stream);
        ready = BZ2_bzDecompressInit(&stream, 0, 0) == BZ_OK;
    }
    Decompressor(const Decompressor&) = delete;
    Decompressor& operator=(const Decompressor&) = delete;
    ~Decompressor() { if (ready) BZ2_bzDecompressEnd(&stream); }
};
struct Compressor {
    bz_stream stream{};
    bool ready = false;
    Compressor(Pool& pool, int level) {
        pool.attach(stream);
        ready = BZ2_bzCompressInit(&stream, level, 0, 0) == BZ_OK;
    }
    Compressor(const Compressor&) = delete;
    Compressor& operator=(const Compressor&) = delete;
    ~Compressor() { if (ready) BZ2_bzCompressEnd(&stream); }
};

unsigned Byte(Bytes b, std::size_t p) { return std::to_integer<unsigned>(b[p]); }
char* Pointer(Bytes b, std::size_t at) { // the library never writes through next_in
    return const_cast<char*>(reinterpret_cast<const char*>(b.data() + at));
}
enum class Magic { stream, partial, version, other };
Magic Classify(Bytes b) {
    if (b.empty() || Byte(b, 0) != 'B') return Magic::other;
    if (b.size() == 1) return Magic::partial;
    if (Byte(b, 1) != 'Z') return Magic::other;
    if (b.size() == 2) return Magic::partial;
    if (Byte(b, 2) == '0') return Magic::version; // the obsolete bzip 0.21 format
    if (Byte(b, 2) != 'h') return Magic::other;
    if (b.size() == 3) return Magic::partial;
    return Byte(b, 3) >= '1' && Byte(b, 3) <= '9' ? Magic::stream : Magic::other;
}

Error RunStream(Bytes source, std::size_t& at, Pool& pool, std::byte* buffer, const Limits& limits, std::vector<std::byte>& out) {
    Decompressor decompressor(pool);
    if (!decompressor.ready) return Error::allocation_failed;
    auto& stream = decompressor.stream;
    for (int state = BZ_OK; state != BZ_STREAM_END;) {
        const auto offered = static_cast<unsigned>(std::min(source.size() - at, inputStep));
        stream.next_in = Pointer(source, at);
        stream.avail_in = offered;
        stream.next_out = reinterpret_cast<char*>(buffer);
        stream.avail_out = static_cast<unsigned>(outputStep);
        state = BZ2_bzDecompress(&stream);
        const std::size_t produced = outputStep - stream.avail_out;
        at += offered - stream.avail_in;
        if (state == BZ_MEM_ERROR) return Error::allocation_failed;
        if (state != BZ_OK && state != BZ_STREAM_END) return Error::corrupt_data;
        if (produced > limits.maximumExpandedBytes - out.size()) return Error::expansion_limit;
        out.insert(out.end(), buffer, buffer + produced);
        if (state == BZ_OK && stream.avail_out != 0 && at == source.size()) return Error::truncated;
    }
    return Error::none;
}
Error Run(Bytes source, const DecompressOptions& options, const Limits& limits, DecompressResult& result) {
    if (source.size() > limits.maximumSourceBytes) return Error::source_limit;
    Pool pool;
    const auto buffer = std::make_unique<std::byte[]>(outputStep);
    std::size_t at = 0;
    while (at < source.size() || !result.streams) {
        const auto rest = source.subspan(at);
        const auto magic = Classify(rest);
        if (magic != Magic::stream) {
            if (!result.streams) return magic == Magic::partial ? Error::truncated : magic == Magic::version ? Error::unsupported_version : Error::not_bzip2;
            // Between streams only another stream or zero padding to the end is admitted by default.
            if (std::all_of(rest.begin(), rest.end(), [](std::byte b) { return b == std::byte{0}; })) result.zeroPaddingBytes = rest.size();
            else if (options.ignoreTrailingData) result.trailingBytesIgnored = rest.size();
            else return magic == Magic::partial ? Error::truncated : Error::trailing_data;
            return Error::none;
        }
        if (result.streams == limits.maximumStreams) return Error::stream_limit;
        const auto error = RunStream(source, at, pool, buffer.get(), limits, result.bytes);
        if (error != Error::none) return error;
        ++result.streams;
    }
    return Error::none;
}
}

DecompressResult Decompress(Bytes source, const DecompressOptions& options, const Limits& limits) noexcept {
    DecompressResult result;
    Error error = Error::allocation_failed;
    try {
        error = Run(source, options, limits, result);
        if (error == Error::none) return result;
    } catch (...) { error = Error::allocation_failed; }
    result = DecompressResult{};
    result.error = error;
    return result;
}

CompressResult Compress(Bytes source, int level, const Limits& limits) noexcept {
    CompressResult result;
    const auto fail = [](Error error) {
        CompressResult failed;
        failed.error = error;
        return failed;
    };
    try {
        if (level < 1 || level > 9) return fail(Error::invalid_option);
        Pool pool;
        Compressor compressor(pool, level);
        if (!compressor.ready) return fail(Error::allocation_failed);
        auto& stream = compressor.stream;
        const auto buffer = std::make_unique<std::byte[]>(outputStep);
        char none = 0;
        std::size_t at = 0;
        for (int state = BZ_RUN_OK; state != BZ_STREAM_END;) {
            const auto offered = static_cast<unsigned>(std::min(source.size() - at, inputStep));
            stream.next_in = source.empty() ? &none : Pointer(source, at);
            stream.avail_in = offered;
            stream.next_out = reinterpret_cast<char*>(buffer.get());
            stream.avail_out = static_cast<unsigned>(outputStep);
            state = BZ2_bzCompress(&stream, at + offered == source.size() ? BZ_FINISH : BZ_RUN);
            if (state != BZ_RUN_OK && state != BZ_FINISH_OK && state != BZ_STREAM_END) return fail(Error::allocation_failed);
            at += offered - stream.avail_in;
            const std::size_t produced = outputStep - stream.avail_out;
            if (produced > limits.maximumOutputBytes - result.bytes.size()) return fail(Error::output_limit);
            result.bytes.insert(result.bytes.end(), buffer.get(), buffer.get() + produced);
        }
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}

bool LooksLikeBzip2(Bytes b) noexcept {
    constexpr unsigned block[] = {0x31, 0x41, 0x59, 0x26, 0x53, 0x59}, end[] = {0x17, 0x72, 0x45, 0x38, 0x50, 0x90};
    if (b.size() < 14 || Classify(b) != Magic::stream) return false; // 14 bytes: the empty stream
    const auto matches = [&](const unsigned (&marker)[6]) {
        for (std::size_t i = 0; i < 6; ++i)
            if (Byte(b, 4 + i) != marker[i]) return false;
        return true;
    };
    return matches(block) || matches(end);
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::expansion_limit: return "model_limit"; // the same budget and code as every archive capsule
        case Error::stream_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_bzip2: return "not_bzip2";
        case Error::unsupported_version: return "unsupported_version";
        case Error::truncated: return "truncated";
        case Error::corrupt_data: return "corrupt_data";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The bzip2 stream was converted.";
        case Error::source_limit: return "The bzip2 file is larger than this conversion admits.";
        case Error::output_limit: return "The bzip2 output is larger than this conversion admits.";
        case Error::expansion_limit: return "The bzip2 file expands to more data than this conversion admits.";
        case Error::stream_limit: return "The bzip2 file holds more streams than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_bzip2: return "The file is not bzip2 data.";
        case Error::unsupported_version: return "The file uses the obsolete bzip 1 format (BZ0), which is not bzip2.";
        case Error::truncated: return "The bzip2 file is truncated.";
        case Error::corrupt_data: return "The compressed data is corrupt or a checksum does not match.";
        case Error::trailing_data: return "The file has data after the last bzip2 stream; set ignore_trailing_data to true to drop it.";
        case Error::invalid_option: return "The compression level must be 1 to 9.";
    }
    return "The bzip2 conversion failed.";
}
} // namespace arken::fmt::bzip2
