#include "container.hpp"
#include <algorithm>
#include <bit>
#include <cstring>

namespace arken::fmt::wavpack::detail {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::size_t kHeader = 32;
constexpr std::uint32_t kMaximumBlockBytes = 1024 * 1024; // the format's own bound, as libwavpack enforces it
constexpr std::uint32_t kMaximumBlockFrames = 0x30000;    // likewise
constexpr std::uint32_t kMaximumLeadingBlocks = 16;       // metadata-only blocks before audio that libwavpack reads
// Block header flags.
constexpr std::uint32_t kBytesMask = 3, kMono = 4, kHybrid = 8, kFloat = 0x80, kInitial = 0x800, kFinal = 0x1000,
    kChecksum = 0x10000000, kFalseStereo = 0x40000000, kDsd = 0x80000000;
// Metadata ids (low six bits); 0x20 marks an item a reader may ignore.
enum Id : std::uint32_t {
    id_optional = 0x20, id_wv = 0x0a, id_wvc = 0x0b, id_wvx = 0x0c, id_channels = 0x0d, id_dsd = 0x0e,
    id_riff_header = 0x21, id_riff_trailer = 0x22, id_alt_header = 0x23, id_alt_trailer = 0x24, id_config = 0x25,
    id_md5 = 0x26, id_sample_rate = 0x27, id_extension = 0x28, id_alt_md5 = 0x29, id_new_config = 0x2a,
    id_identities = 0x2b, id_new_wvx = 0x2c, id_checksum = 0x2f
};

std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t U16(Bytes b, std::size_t p) { return U8(b, p) | (U8(b, p + 1) << 8); }
std::uint32_t U32(Bytes b, std::size_t p) { return U16(b, p) | (U16(b, p + 2) << 16); }
bool Is(Bytes b, std::size_t p, std::string_view text) {
    return b.size() >= p && b.size() - p >= text.size() && std::memcmp(b.data() + p, text.data(), text.size()) == 0;
}

struct Header {
    std::uint32_t bytes = 0, version = 0, frames = 0, flags = 0;
    std::uint64_t index = 0;
    std::optional<std::uint64_t> total;
};

struct Walker {
    Bytes source;
    const Limits& limits;
    Layout out;
    bool sawAudio = false, sawWvStream = false, sawWvcStream = false, sawFloat = false, sawDsd = false;
    std::optional<std::uint32_t> declaredChannels;
    std::optional<std::uint64_t> total;
    // The multichannel group being assembled: one block per mono or stereo stream.
    bool open = false;
    std::uint32_t groupFrames = 0, groupChannels = 0;
    std::uint64_t groupIndex = 0;

    bool fail(Error error) { out.error = error; return false; }
    bool countTag(std::uint32_t Report::* kind, std::uint64_t bytes) {
        auto& r = out.report;
        if (r.id3v1Tags + r.id3v2Tags + r.apeTags >= limits.maximumTags || bytes > limits.maximumTagBytes) return fail(Error::metadata_limit);
        ++(r.*kind);
        r.tagBytes += bytes;
        return true;
    }

    // Size of an ID3v2 tag at p, 0 when there is none; nullopt when it runs past the end.
    std::optional<std::uint64_t> id3v2(std::size_t p, std::size_t end) const {
        if (end - p < 10 || !Is(source, p, "ID3")) return 0;
        std::uint64_t size = 0;
        for (std::size_t i = 6; i < 10; ++i) {
            if (U8(source, p + i) & 0x80) return 0;
            size = (size << 7) | U8(source, p + i);
        }
        size += 10 + ((U8(source, p + 5) & 0x10) ? 10u : 0u);
        if (size > end - p) return std::nullopt;
        return size;
    }
    // APE header or footer at p: the tag's size without its header, or 0.
    std::uint64_t ape(std::size_t p, bool header) const {
        if (!Is(source, p, "APETAGEX") || source.size() - p < 32) return 0;
        const std::uint32_t version = U32(source, p + 8), size = U32(source, p + 12), flags = U32(source, p + 20);
        if ((version != 1000 && version != 2000) || size < 32 || bool(flags & 0x20000000u) != header) return 0;
        return size;
    }

    bool leadingTags(std::size_t& at) {
        for (;;) {
            const auto id3 = id3v2(at, source.size());
            if (!id3) return fail(Error::truncated);
            if (*id3) {
                if (!countTag(&Report::id3v2Tags, *id3)) return false;
                at += static_cast<std::size_t>(*id3);
                continue;
            }
            const std::uint64_t size = ape(at, true);
            if (!size) return true;
            if (size + 32 > source.size() - at) return fail(Error::truncated);
            if (!countTag(&Report::apeTags, size + 32)) return false;
            at += static_cast<std::size_t>(size + 32);
        }
    }

    bool channelInfo(Bytes data) {
        // One to five bytes: count and mask. Six or seven: 12-bit count-1 and stream count-1, then the mask.
        if (data.empty() || data.size() > 7) return fail(Error::invalid_header);
        if (declaredChannels) return true; // later blocks repeat it; the first one counts
        std::uint32_t channels = 0, mask = 0;
        std::size_t p = 1;
        if (data.size() >= 6) {
            channels = (U8(data, 0) | ((U8(data, 2) & 0x0f) << 8)) + 1;
            p = 3;
        } else channels = U8(data, 0);
        for (unsigned shift = 0; p < data.size(); ++p, shift += 8) mask |= U8(data, p) << shift;
        if (channels == 0 || channels > limits.maximumChannels) return fail(Error::channel_limit);
        if (std::popcount(mask) > static_cast<int>(channels)) return fail(Error::invalid_header);
        declaredChannels = channels;
        out.channelMask = mask;
        return true;
    }

    // Verifies one whole block (`block` includes its header): metadata framing and checksum.
    bool metadata(Bytes block, const Header& header) {
        std::size_t p = kHeader;
        bool checksumSeen = false, wv = false;
        while (p < block.size()) {
            if (block.size() - p < 2) return fail(Error::corrupt_block);
            const std::size_t itemStart = p;
            const std::uint32_t raw = U8(block, p), id = raw & 0x3f;
            std::uint32_t size = U8(block, p + 1) << 1;
            p += 2;
            if (raw & 0x80) {
                if (block.size() - p < 2) return fail(Error::corrupt_block);
                size += U16(block, p) << 9;
                p += 2;
            }
            if (size > block.size() - p) return fail(Error::corrupt_block);
            if ((raw & 0x40) && !size) return fail(Error::corrupt_block);
            const Bytes data = block.subspan(p, size - ((raw & 0x40) ? 1u : 0u));
            p += size;
            auto& r = out.report;
            switch (id) {
                case id_wv: wv = true; sawWvStream = true; break;
                case id_wvc: sawWvcStream = true; break;
                case id_dsd: sawDsd = true; break;
                case id_channels: if (!channelInfo(data)) return false; break;
                case id_riff_header: case id_riff_trailer: case id_alt_header: case id_alt_trailer: r.wrapperBytes += data.size(); break;
                case id_identities: if (!r.channelIdentities) r.channelIdentities = static_cast<std::uint32_t>(data.size()); break;
                case id_config: if (data.size() >= 3 && (U8(data, 2) & 0x08)) out.md5Declared = true; break;
                case id_md5: case id_alt_md5:
                    if (data.size() != 16) return fail(Error::corrupt_block);
                    out.md5.emplace();
                    std::memcpy(out.md5->data(), data.data(), 16);
                    break;
                case id_checksum: {
                    // sum = sum * 3 + word over the block before this item; four or two bytes stored.
                    if ((raw & 0x40) || (size != 2 && size != 4)) return fail(Error::corrupt_block);
                    std::uint32_t sum = 0xffffffffu;
                    for (std::size_t i = 0; i + 1 < itemStart; i += 2) sum = sum * 3 + U16(block, i);
                    if (size == 4 ? U32(data, 0) != sum : U16(data, 0) != ((sum ^ (sum >> 16)) & 0xffff)) return fail(Error::corrupt_block);
                    checksumSeen = true;
                    break;
                }
                case id_wvx: case id_new_wvx: case id_sample_rate: case id_extension: case id_new_config: break;
                default:
                    if (id & id_optional) ++r.unknownMetadata;
                    else if (id > id_dsd) return fail(Error::unsupported_metadata);
                    break;
            }
        }
        if ((header.flags & kChecksum) && !checksumSeen) return fail(Error::corrupt_block);
        if (header.frames && !wv && !sawWvcStream && !sawDsd) // a correction block can be empty when nothing was lost
            return fail((header.flags & kHybrid) ? Error::unsupported_correction_file : Error::corrupt_block);
        return true;
    }

    bool parseHeader(std::size_t at, Header& h) {
        const std::size_t left = source.size() - at;
        if (left < 10) return fail(Error::truncated);
        // Legacy (1.x-3.x) blocks keep a small version number in the same place.
        h.version = U16(source, at + 8);
        if (h.version < 0x402 || h.version > 0x410) return fail(Error::unsupported_version);
        if (left < kHeader) return fail(Error::truncated);
        const std::uint32_t size = U32(source, at + 4);
        if (size < kHeader - 8 || (size & 1) || size >= kMaximumBlockBytes) return fail(Error::corrupt_block);
        h.bytes = size + 8;
        if (h.bytes > left) return fail(Error::truncated);
        const std::uint32_t total32 = U32(source, at + 12);
        if (total32 != 0xffffffffu) {
            const std::uint64_t high = U8(source, at + 11);
            h.total = total32 + (high << 32) - high;
        }
        h.index = U32(source, at + 16) + (std::uint64_t(U8(source, at + 10)) << 32);
        h.frames = U32(source, at + 20);
        h.flags = U32(source, at + 24);
        if (h.frames >= kMaximumBlockFrames) return fail(Error::corrupt_block);
        return true;
    }

    bool audioBlock(const Header& h) {
        if (h.flags & kDsd || sawDsd) return fail(Error::unsupported_dsd);
        if (h.flags & kFloat) return fail(Error::unsupported_float);
        if ((h.flags & kMono) && (h.flags & kFalseStereo)) return fail(Error::corrupt_block);
        const std::uint32_t width = (h.flags & kBytesMask) + 1, shift = (h.flags >> 13) & 0x1f;
        if (shift >= width * 8) return fail(Error::invalid_header);
        if (!sawAudio) {
            sawAudio = true;
            out.report.streamVersion = h.version;
            out.containerBytes = width;
            out.paddingBits = shift;
            if (h.index) return fail(Error::truncated); // the start of the recording is missing
            if (h.total && *h.total) total = h.total;
            out.report.unknownLength = !total;
            out.channels = declaredChannels.value_or((h.flags & kMono) ? 1u : 2u);
            if (out.channels > limits.maximumChannels) return fail(Error::channel_limit);
            if (total && *total > limits.maximumTotalSamples / out.channels) return fail(Error::sample_limit);
        }
        if (width != out.containerBytes) return fail(Error::invalid_layout);
        out.paddingBits = std::min(out.paddingBits, shift);
        out.hybrid = out.hybrid || (h.flags & kHybrid);
        if (h.flags & kInitial) {
            if (open || h.index != out.frames) return fail(Error::invalid_layout);
            open = true;
            groupIndex = h.index; groupFrames = h.frames; groupChannels = 0;
        } else if (!open || h.index != groupIndex || h.frames != groupFrames) return fail(Error::invalid_layout);
        groupChannels += (h.flags & kMono) ? 1u : 2u;
        if (groupChannels > out.channels) return fail(Error::invalid_layout);
        if (h.flags & kFinal) {
            if (groupChannels != out.channels) return fail(Error::invalid_layout);
            open = false;
            out.frames += groupFrames;
            if (out.frames > limits.maximumTotalSamples / out.channels) return fail(Error::sample_limit);
            if (total && out.frames > *total) return fail(Error::invalid_layout);
        }
        return true;
    }

    bool trailing(std::size_t at) {
        // Tags end the file, last one last; anything left between the blocks and the tags is counted.
        std::size_t end = source.size();
        while (end > at) {
            if (end - at >= 128 && Is(source, end - 128, "TAG")) {
                if (!countTag(&Report::id3v1Tags, 128)) return false;
                end -= 128;
                continue;
            }
            if (end - at >= 32) {
                std::uint64_t size = ape(end - 32, false);
                if (size && (U32(source, end - 32 + 20) & 0x80000000u)) size += 32; // the size excludes the header
                if (size && size <= end - at) {
                    if (!countTag(&Report::apeTags, size)) return false;
                    end -= static_cast<std::size_t>(size);
                    continue;
                }
            }
            break;
        }
        while (at < end) {
            const auto id3 = id3v2(at, end);
            if (!id3 || !*id3) break;
            if (!countTag(&Report::id3v2Tags, *id3)) return false;
            at += static_cast<std::size_t>(*id3);
        }
        out.report.trailingBytes = end - at;
        if (at == end) return true;
        // A cut block, or a damaged one that no longer starts with its magic, is not trailing data.
        const std::size_t head = std::min<std::size_t>(end - at, 4);
        if (std::memcmp(source.data() + at, "wvpk", head) == 0) return fail(Error::truncated);
        if (!total) return fail(Error::corrupt_block);
        return true;
    }

    bool run() {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
        std::size_t at = 0;
        if (!leadingTags(at)) return false;
        if (Is(source, at, "RIFF")) { // WavPack 1.x-3.x files start with the original WAV header
            const std::size_t window = std::min<std::size_t>(source.size() - at, 65536);
            const std::string_view head(reinterpret_cast<const char*>(source.data()) + at, window);
            return fail(head.find("wvpk") == std::string_view::npos ? Error::wrong_magic : Error::unsupported_version);
        }
        if (!Is(source, at, "wvpk")) return fail(source.size() - at < 4 ? Error::truncated : Error::wrong_magic);
        out.firstBlock = at;
        while (Is(source, at, "wvpk")) {
            Header h;
            if (!parseHeader(at, h)) return false;
            ++out.report.blocks;
            if (!sawAudio && !h.frames && out.report.blocks > kMaximumLeadingBlocks) return fail(Error::metadata_limit);
            if (!h.frames && open) return fail(Error::invalid_layout);
            if (h.frames && (h.flags & kFloat)) sawFloat = true;
            if (!metadata(source.subspan(at, h.bytes), h)) return false;
            if (h.frames && sawWvcStream && !sawWvStream) return fail(Error::unsupported_correction_file);
            if (h.frames && !audioBlock(h)) return false;
            at += h.bytes;
        }
        out.blockEnd = at;
        if (!trailing(at)) return false;
        if (!sawAudio) return fail(Error::no_audio);
        if (open || (total && out.frames != *total)) return fail(out.report.trailingBytes ? Error::corrupt_block : Error::truncated);
        if (out.md5Declared && !out.md5) return fail(Error::truncated); // the signature is written after the audio
        return true;
    }
};
} // namespace

Layout Walk(Bytes source, const Limits& limits) noexcept {
    Walker walker{.source = source, .limits = limits, .out = {}, .declaredChannels = {}, .total = {}};
    walker.run();
    return walker.out;
}
} // namespace arken::fmt::wavpack::detail
