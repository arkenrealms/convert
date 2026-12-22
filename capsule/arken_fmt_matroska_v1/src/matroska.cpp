#include "detail.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <new>

namespace arken::fmt::matroska {
namespace detail {
namespace {
namespace id {
constexpr std::uint32_t ebml = 0x1A45DFA3, readVersion = 0x42F7, maxIdLength = 0x42F2, maxSizeLength = 0x42F3,
    docType = 0x4282, docTypeReadVersion = 0x4285, voidElement = 0xEC, crc32 = 0xBF,
    segment = 0x18538067, seekHead = 0x114D9B74, info = 0x1549A966, tracks = 0x1654AE6B, cluster = 0x1F43B675,
    cues = 0x1C53BB6B, attachments = 0x1941A469, chapters = 0x1043A770, tags = 0x1254C367,
    timestampScale = 0x2AD7B1, title = 0x7BA9, trackName = 0x536E, trackEntry = 0xAE, trackNumber = 0xD7, trackType = 0x83, codecId = 0x86,
    codecPrivate = 0x63A2, codecDelay = 0x56AA, audio = 0xE1, samplingFrequency = 0xB5, channels = 0x9F,
    bitDepth = 0x6264, contentEncodings = 0x6D80, contentEncoding = 0x6240, encodingOrder = 0x5031,
    encodingScope = 0x5032, encodingType = 0x5033, compression = 0x5034, compressionAlgorithm = 0x4254,
    compressionSettings = 0x4255, encryption = 0x5035, clusterTimestamp = 0xE7, simpleBlock = 0xA3,
    blockGroup = 0xA0, block = 0xA1, discardPadding = 0x75A2, encryptedBlock = 0xAF, position = 0xA7, prevSize = 0xAB,
    silentTracks = 0x5854;
}
constexpr std::uint64_t maximumSource = 1ull << 30;
constexpr std::uint32_t maximumEncodings = 4;

struct Element {
    std::uint32_t id = 0;
    bool unknownSize = false;
    std::size_t start = 0, data = 0, end = 0; // end: past the payload (the parent's end when the size is unknown)
};
struct Encoding {
    std::uint64_t order = 0, scope = 1, type = 0, algorithm = 0;
    Bytes settings;
};
struct TrackEntry {
    std::uint64_t number = 0, type = 0;
    std::string codecId;
    Bytes codecPrivate;
    double samplingFrequency = 8000.0;
    std::uint64_t channels = 1, bitDepth = 0, codecDelay = 0;
    bool hasCodecDelay = false, named = false;
    std::vector<Encoding> encodings;
};
struct ClusterRef { std::size_t begin, end; };

class Reader {
public:
    Reader(Bytes source, const Limits& limits, DecodeResult& result) : b_(source), limits_(limits), result_(result) {}

    // Reads the element header at `p`; the payload must end within `end`.
    Error element(std::size_t p, std::size_t end, Element& e) const noexcept {
        const auto shortage = end == b_.size() ? Error::truncated : Error::invalid_element;
        if (p >= end) return shortage;
        const unsigned idLength = unsigned(std::countl_zero(U8(b_, p))) + 1;
        if (idLength > 4) return Error::invalid_element;
        if (idLength >= end - p) return shortage;
        e.start = p;
        e.id = 0;
        for (unsigned i = 0; i < idLength; ++i) e.id = (e.id << 8) | U8(b_, p + i);
        const std::uint32_t valueMask = (std::uint32_t(1) << (7 * idLength)) - 1;
        if ((e.id & valueMask) == 0 || (e.id & valueMask) == valueMask) return Error::invalid_element; // reserved ids
        p += idLength;
        std::uint64_t size = 0;
        unsigned sizeLength = 0;
        if (const auto error = vint(p, end, size, sizeLength); error != Error::none) return error;
        p += sizeLength;
        e.data = p;
        e.unknownSize = size == (std::uint64_t(1) << (7 * sizeLength)) - 1;
        if (e.unknownSize) {
            e.end = end;
            return Error::none;
        }
        if (size > end - p) return size > b_.size() - p ? Error::truncated : Error::invalid_element;
        e.end = p + std::size_t(size);
        return Error::none;
    }
    // Variable-length integer with the length marker removed.
    Error vint(std::size_t p, std::size_t end, std::uint64_t& value, unsigned& length) const noexcept {
        const auto shortage = end == b_.size() ? Error::truncated : Error::invalid_element;
        if (p >= end) return shortage;
        const auto first = U8(b_, p);
        if (first == 0) return Error::invalid_element; // longer than 8 bytes
        length = unsigned(std::countl_zero(first)) + 1;
        if (length > end - p) return shortage;
        value = first & (0xFFu >> length);
        for (unsigned i = 1; i < length; ++i) value = (value << 8) | U8(b_, p + i);
        return Error::none;
    }
    // Calls visit(element) for every child of a sized element. Depth is fixed by the callers.
    template <class Visit> Error children(const Element& parent, Visit visit) const {
        if (parent.unknownSize) return Error::invalid_element; // only Segment and Cluster may be unsized
        for (std::size_t p = parent.data; p < parent.end;) {
            Element e;
            if (const auto error = element(p, parent.end, e); error != Error::none) return error;
            if (e.unknownSize) return Error::invalid_element;
            if (e.id != id::voidElement && e.id != id::crc32)
                if (const Error error = visit(e); error != Error::none) return error;
            p = e.end;
        }
        return Error::none;
    }
    Error unsignedValue(const Element& e, std::uint64_t& out) const noexcept {
        if (e.end - e.data > 8) return Error::invalid_element;
        out = 0;
        for (auto p = e.data; p < e.end; ++p) out = (out << 8) | U8(b_, p);
        return Error::none;
    }
    Error signedValue(const Element& e, std::int64_t& out) const noexcept {
        std::uint64_t raw = 0;
        if (const auto error = unsignedValue(e, raw); error != Error::none) return error;
        const unsigned bits = unsigned(e.end - e.data) * 8;
        if (bits && bits < 64 && (raw >> (bits - 1))) raw |= ~std::uint64_t(0) << bits;
        out = std::int64_t(raw);
        return Error::none;
    }
    Error floatValue(const Element& e, double& out) const noexcept {
        std::uint64_t raw = 0;
        if (const auto error = unsignedValue(e, raw); error != Error::none) return error;
        switch (e.end - e.data) {
        case 0: out = 0; return Error::none;
        case 4: out = double(std::bit_cast<float>(std::uint32_t(raw))); return Error::none;
        case 8: out = std::bit_cast<double>(raw); return Error::none;
        default: return Error::invalid_element;
        }
    }
    Error text(const Element& e, std::string& out) const {
        if (e.end - e.data > 255) return Error::metadata_limit;
        out.clear();
        for (auto p = e.data; p < e.end && U8(b_, p); ++p) out.push_back(char(U8(b_, p)));
        return Error::none;
    }

    Error header(std::size_t& next) {
        if (b_.size() < 4) return Error::truncated;
        if (Be32(b_, 0) != id::ebml) return Error::wrong_magic;
        Element e;
        if (const auto error = element(0, b_.size(), e); error != Error::none) return error;
        if (!e.unknownSize && e.end - e.data > 4096) return Error::metadata_limit;
        std::uint64_t version = 1, idLength = 4, sizeLength = 8, docVersion = 1;
        std::string type = "matroska";
        const auto error = children(e, [&](const Element& c) {
            switch (c.id) {
            case id::readVersion: return unsignedValue(c, version);
            case id::maxIdLength: return unsignedValue(c, idLength);
            case id::maxSizeLength: return unsignedValue(c, sizeLength);
            case id::docTypeReadVersion: return unsignedValue(c, docVersion);
            case id::docType: return text(c, type);
            default: return Error::none;
            }
        });
        if (error != Error::none) return error;
        if (type != "matroska" && type != "webm") return Error::unsupported_doctype;
        if (version > 1 || idLength > 4 || sizeLength > 8 || docVersion > 5) return Error::unsupported_version;
        result_.report.docType = type;
        next = e.end;
        return Error::none;
    }

    // Whole-structure pass over the first segment: Info, Tracks, the cluster list, counts of
    // everything ignored. Every element header of the segment is checked here.
    Error segment(std::size_t p) {
        auto& report = result_.report;
        Element s;
        for (;;) { // Void elements may precede the segment
            if (const auto error = element(p, b_.size(), s); error != Error::none) return error;
            if (s.id == id::segment) break;
            if (s.unknownSize) return Error::invalid_element;
            if (s.id != id::voidElement) ++report.unknownElements;
            p = s.end;
        }
        std::size_t end = s.end;
        for (p = s.data; p < end;) {
            Element e;
            if (const auto error = element(p, end, e); error != Error::none) {
                // Filler that is no element is tolerated only in the header of a live stream.
                if (error != Error::invalid_element || !s.unknownSize || !clusters_.empty()) return error;
                const auto next = nextSegmentLevel(p, end);
                if (next == end) return error;
                report.junkBytes += next - p;
                p = next;
                continue;
            }
            if (s.unknownSize && (e.id == id::ebml || e.id == id::segment)) {
                end = p; // a concatenated file starts here
                break;
            }
            if (e.id == id::cluster) {
                if (e.unknownSize)
                    if (const auto error = measure(e, end); error != Error::none) return error;
                if (clusters_.size() >= limits_.maximumClusters) return Error::metadata_limit;
                clusters_.push_back({e.data, e.end});
                p = e.end;
                continue;
            }
            if (e.unknownSize) { // some live muxers leave Cues and Tags unsized too
                if (e.id != id::cues && e.id != id::tags && e.id != id::seekHead && e.id != id::chapters) return Error::invalid_element;
                if (const auto error = measure(e, end); error != Error::none) return error;
            }
            Error error = Error::none;
            switch (e.id) {
            case id::info:
                if (!haveInfo_) error = info(e);
                haveInfo_ = true;
                break;
            case id::tracks:
                if (!haveTracks_) error = tracks(e); // repeated Tracks elements are copies
                haveTracks_ = true;
                break;
            case id::attachments: ++report.attachments; break;
            case id::chapters: ++report.chapters; break;
            case id::tags: ++report.tags; break;
            case id::seekHead: case id::cues: case id::voidElement: case id::crc32: break;
            default: ++report.unknownElements; break;
            }
            if (error != Error::none) return error;
            p = e.end;
        }
        trailing(end);
        return haveTracks_ ? Error::none : Error::missing_tracks;
    }

    Error select(const DecodeOptions& options, TrackEntry*& chosen) {
        chosen = nullptr;
        for (auto& t : entries_)
            if (t.type == 2 && ++result_.report.audioTracks == options.audioTrack) chosen = &t;
        for (const auto& t : entries_) {
            if (t.type == 1) ++result_.report.videoTracks;
            else if (t.type == 0x11) ++result_.report.subtitleTracks;
            else if (t.type != 2) ++result_.report.otherTracks;
        }
        if (result_.report.audioTracks == 0) return Error::no_audio_track;
        if (!chosen) return Error::track_not_found;
        if (chosen->named) ++result_.report.names;
        if (chosen->number == 0) return Error::invalid_element;
        for (const auto& t : entries_)
            if (&t != chosen && t.number == chosen->number) return Error::invalid_element;
        return Error::none;
    }

    // Collects the selected track's frames and blocks from every cluster.
    Error collect(const TrackEntry& entry, Track& track, std::vector<std::byte>& arena) {
        std::uint32_t deflated = 0;
        for (const auto& encoding : entry.encodings) {
            if (encoding.type != 0) return Error::encrypted_track;
            if (encoding.algorithm != 0 && encoding.algorithm != 3) {
                result_.detail = encoding.algorithm == 1 ? "bzip2" : encoding.algorithm == 2 ? "LZO" : "an unknown method";
                return Error::unsupported_compression;
            }
            if (encoding.algorithm == 0 && ++deflated > 1) { // nested bombs are not worth supporting
                result_.detail = "nested zlib";
                return Error::unsupported_compression;
            }
        }
        track.samplingFrequency = entry.samplingFrequency;
        track.channels = entry.channels;
        track.bitDepth = entry.bitDepth;
        track.codecDelay = entry.codecDelay;
        track.hasCodecDelay = entry.hasCodecDelay;
        track.data = b_;
        // Content encodings are undone from the highest order to the lowest.
        std::vector<Encoding> frameEncodings, privateEncodings;
        for (const auto& encoding : entry.encodings) {
            if (encoding.scope & 1) frameEncodings.push_back(encoding);
            if (encoding.scope & 2) privateEncodings.push_back(encoding);
        }
        if (privateEncodings.empty() || entry.codecPrivate.empty()) {
            track.codecPrivate.assign(entry.codecPrivate.begin(), entry.codecPrivate.end());
        } else {
            if (const auto error = expand(entry.codecPrivate, privateEncodings, limits_.maximumCodecPrivateBytes, track.codecPrivate);
                error != Error::none) return error;
        }
        const auto wanted = entry.number;
        for (const auto& cluster : clusters_) {
            Element parent;
            parent.data = cluster.begin;
            parent.end = cluster.end;
            std::uint64_t base = 0;
            const auto error = children(parent, [&](const Element& e) -> Error {
                if (e.id == id::clusterTimestamp) {
                    if (const auto bad = unsignedValue(e, base); bad != Error::none) return bad;
                    return base > std::uint64_t(1) << 62 ? Error::invalid_timestamp : Error::none;
                }
                if (e.id == id::simpleBlock) return block(e, base, 0, wanted, track);
                if (e.id == id::blockGroup) return group(e, base, wanted, track);
                if (e.id == id::encryptedBlock) ++result_.report.otherBlocks;
                else if (e.id != id::position && e.id != id::prevSize && e.id != id::silentTracks) ++result_.report.unknownElements;
                return Error::none;
            });
            if (error != Error::none) return error;
        }
        if (track.frames.empty()) return Error::no_audio_data;
        if (!frameEncodings.empty()) {
            if (const auto error = expandFrames(frameEncodings, track, arena); error != Error::none) return error;
            track.data = arena;
        }
        return Error::none;
    }
    std::uint64_t scale() const noexcept { return scale_; }

private:
    static bool segmentLevel(std::uint32_t e) noexcept {
        return e == id::cluster || e == id::cues || e == id::tags || e == id::seekHead || e == id::info
            || e == id::tracks || e == id::attachments || e == id::chapters || e == id::segment || e == id::ebml;
    }
    // Next segment-level id within 64 KiB of `p`, or `end`.
    std::size_t nextSegmentLevel(std::size_t p, std::size_t end) const noexcept {
        for (const auto stop = std::min(end, p + 65536); ++p + 4 <= stop;)
            if (segmentLevel(Be32(b_, p))) return p;
        return end;
    }
    // A cluster (or index) of unknown size ends at the next segment-level element.
    Error measure(Element& cluster, std::size_t end) const noexcept {
        std::size_t p = cluster.data;
        while (p < end) {
            Element e;
            if (const auto error = element(p, end, e); error != Error::none) return error;
            if (segmentLevel(e.id)) break;
            if (e.unknownSize && cluster.id == id::cluster) return Error::invalid_element;
            p = e.unknownSize ? e.data : e.end; // an unsized CuePoint: its children follow, flat
        }
        cluster.end = p;
        cluster.unknownSize = false;
        return Error::none;
    }
    // Everything after the first segment is ignored but never silently.
    void trailing(std::size_t p) noexcept {
        while (p < b_.size()) {
            Element e;
            if (element(p, b_.size(), e) != Error::none) break;
            if (e.id == id::segment) ++result_.report.additionalSegments;
            else if (e.id != id::ebml && e.id != id::voidElement) break;
            p = e.end;
        }
        result_.report.trailingBytes = b_.size() - p;
    }
    Error info(const Element& e) {
        const auto error = children(e, [&](const Element& c) {
            if (c.id == id::title && c.end > c.data) ++result_.report.names;
            return c.id == id::timestampScale ? unsignedValue(c, scale_) : Error::none;
        });
        if (error != Error::none) return error;
        return scale_ == 0 || scale_ > 1'000'000'000'000ull ? Error::invalid_timestamp : Error::none;
    }
    Error tracks(const Element& e) {
        return children(e, [&](const Element& c) {
            if (c.id != id::trackEntry) return Error::none;
            if (entries_.size() >= limits_.maximumTracks) return Error::metadata_limit;
            entries_.emplace_back();
            return trackEntry(c, entries_.back());
        });
    }
    Error trackEntry(const Element& e, TrackEntry& t) {
        return children(e, [&](const Element& c) {
            switch (c.id) {
            case id::trackNumber: return unsignedValue(c, t.number);
            case id::trackType: return unsignedValue(c, t.type);
            case id::codecId: return text(c, t.codecId);
            case id::codecPrivate:
                // Video tracks may carry large private data; only audio tracks are ever read.
                t.codecPrivate = b_.subspan(c.data, c.end - c.data);
                return Error::none;
            case id::trackName: t.named = c.end > c.data; return Error::none;
            case id::codecDelay: t.hasCodecDelay = true; return unsignedValue(c, t.codecDelay);
            case id::audio:
                return children(c, [&](const Element& a) {
                    switch (a.id) {
                    case id::samplingFrequency: return floatValue(a, t.samplingFrequency);
                    case id::channels: return unsignedValue(a, t.channels);
                    case id::bitDepth: return unsignedValue(a, t.bitDepth);
                    default: return Error::none;
                    }
                });
            case id::contentEncodings:
                return children(c, [&](const Element& a) {
                    if (a.id != id::contentEncoding) return Error::none;
                    if (t.encodings.size() >= maximumEncodings) return Error::metadata_limit;
                    t.encodings.emplace_back();
                    const auto error = contentEncoding(a, t.encodings.back());
                    std::stable_sort(t.encodings.begin(), t.encodings.end(),
                        [](const Encoding& x, const Encoding& y) { return x.order > y.order; });
                    return error;
                });
            default: return Error::none;
            }
        });
    }
    Error contentEncoding(const Element& e, Encoding& encoding) {
        return children(e, [&](const Element& c) {
            switch (c.id) {
            case id::encodingOrder: return unsignedValue(c, encoding.order);
            case id::encodingScope: return unsignedValue(c, encoding.scope);
            case id::encodingType: return unsignedValue(c, encoding.type);
            case id::encryption: encoding.type = 1; return Error::none;
            case id::compression:
                return children(c, [&](const Element& a) {
                    if (a.id == id::compressionAlgorithm) return unsignedValue(a, encoding.algorithm);
                    if (a.id == id::compressionSettings) {
                        if (a.end - a.data > 4096) return Error::metadata_limit;
                        encoding.settings = b_.subspan(a.data, a.end - a.data);
                    }
                    return Error::none;
                });
            default: return Error::none;
            }
        });
    }
    Error group(const Element& e, std::uint64_t base, std::uint64_t wanted, Track& track) {
        std::int64_t discard = 0;
        Element inner;
        const auto error = children(e, [&](const Element& c) {
            if (c.id == id::block) {
                if (inner.id) return Error::invalid_element;
                inner = c;
            }
            return c.id == id::discardPadding ? signedValue(c, discard) : Error::none;
        });
        if (error != Error::none) return error;
        return inner.id ? block(inner, base, discard, wanted, track) : Error::invalid_element;
    }
    Error block(const Element& e, std::uint64_t base, std::int64_t discard, std::uint64_t wanted, Track& track) {
        std::uint64_t number = 0;
        unsigned length = 0;
        if (vint(e.data, e.end, number, length) != Error::none) return Error::invalid_element;
        std::size_t p = e.data + length;
        if (e.end - p < 3) return Error::invalid_element;
        if (number != wanted) {
            ++result_.report.otherBlocks;
            return Error::none;
        }
        if (discard == std::numeric_limits<std::int64_t>::min()) return Error::invalid_element;
        const auto relative = std::int16_t(std::uint16_t(Be16(b_, p)));
        const auto lacing = (U8(b_, p + 2) >> 1) & 3u;
        p += 3;
        const auto index = std::uint32_t(track.blocks.size()); // bounded: each block adds at least one frame
        std::uint32_t count = 1;
        if (lacing) {
            if (p >= e.end) return Error::invalid_lacing;
            count = std::uint32_t(U8(b_, p++)) + 1;
        }
        if (track.frames.size() + count > limits_.maximumFrames) return Error::frame_limit;
        const auto push = [&](std::uint64_t size) {
            if (size > limits_.maximumFrameBytes) return false;
            track.frames.push_back({0, std::uint32_t(size), index});
            return true;
        };
        const auto firstFrame = track.frames.size();
        std::uint64_t used = 0; // bytes claimed by every frame but the last
        if (lacing == 1) { // Xiph: 255-continued sizes
            for (std::uint32_t i = 0; i + 1 < count; ++i) {
                std::uint64_t size = 0;
                for (std::uint8_t part = 255; part == 255;) {
                    if (p >= e.end) return Error::invalid_lacing;
                    part = U8(b_, p++);
                    size += part;
                }
                used += size;
                if (!push(size)) return Error::frame_size_limit;
            }
        } else if (lacing == 3) { // EBML: first size, then signed differences
            std::int64_t size = 0;
            for (std::uint32_t i = 0; i + 1 < count; ++i) {
                std::uint64_t value = 0;
                if (vint(p, e.end, value, length) != Error::none) return Error::invalid_lacing;
                p += length;
                if (i == 0) size = std::int64_t(value);
                else size += std::int64_t(value) - ((std::int64_t(1) << (7 * length - 1)) - 1);
                if (size < 0) return Error::invalid_lacing;
                if (!push(std::uint64_t(size))) return Error::frame_size_limit;
                used += std::uint64_t(size);
            }
        } else if (lacing == 2) { // fixed: equal sizes
            if ((e.end - p) % count) return Error::invalid_lacing;
            const auto size = (e.end - p) / count;
            for (std::uint32_t i = 0; i + 1 < count; ++i)
                if (!push(size)) return Error::frame_size_limit;
            used = std::uint64_t(size) * (count - 1);
        }
        if (used > e.end - p) return Error::invalid_lacing;
        if (!push(e.end - p - used)) return Error::frame_size_limit;
        for (auto i = firstFrame; i < track.frames.size(); ++i) {
            track.frames[i].offset = p;
            p += track.frames[i].size;
        }
        track.blocks.push_back({std::int64_t(base) + relative, discard, 0});
        return Error::none;
    }
    Error expand(Bytes input, const std::vector<Encoding>& encodings, std::uint64_t limit, std::vector<std::byte>& out) {
        out.assign(input.begin(), input.end());
        for (const auto& encoding : encodings) {
            if (encoding.algorithm == 3) {
                if (out.size() + encoding.settings.size() > limit) return Error::frame_size_limit;
                out.insert(out.begin(), encoding.settings.begin(), encoding.settings.end());
                continue;
            }
            // A deflate stream cannot expand more than 1032 times.
            const auto capacity = std::size_t(std::min<std::uint64_t>(limit, out.size() * 1032ull + 64));
            if (inflated_.size() < capacity + 1) inflated_.resize(capacity + 1);
            std::size_t produced = 0;
            if (!InflateZlib(out, scratch_, inflated_, produced)) return Error::corrupt_compression;
            if (produced > limit) return Error::frame_size_limit;
            const auto* bytes = reinterpret_cast<const std::byte*>(inflated_.data());
            out.assign(bytes, bytes + produced);
        }
        return Error::none;
    }
    Error expandFrames(const std::vector<Encoding>& encodings, Track& track, std::vector<std::byte>& arena) {
        std::vector<std::byte> frame;
        for (auto& f : track.frames) {
            if (const auto error = expand(b_.subspan(std::size_t(f.offset), f.size), encodings, limits_.maximumFrameBytes, frame);
                error != Error::none) return error;
            if (arena.size() + frame.size() > limits_.maximumExpandedBytes) return Error::frame_size_limit;
            f.offset = arena.size();
            f.size = std::uint32_t(frame.size());
            arena.insert(arena.end(), frame.begin(), frame.end());
        }
        return Error::none;
    }

    Bytes b_;
    const Limits& limits_;
    DecodeResult& result_;
    std::uint64_t scale_ = 1'000'000;
    bool haveInfo_ = false, haveTracks_ = false;
    std::vector<TrackEntry> entries_;
    std::vector<ClusterRef> clusters_;
    std::vector<unsigned char> scratch_;
    std::vector<char> inflated_;
};

// Removes the leading delay and every block's DiscardPadding in place.
Error Trim(Context& context) {
    auto& audio = context.result.audio;
    auto& report = context.result.report;
    const auto channels = audio.channels;
    const std::uint64_t decoded = audio.samples.size() / channels;
    std::uint64_t read = 0, written = 0, leadingLeft = context.leading;
    for (const auto& block : context.track.blocks) {
        std::uint64_t from = read, to = read + block.decoded;
        read = to;
        const bool negative = block.discardNanoseconds < 0;
        const auto discard = SamplesOf(std::uint64_t(negative ? -block.discardNanoseconds : block.discardNanoseconds),
            audio.sampleRate, block.decoded);
        if (!negative) {
            to -= discard;
            report.trimmedTrailing += discard;
        }
        const auto skip = std::min(std::max(leadingLeft, negative ? discard : 0), to - from);
        leadingLeft -= std::min(leadingLeft, block.decoded);
        from += skip;
        report.trimmedLeading += skip;
        if (written != from && to > from)
            std::memmove(audio.samples.data() + written * channels, audio.samples.data() + from * channels,
                std::size_t((to - from) * channels) * sizeof(std::int32_t));
        written += to - from;
    }
    if (read != decoded) return Error::codec_failed;
    if (written == 0) return Error::no_audio_data;
    if (written > context.limits.maximumTotalSamples / channels) return Error::sample_limit;
    audio.samples.resize(std::size_t(written * channels));
    audio.frames = written;
    return Error::none;
}

// Compares block timestamps with the running sample count.
void MeasureTimeline(const Context& context, std::uint64_t scale) noexcept {
    const auto& blocks = context.track.blocks;
    auto& report = context.result.report;
    const double unit = double(scale) / 1e9, rate = double(context.result.audio.sampleRate);
    const double delay = context.track.hasCodecDelay ? double(context.track.codecDelay) / 1e9 : 0.0;
    const double start = (double(blocks.front().timestamp) * unit - delay) * 1e6;
    report.startMicroseconds = std::int64_t(std::clamp(start, -9e15, 9e15));
    double drift = 0;
    std::uint64_t position = 0;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const double now = double(blocks[i].timestamp - blocks.front().timestamp) * unit - double(position) / rate;
        if (i && (now - drift > 0.05 || drift - now > 0.05)) {
            ++report.timestampGaps;
            drift = now;
        }
        position += blocks[i].decoded;
    }
}

// Codec ids are short ASCII names; anything else is not repeated in a message.
std::string Printable(const std::string& codecId) {
    if (codecId.empty() || codecId.size() > 48) return "an unnamed codec";
    for (const char c : codecId)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '.' || c == '-'))
            return "an unnamed codec";
    return codecId;
}
} // namespace

std::uint64_t SamplesOf(std::uint64_t nanoseconds, std::uint32_t rate, std::uint64_t cap) noexcept {
    const std::uint64_t seconds = nanoseconds / 1'000'000'000u, rest = nanoseconds % 1'000'000'000u;
    // seconds < 2^35 and rate <= 768000, so neither product overflows.
    return std::min(cap, seconds * rate + (rest * rate + 500'000'000u) / 1'000'000'000u);
}
Error Context::start(std::uint64_t rate, std::uint64_t channels, std::uint32_t bits) {
    if (channels == 0 || channels > limits.maximumChannels || channels > 8) return Error::channel_limit;
    if (rate == 0 || rate > limits.maximumSampleRate) return Error::sample_rate_limit;
    auto& audio = result.audio;
    audio.sampleRate = std::uint32_t(rate);
    audio.channels = std::uint32_t(channels);
    audio.bitsPerSample = bits;
    return Error::none;
}
Error Context::grow(std::uint32_t block, std::uint64_t frames, std::int32_t*& out) {
    auto& samples = result.audio.samples;
    // Bounded slack for frames that trimming removes again (an Opus pre-skip is at most 1.4 s).
    const std::uint64_t rate = result.audio.sampleRate;
    const std::uint64_t slack = (rate + std::min(leading, 2 * rate)) * result.audio.channels;
    const std::uint64_t count = frames * result.audio.channels;
    if (count > limits.maximumTotalSamples + slack - std::min<std::uint64_t>(samples.size(), limits.maximumTotalSamples + slack))
        return Error::sample_limit;
    const auto start = samples.size();
    samples.resize(start + std::size_t(count));
    out = samples.data() + start;
    track.blocks[block].decoded += frames;
    return Error::none;
}
} // namespace detail

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.audio = {};
        return std::move(result);
    };
    try {
        using namespace detail;
        if (source.size() > limits.maximumSourceBytes || source.size() > maximumSource) return fail(Error::source_limit);
        Reader reader(source, limits, result);
        std::size_t next = 0;
        if (const auto error = reader.header(next); error != Error::none) return fail(error);
        if (const auto error = reader.segment(next); error != Error::none) return fail(error);
        TrackEntry* entry = nullptr;
        if (const auto error = reader.select(options, entry); error != Error::none) return fail(error);
        result.report.codecId = Printable(entry->codecId);
        result.report.trackNumber = entry->number;
        if (entry->codecPrivate.size() > limits.maximumCodecPrivateBytes) return fail(Error::metadata_limit);
        Context context{{}, limits, result};
        std::vector<std::byte> arena;
        context.track.codecId = entry->codecId;
        if (const auto error = CheckCodec(context); error != Error::none) return fail(error);
        if (const auto error = reader.collect(*entry, context.track, arena); error != Error::none) return fail(error);
        result.report.blocks = context.track.blocks.size();
        result.report.codecFrames = context.track.frames.size();
        if (const auto error = DecodeTrack(context); error != Error::none) return fail(error);
        if (result.audio.samples.empty()) return fail(Error::no_audio_data);
        result.report.delayFrames = context.leading;
        MeasureTimeline(context, reader.scale());
        if (const auto error = Trim(context); error != Error::none) return fail(error);
        return result;
    } catch (const std::bad_alloc&) {
        return fail(Error::allocation_failed);
    } catch (...) {
        return fail(Error::codec_failed);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::wrong_magic: return "wrong_magic";
    case Error::unsupported_doctype: return "unsupported_doctype";
    case Error::unsupported_version: return "unsupported_version";
    case Error::invalid_element: return "invalid_element";
    case Error::metadata_limit: return "metadata_limit";
    case Error::missing_tracks: return "missing_tracks";
    case Error::no_audio_track: return "no_audio_track";
    case Error::track_not_found: return "track_not_found";
    case Error::unsupported_codec: return "unsupported_codec";
    case Error::unsupported_float: return "unsupported_float";
    case Error::encrypted_track: return "encrypted_track";
    case Error::unsupported_compression: return "unsupported_compression";
    case Error::corrupt_compression: return "corrupt_compression";
    case Error::invalid_lacing: return "invalid_lacing";
    case Error::frame_limit: return "frame_limit";
    case Error::frame_size_limit: return "frame_size_limit";
    case Error::invalid_timestamp: return "invalid_timestamp";
    case Error::no_audio_data: return "no_audio_data";
    case Error::invalid_codec_header: return "invalid_codec_header";
    case Error::unsupported_channel_mapping: return "unsupported_channel_mapping";
    case Error::channel_limit: return "channel_limit";
    case Error::sample_rate_limit: return "sample_rate_limit";
    case Error::unsupported_bit_depth: return "unsupported_bit_depth";
    case Error::corrupt_stream: return "corrupt_stream";
    case Error::format_change: return "format_change";
    case Error::checksum_mismatch: return "checksum_mismatch";
    case Error::sample_limit: return "sample_limit";
    case Error::allocation_failed: return "allocation_failed";
    case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "Matroska audio decoded.";
    case Error::source_limit: return "The Matroska file is larger than this conversion admits.";
    case Error::truncated: return "The Matroska file ends before its declared content does.";
    case Error::wrong_magic: return "The file is not Matroska or WebM (no EBML header).";
    case Error::unsupported_doctype: return "The EBML document is neither matroska nor webm.";
    case Error::unsupported_version: return "The file needs a newer EBML or Matroska reader version.";
    case Error::invalid_element: return "The Matroska element structure is damaged.";
    case Error::metadata_limit: return "The Matroska header has more or larger entries than this conversion admits.";
    case Error::missing_tracks: return "The Matroska file declares no tracks.";
    case Error::no_audio_track: return "The Matroska file has no audio track.";
    case Error::track_not_found: return "The Matroska file has fewer audio tracks than the requested track number.";
    case Error::unsupported_codec: return "The selected audio track uses a codec this converter does not decode.";
    case Error::unsupported_float: return "The selected audio track holds floating-point PCM, which is rejected rather than quantized.";
    case Error::encrypted_track: return "The selected audio track is encrypted.";
    case Error::unsupported_compression: return "The selected audio track uses a content compression other than zlib or header stripping.";
    case Error::corrupt_compression: return "A zlib-compressed frame of the audio track is damaged.";
    case Error::invalid_lacing: return "The frame sizes inside a laced block are inconsistent.";
    case Error::frame_limit: return "The audio track has more frames than this conversion admits.";
    case Error::frame_size_limit: return "An audio frame is larger than this conversion admits.";
    case Error::invalid_timestamp: return "The Matroska timestamps are out of range.";
    case Error::no_audio_data: return "The selected audio track holds no audible samples.";
    case Error::invalid_codec_header: return "The codec header of the audio track is missing or invalid.";
    case Error::unsupported_channel_mapping: return "The Opus channel mapping is not family 0 or 1.";
    case Error::channel_limit: return "The channel count is zero or above the limit.";
    case Error::sample_rate_limit: return "The sample rate is invalid or above the limit.";
    case Error::unsupported_bit_depth: return "The PCM bit depth is not 8, 16, 24 or 32.";
    case Error::corrupt_stream: return "The compressed audio data is damaged.";
    case Error::format_change: return "The audio changes sample rate, channel count or bit depth in the middle of the track.";
    case Error::checksum_mismatch: return "The decoded FLAC audio does not match its MD5 checksum.";
    case Error::sample_limit: return "The audio is longer than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::codec_failed: return "The audio decoder failed.";
    }
    return "Matroska conversion failed.";
}
std::string ErrorText(const DecodeResult& result) {
    std::string text(ErrorMessage(result.error));
    if (!result.detail.empty()) text += " (" + result.detail + ")";
    return text;
}
} // namespace arken::fmt::matroska
