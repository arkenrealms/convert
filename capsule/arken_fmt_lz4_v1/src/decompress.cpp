#include "arken_fmt_lz4_v1/lz4.hpp"
#include <algorithm>
#include <lz4.h>
#include <memory>
#ifndef XXH_NAMESPACE
#define XXH_NAMESPACE LZ4_ // as recipe lz4-1.10.0-convert-v1 compiles it: no clash with another xxHash copy
#endif
#include <xxhash.h>

// The frame layer is parsed here rather than through LZ4F_decompress so that every rejection is
// typed, a declared size of zero is checked (the library reads it as "unknown") and the
// expansion budget is applied block by block. Block decoding and XXH32 are the library's.
namespace arken::fmt::lz4 {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::uint32_t frameMagic = 0x184d2204u, legacyMagic = 0x184c2102u, skippableMagic = 0x184d2a50u;
constexpr std::size_t legacyBlockBytes = 8u << 20;
constexpr std::size_t legacyBound = LZ4_COMPRESSBOUND(8u << 20); // a larger "block size" is the next frame's magic
constexpr std::size_t windowBytes = 64u << 10;

unsigned Byte(Bytes b, std::size_t p) { return std::to_integer<unsigned>(b[p]); }
std::uint32_t Le32(Bytes b, std::size_t p) {
    return Byte(b, p) | (Byte(b, p + 1) << 8) | (Byte(b, p + 2) << 16) | (std::uint32_t(Byte(b, p + 3)) << 24);
}
bool IsSkippable(std::uint32_t magic) { return (magic & 0xfffffff0u) == skippableMagic; }
bool AllZero(Bytes b) { return std::all_of(b.begin(), b.end(), [](std::byte v) { return v == std::byte{0}; }); }
// Fewer than four bytes that could start another frame.
bool MagicPrefix(Bytes b) {
    for (const std::uint32_t magic : {frameMagic, legacyMagic, skippableMagic}) {
        bool same = true;
        for (std::size_t i = 0; i < b.size(); ++i) {
            const unsigned mask = magic == skippableMagic && i == 0 ? 0xf0u : 0xffu;
            same = same && (Byte(b, i) & mask) == ((magic >> (8 * i)) & 0xffu);
        }
        if (same) return true;
    }
    return false;
}
// The format calls a match offset of zero a corrupt block, but the library accepts it and writes zero
// bytes. Walks the sequences of a block that already decoded.
bool ValidOffsets(Bytes block) {
    std::size_t at = 0;
    const auto length = [&](std::size_t nibble) {
        if (nibble != 15) return nibble;
        unsigned next = 255;
        while (next == 255 && at < block.size()) nibble += next = Byte(block, at++);
        return nibble;
    };
    while (at < block.size()) {
        const unsigned token = Byte(block, at++);
        const std::size_t literals = length(token >> 4);
        if (block.size() - at < literals) return false;
        at += literals;
        if (at == block.size()) return true; // the last sequence has no match
        if (block.size() - at < 2 || (Byte(block, at) | Byte(block, at + 1)) == 0) return false;
        at += 2;
        (void)length(token & 15);
    }
    return false;
}
struct FreeState {
    void operator()(XXH32_state_t* state) const noexcept { XXH32_freeState(state); }
};

class Reader {
public:
    Reader(Bytes source, const Limits& limits, DecompressResult& result) : source_(source), limits_(limits), result_(result) {}
    Error run() {
        if (source_.size() > limits_.maximumSourceBytes) return Error::source_limit;
        while (at_ < source_.size()) {
            const auto rest = source_.subspan(at_);
            const bool first = !result_.frames && !result_.skippableFrames;
            if (!first && result_.frames && AllZero(rest)) {
                // A cut inside a legacy block size can look like padding, so it needs four bytes there.
                if (afterLegacy_ && rest.size() < 4) return Error::truncated;
                result_.zeroPaddingBytes = rest.size();
                return Error::none;
            }
            if (rest.size() < 4) {
                if (first) return Error::not_lz4;
                if (afterSize_) {
                    result_.trailingBytesIgnored = rest.size();
                    return Error::none;
                }
                return afterLegacy_ || MagicPrefix(rest) ? Error::truncated : Error::trailing_data;
            }
            const auto magic = Le32(rest, 0);
            const bool known = magic == frameMagic || magic == legacyMagic || IsSkippable(magic);
            if (!known && afterSize_) { // the verified size proves the stream complete: a kernel image cut out of its boot file
                result_.trailingBytesIgnored = rest.size();
                return Error::none;
            }
            if (!known) return result_.frames ? Error::trailing_data : Error::not_lz4;
            afterSize_ = false;
            if (result_.frames + result_.skippableFrames >= limits_.maximumFrames) return Error::frame_limit;
            at_ += 4;
            const auto error = magic == frameMagic ? frame() : magic == legacyMagic ? legacy() : skippable();
            if (error != Error::none) return error;
            afterLegacy_ = magic == legacyMagic && !afterSize_;
        }
        if (result_.frames) return Error::none;
        return result_.skippableFrames ? Error::no_data_frame : Error::not_lz4;
    }

private:
    [[nodiscard]] std::size_t left() const { return source_.size() - at_; }
    [[nodiscard]] std::uint64_t budget() const { return limits_.maximumExpandedBytes - result_.bytes.size(); }
    Error append(Bytes bytes) {
        if (bytes.size() > budget()) return Error::expansion_limit;
        result_.bytes.insert(result_.bytes.end(), bytes.begin(), bytes.end());
        return Error::none;
    }
    void needScratch(std::size_t size) {
        if (scratchBytes_ >= size) return;
        scratchBytes_ = 0;
        scratch_ = std::make_unique_for_overwrite<std::byte[]>(size);
        scratchBytes_ = size;
    }
    // Decodes one compressed block into scratch; `history` is preceding output it may refer to.
    Error decode(Bytes block, std::size_t maximum, Bytes history, Bytes& out) {
        needScratch(maximum);
        const int size = LZ4_decompress_safe_usingDict(reinterpret_cast<const char*>(block.data()), reinterpret_cast<char*>(scratch_.get()),
            static_cast<int>(block.size()), static_cast<int>(maximum), reinterpret_cast<const char*>(history.data()), static_cast<int>(history.size()));
        if (size < 0 || !ValidOffsets(block)) return Error::invalid_block;
        out = Bytes(scratch_.get(), static_cast<std::size_t>(size));
        return Error::none;
    }
    Error skippable() {
        if (left() < 4) return Error::truncated;
        const std::size_t size = Le32(source_, at_);
        at_ += 4;
        if (left() < size) return Error::truncated;
        at_ += size;
        ++result_.skippableFrames;
        result_.skippableBytes += size;
        return Error::none;
    }
    Error frame() {
        const auto descriptor = at_;
        if (left() < 3) return Error::truncated;
        const unsigned flags = Byte(source_, at_), block = Byte(source_, at_ + 1);
        const bool independent = flags & 0x20, blockChecksum = flags & 0x10, sized = flags & 8, checksum = flags & 4, dictionary = flags & 1;
        if ((flags >> 6) != 1) return Error::unsupported_version;
        if ((flags & 2) || (block & 0x8f)) return Error::reserved_flags;
        at_ += 2;
        const std::size_t optional = (sized ? 8u : 0u) + (dictionary ? 4u : 0u);
        if (left() < optional + 1) return Error::truncated;
        std::uint64_t declared = 0;
        if (sized) declared = Le32(source_, at_) | (std::uint64_t(Le32(source_, at_ + 4)) << 32);
        at_ += optional;
        const auto header = source_.subspan(descriptor, at_ - descriptor);
        if (((XXH32(header.data(), header.size(), 0) >> 8) & 0xff) != Byte(source_, at_)) return Error::header_checksum_mismatch;
        ++at_;
        const unsigned blockId = block >> 4;
        if (blockId < 4) return Error::unsupported_block_size;
        if (dictionary) return Error::unsupported_dictionary;
        if (sized && declared > budget()) return Error::expansion_limit;
        const std::size_t blockMaximum = std::size_t{1} << (8 + 2 * blockId);
        const std::size_t start = result_.bytes.size();
        if (sized && !result_.frames) // one compressed byte never yields more than 255
            result_.bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(declared, std::uint64_t(left()) * 255)));
        if (checksum) {
            if (!state_) state_.reset(XXH32_createState());
            if (!state_) return Error::allocation_failed;
            (void)XXH32_reset(state_.get(), 0);
        }
        for (;;) {
            if (left() < 4) return Error::truncated;
            const auto word = Le32(source_, at_);
            at_ += 4;
            if (word == 0) break;
            const std::size_t size = word & 0x7fffffffu;
            if (size > blockMaximum) return Error::invalid_block;
            if (left() < size + (blockChecksum ? 4u : 0u)) return Error::truncated;
            const auto stored = source_.subspan(at_, size);
            at_ += size;
            if (blockChecksum) {
                if (XXH32(stored.data(), stored.size(), 0) != Le32(source_, at_)) return Error::block_checksum_mismatch;
                at_ += 4;
            }
            Bytes data = stored;
            if (!(word >> 31)) {
                Bytes history;
                if (!independent) {
                    const Bytes written = Bytes(result_.bytes).subspan(start);
                    history = written.last(std::min(written.size(), windowBytes));
                }
                const auto error = decode(stored, blockMaximum, history, data);
                if (error != Error::none) return error;
            }
            if (sized && data.size() > declared - (result_.bytes.size() - start)) return Error::size_mismatch;
            if (checksum && !data.empty()) (void)XXH32_update(state_.get(), data.data(), data.size());
            const auto error = append(data);
            if (error != Error::none) return error;
        }
        if (sized && result_.bytes.size() - start != declared) return Error::size_mismatch;
        if (checksum) {
            if (left() < 4) return Error::truncated;
            if (XXH32_digest(state_.get()) != Le32(source_, at_)) return Error::content_checksum_mismatch;
            at_ += 4;
        }
        ++result_.frames;
        result_.uncheckedFrames += !checksum && !blockChecksum;
        return Error::none;
    }
    // Legacy frames have no end mark: they stop at the end of the source or at the next magic number.
    Error legacy() {
        const std::size_t start = result_.bytes.size();
        while (left() >= 4) {
            const auto word = Le32(source_, at_);
            const std::size_t size = result_.bytes.size() - start;
            // The Linux build appends the uncompressed size to `lz4 -l` output. Only a frame whose
            // blocks are all full should go on, but some writers flush short blocks: when the value is
            // also the size of a valid block, it is that block and not a size.
            Bytes data;
            const bool matches = size && word == size && (left() == 4 || size % legacyBlockBytes != 0);
            const bool block = matches && word <= legacyBound && left() - 4 >= word
                && decode(source_.subspan(at_ + 4, word), legacyBlockBytes, {}, data) == Error::none;
            if (matches && !block) {
                at_ += 4;
                ++result_.legacySizeTrailers;
                afterSize_ = true;
                break;
            }
            if (word == 0 || word > legacyBound) break;
            at_ += 4;
            if (left() < word) return Error::truncated;
            auto error = block ? Error::none : decode(source_.subspan(at_, word), legacyBlockBytes, {}, data);
            if (error == Error::none) error = append(data);
            if (error != Error::none) return error;
            at_ += word;
        }
        ++result_.frames;
        ++result_.legacyFrames;
        ++result_.uncheckedFrames;
        return Error::none;
    }

    Bytes source_;
    const Limits& limits_;
    DecompressResult& result_;
    std::size_t at_ = 0;
    bool afterLegacy_ = false, afterSize_ = false; // the previous frame was legacy without / with a verified size
    std::unique_ptr<std::byte[]> scratch_;
    std::size_t scratchBytes_ = 0;
    std::unique_ptr<XXH32_state_t, FreeState> state_;
};
}

DecompressResult Decompress(Bytes source, const Limits& limits) noexcept {
    DecompressResult result;
    Error error = Error::allocation_failed;
    try {
        error = Reader(source, limits, result).run();
        if (error == Error::none) return result;
    } catch (...) { error = Error::allocation_failed; }
    result = DecompressResult{};
    result.error = error;
    return result;
}
bool LooksLikeLz4(Bytes source) noexcept {
    std::size_t at = 0;
    for (int skipped = 0; skipped < 16 && source.size() - at >= 4; ++skipped) {
        const auto magic = Le32(source, at);
        if (magic == frameMagic || magic == legacyMagic) return true;
        if (!IsSkippable(magic) || source.size() - at < 8) return false;
        const std::size_t size = Le32(source, at + 4);
        at += 8;
        if (source.size() - at < size) return false;
        at += size;
    }
    return false;
}
} // namespace arken::fmt::lz4
