#include "detail.hpp"
#include <algorithm>
#include <cstring>
#include <map>

namespace arken::fmt::woff {
namespace detail {
std::string KnownTag(std::uint32_t tag) {
    static constexpr std::string_view known =
        "BASE CBDT CBLC CFF  CFF2 COLR CPAL DSIG EBDT EBLC EBSC GDEF GPOS GSUB HVAR JSTF LTSH MATH MERG MVAR OS/2 "
        "PCLT STAT SVG  VDMX VORG VVAR avar cmap cvar cvt  fpgm fvar gasp glyf gvar hdmx head hhea hmtx kern loca "
        "maxp meta name post prep sbix vhea vmtx ";
    std::string text(4, ' ');
    for (std::size_t i = 0; i < 4; ++i) text[i] = static_cast<char>((tag >> (24 - 8 * i)) & 0xff);
    for (std::size_t at = 0; at + 5 <= known.size(); at += 5)
        if (known.compare(at, 4, text) == 0) {
            while (!text.empty() && text.back() == ' ') text.pop_back();
            return text;
        }
    return {};
}
std::uint32_t Checksum(Bytes table) {
    std::uint32_t sum = 0;
    const std::size_t whole = table.size() & ~std::size_t(3);
    for (std::size_t at = 0; at < whole; at += 4) sum += Be32(table, at);
    for (std::size_t at = whole; at < table.size(); ++at) sum += Byte(table, at) << (24 - 8 * (at - whole));
    return sum;
}
std::uint32_t TableChecksum(std::uint32_t tag, Bytes table) {
    const auto sum = Checksum(table);
    return tag == Tag("head") && table.size() >= 12 ? sum - Be32(table, 8) : sum;
}
bool SupportedVersion(std::uint32_t version) {
    return version == versionTrueType || version == versionApple || version == versionCff;
}
void RequirePrintableTag(std::uint32_t tag) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        const auto c = (tag >> shift) & 0xff;
        if (c < 0x20 || c > 0x7e) throw Failure{Error::invalid_tag};
    }
}
void SortTables(Face& face, Statistics& statistics) {
    const auto before = [](const Table& a, const Table& b) { return a.tag < b.tag; };
    if (!std::is_sorted(face.tables.begin(), face.tables.end(), before)) {
        ++statistics.unsortedDirectories;
        std::sort(face.tables.begin(), face.tables.end(), before);
    }
    for (std::size_t i = 1; i < face.tables.size(); ++i)
        if (face.tables[i].tag == face.tables[i - 1].tag) throw Failure{Error::duplicate_table, face.tables[i].tag};
}
std::uint64_t SfntSize(const Face& face) {
    std::uint64_t size = 12 + 16 * std::uint64_t(face.tables.size());
    for (const auto& table : face.tables) size += Padded(table.data.size());
    return size;
}
void VerifyChecksums(Face& face, const ReadOptions& options, Statistics& statistics) {
    for (auto& table : face.tables) {
        const auto actual = TableChecksum(table.tag, table.data);
        if (actual == table.checksum) continue;
        // Many collections store the head sum with checkSumAdjustment included: the bytes are still proven intact.
        const bool intact = table.tag == Tag("head") && Checksum(table.data) == table.checksum;
        if (!intact && !options.repair) throw Failure{Error::checksum_mismatch, table.tag};
        table.checksum = actual;
        ++statistics.checksumsCorrected;
    }
}
void ValidateFace(Face& face, const ReadOptions& options, Statistics& statistics) {
    const auto find = [&](std::uint32_t tag) -> const Table* {
        const auto it = std::lower_bound(face.tables.begin(), face.tables.end(), tag,
            [](const Table& table, std::uint32_t wanted) { return table.tag < wanted; });
        return it != face.tables.end() && it->tag == tag ? &*it : nullptr;
    };
    const auto missing = [&](std::uint32_t tag) {
        if (!options.allowIncomplete) throw Failure{Error::missing_table, tag};
        const auto name = KnownTag(tag);
        if (("," + statistics.missingTables + ",").find("," + name + ",") != std::string::npos) return;
        if (!statistics.missingTables.empty()) statistics.missingTables += ',';
        statistics.missingTables += name;
    };
    // Fixed-size prefix of a required table; nullptr when absent and that is allowed.
    const auto need = [&](std::uint32_t tag, std::size_t minimum) -> const Table* {
        const auto* table = find(tag);
        if (!table) missing(tag);
        else if (table->data.size() < minimum) throw Failure{Error::invalid_table, tag};
        return table;
    };
    const auto* head = find(Tag("head"));
    if (!head) throw Failure{Error::missing_table, Tag("head")};
    if (head->data.size() < 54 || Be32(head->data, 12) != 0x5f0f3cf5u) throw Failure{Error::invalid_table, Tag("head")};
    const auto unitsPerEm = Be16(head->data, 18), locationFormat = Be16(head->data, 50);
    if (unitsPerEm < 16 || unitsPerEm > 16384) throw Failure{Error::invalid_table, Tag("head")};

    const auto* maxp = need(Tag("maxp"), 6);
    std::uint32_t glyphs = 0;
    if (maxp) {
        const auto version = Be32(maxp->data, 0);
        glyphs = Be16(maxp->data, 4);
        if (glyphs == 0 || (version != 0x00005000u && version != 0x00010000u)
            || (version == 0x00010000u && maxp->data.size() < 32)) throw Failure{Error::invalid_table, Tag("maxp")};
    }
    const auto* hhea = need(Tag("hhea"), 36);
    const auto* hmtx = need(Tag("hmtx"), 4);
    if (hhea && maxp) {
        const auto metrics = Be16(hhea->data, 34);
        if (metrics == 0 || metrics > glyphs) throw Failure{Error::invalid_table, Tag("hhea")};
        if (hmtx && hmtx->data.size() < 4ull * metrics + 2ull * (glyphs - metrics))
            throw Failure{Error::invalid_table, Tag("hmtx")};
    }
    (void)need(Tag("cmap"), 4);
    (void)need(Tag("name"), 6);
    (void)need(Tag("OS/2"), 68);
    (void)need(Tag("post"), 32);

    const auto* glyf = find(Tag("glyf"));
    const auto* loca = find(Tag("loca"));
    const bool cff = find(Tag("CFF ")) || find(Tag("CFF2"));
    if (face.version == versionCff ? (glyf && !cff) : (cff && !glyf)) {
        if (!options.repair) throw Failure{Error::outline_mismatch};
        face.version = cff ? versionCff : versionTrueType;
        ++statistics.versionsCorrected;
    }
    if (face.version == versionCff) {
        if (!cff) missing(Tag("CFF "));
    } else {
        // Bitmap-only fonts (colour emoji, bitmap strikes) legitimately have no outlines.
        const bool bitmaps = (find(Tag("CBDT")) && find(Tag("CBLC"))) || (find(Tag("EBDT")) && find(Tag("EBLC")));
        if (!glyf && !(bitmaps && !loca)) missing(Tag("glyf"));
        if (!loca && !(bitmaps && !glyf)) missing(Tag("loca"));
    }
    if (glyf && loca && maxp) {
        if (locationFormat > 1) throw Failure{Error::invalid_table, Tag("head")};
        const std::size_t width = locationFormat ? 4 : 2;
        if (loca->data.size() < (std::size_t(glyphs) + 1) * width) throw Failure{Error::invalid_table, Tag("loca")};
        std::uint64_t previous = 0;
        for (std::size_t i = 0; i <= glyphs; ++i) {
            const std::uint64_t at = width == 4 ? Be32(loca->data, i * 4) : 2ull * Be16(loca->data, i * 2);
            if (at < previous || at > glyf->data.size()) throw Failure{Error::invalid_table, Tag("loca")};
            previous = at;
        }
    }
    if (find(Tag("DSIG"))) ++statistics.signedFaces;
    if (statistics.faces == 0) {
        statistics.glyphs = glyphs;
        statistics.sfntVersion = face.version;
    }
    ++statistics.faces;
    statistics.tables += static_cast<std::uint32_t>(face.tables.size());
}
void CheckRanges(std::vector<Range>& ranges, Bytes source, Statistics& statistics) {
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) {
        if (a.begin != b.begin) return a.begin < b.begin;
        if (a.end != b.end) return a.end < b.end;
        if (a.shareable != b.shareable) return a.shareable < b.shareable;
        return a.owner < b.owner;
    });
    const auto gap = [&](std::uint64_t from, std::uint64_t to) {
        const auto padding = std::min(to, Padded(from));
        for (auto at = from; at < padding; ++at)
            if (source[static_cast<std::size_t>(at)] != std::byte{0}) ++statistics.unreferencedBytes;
        statistics.unreferencedBytes += to - padding;
    };
    std::uint64_t covered = 0;
    const Range* previous = nullptr;
    for (const auto& range : ranges) {
        if (previous && range.shareable && previous->shareable && range.begin == previous->begin
            && range.end == previous->end && (range.tag == 0) == (previous->tag == 0) && range.owner != previous->owner) {
            if (range.tag) ++statistics.sharedTables;
            previous = &range;
            continue;
        }
        if (range.begin < covered) throw Failure{Error::overlapping_tables, range.tag};
        gap(covered, range.begin);
        covered = range.end;
        previous = &range;
    }
    gap(covered, source.size());
}
std::vector<std::byte> BuildSfnt(const Face& face) {
    std::vector<std::byte> out;
    out.reserve(static_cast<std::size_t>(SfntSize(face)));
    const auto count = static_cast<std::uint32_t>(face.tables.size());
    std::uint32_t selector = 0;
    while ((2u << selector) <= count) ++selector;
    const std::uint32_t searchRange = 16u << selector;
    Put32(out, face.version);
    Put16(out, count);
    Put16(out, searchRange);
    Put16(out, selector);
    Put16(out, count * 16 - searchRange);
    std::uint64_t offset = 12 + 16 * std::uint64_t(count), adjustmentAt = 0;
    for (const auto& table : face.tables) {
        Put32(out, table.tag);
        Put32(out, table.checksum);
        Put32(out, static_cast<std::uint32_t>(offset));
        Put32(out, static_cast<std::uint32_t>(table.data.size()));
        if (table.tag == Tag("head")) adjustmentAt = offset + 8;
        offset += Padded(table.data.size());
    }
    std::uint32_t sum = Checksum(out);
    for (const auto& table : face.tables) {
        out.insert(out.end(), table.data.begin(), table.data.end());
        out.resize(static_cast<std::size_t>(Padded(out.size())));
        sum += table.checksum; // head counts with a zero adjustment
    }
    Set32(out, static_cast<std::size_t>(adjustmentAt), 0xb1b0afbau - sum);
    return out;
}

namespace {
// Directory at `offset`; appends the ranges it owns. Table bytes are not touched yet.
Face ReadDirectory(Bytes source, std::uint64_t offset, std::uint32_t owner, bool shareable,
                   const Limits& limits, Statistics& statistics, std::vector<Range>& ranges) {
    if (offset > source.size() || source.size() - offset < 12) throw Failure{Error::truncated};
    const auto at = static_cast<std::size_t>(offset);
    Face face;
    face.version = Be32(source, at);
    if (!SupportedVersion(face.version)) throw Failure{Error::unsupported_flavour};
    const auto count = Be16(source, at + 4);
    if (count == 0) throw Failure{Error::invalid_header};
    if (count > limits.maximumTables || count > 4095) throw Failure{Error::table_limit};
    if (source.size() - offset - 12 < 16ull * count) throw Failure{Error::truncated};
    std::uint32_t selector = 0;
    while ((2u << selector) <= count) ++selector;
    if (Be16(source, at + 6) != 16u << selector || Be16(source, at + 8) != selector
        || Be16(source, at + 10) != count * 16 - (16u << selector)) ++statistics.searchFieldsCorrected;
    ranges.push_back({offset, offset + 12 + 16ull * count, owner, 0, shareable});
    face.tables.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto record = at + 12 + 16 * std::size_t(i);
        Table table;
        table.tag = Be32(source, record);
        table.checksum = Be32(source, record + 4);
        const std::uint64_t begin = Be32(source, record + 8), length = Be32(source, record + 12);
        RequirePrintableTag(table.tag);
        if (length) {
            if (begin > source.size() || length > source.size() - begin) throw Failure{Error::table_out_of_bounds, table.tag};
            // Common in installed collections and harmless: the table is copied to an aligned place.
            if (begin & 3) ++statistics.misalignedTables;
            table.data = source.subspan(static_cast<std::size_t>(begin), static_cast<std::size_t>(length));
            ranges.push_back({begin, begin + length, owner, table.tag, shareable});
        }
        face.tables.push_back(table);
    }
    SortTables(face, statistics);
    return face;
}
} // namespace

Face ReadSfnt(Bytes source, const ReadOptions& options, const Limits& limits, Statistics& statistics) {
    if (source.size() < 4) throw Failure{Error::truncated};
    const auto magic = Be32(source, 0);
    if (magic == Tag("ttcf")) throw Failure{Error::collection_source};
    if (magic == Tag("wOFF")) throw Failure{Error::woff_source};
    if (magic == Tag("wOF2")) throw Failure{Error::woff2_source};
    if (magic == Tag("typ1")) throw Failure{Error::unsupported_flavour};
    if (!SupportedVersion(magic)) throw Failure{Error::wrong_magic};
    std::vector<Range> ranges;
    auto face = ReadDirectory(source, 0, 0, false, limits, statistics, ranges);
    CheckRanges(ranges, source, statistics);
    if (SfntSize(face) > limits.maximumModelBytes || SfntSize(face) > 0xffffffffull) throw Failure{Error::model_limit};
    VerifyChecksums(face, options, statistics);
    ValidateFace(face, options, statistics);
    return face;
}
Face ReadModelFace(const FontCollection& fonts, std::size_t index, const ReadOptions& options, const Limits& limits, Statistics& statistics) {
    auto lenient = options;
    lenient.repair = true; // the model is trusted to hold the right bytes; the container is rewritten anyway
    return ReadSfnt(fonts.faces[index].sfnt, lenient, limits, statistics);
}
} // namespace detail

using namespace detail;

namespace {
std::uint32_t FaceAdjustment(Bytes canonical, const Face& face) {
    std::uint64_t offset = 12 + 16 * std::uint64_t(face.tables.size());
    for (const auto& table : face.tables) {
        if (table.tag == Tag("head")) return Be32(canonical, static_cast<std::size_t>(offset) + 8);
        offset += Padded(table.data.size());
    }
    return 0;
}
} // namespace

DecodeResult DecodeSfnt(Bytes source, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<DecodeResult>([&](DecodeResult& result) {
        if (source.size() > limits.maximumSourceBytes) throw Failure{Error::source_limit};
        const auto face = ReadSfnt(source, options, limits, result.statistics);
        result.statistics.sourceFaces = 1;
        // A correct head.checkSumAdjustment makes the whole file sum to this constant.
        if (Checksum(source) != 0xb1b0afbau) ++result.statistics.adjustmentsCorrected;
        result.fonts.faces.push_back({BuildSfnt(face)});
    });
}

DecodeResult DecodeCollection(Bytes source, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<DecodeResult>([&](DecodeResult& result) {
        auto& statistics = result.statistics;
        if (source.size() > limits.maximumSourceBytes) throw Failure{Error::source_limit};
        if (source.size() < 4) throw Failure{Error::truncated};
        if (Be32(source, 0) != Tag("ttcf")) throw Failure{Error::wrong_magic};
        if (source.size() < 12) throw Failure{Error::truncated};
        const auto version = Be32(source, 4), count = Be32(source, 8);
        if (version != 0x00010000u && version != 0x00020000u) throw Failure{Error::unsupported_version};
        if (count == 0) throw Failure{Error::invalid_header};
        if (count > limits.maximumFaces) throw Failure{Error::face_limit};
        const std::uint64_t header = 12 + 4ull * count + (version == 0x00020000u ? 12 : 0);
        if (source.size() < header) throw Failure{Error::truncated};
        if (options.face && *options.face >= count) throw Failure{Error::invalid_face};
        statistics.sourceFaces = count;
        std::vector<Range> ranges{{0, header, 0, 0, false}};
        if (version == 0x00020000u) {
            const auto at = static_cast<std::size_t>(12 + 4ull * count);
            const std::uint64_t length = Be32(source, at + 4), offset = Be32(source, at + 8);
            if (Be32(source, at) == Tag("DSIG") && length) {
                if (offset > source.size() || length > source.size() - offset) throw Failure{Error::table_out_of_bounds, Tag("DSIG")};
                ranges.push_back({offset, offset + length, 0, 0, false});
                statistics.collectionSignatureBytes = length;
            }
        }
        std::vector<Face> faces;
        faces.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto offset = Be32(source, 12 + 4 * std::size_t(i));
            if (offset & 3) throw Failure{Error::invalid_header};
            faces.push_back(ReadDirectory(source, offset, i, true, limits, statistics, ranges));
        }
        CheckRanges(ranges, source, statistics);
        ranges = {};
        const std::uint32_t first = options.face.value_or(0), last = options.face ? first + 1 : count;
        std::uint64_t total = 0; // shared tables are copied into every face: bound the expansion first
        for (auto i = first; i < last; ++i) {
            const auto size = SfntSize(faces[i]);
            total += size;
            if (size > 0xffffffffull || total > limits.maximumModelBytes) throw Failure{Error::model_limit};
        }
        result.fonts.faces.reserve(last - first);
        for (auto i = first; i < last; ++i) {
            VerifyChecksums(faces[i], options, statistics);
            ValidateFace(faces[i], options, statistics);
            result.fonts.faces.push_back({BuildSfnt(faces[i])});
        }
    });
}

EncodeResult EncodeSfnt(const FontCollection& fonts, Flavour flavour, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<EncodeResult>([&](EncodeResult& result) {
        if (fonts.faces.empty()) throw Failure{Error::no_faces};
        if (fonts.faces.size() > 1) throw Failure{Error::multiple_faces};
        const auto face = ReadModelFace(fonts, 0, options, limits, result.statistics);
        if ((face.version == versionCff) != (flavour == Flavour::cff)) throw Failure{Error::flavour_mismatch};
        if (SfntSize(face) > limits.maximumOutputBytes) throw Failure{Error::output_limit};
        result.bytes = BuildSfnt(face);
    });
}

EncodeResult EncodeCollection(const FontCollection& fonts, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<EncodeResult>([&](EncodeResult& result) {
        if (fonts.faces.empty()) throw Failure{Error::no_faces};
        if (fonts.faces.size() > limits.maximumFaces) throw Failure{Error::face_limit};
        std::vector<Face> faces;
        std::uint64_t size = 12 + 4 * std::uint64_t(fonts.faces.size()), model = 0;
        for (std::size_t i = 0; i < fonts.faces.size(); ++i) {
            faces.push_back(ReadModelFace(fonts, i, options, limits, result.statistics));
            model += SfntSize(faces.back());
            if (model > limits.maximumModelBytes) throw Failure{Error::model_limit};
            size += 12 + 16 * std::uint64_t(faces.back().tables.size());
        }
        // head keeps the checkSumAdjustment of the standalone face, so splitting the collection
        // gives back the same files. Its patched copy lives here until the file is written.
        std::vector<std::vector<std::byte>> heads(faces.size());
        for (std::size_t i = 0; i < faces.size(); ++i)
            for (auto& table : faces[i].tables)
                if (table.tag == Tag("head")) {
                    heads[i].assign(table.data.begin(), table.data.end());
                    Set32(heads[i], 8, FaceAdjustment(BuildSfnt(faces[i]), faces[i]));
                    table.data = heads[i];
                }
        // Identical table contents are stored once, whichever faces they come from.
        // Keyed by tag as well, so two tables of one face never share bytes.
        const auto less = [](const Table& a, const Table& b) {
            if (a.tag != b.tag) return a.tag < b.tag;
            if (a.data.size() != b.data.size()) return a.data.size() < b.data.size();
            return !a.data.empty() && std::memcmp(a.data.data(), b.data.data(), a.data.size()) < 0;
        };
        std::map<Table, std::uint64_t, decltype(less)> placed(less);
        std::vector<Bytes> order;
        std::vector<std::uint32_t> offsets;
        for (const auto& face : faces)
            for (const auto& table : face.tables) {
                const auto [it, fresh] = placed.try_emplace(table, size);
                if (fresh) {
                    order.push_back(table.data);
                    size += Padded(table.data.size());
                } else ++result.statistics.sharedTables;
                if (size > limits.maximumOutputBytes || size > 0xffffffffull) throw Failure{Error::output_limit};
                offsets.push_back(static_cast<std::uint32_t>(it->second));
            }
        auto& out = result.bytes;
        out.reserve(static_cast<std::size_t>(size));
        Put32(out, Tag("ttcf"));
        Put32(out, 0x00010000u);
        Put32(out, static_cast<std::uint32_t>(faces.size()));
        std::uint64_t directory = 12 + 4 * std::uint64_t(faces.size());
        for (const auto& face : faces) {
            Put32(out, static_cast<std::uint32_t>(directory));
            directory += 12 + 16 * std::uint64_t(face.tables.size());
        }
        std::size_t next = 0;
        for (const auto& face : faces) {
            const auto count = static_cast<std::uint32_t>(face.tables.size());
            std::uint32_t selector = 0;
            while ((2u << selector) <= count) ++selector;
            Put32(out, face.version);
            Put16(out, count);
            Put16(out, 16u << selector);
            Put16(out, selector);
            Put16(out, count * 16 - (16u << selector));
            for (const auto& table : face.tables) {
                Put32(out, table.tag);
                Put32(out, table.checksum);
                Put32(out, offsets[next++]);
                Put32(out, static_cast<std::uint32_t>(table.data.size()));
            }
        }
        for (const auto& data : order) {
            out.insert(out.end(), data.begin(), data.end());
            out.resize(static_cast<std::size_t>(Padded(out.size())));
        }
    });
}
} // namespace arken::fmt::woff
