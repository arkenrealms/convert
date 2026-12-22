#include "../src/samples.hpp"
#include "arken_fmt_woff_v1/woff.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>

namespace {
namespace woff = arken::fmt::woff;
namespace registry = arken::file_conversion::v1::registry;
using woff::Error;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Expect(Error actual, Error wanted, const std::string& what) {
    Check(actual == wanted, what + ": got " + std::string(woff::ErrorCode(actual)) + ", wanted " + std::string(woff::ErrorCode(wanted)));
}
template <std::size_t N> Buffer Load(const unsigned char (&bytes)[N]) {
    Buffer out;
    for (const auto b : bytes) out.push_back(std::byte{b});
    return out;
}
std::uint32_t Get(const Buffer& b, std::size_t at, int width = 4) {
    std::uint32_t v = 0;
    for (int i = 0; i < width; ++i) v = (v << 8) | std::to_integer<std::uint32_t>(b.at(at + static_cast<std::size_t>(i)));
    return v;
}
void Set(Buffer& b, std::size_t at, std::uint32_t v, int width = 4) {
    for (int i = 0; i < width; ++i) b.at(at + static_cast<std::size_t>(i)) = std::byte((v >> (8 * (width - 1 - i))) & 0xff);
}
void Add(Buffer& b, std::uint32_t v, int width = 4) {
    b.resize(b.size() + static_cast<std::size_t>(width));
    Set(b, b.size() - static_cast<std::size_t>(width), v, width);
}
struct Table {
    std::string tag;
    Buffer data;
};
using Tables = std::vector<Table>;
// Independent little reader and writer: the tests never use the capsule to build their sources.
Tables Split(const Buffer& sfnt, std::size_t at = 0) {
    Tables tables;
    for (std::size_t i = 0; i < Get(sfnt, at + 4, 2); ++i) {
        const auto r = at + 12 + 16 * i;
        std::string tag;
        for (std::size_t c = 0; c < 4; ++c) tag += static_cast<char>(sfnt[r + c]);
        const auto offset = static_cast<std::ptrdiff_t>(Get(sfnt, r + 8)), length = static_cast<std::ptrdiff_t>(Get(sfnt, r + 12));
        tables.push_back({tag, Buffer(sfnt.begin() + offset, sfnt.begin() + offset + length)});
    }
    return tables;
}
std::uint32_t Sum(Buffer data, bool head = false) {
    if (head && data.size() >= 12) Set(data, 8, 0);
    data.resize((data.size() + 3) / 4 * 4);
    std::uint32_t sum = 0;
    for (std::size_t at = 0; at < data.size(); at += 4) sum += Get(data, at);
    return sum;
}
Buffer Join(const Tables& tables, std::uint32_t version = 0x00010000) {
    Buffer out;
    Add(out, version);
    Add(out, static_cast<std::uint32_t>(tables.size()), 2);
    std::uint32_t range = 1, selector = 0;
    while (range * 2 <= tables.size()) {
        range *= 2;
        ++selector;
    }
    Add(out, range * 16, 2);
    Add(out, selector, 2);
    Add(out, static_cast<std::uint32_t>(tables.size()) * 16 - range * 16, 2);
    std::size_t offset = 12 + 16 * tables.size();
    for (const auto& t : tables) {
        for (const auto c : t.tag) out.push_back(std::byte(c));
        Add(out, Sum(t.data, t.tag == "head"));
        Add(out, static_cast<std::uint32_t>(offset));
        Add(out, static_cast<std::uint32_t>(t.data.size()));
        offset += (t.data.size() + 3) / 4 * 4;
    }
    for (const auto& t : tables) {
        out.insert(out.end(), t.data.begin(), t.data.end());
        out.resize((out.size() + 3) / 4 * 4);
    }
    return out;
}
Table& Find(Tables& tables, const std::string& tag) {
    for (auto& t : tables)
        if (t.tag == tag) return t;
    throw std::runtime_error("fixture table missing: " + tag);
}
Tables Without(Tables tables, const std::string& tag) {
    std::erase_if(tables, [&](const Table& t) { return t.tag == tag; });
    return tables;
}
// Same tables and contents, ignoring order and head.checkSumAdjustment.
bool SameTables(Tables a, Tables b) {
    const auto order = [](const Table& x, const Table& y) { return x.tag < y.tag; };
    std::sort(a.begin(), a.end(), order);
    std::sort(b.begin(), b.end(), order);
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].tag == "head") {
            Set(a[i].data, 8, 0);
            if (b[i].data.size() >= 12) Set(b[i].data, 8, 0);
        }
        if (a[i].tag != b[i].tag || a[i].data != b[i].data) return false;
    }
    return true;
}
woff::FontCollection One(const Buffer& sfnt) {
    woff::FontCollection fonts;
    fonts.faces.push_back({sfnt});
    return fonts;
}
std::size_t Record(const Buffer& sfnt, const std::string& tag, std::size_t start = 12, std::size_t stride = 16) {
    for (std::size_t at = start; at + stride <= sfnt.size(); at += stride)
        if (std::memcmp(sfnt.data() + at, tag.data(), 4) == 0) return at;
    throw std::runtime_error("record missing: " + tag);
}
const Buffer ttf = Load(woff::samples::ttf), otf = Load(woff::samples::otf), ttc = Load(woff::samples::ttc),
             woffTtf = Load(woff::samples::woff), woffOtf = Load(woff::samples::woffCff);

void Canonical(const Buffer& sfnt) {
    Check(Sum(sfnt) == 0xb1b0afba, "whole-file checksum is wrong");
    const auto count = Get(sfnt, 4, 2);
    std::uint32_t range = 1, selector = 0;
    while (range * 2 <= count) {
        range *= 2;
        ++selector;
    }
    Check(Get(sfnt, 6, 2) == range * 16 && Get(sfnt, 8, 2) == selector && Get(sfnt, 10, 2) == (count - range) * 16, "search fields are wrong");
    std::size_t expected = 12 + 16 * count;
    std::string previous;
    for (const auto& t : Split(sfnt)) {
        const auto record = Record(sfnt, t.tag);
        Check(previous < t.tag, "directory is not sorted");
        previous = t.tag;
        Check(Get(sfnt, record + 8) == expected && Get(sfnt, record + 4) == Sum(t.data, t.tag == "head"), "directory entry is wrong");
        expected += (t.data.size() + 3) / 4 * 4;
    }
    Check(expected == sfnt.size(), "size is not canonical");
}
void Sfnt() {
    for (const auto* source : {&ttf, &otf}) {
        const bool cff = source == &otf;
        const auto decoded = woff::DecodeSfnt(*source);
        Expect(decoded.error, Error::none, "sample sfnt");
        Check(decoded.fonts.faces.size() == 1 && decoded.statistics.glyphs == 2 && decoded.statistics.adjustmentsCorrected == 0
            && decoded.statistics.unreferencedBytes == 0 && decoded.statistics.checksumsCorrected == 0, "sample statistics");
        const auto& face = decoded.fonts.faces[0].sfnt;
        Canonical(face);
        Check(SameTables(Split(*source), Split(face)), "tables changed");
        const auto encoded = woff::EncodeSfnt(decoded.fonts, cff ? woff::Flavour::cff : woff::Flavour::truetype);
        Check(bool(encoded) && encoded.bytes == face, "encoding a canonical face changed it");
        Expect(woff::EncodeSfnt(decoded.fonts, cff ? woff::Flavour::truetype : woff::Flavour::cff).error, Error::flavour_mismatch, "flavour");
        const auto again = woff::DecodeSfnt(face);
        Check(bool(again) && again.fonts.faces[0].sfnt == face, "canonical form is not stable");
    }
    // 'true' (Apple) is TrueType and is preserved.
    auto apple = woff::DecodeSfnt(Join(Split(ttf), 0x74727565));
    Expect(apple.error, Error::none, "Apple version");
    Check(Get(apple.fonts.faces[0].sfnt, 0) == 0x74727565, "Apple version changed");
    Check(bool(woff::EncodeSfnt(apple.fonts, woff::Flavour::truetype)), "Apple version refused by ttf");
    // Unsorted directories are sorted and counted; the last table may lack its padding.
    auto tables = Split(ttf);
    std::reverse(tables.begin(), tables.end());
    auto reversed = woff::DecodeSfnt(Join(tables));
    Check(bool(reversed) && reversed.statistics.unsortedDirectories == 1 && reversed.fonts.faces[0].sfnt == woff::DecodeSfnt(ttf).fonts.faces[0].sfnt, "unsorted directory");
    tables = Split(ttf);
    tables.push_back({"zzzz", Buffer(5, std::byte{7})});
    auto unpadded = Join(tables);
    unpadded.resize(unpadded.size() - 3);
    Expect(woff::DecodeSfnt(unpadded).error, Error::none, "unpadded last table");
    // Bytes nobody owns are counted: nonzero padding and trailing data.
    auto padded = Join(tables);
    padded.back() = std::byte{1};
    padded.insert(padded.end(), 10, std::byte{0});
    const auto dropped = woff::DecodeSfnt(padded);
    Check(bool(dropped) && dropped.statistics.unreferencedBytes == 11 && dropped.statistics.adjustmentsCorrected == 1, "unreferenced bytes");
    // Empty tables survive wherever their offset points.
    tables = Split(ttf);
    tables.push_back({"zero", {}});
    auto empty = Join(tables);
    Set(empty, Record(empty, "zero") + 8, 0xffffffff);
    const auto zero = woff::DecodeSfnt(empty);
    Check(bool(zero) && SameTables(Split(zero.fonts.faces[0].sfnt), tables), "empty table");
}
void Collections() {
    const auto all = woff::DecodeCollection(ttc);
    Expect(all.error, Error::none, "sample collection");
    Check(all.fonts.faces.size() == 2 && all.statistics.sharedTables > 0 && all.statistics.sourceFaces == 2, "collection statistics");
    for (std::uint32_t i = 0; i < 2; ++i) {
        Canonical(all.fonts.faces[i].sfnt);
        Check(SameTables(Split(ttc, Get(ttc, 12 + 4 * i)), Split(all.fonts.faces[i].sfnt)), "collection tables changed");
        woff::ReadOptions read;
        read.face = i;
        const auto one = woff::DecodeCollection(ttc, read);
        Check(bool(one) && one.fonts.faces.size() == 1 && one.fonts.faces[0].sfnt == all.fonts.faces[i].sfnt, "face selection");
    }
    woff::ReadOptions read;
    read.face = 2;
    Expect(woff::DecodeCollection(ttc, read).error, Error::invalid_face, "face out of range");
    Expect(woff::EncodeSfnt(all.fonts, woff::Flavour::truetype).error, Error::multiple_faces, "two faces to ttf");
    Expect(woff::EncodeWoff(all.fonts).error, Error::multiple_faces, "two faces to woff");
    Expect(woff::EncodeCollection({}).error, Error::no_faces, "no faces to ttc");
    Expect(woff::EncodeSfnt({}, woff::Flavour::truetype).error, Error::no_faces, "no faces to ttf");
    Expect(woff::EncodeWoff({}).error, Error::no_faces, "no faces to woff");

    // Mixed flavours, the same face twice, and splitting back to the same files.
    auto fonts = all.fonts;
    fonts.faces.push_back(woff::DecodeSfnt(otf).fonts.faces[0]);
    fonts.faces.push_back(fonts.faces[0]);
    const auto encoded = woff::EncodeCollection(fonts);
    Expect(encoded.error, Error::none, "collection output");
    Check(encoded.statistics.sharedTables >= Split(ttf).size(), "nothing shared");
    Check(woff::EncodeCollection(fonts).bytes == encoded.bytes, "collection output is not deterministic");
    const auto back = woff::DecodeCollection(encoded.bytes);
    Expect(back.error, Error::none, "own collection");
    Check(back.fonts.faces.size() == 4 && back.statistics.unreferencedBytes == 0, "own collection faces");
    for (std::size_t i = 0; i < 4; ++i) Check(back.fonts.faces[i].sfnt == fonts.faces[i].sfnt, "face changed in a collection");
    // Two equal tables inside one face keep separate bytes.
    auto twins = Split(ttf);
    twins.push_back({"zza ", Buffer(8, std::byte{3})});
    twins.push_back({"zzb ", Buffer(8, std::byte{3})});
    const auto twin = woff::EncodeCollection(woff::DecodeSfnt(Join(twins)).fonts);
    Expect(woff::DecodeCollection(twin.bytes).error, Error::none, "equal tables in one face");

    // Version 2 with a collection signature.
    Buffer signedTtc;
    Add(signedTtc, 0x74746366);
    Add(signedTtc, 0x00020000);
    Add(signedTtc, 1);
    Add(signedTtc, 28);
    Add(signedTtc, 0x44534947);
    Add(signedTtc, 8);
    const auto body = Join(Split(ttf));
    Add(signedTtc, static_cast<std::uint32_t>(28 + body.size()));
    Check(signedTtc.size() == 28, "fixture header");
    signedTtc.insert(signedTtc.end(), body.begin(), body.end());
    for (std::size_t i = 0; i < Split(ttf).size(); ++i) Set(signedTtc, 28 + 12 + 16 * i + 8, Get(signedTtc, 28 + 12 + 16 * i + 8) + 28);
    signedTtc.insert(signedTtc.end(), 8, std::byte{9});
    const auto version2 = woff::DecodeCollection(signedTtc);
    Check(bool(version2) && version2.statistics.collectionSignatureBytes == 8 && version2.statistics.unreferencedBytes == 0, "version 2 collection");
    auto bad = signedTtc;
    Set(bad, 24, static_cast<std::uint32_t>(signedTtc.size() - 7));
    Expect(woff::DecodeCollection(bad).error, Error::table_out_of_bounds, "signature bounds");

    bad = ttc;
    Set(bad, 4, 0x00030000);
    Expect(woff::DecodeCollection(bad).error, Error::unsupported_version, "collection version");
    bad = ttc;
    Set(bad, 8, 0);
    Expect(woff::DecodeCollection(bad).error, Error::invalid_header, "empty collection");
    Set(bad, 8, 257);
    Expect(woff::DecodeCollection(bad).error, Error::face_limit, "face limit");
    bad = ttc;
    Set(bad, 12, Get(ttc, 12) + 2);
    Expect(woff::DecodeCollection(bad).error, Error::invalid_header, "unaligned directory");
    Set(bad, 12, 0xfffffff0);
    Expect(woff::DecodeCollection(bad).error, Error::truncated, "directory bounds");
    Expect(woff::DecodeCollection(ttf).error, Error::wrong_magic, "sfnt as collection");
    // Partial overlap between faces is an error although identical ranges are sharing.
    bad = ttc;
    const auto name = Record(bad, "name", Get(ttc, 16) + 12);
    Set(bad, name + 12, Get(bad, name + 12) - 4);
    Expect(woff::DecodeCollection(bad).error, Error::overlapping_tables, "partial sharing");
    // 256 faces of one directory: the expansion is bounded before any copy.
    Buffer many;
    Add(many, 0x74746366);
    Add(many, 0x00010000);
    Add(many, 256);
    const std::uint32_t start = 12 + 256 * 4;
    for (int i = 0; i < 256; ++i) Add(many, start);
    many.insert(many.end(), body.begin(), body.end());
    for (std::size_t i = 0; i < Split(ttf).size(); ++i) Set(many, start + 12 + 16 * i + 8, Get(many, start + 12 + 16 * i + 8) + start);
    woff::Limits limits;
    limits.maximumModelBytes = 256 * body.size();
    Expect(woff::DecodeCollection(many, {}, limits).error, Error::none, "shared directory");
    --limits.maximumModelBytes;
    Expect(woff::DecodeCollection(many, {}, limits).error, Error::model_limit, "collection expansion");
    limits = {};
    limits.maximumFaces = 255;
    Expect(woff::DecodeCollection(many, {}, limits).error, Error::face_limit, "face limit boundary");
}
void Woff() {
    for (const auto* pair : {&ttf, &otf}) {
        const auto& packed = pair == &ttf ? woffTtf : woffOtf;
        const auto plain = woff::DecodeSfnt(*pair), decoded = woff::DecodeWoff(packed);
        Expect(decoded.error, Error::none, "sample woff");
        Check(decoded.fonts.faces[0].sfnt == plain.fonts.faces[0].sfnt && decoded.statistics.compressedTables > 0, "woff differs from its sfnt");
        const auto encoded = woff::EncodeWoff(plain.fonts);
        Expect(encoded.error, Error::none, "woff output");
        Check(encoded.bytes == woff::EncodeWoff(plain.fonts).bytes && Get(encoded.bytes, 8) == encoded.bytes.size()
            && Get(encoded.bytes, 16) == plain.fonts.faces[0].sfnt.size(), "woff header");
        for (std::size_t i = 0; i < Get(encoded.bytes, 12, 2); ++i)
            Check(Get(encoded.bytes, 44 + 20 * i + 8) <= Get(encoded.bytes, 44 + 20 * i + 12), "table grew");
        const auto back = woff::DecodeWoff(encoded.bytes);
        Check(bool(back) && back.fonts.faces[0].sfnt == plain.fonts.faces[0].sfnt && back.statistics.unreferencedBytes == 0
            && back.statistics.adjustmentsCorrected == 0, "woff round trip");
    }
    // Every deflate shape: runs, noise, long matches, over the 32 KiB window and the 5552-byte Adler block.
    std::uint32_t seed = 7;
    for (const std::size_t size : {1u, 2u, 3u, 4u, 5u, 257u, 258u, 259u, 5551u, 5552u, 5553u, 32767u, 32768u, 65536u, 200001u})
        for (int shape = 0; shape < 3; ++shape) {
            auto tables = Split(ttf);
            Buffer data(size);
            for (std::size_t i = 0; i < size; ++i) {
                seed = seed * 1664525u + 1013904223u;
                data[i] = std::byte(shape == 0 ? 0 : shape == 1 ? (seed >> 24) : ((i / 7) * (i % 5) + (seed >> 30)) & 0xff);
            }
            tables.push_back({"zzzz", data});
            const auto plain = woff::DecodeSfnt(Join(tables));
            const auto encoded = woff::EncodeWoff(plain.fonts);
            const auto back = woff::DecodeWoff(encoded.bytes);
            Check(bool(plain) && bool(encoded) && bool(back) && back.fonts.faces[0].sfnt == plain.fonts.faces[0].sfnt, "deflate shape");
        }
    // Past 64 MiB (an expanded WOFF bomb) the match search is short, whatever the table: time stays bounded.
    {
        auto tables = Split(ttf);
        Buffer data(100000);
        for (auto& b : data) {
            seed = seed * 1664525u + 1013904223u;
            b = std::byte('a' + (seed >> 30));
        }
        tables.push_back({"yyyy", data});
        const auto packed = [&](const Tables& source) {
            const auto plain = woff::DecodeSfnt(Join(source));
            const auto encoded = woff::EncodeWoff(plain.fonts);
            const auto back = woff::DecodeWoff(encoded.bytes);
            Check(bool(encoded) && bool(back) && back.fonts.faces[0].sfnt == plain.fonts.faces[0].sfnt, "large woff round trip");
            return Get(encoded.bytes, Record(encoded.bytes, "yyyy", 44, 20) + 8);
        };
        const auto thorough = packed(tables);
        tables.push_back({"zzzz", Buffer(64u * 1024 * 1024)});
        Check(packed(tables) > thorough, "the compression effort is not bounded");
    }
    const auto expect = [](std::size_t at, std::uint32_t value, int width, Error wanted, const char* what) {
        auto bad = woffTtf;
        Set(bad, at, value, width);
        Expect(woff::DecodeWoff(bad).error, wanted, what);
    };
    const auto size = static_cast<std::uint32_t>(woffTtf.size());
    expect(0, 0x774f4632, 4, Error::woff2_source, "woff2");
    expect(0, 0x774f4647, 4, Error::wrong_magic, "woff magic");
    expect(4, 0x74746366, 4, Error::unsupported_flavour, "collection flavour");
    expect(4, 0x4f54544f, 4, Error::outline_mismatch, "OTTO without CFF");
    expect(8, size + 1, 4, Error::truncated, "length too long");
    expect(8, 43, 4, Error::invalid_header, "length too short");
    expect(12, 0, 2, Error::invalid_header, "no tables");
    expect(12, 1025, 2, Error::table_limit, "table limit");
    expect(14, 1, 2, Error::invalid_header, "reserved");
    expect(16, Get(woffTtf, 16) + 4, 4, Error::size_mismatch, "totalSfntSize");
    expect(24, size, 4, Error::invalid_header, "metadata without length");
    expect(40, 1, 4, Error::invalid_header, "private data without offset");
    const auto os2 = Record(woffTtf, "OS/2", 44, 20);
    Check(Get(woffTtf, os2 + 8) < Get(woffTtf, os2 + 12), "fixture OS/2 is not compressed");
    expect(os2 + 4, 0xfffffff0, 4, Error::table_out_of_bounds, "table bounds");
    expect(os2 + 4, Get(woffTtf, os2 + 4) - 4, 4, Error::overlapping_tables, "table overlap");
    expect(os2 + 8, Get(woffTtf, os2 + 12) + 1, 4, Error::invalid_compressed_length, "compLength above origLength");
    auto longer = woffTtf; // 96 bytes: one more also moves the padded total
    Set(longer, os2 + 12, Get(longer, os2 + 12) + 1);
    Expect(woff::DecodeWoff(longer).error, Error::size_mismatch, "origLength against totalSfntSize");
    Set(longer, 16, Get(longer, 16) + 4);
    Expect(woff::DecodeWoff(longer).error, Error::decompressed_length_mismatch, "origLength too long");
    expect(os2 + 12, Get(woffTtf, os2 + 12) - 1, 4, Error::decompressed_length_mismatch, "origLength too short");
    expect(os2 + 16, 1, 4, Error::checksum_mismatch, "woff checksum");
    expect(Get(woffTtf, os2 + 4), 0, 1, Error::corrupt_compressed_table, "zlib header");
    expect(Get(woffTtf, os2 + 4) + Get(woffTtf, os2 + 8) - 1, Get(woffTtf, Get(woffTtf, os2 + 4) + Get(woffTtf, os2 + 8) - 1, 1) ^ 1u, 1,
        Error::corrupt_compressed_table, "Adler-32");
    // The first table moved to an unaligned place at the end.
    auto unaligned = woffTtf;
    unaligned.push_back(std::byte{0});
    const auto from = static_cast<std::ptrdiff_t>(Get(unaligned, os2 + 4)), many = static_cast<std::ptrdiff_t>(Get(unaligned, os2 + 8));
    const Buffer copy(unaligned.begin() + from, unaligned.begin() + from + many);
    Set(unaligned, os2 + 4, static_cast<std::uint32_t>(unaligned.size()));
    unaligned.insert(unaligned.end(), copy.begin(), copy.end());
    Set(unaligned, 8, static_cast<std::uint32_t>(unaligned.size()));
    Expect(woff::DecodeWoff(unaligned).error, Error::misaligned_table, "unaligned woff table");
    woff::ReadOptions realign;
    realign.repair = true;
    const auto realigned = woff::DecodeWoff(unaligned, realign);
    Check(bool(realigned) && realigned.statistics.misalignedTables == 1
        && realigned.fonts.faces[0].sfnt == woff::DecodeWoff(woffTtf).fonts.faces[0].sfnt, "woff alignment repair");
    // Metadata and private blocks: dropped and counted.
    auto blocks = woffTtf;
    blocks.resize((blocks.size() + 3) / 4 * 4);
    const auto metadata = static_cast<std::uint32_t>(blocks.size());
    blocks.insert(blocks.end(), {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{0}});
    const auto secret = static_cast<std::uint32_t>(blocks.size());
    blocks.insert(blocks.end(), 6, std::byte{8});
    Set(blocks, 8, static_cast<std::uint32_t>(blocks.size()));
    Set(blocks, 24, metadata);
    Set(blocks, 28, 3);
    Set(blocks, 32, 30);
    Set(blocks, 36, secret);
    Set(blocks, 40, 6);
    const auto extra = woff::DecodeWoff(blocks);
    Check(bool(extra) && extra.statistics.metadataBytes == 3 && extra.statistics.privateBytes == 6
        && extra.fonts.faces[0].sfnt == woff::DecodeWoff(woffTtf).fonts.faces[0].sfnt, "metadata and private data");
    // Data nobody owns is refused, or dropped and counted with repair.
    woff::ReadOptions repair;
    repair.repair = true;
    auto trailing = woffTtf;
    trailing.insert(trailing.end(), 4, std::byte{0});
    Expect(woff::DecodeWoff(trailing).error, Error::extraneous_data, "bytes after the declared length");
    Check(woff::DecodeWoff(trailing, repair).statistics.unreferencedBytes == 4, "repaired trailing bytes");
    trailing.insert(trailing.end(), 4, std::byte{0});
    Set(trailing, 8, static_cast<std::uint32_t>(trailing.size()));
    Expect(woff::DecodeWoff(trailing).error, Error::extraneous_data, "bytes inside the declared length");
    Expect(woff::DecodeWoff(trailing, repair).error, Error::none, "repaired gap");
}
void Rejections() {
    const auto tables = Split(ttf);
    const auto expect = [](const Buffer& source, Error wanted, const std::string& what) {
        const auto result = woff::DecodeSfnt(source);
        Expect(result.error, wanted, what);
        Check(result.fonts.faces.empty(), what + ": partial model");
        Check(!woff::ErrorMessage(result.error, result.table).empty(), "no message");
    };
    expect(ttc, Error::collection_source, "collection as sfnt");
    expect(woffTtf, Error::woff_source, "woff as sfnt");
    expect(Join(tables, 0x774f4632), Error::woff2_source, "woff2 as sfnt");
    expect(Join(tables, 0x74797031), Error::unsupported_flavour, "typ1");
    expect(Join(tables, 0x12345678), Error::wrong_magic, "magic");
    expect(Join(tables, 0x4f54544f), Error::outline_mismatch, "OTTO with glyf");
    expect(Join(Split(otf)), Error::outline_mismatch, "TrueType version with CFF");
    expect({}, Error::truncated, "nothing");
    auto bad = ttf;
    Set(bad, 4, 0, 2);
    expect(bad, Error::invalid_header, "no tables");
    Set(bad, 4, 1025, 2);
    expect(bad, Error::table_limit, "table limit");
    const auto post = Record(ttf, "post");
    const auto field = [&](std::size_t offset, std::uint32_t value, Error wanted, const char* what) {
        auto changed = ttf;
        Set(changed, post + offset, value);
        expect(changed, wanted, what);
    };
    field(0, 0x706f7307, Error::invalid_tag, "control character in a tag");
    field(4, 1, Error::checksum_mismatch, "checksum");
    field(8, static_cast<std::uint32_t>(ttf.size()), Error::table_out_of_bounds, "offset at the end");
    field(8, 0xfffffff0, Error::table_out_of_bounds, "offset wrap");
    field(12, 0xffffffff, Error::table_out_of_bounds, "length wrap");
    field(8, 12, Error::overlapping_tables, "table over the directory");
    field(8, Get(ttf, post + 8) - 4, Error::overlapping_tables, "table over its neighbour");
    auto twice = tables;
    twice.push_back(tables.back());
    expect(Join(twice), Error::duplicate_table, "duplicate tag");

    // Required tables; allow_incomplete accepts the loss of everything except head.
    woff::ReadOptions incomplete;
    incomplete.allowIncomplete = true;
    for (const std::string tag : {"cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "glyf", "loca"}) {
        const auto source = Join(Without(tables, tag));
        const auto strict = woff::DecodeSfnt(source);
        Expect(strict.error, Error::missing_table, "without " + tag);
        Check(strict.table == tag, "missing table is not named");
        const auto loose = woff::DecodeSfnt(source, incomplete);
        Expect(loose.error, tag == "head" ? Error::missing_table : Error::none, "allow_incomplete without " + tag);
        if (loose) {
            Check(loose.statistics.missingTables == tag, "missing table is not reported");
            Expect(woff::EncodeWoff(loose.fonts).error, Error::missing_table, "encoder without " + tag);
            Expect(woff::EncodeWoff(loose.fonts, incomplete).error, Error::none, "incomplete woff output");
            Expect(woff::EncodeCollection(loose.fonts, incomplete).error, Error::none, "incomplete ttc output");
        }
    }
    Expect(woff::DecodeSfnt(Join(Without(Split(otf), "CFF "), 0x4f54544f)).error, Error::missing_table, "without CFF");
    // Bitmap-only fonts have no outline tables.
    auto bitmaps = Without(Without(tables, "glyf"), "loca");
    bitmaps.insert(bitmaps.begin(), {{"CBDT", Buffer(4)}, {"CBLC", Buffer(8)}});
    Expect(woff::DecodeSfnt(Join(bitmaps)).error, Error::none, "bitmap font");
    // Table contents the container depends on.
    const auto content = [&](const char* tag, std::size_t at, std::uint32_t value, int width) {
        auto changed = tables;
        Set(Find(changed, tag).data, at, value, width);
        const auto result = woff::DecodeSfnt(Join(changed));
        Expect(result.error, Error::invalid_table, std::string("content of ") + tag);
        Check(!result.table.empty(), "malformed table is not named");
    };
    content("head", 12, 0, 4);
    content("head", 18, 15, 2);
    content("head", 18, 16385, 2);
    content("head", 50, 2, 2);
    content("maxp", 0, 0x00020000, 4);
    content("maxp", 4, 0, 2);
    content("maxp", 4, 3, 2);
    content("hhea", 34, 0, 2);
    content("hhea", 34, 3, 2);
    content("loca", 0, 0xffff, 2);
    for (const std::string tag : {"cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "loca", "glyf"}) {
        auto changed = tables;
        Find(changed, tag).data.resize(3);
        Expect(woff::DecodeSfnt(Join(changed)).error, Error::invalid_table, "short " + tag);
    }
    // repair: checksums and alignment.
    woff::ReadOptions repair;
    repair.repair = true;
    bad = ttf;
    for (std::size_t i = 0; i < tables.size(); ++i) Set(bad, 12 + 16 * i + 4, 0);
    const auto repaired = woff::DecodeSfnt(bad, repair);
    Check(bool(repaired) && repaired.statistics.checksumsCorrected == tables.size()
        && repaired.fonts.faces[0].sfnt == woff::DecodeSfnt(ttf).fonts.faces[0].sfnt, "checksum repair");
    const auto direct = woff::EncodeSfnt(One(bad), woff::Flavour::truetype);
    Check(bool(direct) && direct.bytes == repaired.fonts.faces[0].sfnt && direct.statistics.checksumsCorrected == tables.size(), "model checksum repair");
    // A head checksum that includes checkSumAdjustment proves the same bytes.
    bad = ttf;
    Set(bad, Record(bad, "head") + 4, [&] {
        auto copy = tables;
        return Sum(Find(copy, "head").data);
    }());
    const auto summed = woff::DecodeSfnt(bad);
    Check(bool(summed) && summed.statistics.checksumsCorrected == 1, "head checksum with its adjustment");
    auto moved = Join(tables);
    {
        const auto record = Record(moved, "post");
        const auto offset = Get(moved, record + 8), length = Get(moved, record + 12);
        const auto at = moved.size() + 1;
        const Buffer copy(moved.begin() + static_cast<std::ptrdiff_t>(offset), moved.begin() + static_cast<std::ptrdiff_t>(offset + length));
        moved.push_back(std::byte{0});
        moved.insert(moved.end(), copy.begin(), copy.end());
        Set(moved, record + 8, static_cast<std::uint32_t>(at));
    }
    const auto aligned = woff::DecodeSfnt(moved);
    Check(bool(aligned) && aligned.statistics.misalignedTables == 1 && aligned.fonts.faces[0].sfnt == woff::DecodeSfnt(ttf).fonts.faces[0].sfnt, "alignment repair");

    // A wrong sfnt version is corrected from the outlines that are there.
    for (const bool cff : {false, true}) {
        const auto swapped = woff::DecodeSfnt(Join(Split(cff ? otf : ttf), cff ? 0x00010000 : 0x4f54544f), repair);
        Check(bool(swapped) && swapped.statistics.versionsCorrected == 1
            && swapped.fonts.faces[0].sfnt == woff::DecodeSfnt(cff ? otf : ttf).fonts.faces[0].sfnt, "flavour repair");
    }

    // Limits at their boundaries.
    const auto canonical = woff::DecodeSfnt(ttf).fonts;
    woff::Limits limits;
    limits.maximumSourceBytes = ttf.size();
    limits.maximumModelBytes = canonical.faces[0].sfnt.size();
    limits.maximumTables = static_cast<std::uint32_t>(tables.size());
    Expect(woff::DecodeSfnt(ttf, {}, limits).error, Error::none, "limits at the boundary");
    --limits.maximumTables;
    Expect(woff::DecodeSfnt(ttf, {}, limits).error, Error::table_limit, "table limit boundary");
    ++limits.maximumTables;
    --limits.maximumModelBytes;
    Expect(woff::DecodeSfnt(ttf, {}, limits).error, Error::model_limit, "model limit boundary");
    Expect(woff::DecodeWoff(woffTtf, {}, limits).error, Error::model_limit, "woff model limit");
    --limits.maximumSourceBytes;
    Expect(woff::DecodeSfnt(ttf, {}, limits).error, Error::source_limit, "source limit");
    limits = {};
    limits.maximumSourceBytes = 10;
    Expect(woff::DecodeWoff(woffTtf, {}, limits).error, Error::source_limit, "woff source limit");
    Expect(woff::DecodeCollection(ttc, {}, limits).error, Error::source_limit, "collection source limit");
    const auto bounded = [&](std::size_t size, const std::function<woff::EncodeResult(const woff::Limits&)>& run) {
        woff::Limits output;
        output.maximumOutputBytes = size;
        Expect(run(output).error, Error::none, "output limit at the boundary");
        --output.maximumOutputBytes;
        const auto refused = run(output);
        Expect(refused.error, Error::output_limit, "output limit");
        Check(refused.bytes.empty(), "partial output");
    };
    bounded(canonical.faces[0].sfnt.size(), [&](const woff::Limits& l) { return woff::EncodeSfnt(canonical, woff::Flavour::truetype, {}, l); });
    bounded(woff::EncodeWoff(canonical).bytes.size(), [&](const woff::Limits& l) { return woff::EncodeWoff(canonical, {}, l); });
    bounded(woff::EncodeCollection(canonical).bytes.size(), [&](const woff::Limits& l) { return woff::EncodeCollection(canonical, {}, l); });
    // 1024 tables fit; the searchRange arithmetic stays exact.
    auto wide = tables;
    for (std::uint32_t i = 0; wide.size() < 1024; ++i) {
        std::string tag = "z000";
        for (std::size_t d = 0; d < 3; ++d) tag[3 - d] = static_cast<char>('0' + (d == 0 ? i % 10 : d == 1 ? i / 10 % 10 : i / 100 % 10));
        if (i >= 1000) tag[0] = '~';
        wide.push_back({tag, Buffer(i % 5, std::byte{1})});
    }
    const auto full = woff::DecodeSfnt(Join(wide));
    Expect(full.error, Error::none, "1024 tables");
    Canonical(full.fonts.faces[0].sfnt);
    Expect(woff::DecodeWoff(woff::EncodeWoff(full.fonts).bytes).error, Error::none, "1024 tables in woff");
    for (std::uint32_t e = 0; e <= static_cast<std::uint32_t>(Error::compression_failed); ++e)
        Check(woff::ErrorCode(static_cast<Error>(e)) != "unknown", "error without a code");
}
woff::DecodeResult Decode(const Buffer& source, const woff::ReadOptions& read = {}, const woff::Limits& limits = {}) {
    if (source.size() >= 4 && Get(source, 0) == 0x774f4646) return woff::DecodeWoff(source, read, limits);
    if (source.size() >= 4 && Get(source, 0) == 0x74746366) return woff::DecodeCollection(source, read, limits);
    return woff::DecodeSfnt(source, read, limits);
}
void Damage() {
    std::uint32_t seed = 20240607, accepted = 0;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    woff::Limits limits;
    limits.maximumModelBytes = 4 * 1024 * 1024;
    woff::ReadOptions loose;
    loose.repair = loose.allowIncomplete = true;
    for (const auto* source : {&ttf, &otf, &ttc, &woffTtf, &woffOtf}) {
        for (std::size_t cut = 0; cut < source->size(); ++cut) {
            const Buffer partial(source->begin(), source->begin() + static_cast<std::ptrdiff_t>(cut));
            const auto result = Decode(partial);
            // Only the zero padding after the last table may be absent.
            Check(source->size() - cut <= 3 || (!result && result.fonts.faces.empty()), "truncated font accepted");
            const auto repaired = Decode(partial, loose, limits);
            Check(bool(repaired) != repaired.fonts.faces.empty(), "partial model");
        }
        for (int round = 0; round < 12000; ++round) {
            auto bad = *source;
            for (auto edits = 1 + next() % 4; edits > 0; --edits) {
                // Favour the headers and directories, where the structure is.
                const auto span = next() % 3 ? std::min<std::size_t>(bad.size(), 300) : bad.size();
                const auto at = next() % span;
                const auto kind = next() % 4;
                bad[at] = kind == 0 ? std::byte{0} : kind == 1 ? std::byte{0xff} : kind == 2 ? bad[at] ^ std::byte(1u << (next() % 8)) : std::byte(next() & 0xff);
            }
            for (const bool lenient : {false, true}) {
                const auto result = Decode(bad, lenient ? loose : woff::ReadOptions{}, limits);
                Check(bool(result) != result.fonts.faces.empty(), "partial model");
                if (!result) continue;
                ++accepted;
                for (const auto& face : result.fonts.faces) Canonical(face.sfnt);
                const auto collection = woff::EncodeCollection(result.fonts, loose);
                Expect(collection.error, Error::none, "accepted font does not encode");
                const auto back = woff::DecodeCollection(collection.bytes, loose);
                Check(bool(back) && back.fonts.faces.size() == result.fonts.faces.size(), "accepted font does not come back");
                for (std::size_t i = 0; i < back.fonts.faces.size(); ++i)
                    Check(back.fonts.faces[i].sfnt == result.fonts.faces[i].sfnt, "accepted font changed");
            }
        }
    }
    Check(accepted > 100, "the mutation sweep never reached the encoders");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_woff_register(formats);
    Check(formats.formats().size() == 4 && formats.formatForFileName("Font.OTC") == formats.format("ttc"), "format lookup");
    for (const auto& sample : formats.samples()) {
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its own sample");
        for (const auto& info : formats.formats()) {
            Check(info.id == sample.format || !info.sniff(sample.bytes), "sniff accepted another format");
            Check(formats.canConvert(sample.format, info.id), "route missing");
            registry::Options options;
            if (sample.format == "ttc" && info.id != "ttc") options.set("face", "1");
            const auto converted = formats.convert(sample.format, info.id, sample.bytes, options);
            const bool cff = sample.format == "otf" || sample.name == "cff";
            if ((info.id == "ttf" && cff) || (info.id == "otf" && !cff)) {
                Check(!converted && converted.failure->code == "flavour_mismatch", "flavour mismatch through the registry");
                continue;
            }
            Check(bool(converted) && converted.mediaType == info.mediaType && !converted.lossy, "sample route failed");
            Check(info.sniff(converted.bytes), "output is not the requested format");
        }
    }
    const auto code = [&](const char* from, const char* to, const Buffer& source, const char* name, const char* value) {
        registry::Options options;
        if (name) options.set(name, value);
        const auto result = formats.convert(from, to, source, options);
        return result ? std::string("ok") : result.failure->code;
    };
    Check(code("ttc", "ttf", ttc, nullptr, nullptr) == "multiple_faces", "ttc to ttf needs a face");
    Check(code("ttc", "ttc", ttc, "face", "all") == "ok", "face all");
    Check(code("ttc", "ttf", ttc, "face", "2") == "invalid_face", "face out of range");
    Check(code("ttc", "ttf", ttc, "face", "first") == "invalid_options", "face text");
    Check(code("ttf", "woff", ttf, "repair", "maybe") == "invalid_options", "repair value");
    Check(code("ttf", "woff", ttf, "face", "0") == "invalid_options", "face on a single font");
    Check(code("ttf", "ttf", ttf, "allow_incomplete", "true") == "ok", "allow_incomplete");
    // Encoders report bytes of a foreign model that no table owns.
    auto stray = ttf;
    stray.insert(stray.end(), 8, std::byte{5});
    const auto foreign = registry::MakeModel(registry::kind::font, One(stray));
    for (const auto& encoder : formats.encoders()) {
        if (encoder.format == "otf") continue;
        const auto encoded = encoder.run(foreign, {}, {});
        Check(bool(encoded) && std::count(encoded.report.begin(), encoded.report.end(),
            std::pair<std::string, std::string>("unreferenced_bytes_dropped", "8")) == 1, "encoder dropped bytes silently");
    }
    registry::Limits limits;
    limits.maximumItems = 3;
    Check(formats.convert("ttf", "ttf", ttf, {}, limits).failure->code == "table_limit", "registry item limit");
}

// Corpus driver for the external oracle (never part of the automatic run):
//   --corpus <output directory> <file>...   one line per file: index, status, statistics
int Corpus(int argc, char** argv) {
    const std::string directory = argv[2];
    for (int i = 3; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), {});
        Buffer source(text.size());
        if (!text.empty()) std::memcpy(source.data(), text.data(), text.size());
        auto result = Decode(source);
        const auto strict = std::string(woff::ErrorCode(result.error)) + (result.table.empty() ? "" : ":" + result.table);
        woff::ReadOptions loose;
        loose.repair = loose.allowIncomplete = true;
        if (!result) result = Decode(source, loose);
        const auto& s = result.statistics;
        std::printf("%d\t%s\t%s%s%s\t%zu\t%llu\t%u\t%u\t%u\t%u\t%s\t%s\n", i - 3, strict.c_str(), std::string(woff::ErrorCode(result.error)).c_str(),
            result.table.empty() ? "" : ":", result.table.c_str(), result.fonts.faces.size(), static_cast<unsigned long long>(s.unreferencedBytes),
            s.sharedTables, s.adjustmentsCorrected, s.searchFieldsCorrected, s.unsortedDirectories, s.missingTables.c_str(), argv[i]);
        if (!result) continue;
        const auto write = [&](const std::string& name, const Buffer& bytes) {
            std::ofstream out(directory + "/" + std::to_string(i - 3) + name, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        };
        const auto collection = woff::EncodeCollection(result.fonts, loose);
        Check(bool(collection), "collection output failed");
        write(".ttc", collection.bytes);
        for (std::size_t f = 0; f < result.fonts.faces.size(); ++f) {
            const auto one = One(result.fonts.faces[f].sfnt);
            const auto flavour = Get(result.fonts.faces[f].sfnt, 0) == 0x4f54544f ? woff::Flavour::cff : woff::Flavour::truetype;
            const auto sfnt = woff::EncodeSfnt(one, flavour, loose);
            const auto packed = woff::EncodeWoff(one, loose);
            Check(sfnt && packed, "output failed");
            write("." + std::to_string(f) + ".sfnt", sfnt.bytes);
            write("." + std::to_string(f) + ".woff", packed.bytes);
        }
    }
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(woff::revision).c_str());
            return 0;
        }
    try {
        if (argc > 3 && !std::strcmp(argv[1], "--corpus")) return Corpus(argc, argv);
        Sfnt();
        Collections();
        Woff();
        Rejections();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Font container checks passed: %u\n", checks);
    return 0;
}
