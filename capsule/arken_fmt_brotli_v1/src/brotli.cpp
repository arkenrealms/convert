#include "arken_fmt_brotli_v1/brotli.hpp"
#include <algorithm>
#include <brotli/decode.h>
#include <brotli/encode.h>
#include <cstdlib>
#include <memory>

namespace arken::fmt::brotli {
namespace {
using Bytes = std::span<const std::byte>;
constexpr int windowBits = 22;
constexpr std::uint64_t decoderTableBytes = 16ull * 1024 * 1024; // more than any Huffman or context table needs

// Every byte the C library holds comes through here, so the working memory is bounded and a
// refused request surfaces as a library allocation error rather than an abort.
class Memory {
public:
    Memory(std::uint64_t total, std::uint64_t single) noexcept : total_(total), single_(single) {}
    static void* Allocate(void* opaque, std::size_t size) noexcept {
        auto& self = *static_cast<Memory*>(opaque);
        if (size > self.single_) {
            self.singleRefused_ = true;
            return nullptr;
        }
        if (size > self.total_ - self.live_ || size > SIZE_MAX - header) {
            self.refused_ = true;
            return nullptr;
        }
        auto* block = static_cast<std::byte*>(std::malloc(size + header));
        if (!block) {
            self.refused_ = true;
            return nullptr;
        }
        *reinterpret_cast<std::size_t*>(block) = size;
        self.live_ += size;
        return block + header;
    }
    static void Free(void* opaque, void* address) noexcept {
        if (!address) return;
        auto* block = static_cast<std::byte*>(address) - header;
        static_cast<Memory*>(opaque)->live_ -= *reinterpret_cast<std::size_t*>(block);
        std::free(block);
    }
    [[nodiscard]] bool refused() const noexcept { return refused_; }
    [[nodiscard]] bool singleRefused() const noexcept { return singleRefused_; }

private:
    static constexpr std::size_t header = alignof(std::max_align_t);
    std::uint64_t total_, single_, live_ = 0;
    bool refused_ = false, singleRefused_ = false;
};

// Appends without letting the vector's growth policy reserve past the limit.
void Append(std::vector<std::byte>& out, const std::uint8_t* data, std::size_t size, std::uint64_t limit) {
    const std::size_t needed = out.size() + size;
    if (needed > out.capacity()) {
        const std::uint64_t doubled = std::max<std::uint64_t>(needed, std::uint64_t(out.capacity()) * 2);
        out.reserve(static_cast<std::size_t>(std::max<std::uint64_t>(needed, std::min(doubled, limit))));
    }
    const auto* first = reinterpret_cast<const std::byte*>(data);
    out.insert(out.end(), first, first + size);
}
DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
EncodeResult EncodeFail(Error error) {
    EncodeResult result;
    result.error = error;
    return result;
}
struct Window {
    std::uint32_t bits = 0; // 0: not decodable from the bytes present; the library reports why
    bool large = false;
};
// RFC 7932 section 9.1 WBITS, plus the large-window escape (0x11 then six bits).
Window ReadWindow(Bytes source) {
    const auto first = std::to_integer<std::uint32_t>(source[0]);
    if ((first & 1) == 0) return {16, false};
    if (const auto high = (first >> 1) & 7) return {17 + high, false};
    const auto low = (first >> 4) & 7;
    if (low == 0) return {17, false};
    if (low != 1) return {8 + low, false};
    if ((first & 0x80) != 0 || source.size() < 2) return {0, false};
    const auto bits = std::to_integer<std::uint32_t>(source[1]) & 0x3f;
    if (bits < 10 || bits > 30) return {0, false};
    return {bits, true};
}
bool StartsWith(Bytes source, std::initializer_list<unsigned> magic) {
    if (source.size() < magic.size()) return false;
    std::size_t at = 0;
    for (const auto value : magic)
        if (source[at++] != std::byte(value)) return false;
    return true;
}
struct DecoderFree {
    void operator()(BrotliDecoderState* state) const noexcept { BrotliDecoderDestroyInstance(state); }
};
struct EncoderFree {
    void operator()(BrotliEncoderState* state) const noexcept { BrotliEncoderDestroyInstance(state); }
};
void CountBlock(void* opaque, std::size_t size) {
    auto& result = *static_cast<DecodeResult*>(opaque);
    ++result.metadataBlocks;
    result.metadataBytes += size;
}
void IgnoreChunk(void*, const std::uint8_t*, std::size_t) {}

// Decodes one stream from the front of `source` and advances past it.
Error DecodeStream(Bytes& source, DecodeResult& result, const Limits& limits) {
    const auto window = ReadWindow(source);
    if (window.bits && (std::uint64_t(1) << window.bits) > limits.maximumWindowBytes) return Error::window_limit;
    result.windowBits = std::max(result.windowBits, window.bits);
    result.largeWindow = result.largeWindow || window.large;
    // The library sizes its ring buffer below twice the output the stream has declared so far
    // (or 1 KiB), so a request above twice the remaining budget proves an over-limit stream
    // before any of it is expanded.
    const auto remaining = std::min<std::uint64_t>(limits.maximumOutputBytes - result.bytes.size(), 1ull << 31);
    Memory memory(limits.maximumWorkBytes, std::max(decoderTableBytes / 2, remaining * 2 + 8192));
    std::unique_ptr<BrotliDecoderState, DecoderFree> state(
        BrotliDecoderCreateInstance(&Memory::Allocate, &Memory::Free, &memory));
    if (!state) return Error::work_limit;
    // The extension's header is invalid in RFC 7932, so enabling it never changes a standard stream.
    if (!BrotliDecoderSetParameter(state.get(), BROTLI_DECODER_PARAM_LARGE_WINDOW, 1)) return Error::work_limit;
    BrotliDecoderSetMetadataCallbacks(state.get(), &CountBlock, &IgnoreChunk, &result);
    const auto* next = reinterpret_cast<const std::uint8_t*>(source.data());
    std::size_t available = source.size();
    for (;;) {
        std::size_t none = 0;
        const auto status = BrotliDecoderDecompressStream(state.get(), &available, &next, &none, nullptr, nullptr);
        while (status != BROTLI_DECODER_RESULT_ERROR && BrotliDecoderHasMoreOutput(state.get())) {
            std::size_t size = 0;
            const auto* data = BrotliDecoderTakeOutput(state.get(), &size);
            if (size == 0) break;
            if (size > limits.maximumOutputBytes - result.bytes.size()) return Error::expansion_limit;
            Append(result.bytes, data, size, limits.maximumOutputBytes);
        }
        if (status == BROTLI_DECODER_RESULT_SUCCESS) break;
        if (status == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT) return Error::truncated;
        if (status == BROTLI_DECODER_RESULT_ERROR) {
            if (memory.singleRefused()) return Error::expansion_limit;
            return memory.refused() ? Error::work_limit : Error::corrupt;
        }
    }
    source = source.last(available);
    ++result.streams;
    return Error::none;
}
}

DecodeResult Decode(Bytes source, bool concatenated, const Limits& limits) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        if (source.empty()) return Fail(Error::truncated);
        // Neither prefix can start a valid raw stream: both end it at once with nonzero padding.
        if (StartsWith(source, {0xff, 0x44, 0x43, 0x42})) return Fail(Error::dictionary_required);
        if (StartsWith(source, {0xce, 0xb2, 0xcf, 0x81})) return Fail(Error::framed_stream);
        DecodeResult result;
        while (!source.empty()) {
            if (result.streams >= limits.maximumStreams) return Fail(Error::stream_limit);
            if (const auto error = DecodeStream(source, result, limits); error != Error::none) return Fail(error);
            if (!concatenated && !source.empty()) return Fail(Error::trailing_data);
        }
        return result;
    } catch (...) {
        return Fail(Error::work_limit);
    }
}

EncodeResult Encode(Bytes source, int quality, const Limits& limits) noexcept {
    try {
        if (quality < BROTLI_MIN_QUALITY || quality > BROTLI_MAX_QUALITY) return EncodeFail(Error::invalid_quality);
        if (source.size() > limits.maximumSourceBytes) return EncodeFail(Error::source_limit);
        Memory memory(limits.maximumWorkBytes, limits.maximumWorkBytes);
        std::unique_ptr<BrotliEncoderState, EncoderFree> state(
            BrotliEncoderCreateInstance(&Memory::Allocate, &Memory::Free, &memory));
        if (!state) return EncodeFail(Error::work_limit);
        const auto hint = static_cast<std::uint32_t>(std::min<std::uint64_t>(source.size(), 1u << 30));
        if (!BrotliEncoderSetParameter(state.get(), BROTLI_PARAM_QUALITY, static_cast<std::uint32_t>(quality))
            || !BrotliEncoderSetParameter(state.get(), BROTLI_PARAM_LGWIN, windowBits)
            || !BrotliEncoderSetParameter(state.get(), BROTLI_PARAM_MODE, BROTLI_MODE_GENERIC)
            || !BrotliEncoderSetParameter(state.get(), BROTLI_PARAM_SIZE_HINT, hint))
            return EncodeFail(Error::encoder_failed);
        EncodeResult result;
        const auto* next = reinterpret_cast<const std::uint8_t*>(source.data());
        std::size_t available = source.size();
        while (!BrotliEncoderIsFinished(state.get())) {
            std::size_t none = 0;
            const bool ok = BrotliEncoderCompressStream(
                state.get(), BROTLI_OPERATION_FINISH, &available, &next, &none, nullptr, nullptr);
            // Checked even on success: when its input ring buffer cannot be allocated, brotli
            // 1.1.0 drops the input and still reports a complete (empty) stream.
            if (memory.refused() || memory.singleRefused()) return EncodeFail(Error::work_limit);
            if (!ok) return EncodeFail(Error::encoder_failed);
            while (BrotliEncoderHasMoreOutput(state.get())) {
                std::size_t size = 0;
                const auto* data = BrotliEncoderTakeOutput(state.get(), &size);
                if (size == 0) break;
                if (size > limits.maximumOutputBytes - result.bytes.size()) return EncodeFail(Error::output_limit);
                Append(result.bytes, data, size, limits.maximumOutputBytes);
            }
        }
        return result;
    } catch (...) {
        return EncodeFail(Error::work_limit);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::corrupt: return "corrupt_stream";
    case Error::trailing_data: return "trailing_data";
    case Error::window_limit: return "window_limit";
    case Error::expansion_limit: return "expansion_limit";
    case Error::work_limit: return "work_limit";
    case Error::stream_limit: return "stream_limit";
    case Error::dictionary_required: return "dictionary_required";
    case Error::framed_stream: return "unsupported_framing";
    case Error::invalid_quality: return "invalid_options";
    case Error::output_limit: return "output_limit";
    case Error::encoder_failed: return "encoder_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::source_limit: return "The input is larger than the Brotli codec admits.";
    case Error::truncated: return "The Brotli stream ends before its last block.";
    case Error::corrupt: return "The data is not a valid Brotli stream.";
    case Error::trailing_data: return "Data follows the end of the Brotli stream; set concatenated=true if the file holds several streams.";
    case Error::window_limit: return "The Brotli stream declares a sliding window larger than this conversion admits.";
    case Error::expansion_limit: return "The Brotli stream expands to more data than this conversion admits.";
    case Error::work_limit: return "The Brotli codec needs more working memory than this conversion admits.";
    case Error::stream_limit: return "The file holds more concatenated Brotli streams than this conversion admits.";
    case Error::dictionary_required: return "This is a dictionary-compressed Brotli stream (dcb); its external dictionary is not available.";
    case Error::framed_stream: return "This file uses the Brotli framing format; only bare Brotli streams are read.";
    case Error::invalid_quality: return "The Brotli quality must be an integer from 0 to 11.";
    case Error::output_limit: return "The compressed stream is larger than this conversion admits.";
    case Error::encoder_failed: return "The Brotli encoder reported a failure.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::brotli
