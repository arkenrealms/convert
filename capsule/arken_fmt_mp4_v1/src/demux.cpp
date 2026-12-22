#include "pcm_layout.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

// Structure of the parser: every level of the box tree has its own function and children are
// visited with a flat walker, so the nesting depth is fixed by the code and never by the file.
// Work is linear in the source size plus the number of emitted sample runs (limited).
namespace arken::fmt::mp4 {
namespace {
using internal::Rescale;
constexpr std::uint64_t kNone = std::numeric_limits<std::uint64_t>::max();

struct Stop { Error error; std::uint64_t offset; };
[[noreturn]] void Reject(Error error, std::uint64_t offset) { throw Stop{error, offset}; }

std::uint8_t U8(Bytes b, std::uint64_t p) { return std::to_integer<std::uint8_t>(b[static_cast<std::size_t>(p)]); }
std::uint32_t U16(Bytes b, std::uint64_t p) { return (std::uint32_t(U8(b, p)) << 8) | U8(b, p + 1); }
std::uint32_t U32(Bytes b, std::uint64_t p) { return (U16(b, p) << 16) | U16(b, p + 2); }
std::uint64_t U64(Bytes b, std::uint64_t p) { return (std::uint64_t(U32(b, p)) << 32) | U32(b, p + 4); }
std::int32_t S32(Bytes b, std::uint64_t p) { return static_cast<std::int32_t>(U32(b, p)); }
double F64(Bytes b, std::uint64_t p) {
    const std::uint64_t raw = U64(b, p);
    double value = 0;
    static_assert(sizeof value == sizeof raw);
    std::memcpy(&value, &raw, sizeof value);
    return value;
}

struct Box {
    std::uint32_t type = 0;
    std::uint64_t begin = 0, body = 0, end = 0;
    [[nodiscard]] std::uint64_t size() const noexcept { return end - body; }
    explicit operator bool() const noexcept { return end != 0; }
};
struct TrackDefaults { // trex
    std::uint32_t track = 0, description = 1, duration = 0, size = 0, flags = 0;
};

class Parser {
public:
    Parser(Bytes source, const Limits& limits, const ParseOptions& options)
        : b_(source), limits_(limits), options_(options) {}
    Movie run() {
        topLevel();
        if (!moov_) Reject(Error::no_movie, 0);
        movie(moov_);
        for (const auto& moof : moofs_) fragment(moof);
        return std::move(movie_);
    }

private:
    // Next child in [at, end). Returns false at the end. Up to seven stray bytes, and a
    // 32-bit zero terminator (QuickTime user data) followed by anything, end the walk.
    bool next(std::uint64_t& at, std::uint64_t end, Box& box, bool top = false) {
        if (end - at < 8) return false;
        if (++boxes_ > limits_.maximumBoxes) Reject(Error::box_limit, at);
        std::uint64_t size = U32(b_, at), header = 8;
        box.type = U32(b_, at + 4);
        if (size == 1) {
            if (end - at < 16) Reject(top ? Error::truncated : Error::invalid_box, at);
            size = U64(b_, at + 8);
            header = 16;
        } else if (size == 0) {
            if (!top) return false;
            size = end - at; // last box: extends to the end of the file
        }
        if (box.type == Tag("uuid")) header += 16;
        if (size < header) Reject(Error::invalid_box, at);
        if (size > end - at) Reject(top ? Error::truncated : Error::invalid_box, at);
        box.begin = at; box.body = at + header; box.end = at + size;
        at = box.end;
        return true;
    }
    [[nodiscard]] Box child(const Box& parent, std::uint32_t type, std::uint64_t skip = 0) {
        Box box;
        if (parent.size() < skip) return {};
        for (std::uint64_t at = parent.body + skip; next(at, parent.end, box);)
            if (box.type == type) return box;
        return {};
    }
    void need(const Box& box, std::uint64_t bytes) const {
        if (box.size() < bytes) Reject(Error::invalid_box, box.begin);
    }

    void topLevel() {
        std::uint64_t at = 0;
        Box box;
        bool first = true;
        if (b_.size() < 8) Reject(b_.empty() ? Error::truncated : Error::not_iso_media, 0);
        const auto lead = U32(b_, 4);
        if (lead != Tag("ftyp") && lead != Tag("moov") && lead != Tag("mdat") && lead != Tag("wide") && lead != Tag("free")
            && lead != Tag("skip") && lead != Tag("pnot") && lead != Tag("styp") && lead != Tag("moof") && lead != Tag("sidx")
            && lead != Tag("uuid") && lead != Tag("emsg"))
            Reject(Error::not_iso_media, 0);
        movie_.quickTime = true;
        while (next(at, b_.size(), box, true)) {
            if (box.type == Tag("ftyp") && first) {
                need(box, 8);
                movie_.majorBrand = U32(b_, box.body);
                movie_.minorVersion = U32(b_, box.body + 4);
                movie_.quickTime = movie_.majorBrand == Tag("qt  ");
                for (std::uint64_t p = box.body + 8; box.end - p >= 4 && movie_.compatibleBrands.size() < 256; p += 4) {
                    movie_.compatibleBrands.push_back(U32(b_, p));
                    if (movie_.compatibleBrands.back() == Tag("qt  ")) movie_.quickTime = true;
                }
            } else if (box.type == Tag("moov")) {
                if (!moov_) moov_ = box; // a second moov is ignored, as players do
            } else if (box.type == Tag("moof")) moofs_.push_back(box);
            first = false;
        }
        // One to seven bytes after the last box are the start of a box that was cut off, except a
        // 32-bit zero, the classic QuickTime atom list terminator.
        if (at < b_.size() && !(b_.size() - at == 4 && U32(b_, at) == 0)) Reject(Error::truncated, at);
    }

    void movie(const Box& moov) {
        Box box;
        bool header = false;
        for (std::uint64_t at = moov.body; next(at, moov.end, box);) {
            switch (box.type) {
            case Tag("cmov"): Reject(Error::compressed_movie, box.begin);
            case Tag("mvhd"): {
                if (header) break;
                need(box, 4);
                const bool wide = U8(b_, box.body) == 1;
                need(box, wide ? 32 : 20);
                movie_.timescale = U32(b_, box.body + (wide ? 20 : 12));
                movie_.duration = wide ? U64(b_, box.body + 24) : U32(b_, box.body + 16);
                header = true;
                break;
            }
            case Tag("trak"):
                if (movie_.tracks.size() >= limits_.maximumTracks) Reject(Error::track_limit, box.begin);
                track(box);
                break;
            case Tag("mvex"): {
                movie_.fragmented = true;
                Box trex;
                for (std::uint64_t p = box.body; next(p, box.end, trex);) {
                    if (trex.type != Tag("trex")) continue;
                    need(trex, 24);
                    if (defaults_.size() >= limits_.maximumTracks) Reject(Error::track_limit, trex.begin);
                    const auto q = trex.body + 4;
                    defaults_.push_back({U32(b_, q), U32(b_, q + 4), U32(b_, q + 8), U32(b_, q + 12), U32(b_, q + 16)});
                }
                break;
            }
            case Tag("udta"): userData(box); break;
            case Tag("meta"): metadata(box); break;
            default: break;
            }
        }
        if (!header) Reject(Error::invalid_box, moov.begin);
    }

    // --- metadata: informational, so damage here never fails the movie ---
    void userData(const Box& udta) {
        try {
            Box box;
            for (std::uint64_t at = udta.body; next(at, udta.end, box);) {
                if (box.type == Tag("meta")) metadata(box);
                else if ((box.type >> 24) == 0xa9 || isAssetTag(box.type)) ++movie_.tags; // classic QuickTime international text, 3GPP assets
            }
        } catch (const Stop& stop) { if (stop.error == Error::box_limit) throw; }
    }
    // 3GPP TS 26.244 asset information and the Nero chapter list.
    static bool isAssetTag(std::uint32_t type) {
        for (const auto known : {Tag("titl"), Tag("dscp"), Tag("cprt"), Tag("perf"), Tag("auth"), Tag("gnre"), Tag("rtng"), Tag("clsf"),
                 Tag("kywd"), Tag("loci"), Tag("albm"), Tag("yrrc"), Tag("coll"), Tag("thmb"), Tag("chpl")})
            if (type == known) return true;
        return false;
    }
    void metadata(const Box& meta) {
        try {
            // ISO: full box. QuickTime: children start immediately.
            std::uint64_t skip = 4;
            if (meta.size() >= 8 && U32(b_, meta.body + 4) == Tag("hdlr")) skip = 0;
            const auto list = child(meta, Tag("ilst"), skip);
            if (!list) return;
            Box item;
            for (std::uint64_t at = list.body; next(at, list.end, item);) {
                if (item.type == Tag("free")) continue;
                ++movie_.tags;
                if (item.type == Tag("covr")) {
                    Box data;
                    for (std::uint64_t p = item.body; next(p, item.end, data);)
                        if (data.type == Tag("data")) ++movie_.pictures;
                }
                if (item.type != Tag("----") || movie_.gapless) continue;
                const auto name = child(item, Tag("name")), data = child(item, Tag("data"));
                if (!name || !data || name.size() < 4 || data.size() < 8) continue;
                if (text(name.body + 4, name.end) == "iTunSMPB") gapless(text(data.body + 8, std::min(data.end, data.body + 8 + 256)));
            }
        } catch (const Stop& stop) { if (stop.error == Error::box_limit) throw; }
    }
    [[nodiscard]] std::string_view text(std::uint64_t begin, std::uint64_t end) const {
        return {reinterpret_cast<const char*>(b_.data()) + begin, static_cast<std::size_t>(end - begin)};
    }
    void gapless(std::string_view value) {
        std::uint64_t fields[4] = {};
        std::size_t at = 0;
        for (auto& field : fields) {
            while (at < value.size() && value[at] == ' ') ++at;
            const auto parsed = std::from_chars(value.data() + at, value.data() + value.size(), field, 16);
            if (parsed.ec != std::errc{}) return;
            at = static_cast<std::size_t>(parsed.ptr - value.data());
        }
        if (fields[1] > 0xffffffffu || fields[2] > 0xffffffffu || fields[3] == 0) return;
        movie_.gapless = Gapless{static_cast<std::uint32_t>(fields[1]), static_cast<std::uint32_t>(fields[2]), fields[3]};
    }

    // --- tracks ---
    void track(const Box& trak) {
        movie_.tracks.emplace_back();
        auto& t = movie_.tracks.back();
        const auto tkhd = child(trak, Tag("tkhd"));
        if (!tkhd) Reject(Error::invalid_box, trak.begin);
        need(tkhd, 4);
        const bool wide = U8(b_, tkhd.body) == 1;
        need(tkhd, wide ? 24 : 16);
        t.enabled = (U32(b_, tkhd.body) & 1) != 0;
        t.id = U32(b_, tkhd.body + (wide ? 20 : 12));
        if (const auto edts = child(trak, Tag("edts"))) edits(edts, t);
        if (const auto udta = child(trak, Tag("udta"))) userData(udta);
        const auto mdia = child(trak, Tag("mdia"));
        if (!mdia) Reject(Error::invalid_box, trak.begin);
        const auto mdhd = child(mdia, Tag("mdhd"));
        if (!mdhd) Reject(Error::invalid_box, mdia.begin);
        need(mdhd, 4);
        const bool wideMedia = U8(b_, mdhd.body) == 1;
        need(mdhd, wideMedia ? 34 : 22);
        t.timescale = U32(b_, mdhd.body + (wideMedia ? 20 : 12));
        t.duration = wideMedia ? U64(b_, mdhd.body + 24) : U32(b_, mdhd.body + 16);
        const auto language = U16(b_, mdhd.body + (wideMedia ? 32 : 20));
        if (language >= 0x400 && language != 0x7fff)
            for (int shift = 10; shift >= 0; shift -= 5) t.language += static_cast<char>(0x60 + ((language >> shift) & 31));
        if (const auto hdlr = child(mdia, Tag("hdlr"))) {
            need(hdlr, 12);
            t.handler = U32(b_, hdlr.body + 8);
        }
        t.kind = t.handler == Tag("soun") ? TrackKind::audio : t.handler == Tag("vide") ? TrackKind::video : TrackKind::other;
        const auto minf = child(mdia, Tag("minf"));
        const auto stbl = minf ? child(minf, Tag("stbl")) : Box{};
        try {
            if (!stbl) Reject(Error::invalid_sample_table, mdia.begin);
            if (t.timescale == 0) Reject(Error::invalid_box, mdhd.begin);
            const auto dinf = child(minf, Tag("dinf"));
            descriptions(stbl, dinf ? child(dinf, Tag("dref")) : Box{}, t);
            if (options_.audioTablesOnly && t.kind != TrackKind::audio) t.tableSkipped = true;
            else sampleTable(stbl, t);
        } catch (const Stop& stop) { trackFailure(t, stop); }
    }
    void trackFailure(Track& t, const Stop& stop) {
        // Budgets are global: exceeding them stops the whole parse.
        if (stop.error == Error::box_limit || stop.error == Error::sample_limit) throw stop;
        t.tableError = stop.error;
        runs_ -= t.runs.size();
        t.runs = {};
        t.sampleCount = t.mediaDuration = 0;
    }
    void edits(const Box& edts, Track& t) {
        const auto elst = child(edts, Tag("elst"));
        if (!elst) return;
        need(elst, 8);
        const bool wide = U8(b_, elst.body) == 1;
        const std::uint64_t count = U32(b_, elst.body + 4), each = wide ? 20 : 12;
        if (count > (elst.size() - 8) / each || count > limits_.maximumEdits) Reject(Error::invalid_box, elst.begin);
        std::uint64_t p = elst.body + 8;
        for (std::uint64_t i = 0; i < count; ++i, p += each) {
            Edit edit;
            edit.duration = wide ? U64(b_, p) : U32(b_, p);
            edit.mediaTime = wide ? static_cast<std::int64_t>(U64(b_, p + 8)) : S32(b_, p + 4);
            edit.rate = U32(b_, p + (wide ? 16 : 8));
            t.edits.push_back(edit);
        }
    }

    // --- sample descriptions ---
    void descriptions(const Box& stbl, const Box& dref, Track& t) {
        const auto stsd = child(stbl, Tag("stsd"));
        if (!stsd) Reject(Error::invalid_sample_table, stbl.begin);
        need(stsd, 8);
        const auto version = U8(b_, stsd.body);
        const std::uint64_t count = U32(b_, stsd.body + 4);
        if (count > limits_.maximumDescriptions) Reject(Error::invalid_box, stsd.begin);
        std::uint64_t at = stsd.body + 8;
        Box box;
        for (std::uint64_t i = 0; i < count; ++i) {
            if (!next(at, stsd.end, box)) Reject(Error::invalid_box, stsd.begin);
            t.entries.emplace_back();
            auto& entry = t.entries.back();
            entry.codec = box.type;
            if (box.size() < 8) continue;
            entry.externalData = external(dref, U16(b_, box.body + 6));
            if (t.kind == TrackKind::audio) sound(box, version, t, entry);
            else if (t.kind == TrackKind::video && box.size() >= 78) {
                entry.width = U16(b_, box.body + 24);
                entry.height = U16(b_, box.body + 26);
                extensions(box.body + 78, box.end, false, entry);
            }
            normalize(entry);
        }
        if (t.entries.empty()) Reject(Error::invalid_box, stsd.begin);
    }
    bool external(const Box& dref, std::uint32_t index) {
        if (!dref || dref.size() < 8 || index == 0) return false;
        std::uint64_t at = dref.body + 8;
        Box box;
        for (std::uint32_t i = 1; next(at, dref.end, box); ++i)
            if (i == index) return box.size() >= 4 && (U32(b_, box.body) & 1) == 0;
        return false;
    }
    void sound(const Box& box, std::uint8_t stsdVersion, const Track& t, SampleEntry& e) {
        need(box, 28);
        const auto p = box.body;
        const auto version = U16(b_, p + 8);
        e.channels = U16(b_, p + 16);
        e.bitsPerSample = U16(b_, p + 18);
        const auto fixed = U32(b_, p + 24);
        e.sampleRate = (fixed >> 16) + ((fixed >> 15) & 1);
        e.sampleRateRounded = (fixed & 0xffff) != 0;
        std::uint64_t children = p + 28;
        // In a version 1 stsd (ISO), entry version 1 is AudioSampleEntryV1 with no extra fields.
        if (version == 1 && stsdVersion == 0) {
            need(box, 44);
            e.entryVersion = 1;
            e.samplesPerPacket = U32(b_, p + 28);
            e.bytesPerPacket = U32(b_, p + 32);
            e.bytesPerFrame = U32(b_, p + 36);
            e.bytesPerSample = U32(b_, p + 40);
            children = p + 44;
        } else if (version == 2) {
            need(box, 64);
            e.entryVersion = 2;
            const std::uint64_t structure = U32(b_, p + 28); // counted from the box header
            const double rate = F64(b_, p + 32);
            if (!(rate >= 1.0 && rate <= 4294967295.0)) Reject(Error::invalid_box, box.begin);
            e.sampleRate = static_cast<std::uint32_t>(std::lround(rate));
            e.sampleRateRounded = double(e.sampleRate) != rate;
            e.channels = U32(b_, p + 40);
            e.bitsPerSample = U32(b_, p + 48);
            e.formatFlags = U32(b_, p + 52);
            e.bytesPerPacket = U32(b_, p + 56);
            e.samplesPerPacket = U32(b_, p + 60);
            children = p + 64;
            if (structure > 72 && structure - 8 <= box.size()) children = p + structure - 8;
        }
        extensions(children, box.end, false, e);
        if (const auto* srat = e.box(Tag("srat")); srat && srat->payload.size() >= 8) {
            e.sampleRate = U32(srat->payload, 4);
            e.sampleRateRounded = false;
        }
        if (e.sampleRate == 0) { e.sampleRate = t.timescale; e.sampleRateRounded = false; }
        if (const auto* enda = e.box(Tag("enda")); enda && enda->payload.size() >= 2)
            e.littleEndian = (U16(enda->payload, 0) & 0xff) != 0;
    }
    // Children of a sample entry. Writers leave padding and private data here, so an unreadable
    // tail ends the walk; a codec whose configuration is missing is rejected by its decoder.
    void extensions(std::uint64_t at, std::uint64_t end, bool wave, SampleEntry& e) {
        try {
            Box box;
            while (next(at, end, box)) {
                if (box.type == Tag("wave") && !wave) { extensions(box.body, box.end, true, e); continue; }
                if (box.type == 0) return; // wave terminator atom
                if (box.size() > limits_.maximumConfigBytes - configBytes_) Reject(Error::sample_limit, box.begin);
                configBytes_ += static_cast<std::uint32_t>(box.size());
                const auto payload = b_.subspan(static_cast<std::size_t>(box.body), static_cast<std::size_t>(box.size()));
                e.boxes.push_back({box.type, wave, {payload.begin(), payload.end()}});
                if (box.type == Tag("sinf")) {
                    e.encrypted = true;
                    if (const auto frma = child(box, Tag("frma")); frma && frma.size() >= 4) e.originalCodec = U32(b_, frma.body);
                }
            }
        } catch (const Stop& stop) { if (stop.error != Error::invalid_box) throw; }
    }
    static void normalize(SampleEntry& e) {
        if (e.codec == Tag("enca") || e.codec == Tag("encv")) e.encrypted = true;
        const auto codec = e.originalCodec ? e.originalCodec : e.codec;
        const auto take = [&](std::uint32_t type, std::size_t header) {
            if (const auto* box = e.box(type); box && box->payload.size() >= header)
                e.codecConfig.assign(box->payload.begin() + static_cast<std::ptrdiff_t>(header), box->payload.end());
        };
        if (e.box(Tag("esds"))) descriptor(e);
        else if (codec == Tag("alac")) take(Tag("alac"), 4);
        else if (codec == Tag("Opus")) take(Tag("dOps"), 0);
        else if (codec == Tag("fLaC")) take(Tag("dfLa"), 4);
        else if (e.box(Tag("avcC"))) take(Tag("avcC"), 0);
        else if (e.box(Tag("hvcC"))) take(Tag("hvcC"), 0);
        else if (e.box(Tag("av1C"))) take(Tag("av1C"), 0);
    }
    // esds: ES_Descriptor > DecoderConfigDescriptor > DecoderSpecificInfo.
    static void descriptor(SampleEntry& e) {
        const Bytes d = e.box(Tag("esds"))->payload;
        std::uint64_t at = 4, end = d.size();
        const auto open = [&](std::uint8_t tag) {
            while (at < end) {
                const auto found = U8(d, at++);
                std::uint64_t size = 0;
                for (int i = 0;; ++i) {
                    if (at >= end || i == 4) return false;
                    const auto c = U8(d, at++);
                    size = (size << 7) | (c & 0x7f);
                    if (!(c & 0x80)) break;
                }
                // Some writers declare a size larger than the box; use what is there.
                if (found == tag) { end = std::min(end, at + size); return true; }
                if (size > end - at) return false;
                at += size;
            }
            return false;
        };
        if (d.size() < 4) return;
        // QuickTime files sometimes start directly with the DecoderConfigDescriptor.
        if (end > 4 && U8(d, 4) == 0x03) {
            if (!open(0x03) || end - at < 3) return;
            const auto flags = U8(d, at + 2);
            at += 3;
            if (flags & 0x80) at += 2;
            if (flags & 0x40) { if (at >= end) return; at += 1 + std::uint64_t(U8(d, at)); }
            if (flags & 0x20) at += 2;
            if (at > end) return;
        }
        if (!open(0x04) || end - at < 13) return;
        e.objectType = U8(d, at);
        e.maximumBitrate = U32(d, at + 5);
        e.averageBitrate = U32(d, at + 9);
        at += 13;
        if (!open(0x05)) return;
        e.codecConfig.assign(d.begin() + static_cast<std::ptrdiff_t>(at), d.begin() + static_cast<std::ptrdiff_t>(end));
    }

    // --- sample tables ---
    // A full box holding `count` records of `each` bytes after `header` payload bytes.
    struct Table { std::uint64_t at = 0, count = 0; };
    [[nodiscard]] Table table(const Box& box, std::uint64_t header, std::uint64_t each, std::uint64_t countAt) const {
        need(box, header);
        const std::uint64_t count = U32(b_, box.body + countAt);
        if (count > (box.size() - header) / each) Reject(Error::invalid_sample_table, box.begin);
        return {box.body + header, count};
    }
    void append(Track& t, const SampleRun& run) {
        if (run.count == 0) return;
        const std::uint64_t bytes = std::uint64_t(run.size) * run.count;
        const auto& entry = t.entries[run.description];
        if (!entry.externalData && (run.offset > b_.size() || bytes > b_.size() - run.offset)) Reject(Error::truncated, run.offset);
        if (t.sampleCount > limits_.maximumSamples - std::min<std::uint64_t>(limits_.maximumSamples, run.count)) Reject(Error::sample_limit, run.offset);
        // Empty samples cost nothing in the file, so they are limited like stored records.
        if (run.size == 0 && (emptySamples_ += run.count) > limits_.maximumSampleRuns) Reject(Error::sample_limit, run.offset);
        const std::uint64_t span = std::uint64_t(run.duration) * run.count;
        if (span > std::numeric_limits<std::uint64_t>::max() - run.decodeTime) Reject(Error::invalid_sample_table, run.offset);
        if (!t.runs.empty()) {
            auto& last = t.runs.back();
            if (last.size == run.size && last.duration == run.duration && last.compositionOffset == run.compositionOffset
                && last.description == run.description && last.sync == run.sync
                && last.offset + std::uint64_t(last.size) * last.count == run.offset
                && last.decodeTime + std::uint64_t(last.duration) * last.count == run.decodeTime
                && last.count <= std::numeric_limits<std::uint32_t>::max() - run.count) {
                last.count += run.count;
                t.sampleCount += run.count;
                t.mediaDuration += span;
                return;
            }
        }
        if (runs_ >= limits_.maximumSampleRuns) Reject(Error::sample_limit, run.offset);
        ++runs_;
        t.runs.push_back(run);
        t.runs.back().first = t.sampleCount;
        t.sampleCount += run.count;
        t.mediaDuration += span;
    }
    void sampleTable(const Box& stbl, Track& t) {
        const auto stts = child(stbl, Tag("stts")), stsc = child(stbl, Tag("stsc")), ctts = child(stbl, Tag("ctts")),
                   stss = child(stbl, Tag("stss"));
        auto stsz = child(stbl, Tag("stsz")), stco = child(stbl, Tag("stco"));
        const auto stz2 = stsz ? Box{} : child(stbl, Tag("stz2")), co64 = stco ? Box{} : child(stbl, Tag("co64"));
        if (!stsz && !stz2 && !stco && !co64) {
            // Initialization segments may leave the tables out altogether.
            return;
        }
        if (!stts || !stsc || (!stsz && !stz2) || (!stco && !co64)) Reject(Error::invalid_sample_table, stbl.begin);

        // Sizes.
        std::uint32_t constant = 0, field = 32;
        Table sizes;
        std::uint64_t total = 0;
        if (stsz) {
            need(stsz, 12);
            constant = U32(b_, stsz.body + 4);
            total = U32(b_, stsz.body + 8);
            if (constant == 0) sizes = table(stsz, 12, 4, 8);
        } else {
            need(stz2, 12);
            field = U8(b_, stz2.body + 7);
            total = U32(b_, stz2.body + 8);
            if (field != 4 && field != 8 && field != 16) Reject(Error::invalid_sample_table, stz2.begin);
            if ((total * field + 7) / 8 > stz2.size() - 12) Reject(Error::invalid_sample_table, stz2.begin);
            sizes = {stz2.body + 12, total};
        }
        if (total > limits_.maximumSamples) Reject(Error::sample_limit, stbl.begin);
        if (total == 0) return;
        const auto sizeOf = [&](std::uint64_t i) -> std::uint32_t {
            if (constant) return constant;
            if (field == 32) return U32(b_, sizes.at + i * 4);
            if (field == 16) return U16(b_, sizes.at + i * 2);
            if (field == 8) return U8(b_, sizes.at + i);
            return (i & 1) ? (U8(b_, sizes.at + i / 2) & 15u) : (U8(b_, sizes.at + i / 2) >> 4);
        };
        const auto times = table(stts, 8, 8, 4), map = table(stsc, 8, 12, 4);
        const auto offsets = ctts ? table(ctts, 8, 8, 4) : Table{};
        const auto keys = stss ? table(stss, 8, 4, 4) : Table{};
        const auto chunks = stco ? table(stco, 8, 4, 4) : table(co64, 8, 8, 4);
        if (map.count == 0 || U32(b_, map.at) != 1) Reject(Error::invalid_sample_table, stsc.begin);

        // Classic QuickTime sound tables count audio frames (every stts duration is 1) and may
        // store a meaningless size of 1 or the size of one channel: the sound description
        // decides. Constant bit rate packets span samplesPerPacket of those frames.
        std::uint32_t packetFrames = 1;
        const auto& entry = t.entries.front();
        if (t.kind == TrackKind::audio && times.count > 0 && constant != 0) {
            bool frameTable = true;
            for (std::uint64_t i = 0; i < times.count && frameTable; ++i) frameTable = U32(b_, times.at + i * 8 + 4) == 1;
            if (frameTable) {
                if (const auto bytes = internal::DescribePcm(entry).frameBytes; bytes && entry.codec != Tag("ipcm") && entry.codec != Tag("fpcm")) constant = bytes;
                else if (entry.entryVersion == 1 && entry.samplesPerPacket > 1) {
                    std::uint32_t bytes = entry.bytesPerFrame;
                    if (bytes == 0 && entry.codec == Tag("ima4") && entry.channels <= 256) bytes = 34 * entry.channels;
                    if (bytes) { constant = bytes; packetFrames = entry.samplesPerPacket; }
                }
            }
        }

        // One pass over chunks; every step consumes a chunk, a table record or a stored sample.
        std::uint64_t done = 0, decode = 0;       // samples emitted (table units), decode time
        std::uint64_t timeIndex = 0, timeLeft = 0, offsetIndex = 0, offsetLeft = 0, key = 0, mapIndex = 0;
        std::uint32_t duration = 0, perChunk = 0, description = 0;
        std::int32_t composition = 0;
        for (std::uint64_t chunk = 0; chunk < chunks.count && done < total; ++chunk) {
            while (mapIndex < map.count && U32(b_, map.at + mapIndex * 12) == chunk + 1) {
                perChunk = U32(b_, map.at + mapIndex * 12 + 4);
                description = U32(b_, map.at + mapIndex * 12 + 8);
                if (description == 0 || description > t.entries.size()) Reject(Error::invalid_sample_table, stsc.begin);
                ++mapIndex;
                if (mapIndex < map.count && U32(b_, map.at + mapIndex * 12) <= chunk + 1) Reject(Error::invalid_sample_table, stsc.begin);
            }
            std::uint64_t offset = stco ? U32(b_, chunks.at + chunk * 4) : U64(b_, chunks.at + chunk * 8);
            std::uint64_t left = std::min<std::uint64_t>(perChunk, total - done);
            if (packetFrames > 1) {
                SampleRun run;
                run.offset = offset; run.decodeTime = decode; run.size = constant; run.duration = packetFrames;
                run.count = static_cast<std::uint32_t>((left + packetFrames - 1) / packetFrames);
                run.description = description - 1;
                append(t, run);
                decode += std::uint64_t(run.count) * packetFrames;
                done += left;
                continue;
            }
            while (left > 0) {
                while (timeLeft == 0) {
                    if (timeIndex == times.count) Reject(Error::invalid_sample_table, stts.begin);
                    timeLeft = U32(b_, times.at + timeIndex * 8);
                    duration = U32(b_, times.at + timeIndex * 8 + 4);
                    ++timeIndex;
                }
                while (offsetLeft == 0 && offsetIndex < offsets.count) {
                    offsetLeft = U32(b_, offsets.at + offsetIndex * 8);
                    composition = S32(b_, offsets.at + offsetIndex * 8 + 4);
                    ++offsetIndex;
                }
                std::uint64_t count = std::min(left, timeLeft);
                if (offsetLeft) count = std::min(count, offsetLeft);
                else composition = 0;
                if (!constant) count = 1;
                bool sync = true;
                if (stss) {
                    while (key < keys.count && U32(b_, keys.at + key * 4) < done + 1) ++key; // duplicates, disorder
                    if (key < keys.count && U32(b_, keys.at + key * 4) == done + 1) count = 1;
                    else {
                        sync = false;
                        if (key < keys.count) count = std::min<std::uint64_t>(count, U32(b_, keys.at + key * 4) - done - 1);
                    }
                }
                SampleRun run;
                run.offset = offset; run.decodeTime = decode; run.duration = duration;
                run.count = static_cast<std::uint32_t>(count);
                run.size = constant ? constant : sizeOf(done);
                run.compositionOffset = composition;
                run.description = description - 1;
                run.sync = sync;
                append(t, run);
                const auto bytes = std::uint64_t(run.size) * count;
                offset += bytes; // checked against the file size by append()
                decode += std::uint64_t(duration) * count;
                left -= count; timeLeft -= count; done += count;
                if (offsetLeft) offsetLeft -= count;
            }
        }
        if (done != total) Reject(Error::invalid_sample_table, stbl.begin);
    }

    // --- movie fragments ---
    void fragment(const Box& moof) {
        ++movie_.fragments;
        std::uint64_t follow = moof.begin; // where data of a traf without an explicit base starts
        Box traf;
        for (std::uint64_t at = moof.body; next(at, moof.end, traf);)
            if (traf.type == Tag("traf")) trackFragment(moof, traf, follow);
    }
    void trackFragment(const Box& moof, const Box& traf, std::uint64_t& follow) {
        const auto tfhd = child(traf, Tag("tfhd"));
        if (!tfhd) Reject(Error::invalid_box, traf.begin);
        need(tfhd, 8);
        const auto flags = U32(b_, tfhd.body) & 0xffffff;
        const auto id = U32(b_, tfhd.body + 4);
        Track* t = nullptr;
        for (auto& candidate : movie_.tracks)
            if (candidate.id == id) { t = &candidate; break; }
        TrackDefaults d;
        for (const auto& candidate : defaults_)
            if (candidate.track == id) { d = candidate; break; }
        const std::uint64_t optional = ((flags & 1) ? 8u : 0u) + ((flags & 2) ? 4u : 0u) + ((flags & 8) ? 4u : 0u)
            + ((flags & 0x10) ? 4u : 0u) + ((flags & 0x20) ? 4u : 0u);
        need(tfhd, 8 + optional);
        std::uint64_t p = tfhd.body + 8;
        std::uint64_t base = (flags & 0x20000) ? moof.begin : follow;
        if (flags & 1) { base = U64(b_, p); p += 8; }
        if (flags & 2) { d.description = U32(b_, p); p += 4; }
        if (flags & 8) { d.duration = U32(b_, p); p += 4; }
        if (flags & 0x10) { d.size = U32(b_, p); p += 4; }
        if (flags & 0x20) { d.flags = U32(b_, p); p += 4; }
        if (!t) ++movie_.orphanFragments;
        const bool skip = !t || t->tableError != Error::none || t->tableSkipped;
        std::uint64_t decode = 0;
        if (!skip && !t->runs.empty()) decode = t->runs.back().decodeTime + std::uint64_t(t->runs.back().duration) * t->runs.back().count;
        try {
            if (!skip && (d.description == 0 || d.description > t->entries.size())) Reject(Error::invalid_sample_table, tfhd.begin);
            if (const auto tfdt = child(traf, Tag("tfdt")); tfdt && !skip) {
                need(tfdt, 4);
                const bool wide = U8(b_, tfdt.body) == 1;
                need(tfdt, wide ? 12 : 8);
                const auto declared = wide ? U64(b_, tfdt.body + 4) : U32(b_, tfdt.body + 4);
                if (declared >= decode) decode = declared; // never run backwards
            }
            Box trun;
            std::uint64_t data = base;
            for (std::uint64_t at = traf.body; next(at, traf.end, trun);)
                if (trun.type == Tag("trun")) trackRun(trun, d, skip ? nullptr : t, base, data, decode);
            follow = data;
        } catch (const Stop& stop) {
            if (!t) throw;
            trackFailure(*t, stop);
        }
    }
    void trackRun(const Box& trun, const TrackDefaults& d, Track* t, std::uint64_t base, std::uint64_t& data, std::uint64_t& decode) {
        need(trun, 8);
        const auto flags = U32(b_, trun.body) & 0xffffff;
        const std::uint64_t count = U32(b_, trun.body + 4);
        const std::uint64_t header = 8 + ((flags & 1) ? 4u : 0u) + ((flags & 4) ? 4u : 0u);
        const std::uint64_t each = ((flags & 0x100) ? 4u : 0u) + ((flags & 0x200) ? 4u : 0u) + ((flags & 0x400) ? 4u : 0u) + ((flags & 0x800) ? 4u : 0u);
        need(trun, header);
        if (each != 0 && count > (trun.size() - header) / each) Reject(Error::invalid_sample_table, trun.begin);
        std::uint64_t p = trun.body + 8;
        if (flags & 1) {
            const std::int64_t relative = S32(b_, p);
            if (relative < 0 && std::uint64_t(-relative) > base) Reject(Error::invalid_sample_table, trun.begin);
            data = base + static_cast<std::uint64_t>(relative);
            p += 4;
        }
        const bool firstOverride = (flags & 4) != 0;
        const auto firstFlags = firstOverride ? U32(b_, p) : 0u;
        p = trun.body + header;
        for (std::uint64_t i = 0; i < count;) {
            SampleRun run;
            auto sampleFlags = (i == 0 && firstOverride) ? firstFlags : d.flags;
            run.duration = d.duration; run.size = d.size;
            if (flags & 0x100) { run.duration = U32(b_, p); p += 4; }
            if (flags & 0x200) { run.size = U32(b_, p); p += 4; }
            if (flags & 0x400) { sampleFlags = U32(b_, p); if (i == 0 && firstOverride) sampleFlags = firstFlags; p += 4; }
            if (flags & 0x800) { run.compositionOffset = S32(b_, p); p += 4; }
            run.count = each != 0 || (i == 0 && firstOverride) ? 1u : static_cast<std::uint32_t>(count - i);
            run.sync = (sampleFlags & 0x10000) == 0;
            run.offset = data;
            run.decodeTime = decode;
            run.description = d.description - 1;
            i += run.count;
            const auto bytes = std::uint64_t(run.size) * run.count;
            if (bytes > kNone - data) Reject(Error::invalid_sample_table, trun.begin);
            if (t) {
                append(*t, run);
                decode += std::uint64_t(run.duration) * run.count;
            }
            data += bytes;
        }
    }
    Bytes b_;
    const Limits& limits_;
    ParseOptions options_;
    Movie movie_;
    Box moov_;
    std::vector<Box> moofs_;
    std::vector<TrackDefaults> defaults_;
    std::uint32_t boxes_ = 0, configBytes_ = 0;
    std::uint64_t runs_ = 0, emptySamples_ = 0;
};

} // namespace

ParseResult Parse(Bytes source, const Limits& limits, const ParseOptions& options) noexcept {
    ParseResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) { result.error = Error::source_limit; return result; }
        result.movie = Parser(source, limits, options).run();
    } catch (const Stop& stop) {
        result.error = stop.error;
        result.offset = stop.offset;
    } catch (const std::bad_alloc&) { result.error = Error::allocation_failed; }
    return result;
}

const Track* AudioTrack(const Movie& movie, std::uint32_t ordinal) noexcept {
    for (const auto& track : movie.tracks)
        if (track.kind == TrackKind::audio && ordinal-- == 0) return &track;
    return nullptr;
}

std::optional<Sample> SampleAt(const Track& track, std::uint64_t index) noexcept {
    if (index >= track.sampleCount) return std::nullopt;
    auto it = std::upper_bound(track.runs.begin(), track.runs.end(), index, [](std::uint64_t i, const SampleRun& run) { return i < run.first; });
    if (it == track.runs.begin()) return std::nullopt;
    --it;
    const auto within = index - it->first;
    if (within >= it->count) return std::nullopt;
    return Sample{it->offset + within * it->size, it->size, it->duration, it->decodeTime + within * it->duration,
        it->compositionOffset, it->description, it->sync};
}

std::optional<Bytes> SampleBytes(Bytes source, const Track& track, std::uint64_t index) noexcept {
    const auto sample = SampleAt(track, index);
    if (!sample || sample->description >= track.entries.size() || track.entries[sample->description].externalData
        || sample->offset > source.size() || sample->size > source.size() - sample->offset)
        return std::nullopt;
    return source.subspan(static_cast<std::size_t>(sample->offset), sample->size);
}

Trim AudioTrimming(const Movie& movie, const Track& track, std::uint32_t sampleRate) noexcept {
    Trim trim;
    if (sampleRate == 0 || track.timescale == 0) return trim;
    // iTunSMPB is a movie-level tag about the (only) music track.
    const Gapless* tag = nullptr;
    if (movie.gapless && AudioTrack(movie) == &track) {
        const auto total = Rescale(track.mediaDuration, sampleRate, track.timescale);
        if (movie.gapless->delay < total && movie.gapless->length <= total - movie.gapless->delay) tag = &*movie.gapless;
    }
    const Edit* main = nullptr;
    for (const auto& edit : track.edits) {
        if (edit.mediaTime < 0) {
            if (!main) trim.emptyFrames += std::min(kNone - trim.emptyFrames, Rescale(edit.duration, sampleRate, movie.timescale));
        } else if (!main) main = &edit;
        else trim.complex = true;
    }
    if (!main) {
        if (tag) { trim.source = Trim::Source::itunes; trim.start = tag->delay; trim.frames = tag->length; }
        return trim;
    }
    trim.source = Trim::Source::edit_list;
    const auto start = static_cast<std::uint64_t>(main->mediaTime);
    trim.start = Rescale(start, sampleRate, track.timescale);
    if (tag && !trim.complex && tag->delay == trim.start) { trim.source = Trim::Source::itunes; trim.frames = tag->length; return trim; }
    const auto available = track.mediaDuration > start ? track.mediaDuration - start : 0;
    if (main->duration == 0 && movie.fragmented) { trim.frames = Rescale(available, sampleRate, track.timescale); return trim; }
    const auto wanted = Rescale(main->duration, track.timescale, movie.timescale);
    // Media ticks per movie tick, rounded up: a difference below it is only rounding.
    const auto tick = movie.timescale ? (std::uint64_t(track.timescale) + movie.timescale - 1) / movie.timescale : 1;
    // Without a movie timescale the edit length has no meaning; the media itself is still complete.
    const bool toEnd = movie.timescale == 0 || wanted >= available || available - wanted < tick;
    trim.frames = Rescale(toEnd ? available : wanted, sampleRate, track.timescale);
    return trim;
}

std::string TagText(std::uint32_t tag) {
    std::string text;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const auto c = static_cast<unsigned char>(tag >> shift);
        if (c >= 0x20 && c <= 0x7e) text += static_cast<char>(c);
        else {
            constexpr char digits[] = "0123456789abcdef";
            text += "\\x";
            text += digits[c >> 4];
            text += digits[c & 15];
        }
    }
    return text;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "ok";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::not_iso_media: return "wrong_magic";
    case Error::invalid_box: return "invalid_box";
    case Error::box_limit: return "box_limit";
    case Error::track_limit: return "track_limit";
    case Error::no_movie: return "no_movie";
    case Error::compressed_movie: return "unsupported_compressed_movie";
    case Error::sample_limit: return "sample_limit";
    case Error::invalid_sample_table: return "invalid_sample_table";
    case Error::no_audio_track: return "no_audio_track";
    case Error::no_samples: return "no_samples";
    case Error::external_data: return "external_data";
    case Error::encrypted: return "encrypted";
    case Error::unsupported_codec: return "unsupported_codec";
    case Error::unsupported_float: return "unsupported_float";
    case Error::unsupported_pcm: return "unsupported_pcm";
    case Error::multiple_descriptions: return "multiple_descriptions";
    case Error::unsupported_edit_list: return "unsupported_edit_list";
    case Error::channel_limit: return "channel_limit";
    case Error::sample_rate_limit: return "sample_rate_limit";
    case Error::invalid_option: return "invalid_option";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}

std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::source_limit: return "The media file is larger than this conversion admits.";
    case Error::truncated: return "The media file is truncated: a box or a sample extends past its end.";
    case Error::not_iso_media: return "The file is not an MP4, M4A, QuickTime or 3GP container.";
    case Error::invalid_box: return "The media file has a damaged header box.";
    case Error::box_limit: return "The media file has more boxes than this conversion admits.";
    case Error::track_limit: return "The media file has more tracks than this conversion admits.";
    case Error::no_movie: return "The file has no movie header (moov); a lone streaming segment needs its initialization segment.";
    case Error::compressed_movie: return "The QuickTime movie header is compressed (cmov), which is not supported.";
    case Error::sample_limit: return "The media sample tables are larger than this conversion admits.";
    case Error::invalid_sample_table: return "The media sample tables contradict each other.";
    case Error::no_audio_track: return "The media file has no audio track with that number.";
    case Error::no_samples: return "The audio track is empty.";
    case Error::external_data: return "The audio data is stored in another file.";
    case Error::encrypted: return "The audio track is encrypted.";
    case Error::unsupported_codec: return "The audio codec is not supported.";
    case Error::unsupported_float: return "Floating-point audio is not converted, because that would lose precision.";
    case Error::unsupported_pcm: return "The uncompressed audio uses an unsupported sample layout.";
    case Error::multiple_descriptions: return "The audio track changes its format midway.";
    case Error::unsupported_edit_list: return "The audio track has an edit that changes the playback rate or repeats too much audio.";
    case Error::channel_limit: return "The audio track has no channels or more than this conversion admits.";
    case Error::sample_rate_limit: return "The audio sample rate is outside the admitted range.";
    case Error::invalid_option: return "A container writer argument is outside its range.";
    case Error::output_limit: return "The media file would be larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown media container error.";
}
} // namespace arken::fmt::mp4
