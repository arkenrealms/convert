#include "common.hpp"

namespace arken::fmt::avcontainers {
namespace detail {
namespace {
struct Range { std::size_t begin = 0, end = 0; };
struct AviStream { Stream stream; std::uint32_t start = 0; };
struct Movi {
    Range body;               // after the 'movi' type
    bool clipped = false;     // the declared size runs past the end of the file
};
struct Avi {
    std::vector<AviStream> streams;
    std::vector<Movi> movis;
    std::optional<Range> index;
    bool interleavedDv = false;
};
struct Scan {
    std::vector<Segment> chunks; // selected track, offsets into the file
    std::string code, problem;   // first defect, empty when the list walked cleanly
    std::uint64_t otherChunks = 0, skippedBytes = 0;
};
constexpr std::array<std::uint8_t, 12> pcmGuidTail = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};

std::string TagName(std::uint32_t tag) {
    switch (tag) {
        case 0x0001: return "PCM"; case 0x0002: return "Microsoft ADPCM"; case 0x0003: return "IEEE float PCM";
        case 0x0006: return "A-law"; case 0x0007: return "mu-law"; case 0x0011: return "IMA ADPCM";
        case 0x0031: return "GSM 6.10"; case 0x0050: return "MPEG audio Layer I/II"; case 0x0055: return "MP3";
        case 0x0061: return "Duck DK4 ADPCM"; case 0x0062: return "Duck DK3 ADPCM"; case 0x0075: return "VoxWare";
        case 0x00ff: case 0x1600: case 0x1601: case 0x1602: case 0x1610: case 0x706d: return "AAC";
        case 0x0130: return "ACELP.net"; case 0x0160: return "Windows Media Audio 1"; case 0x0161: return "Windows Media Audio 2";
        case 0x0162: return "Windows Media Audio Pro"; case 0x0163: return "Windows Media Audio Lossless";
        case 0x0401: return "Intel Music Coder"; case 0x2000: return "AC-3"; case 0x2001: return "DTS";
        case 0x566f: case 0x674f: case 0x6750: case 0x6751: case 0x676f: case 0x6770: case 0x6771: return "Vorbis";
        case 0xf1ac: return "FLAC"; default: return "unknown audio codec";
    }
}
AudioFormat ParseWaveFormat(View v, std::size_t p, std::size_t size) {
    AudioFormat f;
    if (size < 14) {
        f.name = "an audio format header that is too short";
        return f;
    }
    std::uint32_t tag = v.le16(p);
    f.channels = v.le16(p + 2);
    f.sampleRate = v.le32(p + 4);
    f.blockAlign = v.le16(p + 12);
    std::uint32_t bits = size >= 16 ? v.le16(p + 14) : 8;
    std::uint32_t valid = 0;
    bool knownGuid = true;
    const bool extensible = tag == 0xfffe;
    if (extensible && size >= 40) {
        valid = v.le16(p + 18);
        f.channelMask = v.le32(p + 20); // zero is a declared mask: no speaker assignment
        tag = v.le32(p + 24);
        for (std::size_t i = 0; i < pcmGuidTail.size(); ++i) knownGuid = knownGuid && v[p + 28 + i] == pcmGuidTail[i];
        knownGuid = knownGuid && tag <= 0xffff;
        tag &= 0xffff;
    }
    f.name = (knownGuid ? TagName(tag) : "an unknown extensible audio subformat") + " (tag " + Hex(tag, 4) + (extensible ? ", extensible)" : ")");
    if (!knownGuid) return f;
    if (tag == 0x50 || tag == 0x55) f.codec = Codec::mpeg;
    else if ((tag == 6 || tag == 7) && bits == 8) f.codec = tag == 6 ? Codec::alaw : Codec::mulaw;
    else if (tag == 1) {
        // The block size decides the container width; damaged block sizes fall back to the bit depth.
        std::uint32_t container = f.channels && f.blockAlign % f.channels == 0 ? f.blockAlign / f.channels * 8 : 0;
        if (container < bits || container > 32 || container >= bits + 8) container = (bits + 7) / 8 * 8;
        if (!valid || valid > container) valid = bits;
        if (bits < 4 || container > 32 || valid < 4 || container - valid > 28) {
            f.name += " with " + std::to_string(bits) + " bits";
            return f;
        }
        f.containerBits = container;
        f.validBits = valid;
        f.codec = Codec::pcm;
    } else if ((tag == 0x11 || tag == 2) && bits == 4 && f.blockAlign) {
        f.codec = tag == 2 ? Codec::msAdpcm : Codec::imaAdpcm;
        if (tag == 2) {
            const std::uint32_t count = size >= 22 ? v.le16(p + 20) : 0;
            for (std::uint32_t i = 0; i < count && 22 + 4 * std::size_t(i) + 4 <= size && i < 256; ++i) {
                const auto a = v.le16(p + 22 + 4 * i), b = v.le16(p + 24 + 4 * i);
                f.coefficients.push_back({a >= 0x8000 ? int(a) - 0x10000 : int(a), b >= 0x8000 ? int(b) - 0x10000 : int(b)});
            }
            if (f.coefficients.size() < 7)
                f.coefficients = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
        }
    } else if (tag == 0x11 || tag == 2) f.name += " with " + std::to_string(bits) + " bits per sample";
    return f;
}
bool Digit(std::uint8_t c) noexcept { return c >= '0' && c <= '9'; }
// "00dc", "01wb", "ix01", "LIST", "JUNK", ...: something that can start a chunk in a movi list.
bool Plausible(View v, std::size_t p) noexcept {
    if (!v.has(p, 8)) return false;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto c = v[p + i];
        if (!(Digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' ' || c == '_')) return false;
    }
    return true;
}
bool ResyncPoint(View v, std::size_t p, std::size_t end, std::size_t streams) noexcept {
    if (!Plausible(v, p)) return false;
    if (v.is(p, "LIST")) return v.is(p + 8, "rec ") || v.is(p + 8, "movi");
    if (!Digit(v[p]) || !Digit(v[p + 1]) || std::size_t(v[p] - '0') * 10 + v[p + 1] - '0' >= streams) return false;
    if (!(v.is(p + 2, "wb") || v.is(p + 2, "dc") || v.is(p + 2, "db") || v.is(p + 2, "tx") || v.is(p + 2, "pc"))) return false;
    return p + 8 <= end && v.le32(p + 4) <= end - p - 8;
}
Scan ScanMovi(const Context& ctx, const Movi& movi, std::size_t track, std::size_t streams) {
    const View v = ctx.file;
    Scan scan;
    const auto defect = [&](std::string_view code, std::string_view text) {
        if (scan.problem.empty()) {
            scan.code = std::string(code);
            scan.problem = std::string(text);
        }
    };
    if (movi.clipped) defect("truncated", "The AVI file ends inside its movie data.");
    std::size_t p = movi.body.begin;
    const std::size_t end = movi.body.end;
    bool odd = false; // the previous chunk had an odd size, so p assumes a padding byte
    while (p < end && end - p >= 8) {
        // Chunks are padded to even offsets; some writers forget the padding. The shifted header can
        // look plausible ("0wb" and a size byte that is a letter or digit), so this comes first.
        if (std::exchange(odd, false) && !ResyncPoint(v, p, end, streams) && ResyncPoint(v, p - 1, end, streams)) {
            --p;
            continue;
        }
        if (v.is(p, "LIST") && end - p >= 12) { // 'rec ' groups hold ordinary chunks: step inside
            p += 12;
            continue;
        }
        const std::uint64_t size = v.le32(p + 4);
        if (!Plausible(v, p)) {
            // The padding byte of a 'rec ' group, whose end is not tracked.
            if (!v[p] && Plausible(v, p + 1)) {
                ++p;
                continue;
            }
            defect("corrupt_stream", "The AVI movie data is damaged between two chunks.");
            std::size_t next = p + 1;
            const std::size_t stop = std::size_t(std::min<std::uint64_t>(end, std::uint64_t(p) + ctx.limits.maximumResyncBytes));
            while (next < stop && !ResyncPoint(v, next, end, streams)) ++next;
            scan.skippedBytes += next - p;
            if (next >= stop) {
                if (stop != end) defect("corrupt_stream", "The AVI movie data has no valid chunk within the search limit.");
                break;
            }
            p = next;
            continue;
        }
        const std::uint64_t room = end - p - 8;
        const bool mine = Digit(v[p]) && Digit(v[p + 1]) && std::size_t(v[p] - '0') * 10 + v[p + 1] - '0' == track;
        if (size > room) {
            defect(end == v.size ? "truncated" : "corrupt_stream", "An AVI chunk runs past the end of the movie data.");
            if (mine && room) scan.chunks.push_back({p + 8, std::size_t(room)});
            break;
        }
        if (mine) {
            if (scan.chunks.size() >= ctx.limits.maximumItems) Fail("item_limit", "The file holds more audio pieces than this conversion admits.");
            scan.chunks.push_back({p + 8, std::size_t(size)});
        } else ++scan.otherChunks;
        p += 8 + std::size_t(size);
        odd = (size & 1) != 0;
        if (odd) ++p;
    }
    return scan;
}
// The legacy index lists every chunk of the first movi. It is used only when each entry of the
// track names a real chunk header with the same identifier and size, in file order.
bool ReadIndex(const Context& ctx, const Avi& avi, std::size_t track, std::vector<Segment>& chunks) {
    const View v = ctx.file;
    if (!avi.index || avi.movis.empty()) return false;
    const auto& movi = avi.movis.front().body;
    const std::array<std::uint64_t, 2> bases = {std::uint64_t(movi.begin) - 4, 0};
    std::optional<std::uint64_t> base;
    std::uint64_t previousEnd = movi.begin;
    for (std::size_t p = avi.index->begin; avi.index->end - p >= 16; p += 16) {
        if (!Digit(v[p]) || !Digit(v[p + 1]) || std::size_t(v[p] - '0') * 10 + v[p + 1] - '0' != track) continue;
        const std::uint64_t offset = v.le32(p + 8), size = v.le32(p + 12);
        const auto matches = [&](std::uint64_t from) {
            const auto at = from + offset;
            return at >= previousEnd && at + 8 + size <= movi.end && v.be32(std::size_t(at)) == v.be32(p) && v.le32(std::size_t(at) + 4) == size;
        };
        if (!base)
            for (const auto candidate : bases)
                if (!base && matches(candidate)) base = candidate;
        if (!base || !matches(*base)) return false;
        if (chunks.size() >= ctx.limits.maximumItems) Fail("item_limit", "The file holds more audio pieces than this conversion admits.");
        chunks.push_back({std::size_t(*base + offset + 8), std::size_t(size)});
        previousEnd = *base + offset + 8 + size;
    }
    return !chunks.empty();
}
void ReadStreamList(const Context& ctx, Avi& avi, Range list) {
    const View v = ctx.file;
    std::optional<Range> header, format;
    for (std::size_t p = list.begin; p < list.end && list.end - p >= 8;) {
        const std::uint64_t size = v.le32(p + 4);
        if (size > list.end - p - 8) break;
        const Range body{p + 8, p + 8 + std::size_t(size)};
        if (v.is(p, "strh") && !header) header = body;
        if (v.is(p, "strf") && !format) format = body;
        p = body.end + std::size_t(size & 1);
    }
    if (avi.streams.size() >= std::min<std::size_t>(ctx.limits.maximumStreams, 100))
        Fail("stream_limit", "The AVI file declares more streams than this conversion admits.");
    AviStream entry;
    entry.stream.id = std::uint32_t(avi.streams.size());
    const std::string prefix = "stream " + std::to_string(entry.stream.id) + ": ";
    if (!header || header->end - header->begin < 8) {
        entry.stream.label = prefix + "no stream header";
        avi.streams.push_back(std::move(entry));
        return;
    }
    const std::size_t h = header->begin, formatSize = format ? format->end - format->begin : 0;
    if (header->end - h >= 32) entry.start = v.le32(h + 28);
    if (v.is(h, "vids")) {
        entry.stream.kind = Kind::video;
        const bool bitmap = formatSize >= 20;
        entry.stream.label = prefix + "video " + (bitmap ? v.le32(format->begin + 16) ? FourCc(v, format->begin + 16) : "uncompressed" : FourCc(v, h + 4));
        if (bitmap) entry.stream.label += " " + std::to_string(v.le32(format->begin + 4)) + "x" + std::to_string(std::int64_t(std::int32_t(v.le32(format->begin + 8))));
    } else if (v.is(h, "auds")) {
        entry.stream.kind = Kind::audio;
        entry.stream.format = ParseWaveFormat(v, format ? format->begin : 0, formatSize);
        entry.stream.label = entry.stream.format.name;
    } else if (v.is(h, "iavs")) {
        avi.interleavedDv = true;
        entry.stream.kind = Kind::video;
        entry.stream.label = prefix + "interleaved DV " + FourCc(v, h + 4);
    } else entry.stream.label = prefix + FourCc(v, h);
    avi.streams.push_back(std::move(entry));
}
Avi ReadStructure(Context& ctx) {
    const View v = ctx.file;
    if (!v.has(0, 12)) Fail(v.is(0, "RIFF") ? "truncated" : "wrong_magic", "The file is not an AVI file or ends inside its first header.");
    if (!v.is(0, "RIFF") || !v.is(8, "AVI ")) Fail("wrong_magic", "The file is not an AVI file.");
    Avi avi;
    std::size_t p = 0;
    std::uint64_t riffs = 0, trailing = 0;
    while (v.has(p, 12) && v.is(p, "RIFF") && (v.is(p + 8, "AVI ") || v.is(p + 8, "AVIX"))) {
        const bool firstRiff = p == 0;
        const std::uint64_t declared = v.le32(p + 4);
        // Recorders that never closed the file leave zero sizes: read to the end of the file.
        const bool open = declared < 4;
        const std::uint64_t riffEnd = open ? v.size : std::uint64_t(p) + 8 + declared;
        std::size_t q = p + 12;
        const std::size_t end = std::size_t(std::min<std::uint64_t>(riffEnd, v.size));
        ++riffs;
        bool openList = false;
        while (q < end && end - q >= 8) {
            const std::uint64_t size = v.le32(q + 4);
            const bool movi = end - q >= 12 && v.is(q, "LIST") && v.is(q + 8, "movi");
            const std::uint64_t room = v.size - q - 8;
            if (movi) {
                Movi entry;
                entry.clipped = size > room || size < 4;
                entry.body = {q + 12, entry.clipped ? v.size : q + 8 + std::size_t(size)};
                openList = entry.clipped;
                if (avi.movis.size() >= 4096) Fail("item_limit", "The AVI file holds more movie lists than this conversion admits.");
                avi.movis.push_back(entry);
                if (entry.clipped) {
                    q = v.size;
                    break;
                }
            } else {
                if (!Plausible(v, q)) {
                    ctx.damage("corrupt_stream", "The AVI file is damaged between two chunks.");
                    q = end;
                    break;
                }
                if (size > room) {
                    ctx.damage("truncated", "The AVI file ends inside a chunk.");
                    q = v.size;
                    break;
                }
                if (firstRiff && avi.streams.empty() && size >= 4 && v.is(q, "LIST") && v.is(q + 8, "hdrl")) {
                    const std::size_t listEnd = q + 8 + std::size_t(size);
                    for (std::size_t r = q + 12; r < listEnd && listEnd - r >= 8;) {
                        const std::uint64_t part = v.le32(r + 4);
                        if (part > listEnd - r - 8) Fail("invalid_header", "An AVI header chunk runs past its list.");
                        if (part >= 4 && v.is(r, "LIST") && v.is(r + 8, "strl")) ReadStreamList(ctx, avi, {r + 12, r + 8 + std::size_t(part)});
                        r += 8 + std::size_t(part) + std::size_t(part & 1);
                    }
                }
                if (firstRiff && v.is(q, "idx1")) avi.index = Range{q + 8, q + 8 + std::size_t(size)};
            }
            q = std::size_t(std::min<std::uint64_t>(v.size, std::uint64_t(q) + 8 + size + (size & 1)));
        }
        // Several writers overstate the RIFF size by one chunk header; more is a cut file.
        if (!openList && (open || (riffEnd > v.size && (riffEnd - v.size > 8 || q < v.size))))
            ctx.damage("truncated", "The AVI file is shorter than its header declares.");
        const std::uint64_t next = std::max<std::uint64_t>(riffEnd, q);
        if (next >= v.size) {
            p = v.size;
            break;
        }
        p = std::size_t(next);
        if (!v.is(p, "RIFF") && v.is(p + 1, "RIFF")) ++p;
    }
    trailing = v.size - p;
    // An extension segment cut inside its own header.
    if (trailing && trailing < 12 && v.is(p, std::string_view("RIFF").substr(0, std::size_t(std::min<std::uint64_t>(4, trailing)))))
        ctx.damage("truncated", "The AVI file ends inside an extension header.");
    ctx.add("riff_segments", riffs);
    ctx.count("trailing_bytes_ignored", trailing);
    return avi;
}
arken::audio::v1::Audio Avi_(Context& ctx) {
    ctx.add("container", "avi");
    const auto avi = ReadStructure(ctx);
    if (avi.streams.empty()) Fail("invalid_header", "The AVI file has no stream headers.");
    std::vector<Stream> streams;
    for (const auto& s : avi.streams) streams.push_back(s.stream);
    if (avi.interleavedDv && std::none_of(streams.begin(), streams.end(), [](const Stream& s) { return s.kind == Kind::audio; }))
        Fail("unsupported_codec", "The audio is interleaved inside a DV video stream (type 1 AVI), which this conversion does not decode.");
    const auto& chosen = Select(ctx, streams);
    if (avi.movis.empty()) Fail("invalid_header", "The AVI file has no movie data.");
    ctx.count("audio_start_delay_ignored", avi.streams[chosen.id].start);
    std::vector<Segment> indexed;
    const bool indexValid = ReadIndex(ctx, avi, chosen.id, indexed);
    std::uint64_t skipped = 0;
    Elementary track;
    std::string indexState = !avi.index ? "absent" : indexValid ? "valid" : "ignored";
    for (std::size_t i = 0; i < avi.movis.size(); ++i) {
        auto scan = ScanMovi(ctx, avi.movis[i], chosen.id, streams.size());
        if (!i && indexValid) {
            // Every audio chunk the index names is intact, so damage elsewhere costs no audio unless
            // the scan finds chunks the index misses: then the index is partial and hides nothing.
            const bool complete = std::includes(indexed.begin(), indexed.end(), scan.chunks.begin(), scan.chunks.end(),
                [](const Segment& a, const Segment& b) { return a.offset < b.offset; });
            if (complete) {
                scan.chunks = indexed;
                if (!scan.problem.empty()) indexState = "repaired";
                scan.problem.clear();
                scan.skippedBytes = 0;
            } else indexState = "incomplete";
        }
        if (!scan.problem.empty()) ctx.damage(scan.code, scan.problem);
        skipped += scan.skippedBytes;
        for (const auto& chunk : scan.chunks) track.append(ctx, chunk.offset, chunk.size);
    }
    ctx.add("avi_index", indexState);
    ctx.count("skipped_container_bytes", skipped);
    return DecodeAudio(ctx, chosen.format, track);
}
}
}
Result DecodeAvi(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return detail::Run(source, options, limits, detail::Avi_);
}
} // namespace arken::fmt::avcontainers
