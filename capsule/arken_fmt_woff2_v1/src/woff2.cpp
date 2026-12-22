#include "sfnt.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <woff2/decode.h>
#include <woff2/encode.h>

namespace arken::fmt::woff2 {
namespace {
using sfnt::Be16;
using sfnt::Be32;
using sfnt::Bytes;
using sfnt::Face;
using sfnt::Table;

const std::uint8_t* Raw(Bytes bytes) noexcept { return reinterpret_cast<const std::uint8_t*>(bytes.data()); }
std::uint64_t ModelLimit(const Limits& limits) noexcept { return std::min(limits.maximumModelBytes, sfnt::absoluteMaximum); }

// The WOFF2 header, table directory and collection directory, read ahead of the library so
// that every size is bounded before it is used and every rejection has a name.
constexpr char knownTags[63][5] = {
    "cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "cvt ", "fpgm", "glyf", "loca", "prep", "CFF ", "VORG", "EBDT",
    "EBLC", "gasp", "hdmx", "kern", "LTSH", "PCLT", "VDMX", "vhea", "vmtx", "BASE", "GDEF", "GPOS", "GSUB", "EBSC", "JSTF", "MATH",
    "CBDT", "CBLC", "COLR", "CPAL", "SVG ", "sbix", "acnt", "avar", "bdat", "bloc", "bsln", "cvar", "fdsc", "feat", "fmtx", "fvar",
    "gvar", "hsty", "just", "lcar", "mort", "morx", "opbd", "prop", "trak", "Zapf", "Silf", "Glat", "Gloc", "Feat", "Sill"};
struct Entry {
    std::uint32_t tag = 0;
    std::uint64_t offset = 0, stored = 0, original = 0;
    bool transformed = false;
};
struct Directory {
    std::vector<Entry> entries;
    bool collection = false;
    bool glyfTransformed = false, hmtxTransformed = false;
    std::uint64_t uncompressed = 0, metadata = 0, privateData = 0;
    std::uint64_t expanded = 0; // declared bytes of all faces with shared tables counted for each face
};
class Reader {
public:
    Reader(Bytes bytes, std::size_t at) : bytes_(bytes), at_(at) {}
    [[nodiscard]] std::size_t at() const noexcept { return at_; }
    [[nodiscard]] bool u8(std::uint32_t& out) noexcept {
        if (at_ >= bytes_.size()) return false;
        out = std::to_integer<std::uint8_t>(bytes_[at_++]);
        return true;
    }
    [[nodiscard]] bool u32(std::uint32_t& out) noexcept {
        if (bytes_.size() - at_ < 4) return false;
        out = Be32(bytes_, at_);
        at_ += 4;
        return true;
    }
    [[nodiscard]] bool base128(std::uint32_t& out) noexcept {
        std::uint32_t value = 0;
        for (int i = 0; i < 5; ++i) {
            std::uint32_t code = 0;
            if (!u8(code) || (i == 0 && code == 0x80) || (value & 0xfe000000u)) return false;
            value = (value << 7) | (code & 0x7f);
            if (!(code & 0x80)) {
                out = value;
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] bool u255(std::uint32_t& out) noexcept {
        std::uint32_t code = 0, low = 0;
        if (!u8(code)) return false;
        if (code < 253) {
            out = code;
            return true;
        }
        if (!u8(low)) return false;
        if (code == 255) out = low + 253;
        else if (code == 254) out = low + 506;
        else {
            std::uint32_t next = 0;
            if (!u8(next)) return false;
            out = (low << 8) | next;
        }
        return true;
    }

private:
    Bytes bytes_;
    std::size_t at_;
};

Error ReadCollection(Reader& reader, const Limits& limits, Directory& out) {
    std::uint32_t version = 0, faces = 0;
    if (!reader.u32(version) || !reader.u255(faces)) return Error::invalid_collection;
    if ((version != 0x00010000u && version != 0x00020000u) || faces == 0) return Error::invalid_collection;
    if (faces > limits.maximumFaces) return Error::face_limit;
    for (std::uint32_t f = 0; f < faces; ++f) {
        std::uint32_t count = 0, flavor = 0;
        if (!reader.u255(count) || !reader.u32(flavor) || count == 0) return Error::invalid_collection;
        if (!sfnt::SupportedFlavor(flavor)) return Error::unsupported_flavor;
        if (count > limits.maximumTables) return Error::table_limit;
        std::set<std::uint32_t> tags;
        std::uint32_t glyf = 0xffffffffu, loca = 0xffffffffu;
        std::uint64_t size = 12 + 16 * std::uint64_t(count);
        for (std::uint32_t t = 0; t < count; ++t) {
            std::uint32_t index = 0;
            if (!reader.u255(index) || index >= out.entries.size()) return Error::invalid_collection;
            const auto& entry = out.entries[index];
            if (!tags.insert(entry.tag).second) return Error::invalid_collection;
            if (entry.tag == sfnt::glyfTag) glyf = index;
            if (entry.tag == sfnt::locaTag) loca = index;
            size += sfnt::Align4(entry.original);
        }
        // Every loca must be the one that belongs to the glyf of the same face.
        if (glyf != loca && (glyf == 0xffffffffu || loca != glyf + 1)) return Error::invalid_collection;
        out.expanded += size;
        if (out.expanded > ModelLimit(limits)) return Error::model_limit;
    }
    return Error::none;
}

Error ReadDirectory(Bytes source, const Limits& limits, Directory& out) {
    if (source.size() < 4) return Error::truncated;
    if (Be32(source, 0) != sfnt::Tag('w','O','F','2')) return Error::wrong_magic;
    if (source.size() < 48) return Error::truncated;
    const std::uint32_t flavor = Be32(source, 4), length = Be32(source, 8), count = Be16(source, 12);
    if (length > source.size()) return Error::truncated;
    if (length < source.size()) return Error::trailing_data;
    out.collection = flavor == sfnt::ttcfTag;
    if (!out.collection && !sfnt::SupportedFlavor(flavor)) return Error::unsupported_flavor;
    if (count == 0) return Error::invalid_header;
    if (count > limits.maximumTables) return Error::table_limit;
    const std::uint64_t compressed = Be32(source, 20);

    Reader reader(source, 48);
    out.entries.reserve(count);
    std::uint64_t offset = 0, declared = 12 + 16 * std::uint64_t(count);
    std::set<std::pair<std::uint32_t, std::uint64_t>> keys; // (tag, offset) for a collection, (tag, 0) for one font
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t flags = 0, stored = 0;
        Entry entry;
        if (!reader.u8(flags)) return Error::invalid_directory;
        if ((flags & 0x3f) == 0x3f) {
            if (!reader.u32(entry.tag)) return Error::invalid_directory;
        } else {
            const char* known = knownTags[flags & 0x3f];
            entry.tag = sfnt::Tag(known[0], known[1], known[2], known[3]);
        }
        if (!sfnt::PrintableTag(entry.tag)) return Error::invalid_directory;
        const std::uint32_t version = flags >> 6;
        const bool outline = entry.tag == sfnt::glyfTag || entry.tag == sfnt::locaTag;
        if (outline ? (version != 0 && version != 3) : (version > (entry.tag == sfnt::hmtxTag ? 1u : 0u))) return Error::unsupported_transform;
        entry.transformed = outline ? version == 0 : version != 0;
        std::uint32_t original = 0;
        if (!reader.base128(original)) return Error::invalid_directory;
        stored = original;
        if (entry.transformed && !reader.base128(stored)) return Error::invalid_directory;
        if (entry.transformed && entry.tag == sfnt::locaTag && stored != 0) return Error::invalid_directory;
        entry.original = original;
        entry.stored = stored;
        entry.offset = offset;
        if (entry.tag == sfnt::locaTag) {
            // loca comes after its glyf (directly after it in a collection), transformed or not like it.
            const auto glyf = std::find_if(out.entries.rbegin(), out.entries.rend(), [](const Entry& e) { return e.tag == sfnt::glyfTag; });
            if (glyf == out.entries.rend() || glyf->transformed != entry.transformed || (out.collection && glyf != out.entries.rbegin()))
                return Error::invalid_directory;
        }
        if (!keys.insert({entry.tag, out.collection ? offset : 0}).second) return Error::invalid_directory;
        offset += stored;
        declared += sfnt::Align4(original);
        if (offset > ModelLimit(limits) || declared > ModelLimit(limits)) return Error::model_limit;
        if (entry.transformed && entry.tag == sfnt::glyfTag) out.glyfTransformed = true;
        if (entry.transformed && entry.tag == sfnt::hmtxTag) out.hmtxTransformed = true;
        out.entries.push_back(entry);
    }
    if (offset == 0) return Error::invalid_directory;
    out.uncompressed = offset;
    out.expanded = declared;
    if (out.collection) {
        out.expanded = 0;
        if (const auto error = ReadCollection(reader, limits, out); error != Error::none) return error;
    }

    // Block layout: compressed tables, then optional metadata, then optional private data,
    // each 4-byte aligned, nothing between or after them.
    std::uint64_t end = sfnt::Align4(reader.at() + compressed);
    if (reader.at() + compressed > source.size()) return Error::invalid_header;
    const std::uint64_t metaOffset = Be32(source, 28), metaLength = Be32(source, 32);
    const std::uint64_t privateOffset = Be32(source, 40), privateLength = Be32(source, 44);
    if (metaOffset ? (metaOffset != end || metaLength == 0 || metaLength > source.size() || metaOffset > source.size() - metaLength)
                   : metaLength != 0) return Error::invalid_header;
    if (metaOffset) end = sfnt::Align4(metaOffset + metaLength);
    if (privateOffset ? (privateOffset != end || privateLength == 0 || privateLength > source.size() || privateOffset > source.size() - privateLength)
                      : privateLength != 0) return Error::invalid_header;
    if (privateOffset) end = sfnt::Align4(privateOffset + privateLength);
    if (end != sfnt::Align4(source.size())) return Error::invalid_header;
    out.metadata = metaLength;
    out.privateData = privateLength;
    // The library refuses ratios above 100 as implausible; say so before any work is done.
    if (out.uncompressed > 100 * std::uint64_t(source.size())) return Error::implausible_compression;
    return Error::none;
}

// Bounded growing sink for the library: refuses the write that would pass the limit.
class Sink final : public ::woff2::WOFF2Out {
public:
    Sink(std::uint64_t limit, std::uint64_t expected) : limit_(limit) { bytes_.reserve(static_cast<std::size_t>(std::min(limit, expected))); }
    bool Write(const void* data, std::size_t size) override { return Write(data, bytes_.size(), size); }
    bool Write(const void* data, std::size_t offset, std::size_t size) override {
        if (offset > limit_ || size > limit_ - offset) {
            exceeded_ = true;
            return false;
        }
        if (size == 0) return true;
        if (offset + size > bytes_.size()) bytes_.resize(offset + size);
        std::memcpy(bytes_.data() + offset, data, size);
        return true;
    }
    std::size_t Size() override { return bytes_.size(); }
    [[nodiscard]] bool exceeded() const noexcept { return exceeded_; }
    [[nodiscard]] std::vector<std::byte>& bytes() noexcept { return bytes_; }

private:
    std::uint64_t limit_;
    std::vector<std::byte> bytes_;
    bool exceeded_ = false;
};

DecodeResult DecodeFail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}

DecodeResult DecodeChecked(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return DecodeFail(Error::source_limit);
    Directory directory;
    if (const auto error = ReadDirectory(source, limits, directory); error != Error::none) return DecodeFail(error);
    const auto limit = ModelLimit(limits);
    // totalSfntSize is only a hint in the format, but a declaration above the budget is refused.
    if (::woff2::ComputeWOFF2FinalSize(Raw(source), source.size()) > limit) return DecodeFail(Error::model_limit);
    // Reserve what the directory accounts for; a transformed glyf may need more and grows the sink.
    Sink sink(limit, std::min<std::uint64_t>(directory.expanded, directory.uncompressed * 2 + 4096));
    if (!::woff2::ConvertWOFF2ToTTF(Raw(source), source.size(), &sink))
        return DecodeFail(sink.exceeded() ? Error::model_limit : Error::corrupt_data);

    DecodeResult result;
    result.collection = directory.collection;
    result.tables = static_cast<std::uint32_t>(directory.entries.size());
    result.glyfTransformed = directory.glyfTransformed;
    result.hmtxTransformed = directory.hmtxTransformed;
    result.metadataBytes = directory.metadata;
    result.privateBytes = directory.privateData;
    const Bytes rebuilt(sink.bytes());
    if (!directory.collection) {
        Face face;
        if (const auto error = sfnt::Parse(rebuilt, 0, limits, face); error != Error::none) return DecodeFail(error);
        if (const auto error = sfnt::Check(face); error != Error::none) return DecodeFail(error);
        result.font.faces.push_back({std::move(sink.bytes())});
        return result;
    }
    if (rebuilt.size() < 12 || Be32(rebuilt, 0) != sfnt::ttcfTag) return DecodeFail(Error::corrupt_data);
    const std::size_t count = Be32(rebuilt, 8);
    if (count == 0 || count > limits.maximumFaces || (rebuilt.size() - 12) / 4 < count) return DecodeFail(Error::corrupt_data);
    std::vector<Face> faces(count);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (const auto error = sfnt::Parse(rebuilt, Be32(rebuilt, 12 + 4 * i), limits, faces[i]); error != Error::none) return DecodeFail(error);
        if (const auto error = sfnt::Check(faces[i]); error != Error::none) return DecodeFail(error);
        total += sfnt::SizeOf(faces[i]);
        if (total > limit) return DecodeFail(Error::model_limit);
    }
    result.font.faces.reserve(count);
    for (const auto& face : faces) result.font.faces.push_back({sfnt::Write(face)});
    return result;
}

std::string_view View(Bytes bytes) noexcept { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

// Simple-glyph points of a face, from the last end point of every glyph: a few source bytes can
// declare 65,536 points, and the transform writes at least two bytes for each of them.
bool PointsWithin(const Face& face, std::uint64_t maximum) noexcept {
    const auto* glyf = face.find(sfnt::glyfTag);
    if (!glyf) return true;
    const auto& loca = face.find(sfnt::locaTag)->data;
    const bool wide = Be16(face.find(sfnt::headTag)->data, 50) != 0;
    const std::size_t glyphs = Be16(face.find(sfnt::maxpTag)->data, 4);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < glyphs; ++i) {
        const std::size_t begin = wide ? Be32(loca, 4 * i) : 2 * std::size_t(Be16(loca, 2 * i));
        const std::size_t end = wide ? Be32(loca, 4 * i + 4) : 2 * std::size_t(Be16(loca, 2 * i + 2));
        if (end - begin < 12) continue;
        const std::size_t contours = Be16(glyf->data, begin);
        if (contours == 0 || contours > 0x7fff || end - begin < 10 + 2 * contours) continue;
        total += Be16(glyf->data, begin + 10 + 2 * (contours - 1)) + 1;
        if (total > maximum) return false;
    }
    return true;
}

EncodeResult EncodeFail(Error error) {
    EncodeResult result;
    result.error = error;
    return result;
}

// A TTC image with identical tables stored once. head is never shared (the library edits it),
// and glyf/loca are shared only as a pair read with the same loca format.
std::vector<std::byte> WriteCollection(const std::vector<Face>& faces, std::uint32_t& shared) {
    std::uint64_t size = 12 + 4 * std::uint64_t(faces.size());
    for (const auto& face : faces) size += 12 + 16 * std::uint64_t(face.tables.size());
    std::uint64_t at = size;
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::string_view, std::string_view>, std::uint64_t> seen;
    std::vector<std::vector<std::uint64_t>> offsets(faces.size());
    std::vector<std::pair<std::uint64_t, Bytes>> stored;
    for (std::size_t f = 0; f < faces.size(); ++f) {
        const auto& face = faces[f];
        const auto* glyf = face.find(sfnt::glyfTag);
        const auto* loca = face.find(sfnt::locaTag);
        for (const auto& table : face.tables) {
            const bool outline = glyf && (table.tag == sfnt::glyfTag || table.tag == sfnt::locaTag);
            const auto key = outline
                ? std::make_tuple(table.tag, Be16(face.find(sfnt::headTag)->data, 50), View(glyf->data), View(loca->data))
                : std::make_tuple(table.tag, table.tag == sfnt::headTag ? static_cast<std::uint32_t>(f) : 0u, View(table.data), std::string_view{});
            const auto [it, inserted] = seen.try_emplace(key, at);
            if (inserted) {
                stored.emplace_back(at, table.data);
                at += std::max<std::uint64_t>(sfnt::Align4(table.data.size()), 4); // empty tables keep distinct offsets
            } else ++shared;
            offsets[f].push_back(it->second);
        }
    }
    std::vector<std::byte> out(static_cast<std::size_t>(at));
    sfnt::Put32(out, 0, sfnt::ttcfTag);
    sfnt::Put32(out, 4, 0x00010000u);
    sfnt::Put32(out, 8, static_cast<std::uint32_t>(faces.size()));
    std::size_t header = 12 + 4 * faces.size();
    for (std::size_t f = 0; f < faces.size(); ++f) {
        sfnt::Put32(out, 12 + 4 * f, static_cast<std::uint32_t>(header));
        sfnt::PutHeader(out, header, faces[f].flavor, faces[f].tables.size());
        header += 12;
        for (std::size_t t = 0; t < faces[f].tables.size(); ++t, header += 16) {
            sfnt::Put32(out, header, faces[f].tables[t].tag);
            sfnt::Put32(out, header + 8, static_cast<std::uint32_t>(offsets[f][t]));
            sfnt::Put32(out, header + 12, static_cast<std::uint32_t>(faces[f].tables[t].data.size()));
        }
    }
    for (const auto& [offset, data] : stored)
        if (!data.empty()) std::memcpy(out.data() + offset, data.data(), data.size());
    return out;
}

// Decoded faces must carry the source tables: byte for byte, except glyf/loca (re-encoded
// losslessly) and the three head fields the conversion owns.
bool SameTables(const Face& before, Bytes after, const Limits& limits) {
    Face face;
    if (sfnt::Parse(after, 0, limits, face) != Error::none || face.flavor != before.flavor || face.tables.size() != before.tables.size()) return false;
    for (std::size_t i = 0; i < face.tables.size(); ++i) {
        const auto& a = before.tables[i];
        const auto& b = face.tables[i];
        if (a.tag != b.tag) return false;
        if (a.tag == sfnt::glyfTag || a.tag == sfnt::locaTag) continue;
        if (a.data.size() != b.data.size()) return false;
        if (a.tag != sfnt::headTag) {
            if (View(a.data) != View(b.data)) return false;
            continue;
        }
        for (std::size_t p = 0; p < a.data.size(); ++p) {
            if ((p >= 8 && p < 12) || p == 50 || p == 51) continue;             // checkSumAdjustment, indexToLocFormat
            const auto x = p == 16 ? a.data[p] | std::byte{8} : a.data[p];     // flags bit 11: lossless transform
            if (x != b.data[p]) return false;
        }
    }
    return true;
}

EncodeResult EncodeChecked(const Font& font, const EncodeOptions& options, const Limits& limits) {
    if (options.quality > 11) return EncodeFail(Error::invalid_quality);
    if (font.faces.empty()) return EncodeFail(Error::no_faces);
    if (font.faces.size() > limits.maximumFaces) return EncodeFail(Error::face_limit);
    const auto limit = ModelLimit(limits);
    EncodeResult result;
    std::vector<Face> faces(font.faces.size());
    std::vector<std::vector<std::byte>> rewritten; // widened loca and matching head tables
    std::uint64_t total = 0, entries = 0;
    for (std::size_t f = 0; f < faces.size(); ++f) {
        auto& face = faces[f];
        const Bytes bytes(font.faces[f].sfnt);
        if (bytes.size() > limit) return EncodeFail(Error::model_limit);
        if (const auto error = sfnt::Parse(bytes, 0, limits, face); error != Error::none) return EncodeFail(error);
        if (const auto error = sfnt::Check(face); error != Error::none) return EncodeFail(error);
        if (!PointsWithin(face, limits.maximumGlyphPoints)) return EncodeFail(Error::glyph_point_limit);
        // The specification requires DSIG to go: the signature cannot survive the transform.
        result.signaturesDropped += static_cast<std::uint32_t>(std::erase_if(face.tables, [](const Table& t) { return t.tag == sfnt::dsigTag; }));
        if (auto* loca = face.find(sfnt::locaTag)) {
            auto* head = face.find(sfnt::headTag);
            const bool wide = Be16(head->data, 50) != 0;
            const std::size_t glyphs = Be16(face.find(sfnt::maxpTag)->data, 4), width = wide ? 4 : 2;
            result.locaEntriesTrimmed += loca->data.size() / width - (glyphs + 1);
            loca->data = loca->data.first((glyphs + 1) * width);
            // Canonical flags and four-byte glyph alignment can push a short loca past its reach. The library then
            // widens it, but only for the first of several faces sharing it: widen it here.
            const std::uint64_t glyf = face.find(sfnt::glyfTag)->data.size();
            if (!wide && faces.size() > 1 && 2 * glyf + 4 * std::uint64_t(glyphs) >= 0x20000) {
                std::vector<std::byte> longer((glyphs + 1) * 4);
                for (std::size_t i = 0; i <= glyphs; ++i) sfnt::Put32(longer, 4 * i, Be16(loca->data, 2 * i) * 2);
                std::vector<std::byte> format(head->data.begin(), head->data.end());
                sfnt::Put16(format, 50, 1);
                rewritten.push_back(std::move(longer));
                loca->data = rewritten.back();
                rewritten.push_back(std::move(format));
                head->data = rewritten.back();
            }
        }
        total += sfnt::SizeOf(face) + 4;
        entries += face.tables.size();
        if (total > limit) return EncodeFail(Error::model_limit);
        if (entries > 0xffff) return EncodeFail(Error::table_limit);
    }

    const bool collection = faces.size() > 1;
    const auto image = collection ? WriteCollection(faces, result.sharedTables) : sfnt::Write(faces.front());
    // A file has one directory entry per stored table; readers here refuse more than the limit.
    if (entries - result.sharedTables > limits.maximumTables) return EncodeFail(Error::table_limit);
    ::woff2::WOFF2Params params;
    params.brotli_quality = static_cast<int>(options.quality);
    params.allow_transforms = true;
    // Room for the worst case (incompressible tables), so that running out means a real failure.
    std::vector<std::byte> out(::woff2::MaxWOFF2CompressedSize(Raw(image), image.size()) + image.size() / 2 + 16384);
    std::size_t size = out.size();
    if (!::woff2::ConvertTTFToWOFF2(Raw(image), image.size(), reinterpret_cast<std::uint8_t*>(out.data()), &size, params) || size > out.size())
        return EncodeFail(Error::encode_failed);
    if (size > limits.maximumOutputBytes) return EncodeFail(Error::output_limit);
    out.resize(size);
    out.shrink_to_fit();

    // Prove the result before returning it.
    Limits check = limits;
    check.maximumSourceBytes = size;
    check.maximumModelBytes = std::max<std::uint64_t>(limit, 2 * total + 65536);
    const auto decoded = DecodeChecked(out, check);
    if (decoded.error == Error::implausible_compression) return EncodeFail(Error::implausible_compression);
    if (!decoded || decoded.font.faces.size() != faces.size()) return EncodeFail(Error::encode_failed);
    for (std::size_t f = 0; f < faces.size(); ++f)
        if (!SameTables(faces[f], decoded.font.faces[f].sfnt, check)) return EncodeFail(Error::encode_failed);
    result.bytes = std::move(out);
    return result;
}
} // namespace

DecodeResult Decode(Bytes source, const Limits& limits) noexcept {
    try {
        return DecodeChecked(source, limits);
    } catch (...) { return DecodeFail(Error::allocation_failed); }
}
EncodeResult Encode(const Font& font, const EncodeOptions& options, const Limits& limits) noexcept {
    try {
        return EncodeChecked(font, options, limits);
    } catch (...) { return EncodeFail(Error::allocation_failed); }
}
Error ValidateFace(Bytes bytes, const Limits& limits) noexcept {
    try {
        Face face;
        if (const auto error = sfnt::Parse(bytes, 0, limits, face); error != Error::none) return error;
        return sfnt::Check(face);
    } catch (...) { return Error::allocation_failed; }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_header: return "invalid_header";
        case Error::trailing_data: return "trailing_data";
        case Error::unsupported_flavor: return "unsupported_flavor";
        case Error::unsupported_transform: return "unsupported_transform";
        case Error::invalid_directory: return "invalid_directory";
        case Error::invalid_collection: return "invalid_collection";
        case Error::implausible_compression: return "implausible_compression";
        case Error::corrupt_data: return "corrupt_data";
        case Error::face_limit: return "face_limit";
        case Error::table_limit: return "table_limit";
        case Error::glyph_point_limit: return "glyph_point_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::no_faces: return "no_faces";
        case Error::invalid_sfnt: return "invalid_sfnt";
        case Error::missing_table: return "missing_table";
        case Error::invalid_head: return "invalid_head";
        case Error::invalid_maxp: return "invalid_maxp";
        case Error::invalid_loca: return "invalid_loca";
        case Error::invalid_hmtx: return "invalid_hmtx";
        case Error::invalid_quality: return "invalid_options";
        case Error::encode_failed: return "encode_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "WOFF2 font converted.";
        case Error::source_limit: return "The WOFF2 file is larger than this conversion admits.";
        case Error::truncated: return "The WOFF2 file is truncated.";
        case Error::wrong_magic: return "The file is not a WOFF2 font.";
        case Error::invalid_header: return "The WOFF2 header or its block layout is inconsistent.";
        case Error::trailing_data: return "The WOFF2 file has data after its declared end.";
        case Error::unsupported_flavor: return "Only TrueType and OpenType/CFF fonts and collections of them are supported.";
        case Error::unsupported_transform: return "The WOFF2 file uses a table transform that the specification does not define.";
        case Error::invalid_directory: return "The WOFF2 table directory is invalid.";
        case Error::invalid_collection: return "The WOFF2 collection directory is invalid.";
        case Error::implausible_compression: return "The font expands more than 100 times, which WOFF2 readers refuse as implausible.";
        case Error::corrupt_data: return "The WOFF2 font data is corrupt or breaks the rules of its table transforms.";
        case Error::face_limit: return "The font collection has more faces than this conversion admits.";
        case Error::table_limit: return "The font has more tables than this conversion admits.";
        case Error::glyph_point_limit: return "The font outlines have more points than this conversion admits.";
        case Error::model_limit: return "The uncompressed font is larger than this conversion admits.";
        case Error::output_limit: return "The WOFF2 output is larger than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::no_faces: return "There is no font face to write.";
        case Error::invalid_sfnt: return "The font's table directory is invalid.";
        case Error::missing_table: return "The font lacks a required table (head, maxp, hhea, hmtx, cmap, and outlines or bitmaps).";
        case Error::invalid_head: return "The font's head table is invalid.";
        case Error::invalid_maxp: return "The font's maxp table is invalid or declares no glyphs.";
        case Error::invalid_loca: return "The font's glyph locations are inconsistent with its glyph data.";
        case Error::invalid_hmtx: return "The font's horizontal metrics are inconsistent.";
        case Error::invalid_quality: return "The quality must be a whole number from 0 to 11.";
        case Error::encode_failed: return "The font's glyph data cannot be represented in WOFF2.";
    }
    return "WOFF2 conversion failed.";
}
} // namespace arken::fmt::woff2
