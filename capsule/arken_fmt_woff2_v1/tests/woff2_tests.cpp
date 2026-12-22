#include "arken_fmt_woff2_v1/woff2.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

namespace {
namespace woff2 = arken::fmt::woff2;
namespace registry = arken::file_conversion::v1::registry;
using Data = std::vector<std::byte>;
using woff2::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Expect(Error actual, Error expected, const std::string& what) {
    Check(actual == expected, what + ": expected " + std::string(woff2::ErrorCode(expected)) + ", got " + std::string(woff2::ErrorCode(actual)));
}
std::uint32_t U8(const Data& b, std::size_t p) { return std::to_integer<std::uint32_t>(b.at(p)); }
std::uint32_t U16(const Data& b, std::size_t p) { return U8(b, p) << 8 | U8(b, p + 1); }
std::uint32_t U32(const Data& b, std::size_t p) { return U16(b, p) << 16 | U16(b, p + 2); }
void Add8(Data& b, std::uint32_t v) { b.push_back(std::byte(v & 0xff)); }
void Add16(Data& b, std::uint32_t v) { Add8(b, v >> 8); Add8(b, v); }
void Add32(Data& b, std::uint32_t v) { Add16(b, v >> 16); Add16(b, v); }
void Set16(Data& b, std::size_t p, std::uint32_t v) { b.at(p) = std::byte((v >> 8) & 0xff); b.at(p + 1) = std::byte(v & 0xff); }
void Set32(Data& b, std::size_t p, std::uint32_t v) { Set16(b, p, v >> 16); Set16(b, p + 2, v & 0xffff); }

// A small independent sfnt reader and writer.
struct Sfnt {
    std::uint32_t flavor = 0x00010000;
    std::map<std::string, Data> tables;
};
Sfnt Read(const Data& bytes) {
    Sfnt font;
    font.flavor = U32(bytes, 0);
    for (std::uint32_t i = 0; i < U16(bytes, 4); ++i) {
        const std::size_t at = 12 + 16 * i, start = U32(bytes, at + 8), size = U32(bytes, at + 12);
        std::string tag;
        for (int c = 0; c < 4; ++c) tag += static_cast<char>(U8(bytes, at + static_cast<std::size_t>(c)));
        Check(start % 4 == 0 && start + size <= bytes.size(), "decoded table is misplaced");
        font.tables[tag] = Data(bytes.begin() + static_cast<std::ptrdiff_t>(start), bytes.begin() + static_cast<std::ptrdiff_t>(start + size));
    }
    return font;
}
Data Write(const Sfnt& font) {
    Data out, body;
    Add32(out, font.flavor); Add16(out, static_cast<std::uint32_t>(font.tables.size())); Add32(out, 0); Add16(out, 0);
    for (const auto& [tag, data] : font.tables) {
        for (const char c : tag) Add8(out, static_cast<unsigned char>(c));
        Add32(out, 0);
        Add32(out, static_cast<std::uint32_t>(12 + 16 * font.tables.size() + body.size()));
        Add32(out, static_cast<std::uint32_t>(data.size()));
        body.insert(body.end(), data.begin(), data.end());
        body.resize((body.size() + 3) / 4 * 4);
    }
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
std::uint32_t Sum(const Data& b) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < b.size(); i += 4) sum += U32(b, i);
    return sum;
}
std::vector<registry::Sample> Samples() {
    registry::Registry formats;
    arken_fmt_woff2_register(formats);
    return formats.samples();
}
Data Sample(std::size_t index) { return Samples().at(index).bytes; }
Sfnt SampleFont(std::size_t index) { return Read(woff2::Decode(Sample(index)).font.faces.at(0).sfnt); }
woff2::Font Faces(std::initializer_list<Sfnt> fonts) {
    woff2::Font font;
    for (const auto& one : fonts) font.faces.push_back({Write(one)});
    return font;
}
Data Encoded(const woff2::Font& font, std::uint32_t quality = 11) {
    const auto encoded = woff2::Encode(font, {quality});
    Expect(encoded.error, Error::none, "encode");
    return encoded.bytes;
}
void SameExceptHead(const Sfnt& before, const Sfnt& after, const std::string& what) {
    Check(before.flavor == after.flavor && before.tables.size() == after.tables.size(), what + ": tables differ");
    for (const auto& [tag, data] : before.tables)
        if (tag != "head") Check(after.tables.count(tag) && after.tables.at(tag) == data, what + ": table " + tag + " changed");
    auto a = before.tables.at("head"), b = after.tables.at("head");
    Set32(a, 8, 0); Set32(b, 8, 0);
    Set16(a, 16, U16(a, 16) | 0x0800); Set16(b, 16, U16(b, 16) | 0x0800);
    Check(a == b, what + ": head changed");
}

void SampleProfile() {
    const auto first = woff2::Decode(Sample(0));
    Expect(first.error, Error::none, "TrueType sample");
    Check(first.font.faces.size() == 1 && !first.collection && first.glyfTransformed && first.hmtxTransformed, "sample transforms not seen");
    Check(first.metadataBytes > 0 && first.privateBytes == 5, "metadata and private data not counted");
    const auto font = Read(first.font.faces[0].sfnt);
    Check(font.tables.count("glyf") && font.tables.count("cmap") && U16(font.tables.at("maxp"), 4) == 4, "sample content wrong");
    // hmtx was rebuilt from glyph bounding boxes: one advance of 600, side bearings 80, 0 (space), 50, 80.
    const auto& hmtx = font.tables.at("hmtx");
    Check(hmtx.size() == 10 && U16(hmtx, 0) == 600 && U16(hmtx, 2) == 80 && U16(hmtx, 6) == 50, "transformed hmtx rebuilt wrongly");
    Check(Sum(first.font.faces[0].sfnt) == 0xB1B0AFBAu, "whole-file checksum wrong");
    const auto cff = woff2::Decode(Sample(1));
    Expect(cff.error, Error::none, "CFF sample");
    Check(!cff.glyfTransformed && Read(cff.font.faces[0].sfnt).flavor == 0x4F54544Fu, "CFF flavor lost");
}

void RoundTrips() {
    for (const std::size_t index : {std::size_t(0), std::size_t(1)}) {
        const auto font = SampleFont(index);
        for (std::uint32_t quality = 0; quality <= 11; ++quality) {
            const auto bytes = Encoded(Faces({font}), quality);
            Check(bytes == Encoded(Faces({font}), quality), "encoding is not deterministic");
            const auto decoded = woff2::Decode(bytes);
            Expect(decoded.error, Error::none, "own output");
            SameExceptHead(font, Read(decoded.font.faces.at(0).sfnt), "round trip");
            Check(Sum(decoded.font.faces[0].sfnt) == 0xB1B0AFBAu, "checksum wrong");
            Check(Encoded(decoded.font, quality) == bytes, "second generation differs");
        }
    }
    auto font = SampleFont(0);
    font.tables["DSIG"] = Data(8);
    font.tables["zero"] = {};           // an empty table with an unknown tag
    auto& loca = font.tables["loca"];
    const auto exact = loca;
    loca.insert(loca.end(), loca.end() - (U16(font.tables["head"], 50) ? 4 : 2), loca.end());
    const auto encoded = woff2::Encode(Faces({font}));
    Expect(encoded.error, Error::none, "DSIG and surplus loca");
    Check(encoded.signaturesDropped == 1 && encoded.locaEntriesTrimmed == 1, "dropped content not counted");
    font.tables.erase("DSIG");
    font.tables["loca"] = exact;
    SameExceptHead(font, Read(woff2::Decode(encoded.bytes).font.faces.at(0).sfnt), "DSIG and surplus loca");
}

// One triangle per glyph, `glyphs` glyphs; overlap marks the first point of every glyph.
Sfnt Triangles(std::uint32_t glyphs, bool wide, bool overlap, std::size_t instructions = 0, std::size_t unaligned = 0) {
    auto font = SampleFont(0);
    Data glyf, loca;
    const auto offset = [&] {
        if (wide) Add32(loca, static_cast<std::uint32_t>(glyf.size()));
        else Add16(loca, static_cast<std::uint32_t>(glyf.size() / 2));
    };
    for (std::uint32_t i = 0; i < glyphs; ++i) {
        offset();
        Add16(glyf, 1);
        Add16(glyf, 0); Add16(glyf, 0); Add16(glyf, 300); Add16(glyf, 300 + i % 200);
        Add16(glyf, 2);
        Add16(glyf, static_cast<std::uint32_t>(instructions));
        for (std::size_t k = 0; k < instructions; ++k) Add8(glyf, static_cast<std::uint32_t>(k * 7 + i));
        Add8(glyf, overlap ? 0x71 : 0x31); Add8(glyf, 0x21); Add8(glyf, 0x11);
        Add16(glyf, 300);
        Add16(glyf, 300 + i % 200);
        if (i == 0) { // third point would move x back: keep the outline inside the box
            Add8(glyf, 0);
            Add8(glyf, 0);
        }
        while (glyf.size() % (wide && unaligned ? unaligned : 2)) Add8(glyf, 0);
    }
    offset();
    font.tables["glyf"] = glyf;
    font.tables["loca"] = loca;
    Set16(font.tables["head"], 50, wide ? 1 : 0);
    Set16(font.tables["maxp"], 4, glyphs);
    Data hmtx;
    Set16(font.tables["hhea"], 34, 1);
    Add16(hmtx, 600);
    for (std::uint32_t i = 0; i < glyphs; ++i) Add16(hmtx, 0);
    font.tables["hmtx"] = hmtx;
    return font;
}
void Glyphs() {
    // OVERLAP_SIMPLE survives both directions.
    for (const bool overlap : {false, true}) {
        const auto after = Read(woff2::Decode(Encoded(Faces({Triangles(300, false, overlap)}))).font.faces.at(0).sfnt);
        const auto& loca = after.tables.at("loca");
        for (std::uint32_t i = 0; i < 300; ++i) {
            const auto start = 2 * U16(loca, 2 * i);
            Check(((U8(after.tables.at("glyf"), start + 14) & 0x40) != 0) == overlap, "overlap flag changed");
        }
    }
    // Odd glyph offsets in a long loca need up to three bytes of padding per glyph.
    Expect(woff2::Decode(Encoded(Faces({Triangles(5000, true, false, 0, 1)}), 1)).error, Error::none, "unaligned glyphs");
    // A short loca at the edge of its reach is widened, alone and shared by two faces.
    const auto large = Triangles(5000, false, false, 4);
    Check(large.tables.at("glyf").size() < 0x20000 && large.tables.at("glyf").size() > 0x1c000, "edge font has the wrong size");
    for (const auto& font : {Faces({large}), Faces({large, large}), Faces({large, SampleFont(0), large})}) {
        const auto encoded = woff2::Encode(font, {1});
        Expect(encoded.error, Error::none, "loca widening");
        const auto decoded = woff2::Decode(encoded.bytes);
        Expect(decoded.error, Error::none, "widened font");
        Check(decoded.font.faces.size() == font.faces.size(), "faces lost");
        const auto after = Read(decoded.font.faces.back().sfnt);
        Check(U16(after.tables.at("head"), 50) == 1 && after.tables.at("loca").size() == 4 * 5001, "loca was not widened");
    }
}

// Glyphs whose x deltas alternate between long and short, all stored as words under one repeated flag:
// valid, but a quarter larger once every delta takes its shortest form.
Sfnt Repeated(std::uint32_t glyphs, std::uint32_t points, bool wide) {
    auto font = Triangles(glyphs, wide, false);
    Data glyf, loca;
    const auto offset = [&] {
        if (wide) Add32(loca, static_cast<std::uint32_t>(glyf.size()));
        else Add16(loca, static_cast<std::uint32_t>(glyf.size() / 2));
    };
    std::vector<std::uint32_t> noise(points / 4 + 1); // keeps the file under the plausible expansion
    for (std::uint32_t i = 0, state = 1; i < glyphs; ++i) {
        for (auto& n : noise) n = (state = state * 1103515245u + 12345u) >> 25;
        offset();
        for (const std::uint32_t v : {1u, 0u, 0u, 559u, 0u}) Add16(glyf, v);
        Add16(glyf, points - 1);
        Add16(glyf, 0);
        for (std::uint32_t left = points; left;) {
            const auto run = std::min(left, 256u);
            Add8(glyf, 0x29); Add8(glyf, run - 1);
            left -= run;
        }
        for (std::uint32_t p = 0; p < points; ++p) {
            const auto size = p % 2 ? 5 + noise[p / 4] : 300 + noise[p / 4];
            Add16(glyf, p % 4 < 2 ? size : 0x10000u - size);
        }
        if (glyf.size() % 2) Add8(glyf, 0);
    }
    offset();
    font.tables["glyf"] = glyf;
    font.tables["loca"] = loca;
    return font;
}
void GrowingGlyphs() {
    const auto small = Repeated(3, 4000, true), edge = Repeated(14, 4000, false);
    Check(edge.tables.at("glyf").size() < 0x1c000, "edge font has the wrong size");
    for (const auto& font : {Faces({small}), Faces({edge}), Faces({edge, edge})}) {
        const auto encoded = woff2::Encode(font, {1});
        Expect(encoded.error, Error::none, "glyphs that grow");
        const auto decoded = woff2::Decode(encoded.bytes);
        Expect(decoded.error, Error::none, "glyphs that grew");
        Check(decoded.font.faces.size() == font.faces.size(), "faces lost");
        for (const auto& face : decoded.font.faces) {
            const auto after = Read(face.sfnt);
            const auto& glyf = after.tables.at("glyf");
            Check(U16(glyf, 10) == 3999 && glyf.size() > Read(font.faces[0].sfnt).tables.at("glyf").size() * 6 / 5, "grown glyph changed");
        }
    }
}

void Collections() {
    auto bold = SampleFont(0);
    bold.tables["name"].push_back(std::byte{0});
    const auto regular = SampleFont(0), cff = SampleFont(1);
    const auto font = Faces({regular, bold, cff, regular});
    const auto encoded = woff2::Encode(font);
    Expect(encoded.error, Error::none, "collection");
    Check(encoded.sharedTables > 2 * regular.tables.size() - 4, "identical tables were not shared");
    Check(woff2::Encode(font).bytes == encoded.bytes, "collection encoding is not deterministic");
    const auto decoded = woff2::Decode(encoded.bytes);
    Expect(decoded.error, Error::none, "collection decode");
    Check(decoded.collection && decoded.font.faces.size() == 4, "collection faces lost");
    const Sfnt* expected[] = {&regular, &bold, &cff, &regular};
    for (std::size_t i = 0; i < 4; ++i) {
        SameExceptHead(*expected[i], Read(decoded.font.faces[i].sfnt), "collection face");
        Check(Sum(decoded.font.faces[i].sfnt) == 0xB1B0AFBAu, "face checksum wrong");
        Expect(woff2::ValidateFace(decoded.font.faces[i].sfnt), Error::none, "face");
    }
    woff2::Limits limits;
    limits.maximumFaces = 4;
    Expect(woff2::Decode(encoded.bytes, limits).error, Error::none, "face limit boundary");
    Expect(woff2::Encode(font, {}, limits).error, Error::none, "face limit boundary (encode)");
    limits.maximumFaces = 3;
    Expect(woff2::Decode(encoded.bytes, limits).error, Error::face_limit, "face limit");
    Expect(woff2::Encode(font, {}, limits).error, Error::face_limit, "face limit (encode)");
    for (std::size_t cut = 0; cut < encoded.bytes.size(); ++cut)
        Check(!woff2::Decode(std::span(encoded.bytes).first(cut)), "truncated collection accepted");
}

void StoredTableLimit() {
    // Faces within the per-face limit whose distinct tables exceed what one file may hold.
    woff2::Limits limits;
    auto bold = SampleFont(0);
    for (auto& [tag, data] : bold.tables)
        if (tag == "name" || tag == "post" || tag == "OS/2") data.resize(data.size() + 4);
    const auto font = Faces({SampleFont(0), bold});
    const auto whole = woff2::Encode(font);
    Expect(whole.error, Error::none, "two faces");
    const auto stored = 2 * static_cast<std::uint32_t>(SampleFont(0).tables.size()) - whole.sharedTables;
    limits.maximumTables = stored;
    Expect(woff2::Encode(font, {}, limits).error, Error::none, "stored table boundary");
    Expect(woff2::Decode(whole.bytes, limits).error, Error::none, "stored table boundary (decode)");
    --limits.maximumTables;
    Expect(woff2::Encode(font, {}, limits).error, Error::table_limit, "stored table limit");
    Expect(woff2::Decode(whole.bytes, limits).error, Error::table_limit, "stored table limit (decode)");
}

void Rejections() {
    const auto good = Sample(0);
    const auto changed = [&](auto&& edit) {
        auto bytes = good;
        edit(bytes);
        return woff2::Decode(bytes).error;
    };
    Expect(woff2::Decode({}).error, Error::truncated, "empty");
    Expect(changed([](Data& b) { b[3] = std::byte{'F'}; }), Error::wrong_magic, "WOFF 1 magic");
    Expect(changed([](Data& b) { Set32(b, 4, 0x74797031); }), Error::unsupported_flavor, "typ1 flavor");
    Expect(changed([](Data& b) { b.push_back({}); }), Error::trailing_data, "trailing byte");
    Expect(changed([](Data& b) { Set16(b, 12, 0); }), Error::invalid_header, "no tables");
    Expect(changed([](Data& b) { Set32(b, 28, U32(b, 28) + 4); }), Error::invalid_header, "metadata offset");
    Expect(changed([](Data& b) { Set32(b, 44, 4000); }), Error::invalid_header, "private length");
    Expect(changed([](Data& b) { Set32(b, 20, 0x7fffffff); }), Error::invalid_header, "compressed size");
    Expect(changed([](Data& b) { b[48] = b[48] | std::byte{0x40}; }), Error::unsupported_transform, "transform version");
    Expect(changed([](Data& b) { b[50] = b[48]; }), Error::invalid_directory, "duplicate table");
    Expect(changed([](Data& b) { b[U32(b, 28) - 40] ^= std::byte{0x55}; }), Error::corrupt_data, "damaged Brotli data");
    Expect(changed([](Data& b) { Set32(b, 16, 0x7fffffff); }), Error::model_limit, "declared size over the limit");
    for (std::size_t cut = 0; cut < good.size(); ++cut)
        Expect(woff2::Decode(std::span(good).first(cut)).error, Error::truncated, "prefix");

    const auto encode = [](auto&& edit) {
        auto font = SampleFont(0);
        edit(font);
        return woff2::Encode(Faces({font})).error;
    };
    Expect(woff2::Encode({}).error, Error::no_faces, "no faces");
    Expect(woff2::Encode({{{Data(11)}}}).error, Error::invalid_sfnt, "short face");
    Expect(woff2::Encode(Faces({SampleFont(0)}), {12}).error, Error::invalid_quality, "quality 12");
    Expect(encode([](Sfnt& f) { f.flavor = 0x74746366; }), Error::unsupported_flavor, "nested collection");
    for (const char* tag : {"head", "maxp", "hhea", "hmtx", "cmap", "loca", "glyf"})
        Expect(encode([&](Sfnt& f) { f.tables.erase(tag); }), Error::missing_table, std::string("without ") + tag);
    Expect(encode([](Sfnt& f) { f.tables["\xe7lyf"] = Data(4); }), Error::invalid_sfnt, "non-ASCII tag");
    Expect(encode([](Sfnt& f) { Set32(f.tables["head"], 12, 0); }), Error::invalid_head, "head magic");
    Expect(encode([](Sfnt& f) { Set16(f.tables["head"], 50, 2); }), Error::invalid_head, "loca format 2");
    Expect(encode([](Sfnt& f) { f.tables["head"].resize(53); }), Error::invalid_head, "short head");
    Expect(encode([](Sfnt& f) { Set16(f.tables["maxp"], 4, 0); }), Error::invalid_maxp, "no glyphs");
    Expect(encode([](Sfnt& f) { f.tables["loca"].resize(f.tables["loca"].size() - 2); }), Error::invalid_loca, "short loca");
    Expect(encode([](Sfnt& f) { Set16(f.tables["loca"], 0, 0xffff); }), Error::invalid_loca, "loca out of range");
    Expect(encode([](Sfnt& f) { Set16(f.tables["hhea"], 34, 9); }), Error::invalid_hmtx, "too many metrics");
    Expect(encode([](Sfnt& f) { f.tables["hmtx"].pop_back(); }), Error::invalid_hmtx, "short hmtx");
    Expect(encode([](Sfnt& f) { Set16(f.tables["glyf"], 0, 0x8000); }), Error::encode_failed, "negative contour count");
    Expect(encode([](Sfnt& f) { Set16(f.tables["glyf"], 0, 0x7fff); }), Error::encode_failed, "contours past the glyph");
    Expect(encode([](Sfnt& f) { f.tables["zero"] = Data(1 << 20); }), Error::implausible_compression, "expansion above 100");
    auto overlapped = Write(SampleFont(0));
    Set32(overlapped, 12 + 8, 4);
    Expect(woff2::ValidateFace(overlapped), Error::invalid_sfnt, "table inside the header");
}

void Boundaries() {
    const auto good = Sample(0);
    const auto font = Faces({SampleFont(0)});
    const auto encoded = Encoded(font);
    const auto passes = [&](auto member, std::uint64_t value) {
        woff2::Limits limits;
        limits.*member = value;
        return limits;
    };
    Expect(woff2::Decode(good, passes(&woff2::Limits::maximumSourceBytes, good.size())).error, Error::none, "source boundary");
    Expect(woff2::Decode(good, passes(&woff2::Limits::maximumSourceBytes, good.size() - 1)).error, Error::source_limit, "source limit");
    Expect(woff2::Encode(font, {}, passes(&woff2::Limits::maximumOutputBytes, encoded.size())).error, Error::none, "output boundary");
    Expect(woff2::Encode(font, {}, passes(&woff2::Limits::maximumOutputBytes, encoded.size() - 1)).error, Error::output_limit, "output limit");
    // Every model budget either gives the same font or a typed limit failure.
    const auto whole = woff2::Decode(good).font.faces[0].sfnt;
    bool accepted = false;
    for (std::uint64_t budget = 0; budget < whole.size() + 256; ++budget) {
        const auto decoded = woff2::Decode(good, passes(&woff2::Limits::maximumModelBytes, budget));
        if (decoded) {
            accepted = true;
            Check(budget >= whole.size() && decoded.font.faces[0].sfnt == whole, "budget ignored");
        } else {
            Check(!accepted, "a larger budget failed");
            Expect(decoded.error, Error::model_limit, "model budget");
        }
    }
    Check(accepted, "budget never accepted");
    woff2::Limits limits;
    limits.maximumTables = static_cast<std::uint32_t>(SampleFont(0).tables.size());
    Expect(woff2::Decode(good, limits).error, Error::none, "table boundary");
    Expect(woff2::Encode(font, {}, limits).error, Error::none, "table boundary (encode)");
    --limits.maximumTables;
    Expect(woff2::Decode(good, limits).error, Error::table_limit, "table limit");
    Expect(woff2::Encode(font, {}, limits).error, Error::table_limit, "table limit (encode)");
    const auto triangles = Faces({Triangles(100, false, false)});
    Expect(woff2::Encode(triangles, {}, passes(&woff2::Limits::maximumGlyphPoints, 300)).error, Error::none, "point boundary");
    Expect(woff2::Encode(triangles, {}, passes(&woff2::Limits::maximumGlyphPoints, 299)).error, Error::glyph_point_limit, "point limit");
}

struct Random {
    std::uint32_t state;
    std::uint32_t operator()(std::uint32_t bound) {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return state % bound;
    }
};
void Mutations() {
    unsigned accepted = 0, refused = 0;
    const auto decode = [&](const Data& bytes) {
        const auto decoded = woff2::Decode(bytes);
        if (!decoded) {
            Check(decoded.font.faces.empty(), "a failure carries a font");
            ++refused;
            return;
        }
        ++accepted;
        for (const auto& face : decoded.font.faces) Expect(woff2::ValidateFace(face.sfnt), Error::none, "mutated face");
    };
    const auto regular = SampleFont(0);
    auto bold = regular;
    bold.tables["name"].push_back(std::byte{0});
    const Data sources[] = {Sample(0), Sample(1), Encoded(Faces({regular, bold, SampleFont(1)})), Encoded(Faces({Triangles(40, false, true)}))};
    Random random{20261222};
    for (const auto& source : sources)
        for (int round = 0; round < 6000; ++round) {
            auto bytes = source;
            const auto edits = 1 + random(4);
            for (std::uint32_t e = 0; e < edits; ++e) bytes[random(static_cast<std::uint32_t>(round % 2 ? bytes.size() : 160))] = std::byte(random(256));
            if (round % 3 == 0) { // insert or remove a byte, keeping the declared length honest
                const auto at = static_cast<std::ptrdiff_t>(48 + random(static_cast<std::uint32_t>(bytes.size() - 48)));
                if (round % 2) bytes.insert(bytes.begin() + at, std::byte(random(256)));
                else bytes.erase(bytes.begin() + at);
                Set32(bytes, 8, static_cast<std::uint32_t>(bytes.size()));
            }
            decode(bytes);
        }
    // Damaged sfnt faces, including glyph data that only the encoder reads.
    for (int round = 0; round < 6000; ++round) {
        auto font = round % 4 == 0 ? Triangles(40, false, true) : regular;
        for (const char* tag : {"glyf", "loca", "head", "maxp"}) {
            auto& table = font.tables[tag];
            if (random(3) == 0) table[random(static_cast<std::uint32_t>(table.size()))] = std::byte(random(256));
        }
        auto bytes = Write(font);
        if (round % 5 == 0) bytes[random(static_cast<std::uint32_t>(bytes.size()))] = std::byte(random(256));
        woff2::Font model;
        model.faces.push_back({bytes});
        if (round % 7 == 0) model.faces.push_back({Write(regular)});
        const auto encoded = woff2::Encode(model, {1});
        if (encoded) decode(encoded.bytes);
        else Check(encoded.bytes.empty(), "a failure carries bytes");
    }
    Check(accepted > 100 && refused > 1000, "mutation sweep is one-sided");
    std::printf("mutations: %u accepted, %u refused\n", accepted, refused);
}

// The mutation sweep cannot reach far behind Brotli; these files carry crafted glyf streams in
// a stored (uncompressed) Brotli meta-block, so that every byte of the transform is fuzzed.
Data Stored(const Data& raw) {
    Data out;
    std::uint64_t bits = 0;
    int count = 0;
    const auto put = [&](std::uint64_t value, int width) {
        for (int i = 0; i < width; ++i) {
            bits |= ((value >> i) & 1) << count;
            if (++count == 8) {
                Add8(out, static_cast<std::uint32_t>(bits));
                bits = 0;
                count = 0;
            }
        }
    };
    const auto align = [&] {
        while (count) put(0, 1);
    };
    put(0, 1); // window of 16 bits
    for (std::size_t at = 0; at < raw.size();) {
        const auto size = std::min<std::size_t>(raw.size() - at, 65536);
        put(0, 1); put(0, 2); put(size - 1, 16); put(1, 1); // not last, four nibbles, length, uncompressed
        align();
        out.insert(out.end(), raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + size));
        at += size;
    }
    put(3, 2); // last, empty
    align();
    return out;
}
void Base128(Data& out, std::uint32_t v) {
    for (int shift = 28; shift > 0; shift -= 7)
        if (v >> shift) Add8(out, 0x80 | ((v >> shift) & 0x7f));
    Add8(out, v & 0x7f);
}
struct Shape {
    bool plainGlyf = false; // glyf/loca stored as they are, hmtx still transformed
    bool reversed = false;  // table directory in descending tag order
    bool pair = false;      // a collection of two faces that share all tables but hmtx
};
Data TransformedFile(const Sfnt& font, const Data& glyf, const Data& hmtx, Shape shape = {}) {
    Data directory, raw;
    std::vector<std::string> order;
    const auto entry = [&](const std::string& tag, std::uint32_t version, const Data& data, std::uint32_t original, bool transformed) {
        Add8(directory, version << 6 | 0x3f);
        for (const char c : tag) Add8(directory, static_cast<unsigned char>(c));
        Base128(directory, original);
        if (transformed) Base128(directory, static_cast<std::uint32_t>(data.size()));
        raw.insert(raw.end(), data.begin(), data.end());
        order.push_back(tag);
    };
    std::vector<std::string> tags;
    for (const auto& [tag, data] : font.tables)
        if (tag != "loca") tags.push_back(tag);
    if (shape.reversed) std::reverse(tags.begin(), tags.end());
    for (const auto& tag : tags) {
        const auto& data = font.tables.at(tag);
        const auto size = static_cast<std::uint32_t>(data.size());
        if (tag == "glyf") {
            const auto& loca = font.tables.at("loca");
            entry("glyf", shape.plainGlyf ? 3 : 0, shape.plainGlyf ? data : glyf, size, !shape.plainGlyf);
            entry("loca", shape.plainGlyf ? 3 : 0, shape.plainGlyf ? loca : Data{}, static_cast<std::uint32_t>(loca.size()), !shape.plainGlyf);
        } else if (tag == "hmtx") entry("hmtx", 1, hmtx, size, true);
        else entry(tag, 0, data, size, false);
    }
    const auto count = static_cast<std::uint32_t>(order.size());
    if (shape.pair) {
        entry("hmtx", 1, hmtx, static_cast<std::uint32_t>(font.tables.at("hmtx").size()), true);
        Add32(directory, 0x00010000); Add8(directory, 2);
        for (int face = 0; face < 2; ++face) {
            Add8(directory, count); Add32(directory, font.flavor);
            for (std::uint32_t i = 0; i < count; ++i) Add8(directory, face == 1 && order[i] == "hmtx" ? count : i);
        }
    }
    const auto body = Stored(raw);
    Data out;
    Add32(out, 0x774F4632); Add32(out, shape.pair ? 0x74746366 : font.flavor); Add32(out, 0); Add16(out, static_cast<std::uint32_t>(order.size())); Add16(out, 0);
    Add32(out, 0); Add32(out, static_cast<std::uint32_t>(body.size())); Add32(out, 0x00010000);
    for (int i = 0; i < 5; ++i) Add32(out, 0);
    out.insert(out.end(), directory.begin(), directory.end());
    out.insert(out.end(), body.begin(), body.end());
    out.resize((out.size() + 3) / 4 * 4);
    Set32(out, 8, static_cast<std::uint32_t>(out.size()));
    return out;
}
void Transforms() {
    // Two glyphs: a triangle (0,0) (10,0) (10,20) with instructions, and an empty glyph.
    auto font = Triangles(2, false, false);
    Data glyf;
    Add32(glyf, 0); Add16(glyf, 2); Add16(glyf, 0);
    for (const std::uint32_t size : {4u, 1u, 3u, 4u, 0u, 4u, 2u}) Add32(glyf, size);
    Add16(glyf, 1); Add16(glyf, 0);                     // contours
    Add8(glyf, 3);                                      // points
    Add8(glyf, 1); Add8(glyf, 11); Add8(glyf, 1);       // flags: dy +, dx +, dy +
    Add8(glyf, 0); Add8(glyf, 10); Add8(glyf, 20);      // triplets
    Add8(glyf, 2);                                      // instruction length
    Add32(glyf, 0);                                     // bounding box bitmap
    Add8(glyf, 0xb0); Add8(glyf, 1);                    // instructions
    Data hmtx;
    Add8(hmtx, 3); Add16(hmtx, 600);                    // one advance, no side bearings stored
    const auto file = TransformedFile(font, glyf, hmtx);
    const auto decoded = woff2::Decode(file);
    Expect(decoded.error, Error::none, "crafted transform");
    const auto after = Read(decoded.font.faces.at(0).sfnt);
    const Data expected = [] {
        Data g;
        for (const std::uint32_t v : {1u, 0u, 0u, 10u, 20u, 2u, 2u, 0xb001u}) Add16(g, v);
        for (const std::uint32_t v : {0x31u, 0x33u, 0x35u, 10u, 20u, 0u, 0u, 0u}) Add8(g, v);
        return g;
    }();
    Check(after.tables.at("glyf") == expected, "crafted glyph rebuilt wrongly");
    Check(U16(after.tables.at("loca"), 2) == 12 && U16(after.tables.at("loca"), 4) == 12, "crafted loca wrong");

    // The same font with its tables in another order, with a plain glyf table beside the
    // transformed hmtx, and as a collection whose faces share glyf but not hmtx.
    const auto same = [&](const std::string& tag, const Data& data) { Check(after.tables.at(tag) == data, "shape changed " + tag); };
    Sfnt plain = font;
    plain.tables["glyf"] = after.tables.at("glyf");
    plain.tables["loca"] = after.tables.at("loca");
    Set16(plain.tables["glyf"], 2, 7); // xMin, and with it the side bearing
    const Shape shapes[] = {{false, true, false}, {true, false, false}, {true, true, false}, {false, false, true}, {true, false, true}, {false, true, true}};
    for (const auto shape : shapes) {
        const auto other = woff2::Decode(TransformedFile(shape.plainGlyf ? plain : font, glyf, hmtx, shape));
        Expect(other.error, Error::none, "crafted shape");
        Check(other.font.faces.size() == (shape.pair ? 2u : 1u), "crafted faces lost");
        for (const auto& face : other.font.faces) {
            const auto read = Read(face.sfnt);
            same("loca", read.tables.at("loca"));
            if (!shape.plainGlyf) same("glyf", read.tables.at("glyf"));
            const auto& metrics = read.tables.at("hmtx");
            Check(metrics.size() == 6 && U16(metrics, 0) == 600 && U16(metrics, 2) == (shape.plainGlyf ? 7u : 0u) && U16(metrics, 4) == 0, "crafted hmtx wrong");
        }
    }
    // A long loca under a head that declares a short one would read as empty glyphs.
    auto mismatched = glyf;
    Set16(mismatched, 6, 1);
    auto longer = font;
    longer.tables["loca"].resize(12);
    for (const bool pair : {false, true})
        Expect(woff2::Decode(TransformedFile(longer, mismatched, hmtx, {false, false, pair})).error, Error::corrupt_data, "loca format mismatch");
    Set16(longer.tables["head"], 50, 1);
    Expect(woff2::Decode(TransformedFile(longer, mismatched, hmtx)).error, Error::none, "long loca");
    // Surplus bytes in the original hmtx leave no trace but the declared length.
    for (const std::size_t surplus : {1u, 2u, 6u}) {
        auto padded = font;
        padded.tables["hmtx"].resize(6 + surplus);
        const auto other = woff2::Decode(TransformedFile(padded, glyf, hmtx));
        Expect(other.error, Error::none, "surplus hmtx bytes");
        same("hmtx", Read(other.font.faces.at(0).sfnt).tables.at("hmtx"));
    }

    Random random{77};
    unsigned accepted = 0;
    for (int round = 0; round < 20000; ++round) {
        auto g = glyf;
        auto h = hmtx;
        const auto edits = 1 + random(3);
        for (std::uint32_t e = 0; e < edits; ++e) g[random(static_cast<std::uint32_t>(g.size()))] = std::byte(random(256));
        if (random(4) == 0) h[random(3)] = std::byte(random(256));
        if (random(4) == 0) g.resize(g.size() + random(64));
        auto damaged = random(3) ? font : plain;
        for (const char* tag : {"glyf", "loca", "head", "maxp", "hhea"}) {
            auto& table = damaged.tables[tag];
            if (random(8) == 0) table[random(static_cast<std::uint32_t>(table.size()))] = std::byte(random(256));
        }
        const auto result = woff2::Decode(TransformedFile(damaged, g, h, {random(3) == 0, random(4) == 0, random(4) == 0}));
        if (result) ++accepted;
        for (const auto& face : result.font.faces) Expect(woff2::ValidateFace(face.sfnt), Error::none, "mutated transform");
    }
    Check(accepted > 100, "no mutated transform was accepted");
    // 40,000 points moving the same way: the running coordinate must not overflow.
    Data far;
    Add32(far, 0); Add16(far, 2); Add16(far, 0);
    for (const std::uint32_t size : {4u, 3u, 40000u, 160001u, 0u, 4u, 0u}) Add32(far, size);
    Add16(far, 1); Add16(far, 0);
    Add8(far, 253); Add16(far, 40000);
    for (int i = 0; i < 40000; ++i) Add8(far, 127);
    for (int i = 0; i < 40000; ++i) Add32(far, 0xffffffff);
    Add8(far, 0); Add32(far, 0);
    Expect(woff2::Decode(TransformedFile(font, far, hmtx)).error, Error::corrupt_data, "coordinate overflow");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_woff2_register(formats);
    Check(formats.format("woff2") && formats.formatForFileName("Inter.WOFF2") == formats.format("woff2"), "format lookup failed");
    Check(formats.canConvert("woff2", "woff2") && formats.samples().size() == 2, "route or samples missing");
    // Stand-in for the sfnt formats that arken_fmt_woff_v1 registers.
    registry::FormatInfo stub;
    stub.id = "stub"; stub.name = "stub"; stub.family = "font"; stub.extensions = {"stub"}; stub.mediaType = "font/ttf";
    formats.addFormat(stub);
    formats.addEncoder({"stub", "font", {}, [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        out.bytes = registry::ModelAs<woff2::Font>(model).faces.at(0).sfnt;
        return out;
    }, "", false});
    formats.addDecoder({"stub", "font", {}, [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        registry::Decoded out;
        out.model = registry::MakeModel("font", woff2::Font{{{Data(source.begin(), source.end())}}});
        return out;
    }, ""});
    for (const auto& sample : formats.samples()) {
        Check(formats.format("woff2")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto again = formats.convert("woff2", "woff2", sample.bytes);
        Check(bool(again) && again.mediaType == "font/woff2" && again.route == "decode:font:encode", "sample did not convert");
        const auto sfnt = formats.convert("woff2", "stub", sample.bytes);
        Check(bool(sfnt), "sample did not unpack");
        const auto packed = formats.convert("stub", "woff2", sfnt.bytes);
        Check(bool(packed) && packed.bytes == again.bytes, "routes disagree");
        for (const char* quality : {"0", "5", "11"}) {
            registry::Options options;
            options.set("quality", quality);
            Check(bool(formats.convert("stub", "woff2", sfnt.bytes, options)), "quality option refused");
        }
        for (const char* quality : {"12", "-1", "best"}) {
            registry::Options options;
            options.set("quality", quality);
            Check(formats.convert("stub", "woff2", sfnt.bytes, options).failure->code == "invalid_options", "bad quality accepted");
        }
    }
    registry::Options unknown;
    unknown.set("effort", "5");
    Check(formats.convert("woff2", "woff2", formats.samples()[0].bytes, unknown).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(formats.convert("woff2", "woff2", formats.samples()[0].bytes, {}, limits).failure->code == "model_limit", "model limit ignored");
    limits = {};
    limits.maximumSourceBytes = 8;
    Check(formats.convert("woff2", "woff2", formats.samples()[0].bytes, {}, limits).failure->code == "source_limit", "source limit ignored");
}

// --batch LIST OUTDIR QUALITY, for tests/oracle.py: every listed WOFF2 is decoded to
// OUTDIR/<line>.<face>.sfnt, and every pack of sfnt faces ("a|b|c") encoded to OUTDIR/<line>.woff2.
Data ReadFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto view = std::as_bytes(std::span(text));
    return Data(view.begin(), view.end());
}
void WriteFile(const std::string& path, const Data& bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
int Batch(const std::string& list, const std::string& out, std::uint32_t quality) {
    std::ifstream lines(list);
    std::string line;
    for (int i = 0; std::getline(lines, line); ++i) {
        const auto base = out + "/" + std::to_string(i);
        if (line.ends_with(".woff2")) {
            const auto decoded = woff2::Decode(ReadFile(line));
            for (std::size_t f = 0; f < decoded.font.faces.size(); ++f) WriteFile(base + "." + std::to_string(f) + ".sfnt", decoded.font.faces[f].sfnt);
            std::printf("%d %s %zu\n", i, std::string(woff2::ErrorCode(decoded.error)).c_str(), decoded.font.faces.size());
        } else {
            woff2::Font font;
            for (std::size_t at = 0; at <= line.size();) {
                const auto end = std::min(line.find('|', at), line.size());
                font.faces.push_back({ReadFile(line.substr(at, end - at))});
                at = end + 1;
            }
            const auto encoded = woff2::Encode(font, {quality});
            if (encoded) WriteFile(base + ".woff2", encoded.bytes);
            std::printf("%d %s %zu\n", i, std::string(woff2::ErrorCode(encoded.error)).c_str(), encoded.bytes.size());
        }
        std::fflush(stdout);
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(woff2::revision).c_str());
            return 0;
        }
    if (argc == 5 && !std::strcmp(argv[1], "--batch")) return Batch(argv[2], argv[3], static_cast<std::uint32_t>(std::stoul(argv[4])));
    try {
        SampleProfile(); RoundTrips(); Glyphs(); GrowingGlyphs(); Collections(); StoredTableLimit(); Rejections(); Boundaries(); Transforms(); Mutations(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("WOFF2 format checks passed: %u\n", checks);
    return 0;
}
