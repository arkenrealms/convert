#include "arken_fmt_xz_v1/xz.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <lzma.h>
#include <memory>

namespace arken::fmt::xz {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::size_t outputStep = 1u << 16;
constexpr std::size_t lzmaHeaderBytes = 13;  // properties, dictionary size, uncompressed size
constexpr std::uint64_t unknownSize = ~std::uint64_t{0};
constexpr std::array<unsigned, 6> magic = {0xfd, '7', 'z', 'X', 'Z', 0};

unsigned Byte(Bytes b, std::size_t p) { return std::to_integer<unsigned>(b[p]); }
std::uint64_t LittleEndian(Bytes b, std::size_t p, unsigned size) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < size; ++i) value |= std::uint64_t{Byte(b, p + i)} << (8 * i);
    return value;
}
const std::uint8_t* Pointer(Bytes b) { return reinterpret_cast<const std::uint8_t*>(b.data()); }

struct Coder {
    lzma_stream stream = LZMA_STREAM_INIT;
    Coder() = default;
    Coder(const Coder&) = delete;
    Coder& operator=(const Coder&) = delete;
    ~Coder() { lzma_end(&stream); }
};

// Decoder memory that keeps the largest dictionary for the next block. liblzma allocates a new one
// whenever the declared size changes, so a file of millions of empty 16-byte blocks that alternate
// between two huge sizes would otherwise spend a minute mapping and unmapping memory.
class DictionaryCache {
public:
    DictionaryCache() = default;
    DictionaryCache(const DictionaryCache&) = delete;
    DictionaryCache& operator=(const DictionaryCache&) = delete;
    ~DictionaryCache() { std::free(kept_); }
    const lzma_allocator* allocator() const noexcept { return &allocator_; }

private:
    static constexpr std::size_t smallest = 1u << 16;
    static void* Allocate(void* self, std::size_t count, std::size_t size) noexcept {
        auto& cache = *static_cast<DictionaryCache*>(self);
        if (size != 0 && count > ~std::size_t{0} / size) return nullptr;
        const auto bytes = count * size;
        if (bytes < smallest || cache.used_) return std::malloc(bytes);
        if (cache.size_ < bytes) {
            std::free(cache.kept_); // first: never both within one memory budget
            cache.kept_ = std::malloc(bytes);
            cache.size_ = cache.kept_ ? bytes : 0;
        }
        cache.used_ = cache.kept_ != nullptr;
        return cache.kept_;
    }
    static void Release(void* self, void* block) noexcept {
        auto& cache = *static_cast<DictionaryCache*>(self);
        if (block && block == cache.kept_) cache.used_ = false;
        else std::free(block);
    }
    void* kept_ = nullptr;
    std::size_t size_ = 0;
    bool used_ = false;
    lzma_allocator allocator_{Allocate, Release, this};
};

// Magic bytes matched at the start of `rest`; a short match at the end of the file is a truncation.
Error CheckMagic(Bytes rest, Error mismatch) {
    for (std::size_t i = 0; i < magic.size(); ++i) {
        if (i == rest.size()) return Error::truncated;
        if (Byte(rest, i) != magic[i]) return mismatch;
    }
    return Error::none;
}
Error FromInit(lzma_ret state) {
    if (state == LZMA_OK) return Error::none;
    if (state == LZMA_MEM_ERROR) return Error::allocation_failed;
    if (state == LZMA_MEMLIMIT_ERROR) return Error::memory_limit;
    return Error::unsupported_filter;
}
// Runs an initialised decoder over `source` until its end mark. Appends to `out` when given,
// otherwise only counts; `consumed` receives the source bytes used.
Error Expand(Coder& coder, Bytes source, std::uint64_t budget, std::byte* buffer, std::vector<std::byte>* out,
             std::uint64_t& consumed, lzma_check* check) {
    auto& stream = coder.stream;
    stream.next_in = Pointer(source);
    stream.avail_in = source.size();
    for (;;) {
        // One byte above the budget is enough to know that the stream does not fit.
        const auto room = static_cast<std::size_t>(std::min<std::uint64_t>(budget, outputStep - 1)) + 1;
        stream.next_out = reinterpret_cast<std::uint8_t*>(buffer);
        stream.avail_out = room;
        const auto state = lzma_code(&stream, LZMA_FINISH);
        const std::size_t produced = room - stream.avail_out;
        consumed = source.size() - stream.avail_in;
        if (state == LZMA_GET_CHECK || state == LZMA_NO_CHECK) {
            if (check) *check = lzma_get_check(&stream);
            continue;
        }
        if (state == LZMA_MEM_ERROR) return Error::allocation_failed;
        if (state == LZMA_MEMLIMIT_ERROR) return Error::memory_limit;
        if (state == LZMA_UNSUPPORTED_CHECK) return Error::unsupported_check;
        if (state == LZMA_FORMAT_ERROR) return Error::corrupt_data; // the magic was checked before
        if (state == LZMA_OPTIONS_ERROR)
            return consumed <= LZMA_STREAM_HEADER_SIZE ? Error::unsupported_stream_flags : Error::unsupported_filter;
        if (state == LZMA_BUF_ERROR) return stream.avail_in == 0 ? Error::truncated : Error::corrupt_data;
        if (state != LZMA_OK && state != LZMA_STREAM_END) return Error::corrupt_data;
        if (produced > budget) return Error::expansion_limit;
        budget -= produced;
        if (out) out->insert(out->end(), buffer, buffer + produced);
        if (state == LZMA_STREAM_END) return Error::none;
    }
}
Error RunXz(Bytes source, const Limits& limits, std::byte* buffer, DecompressResult& result) {
    DictionaryCache dictionaries; // outlives the coder
    Coder coder;
    coder.stream.allocator = dictionaries.allocator();
    std::size_t at = 0;
    while (at < source.size()) {
        if (result.streams) {
            std::size_t padding = 0;
            while (at + padding < source.size() && Byte(source, at + padding) == 0) ++padding;
            at += padding;
            result.paddingBytes += padding;
            if (padding % 4) return Error::invalid_padding;
            if (at == source.size()) break;
        }
        const auto rest = source.subspan(at);
        const auto start = CheckMagic(rest, result.streams ? Error::trailing_data : Error::not_xz);
        if (start != Error::none) return start;
        if (result.streams == limits.maximumStreams) return Error::stream_limit;
        const auto memory = std::max<std::uint64_t>(limits.maximumCodecMemoryBytes, 1);
        const auto budget = limits.maximumExpandedBytes - result.bytes.size();
        auto error = FromInit(lzma_stream_decoder(&coder.stream, memory, LZMA_TELL_UNSUPPORTED_CHECK | LZMA_TELL_ANY_CHECK));
        if (error != Error::none) return error;
        std::uint64_t consumed = 0;
        auto check = LZMA_CHECK_NONE;
        error = Expand(coder, rest, budget, buffer, &result.bytes, consumed, &check);
        if (error == Error::corrupt_data) {
            // liblzma reports a wrong integrity check as corrupt data. A stream that reads to its
            // end when the check is ignored has intact structure: name that failure precisely.
            result.bytes.clear();
            if (lzma_stream_decoder(&coder.stream, memory, LZMA_IGNORE_CHECK) == LZMA_OK
                && Expand(coder, rest, budget, buffer, nullptr, consumed, nullptr) == Error::none)
                return Error::checksum_mismatch;
        }
        if (error != Error::none) return error;
        result.usedNone |= check == LZMA_CHECK_NONE;
        result.usedCrc32 |= check == LZMA_CHECK_CRC32;
        result.usedCrc64 |= check == LZMA_CHECK_CRC64;
        result.usedSha256 |= check == LZMA_CHECK_SHA256;
        at += static_cast<std::size_t>(consumed);
        ++result.streams;
    }
    return result.streams ? Error::none : Error::not_xz;
}
Error RunLzma(Bytes source, const Limits& limits, std::byte* buffer, DecompressResult& result) {
    if (source.empty() || Byte(source, 0) >= 9 * 5 * 5) return Error::not_lzma;
    if (source.size() <= lzmaHeaderBytes) return Error::truncated;
    if (Byte(source, lzmaHeaderBytes) != 0) return Error::not_lzma; // every range coder stream starts with 0
    const unsigned properties = Byte(source, 0);
    if (properties % 9 + properties / 9 % 5 > LZMA_LCLP_MAX) return Error::unsupported_properties;
    if (limits.maximumStreams == 0) return Error::stream_limit;
    const auto size = LittleEndian(source, 5, 8);
    if (size != unknownSize && size > limits.maximumExpandedBytes) return Error::expansion_limit;
    // No match can reach further back than the bytes produced, so a dictionary above the known
    // size or the budget only costs memory (files with a 4 GiB dictionary field exist).
    const auto reach = std::max<std::uint64_t>(std::min(size, limits.maximumExpandedBytes), LZMA_DICT_SIZE_MIN);
    const auto dictionary = std::min(LittleEndian(source, 1, 4), reach);
    std::array<std::uint8_t, lzmaHeaderBytes> header{};
    std::copy_n(Pointer(source), header.size(), header.begin());
    for (unsigned i = 0; i < 4; ++i) header[1 + i] = static_cast<std::uint8_t>((dictionary >> (8 * i)) & 0xff);

    Coder coder;
    auto error = FromInit(lzma_alone_decoder(&coder.stream, std::max<std::uint64_t>(limits.maximumCodecMemoryBytes, 1)));
    if (error != Error::none) return error;
    coder.stream.next_in = header.data();
    coder.stream.avail_in = header.size();
    coder.stream.next_out = reinterpret_cast<std::uint8_t*>(buffer); // liblzma reads nothing without output room
    coder.stream.avail_out = 1;
    const auto state = lzma_code(&coder.stream, LZMA_RUN);
    if (state == LZMA_OPTIONS_ERROR) return Error::unsupported_properties;
    if (state != LZMA_OK) return FromInit(state);
    if (coder.stream.avail_in != 0) return Error::corrupt_data;
    const auto body = source.subspan(lzmaHeaderBytes);
    std::uint64_t consumed = 0;
    error = Expand(coder, body, limits.maximumExpandedBytes, buffer, &result.bytes, consumed, nullptr);
    if (error == Error::unsupported_filter || error == Error::unsupported_stream_flags) return Error::unsupported_properties;
    if (error != Error::none) return error;
    if (consumed != body.size()) return Error::trailing_data;
    result.streams = 1;
    result.usedNone = true;
    return Error::none;
}

// Smallest 2^n or 2^n + 2^(n-1) that covers `size`: the only sizes both containers' headers
// express for every reader.
std::uint32_t DictionaryFor(std::uint64_t size, std::uint32_t maximum) {
    std::uint64_t dictionary = LZMA_DICT_SIZE_MIN;
    while (dictionary < size && dictionary < maximum) {
        if (dictionary + dictionary / 2 >= size) dictionary += dictionary / 2;
        else dictionary *= 2;
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(dictionary, maximum));
}
}

DecompressResult Decompress(Container container, Bytes source, const Limits& limits) noexcept {
    DecompressResult result;
    auto error = Error::allocation_failed;
    try {
        if (source.size() > limits.maximumSourceBytes) error = Error::source_limit;
        else {
            const auto buffer = std::make_unique<std::byte[]>(outputStep);
            error = container == Container::xz ? RunXz(source, limits, buffer.get(), result) : RunLzma(source, limits, buffer.get(), result);
        }
        if (error == Error::none) return result;
    } catch (...) { error = Error::allocation_failed; }
    result = DecompressResult{};
    result.error = error;
    return result;
}

CompressResult Compress(Container container, Bytes source, int preset, const Limits& limits) noexcept {
    CompressResult result;
    const auto fail = [](Error error) {
        CompressResult failed;
        failed.error = error;
        return failed;
    };
    try {
        lzma_options_lzma options{};
        if (preset < 0 || preset > 9 || lzma_lzma_preset(&options, static_cast<std::uint32_t>(preset))) return fail(Error::invalid_option);
        options.dict_size = DictionaryFor(source.size(), options.dict_size);
        const std::array<lzma_filter, 2> filters = {{{container == Container::xz ? LZMA_FILTER_LZMA2 : LZMA_FILTER_LZMA1, &options},
            {LZMA_VLI_UNKNOWN, nullptr}}};
        while (lzma_raw_encoder_memusage(filters.data()) > limits.maximumCodecMemoryBytes) {
            if (options.dict_size <= LZMA_DICT_SIZE_MIN) return fail(Error::memory_limit);
            // Steps through 2^n + 2^(n-1) and 2^n downwards.
            options.dict_size = DictionaryFor(options.dict_size / 2 + 1, options.dict_size);
            result.dictionaryReduced = true;
        }
        result.dictionaryBytes = options.dict_size;
        Coder coder;
        auto& stream = coder.stream;
        const auto ready = container == Container::xz ? lzma_stream_encoder(&stream, filters.data(), LZMA_CHECK_CRC64)
                                                      : lzma_alone_encoder(&stream, &options);
        if (ready != LZMA_OK) return fail(Error::allocation_failed);
        const auto buffer = std::make_unique<std::byte[]>(outputStep);
        stream.next_in = Pointer(source);
        stream.avail_in = source.size();
        for (auto state = LZMA_OK; state != LZMA_STREAM_END;) {
            stream.next_out = reinterpret_cast<std::uint8_t*>(buffer.get());
            stream.avail_out = outputStep;
            state = lzma_code(&stream, LZMA_FINISH);
            if (state != LZMA_OK && state != LZMA_STREAM_END) return fail(Error::allocation_failed);
            const std::size_t produced = outputStep - stream.avail_out;
            if (produced > limits.maximumOutputBytes - result.bytes.size()) return fail(Error::output_limit);
            result.bytes.insert(result.bytes.end(), buffer.get(), buffer.get() + produced);
        }
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}

bool LooksLike(Container container, Bytes source) noexcept {
    if (container == Container::xz) return CheckMagic(source, Error::not_xz) == Error::none;
    if (source.size() < lzmaHeaderBytes + 5 || Byte(source, 0) >= 9 * 5 * 5 || Byte(source, lzmaHeaderBytes) != 0) return false;
    const unsigned properties = Byte(source, 0);
    if (properties % 9 + properties / 9 % 5 > LZMA_LCLP_MAX) return false;
    const auto dictionary = LittleEndian(source, 1, 4), size = LittleEndian(source, 5, 8);
    if (dictionary < LZMA_DICT_SIZE_MIN || (size != unknownSize && size >= std::uint64_t{1} << 38)) return false;
    if (dictionary == 0xffffffffu) return true;
    const auto lowest = dictionary & (~dictionary + 1); // 2^n, or 2^n + 2^(n-1) = 3 * 2^(n-1)
    return dictionary == lowest || dictionary == 3 * lowest;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::expansion_limit: return "model_limit"; // the same budget and code as every archive capsule
        case Error::stream_limit: return "entry_limit";
        case Error::memory_limit: return "memory_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_xz: return "not_xz";
        case Error::not_lzma: return "not_lzma";
        case Error::truncated: return "truncated";
        case Error::unsupported_stream_flags: return "unsupported_stream_flags";
        case Error::unsupported_check: return "unsupported_check";
        case Error::unsupported_filter: return "unsupported_filter";
        case Error::unsupported_properties: return "unsupported_properties";
        case Error::corrupt_data: return "corrupt_data";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::invalid_padding: return "invalid_padding";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The compressed stream was converted.";
        case Error::source_limit: return "The compressed file is larger than this conversion admits.";
        case Error::output_limit: return "The compressed output is larger than this conversion admits.";
        case Error::expansion_limit: return "The compressed file expands to more data than this conversion admits.";
        case Error::stream_limit: return "The file holds more xz streams than this conversion admits.";
        case Error::memory_limit: return "The compression dictionary needs more memory than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_xz: return "The file is not xz data.";
        case Error::not_lzma: return "The file is not .lzma data.";
        case Error::truncated: return "The compressed file is truncated.";
        case Error::unsupported_stream_flags: return "The xz stream header sets flags reserved for a newer format version.";
        case Error::unsupported_check: return "The xz stream uses an integrity check other than CRC32, CRC64 or SHA-256.";
        case Error::unsupported_filter: return "An xz block uses an unknown filter, filter option or reserved header flag.";
        case Error::unsupported_properties: return "The .lzma file uses literal coding properties (lc + lp above 4) that are not supported.";
        case Error::corrupt_data: return "The compressed data is corrupt.";
        case Error::checksum_mismatch: return "The decompressed data does not match the integrity check stored in the xz file.";
        case Error::invalid_padding: return "The zero padding after an xz stream is not a multiple of four bytes.";
        case Error::trailing_data: return "The file has other data after the end of the compressed stream.";
        case Error::invalid_option: return "The compression preset must be an integer from 0 to 9.";
    }
    return "The conversion failed.";
}
} // namespace arken::fmt::xz
