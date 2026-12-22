#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Minimal Mobipocket/KF8 writer for the tests, written from the format description and
// independent of the reader: PalmDB, headers, EXTH, trailing entries, LZ77, HUFF/CDIC, INDX.
namespace build {
inline void P16(std::string& s, std::uint32_t v) { s.push_back(char(v >> 8 & 255)); s.push_back(char(v & 255)); }
inline void P32(std::string& s, std::uint32_t v) { P16(s, v >> 16); P16(s, v & 0xffff); }
inline void Set16(std::string& s, std::size_t at, std::uint32_t v) { s[at] = char(v >> 8 & 255); s[at + 1] = char(v & 255); }
inline void Set32(std::string& s, std::size_t at, std::uint32_t v) { Set16(s, at, v >> 16); Set16(s, at + 2, v & 0xffff); }

inline std::string Palm(const std::string& type, const std::string& name, const std::vector<std::string>& records) {
    std::string out(60, '\0');
    out.replace(0, name.size(), name);
    out += type;
    out.append(8, '\0');
    P16(out, std::uint32_t(records.size()));
    std::uint32_t at = std::uint32_t(78 + 8 * records.size() + 2), uid = 0;
    for (const auto& r : records) { P32(out, at); P32(out, uid++ * 2); at += std::uint32_t(r.size()); }
    out.append(2, '\0');
    for (const auto& r : records) out += r;
    return out;
}

inline std::string Lz77(const std::string& in) {
    std::string out;
    for (std::size_t i = 0; i < in.size();) {
        std::size_t best = 0, distance = 0;
        for (std::size_t d = 1; d <= i && d < 2048; ++d) {
            std::size_t n = 0;
            while (n < 10 && i + n < in.size() && in[i + n] == in[i + n - d]) ++n;
            if (n > best) { best = n; distance = d; }
        }
        const auto c = static_cast<unsigned char>(in[i]);
        if (best >= 3) { P16(out, std::uint32_t(0x8000 | distance << 3 | (best - 3))); i += best; continue; }
        if (c == ' ' && i + 1 < in.size() && in[i + 1] >= 0x40) { out.push_back(char(in[i + 1] ^ 0x80)); i += 2; continue; }
        if (c == 0 || (c >= 9 && c < 0x80)) { out.push_back(char(c)); ++i; continue; }
        std::size_t n = 1;
        while (n < 8 && i + n < in.size() && static_cast<unsigned char>(in[i + n]) >= 0x80) ++n;
        out.push_back(char(n));
        out += in.substr(i, n);
        i += n;
    }
    return out;
}

// Phrases 0..7 have 4-bit codes, phrases 8 + byte have 12-bit codes. Phrase 1 is itself
// coded: phrase 0 followed by two single bytes.
struct Huff {
    std::array<std::string, 8> common{"the ", "the <p", "</p>", "<p>", " and ", "ing ", "\xc3\xa9", "tion"};
    static void Bits(std::string& bits, unsigned index) {
        const unsigned length = index < 8 ? 4 : 12, code = index < 8 ? 15 - index : 2055 - index;
        for (unsigned i = length; i-- > 0;) bits.push_back(char('0' + (code >> i & 1)));
    }
    static std::string Pack(std::string bits) {
        while (bits.size() % 8) bits.push_back('0');
        std::string out;
        for (std::size_t i = 0; i < bits.size(); i += 8) out.push_back(char(std::stoi(bits.substr(i, 8), nullptr, 2)));
        return out;
    }
    [[nodiscard]] std::string Encode(const std::string& in) const {
        std::string bits;
        for (std::size_t i = 0; i < in.size();) {
            unsigned pick = 8u + static_cast<unsigned char>(in[i]);
            std::size_t length = 1;
            for (unsigned k = 0; k < 8; ++k)
                if (common[k].size() > length && in.compare(i, common[k].size(), common[k]) == 0) { pick = k; length = common[k].size(); }
            Bits(bits, pick);
            i += length;
        }
        return Pack(bits);
    }
    [[nodiscard]] std::vector<std::string> Records(bool cyclic = false) const {
        std::string huff("HUFF");
        P32(huff, 24); P32(huff, 24); P32(huff, 24 + 1024); P32(huff, 0); P32(huff, 0);
        for (unsigned b = 0; b < 256; ++b) P32(huff, b >= 128 ? 15u << 8 | 0x80 | 4 : 9);
        for (unsigned n = 1; n <= 32; ++n) {
            P32(huff, n == 12 ? 0 : 1u << (n - 1));
            P32(huff, n == 12 ? 2055 : n == 32 ? 0xffffffffu : (1u << n) - 1);
        }
        std::vector<std::string> phrases;
        for (unsigned k = 0; k < 8; ++k) {
            std::string text = common[k], entry;
            const bool coded = k == 1;
            if (coded) {
                std::string bits;
                Bits(bits, cyclic ? 1 : 0); Bits(bits, 8 + '<'); Bits(bits, 8 + 'p');
                text = Pack(bits);
            }
            P16(entry, std::uint32_t(text.size()) | (coded ? 0 : 0x8000));
            phrases.push_back(entry + text);
        }
        for (unsigned b = 0; b < 256; ++b) { std::string e; P16(e, 0x8001); e.push_back(char(b)); phrases.push_back(e); }
        std::vector<std::string> out{huff};
        for (std::size_t from = 0; from < phrases.size(); from += 256) {
            std::string cdic("CDIC"), body;
            P32(cdic, 16); P32(cdic, std::uint32_t(phrases.size())); P32(cdic, 8);
            const auto n = std::min<std::size_t>(256, phrases.size() - from);
            for (std::size_t i = 0; i < n; ++i) { P16(cdic, std::uint32_t(2 * n + body.size())); body += phrases[from + i]; }
            out.push_back(cdic + body);
        }
        return out;
    }
};

inline std::string Varint(std::uint32_t v) {
    std::string out(1, char((v & 127) | 128));
    while (v >>= 7) out.insert(out.begin(), char(v & 127));
    return out;
}
using Tags = std::vector<std::array<int, 4>>;
struct Entry { std::string name; int control; std::vector<std::uint32_t> values; };
inline std::vector<std::string> Index(const Tags& tags, const std::vector<Entry>& entries, std::size_t perRecord = 1000) {
    std::vector<std::string> data;
    for (std::size_t from = 0; from < entries.size(); from += perRecord) {
        std::string record("INDX");
        record.resize(192, '\0');
        Set32(record, 4, 192);
        std::string offsets("IDXT");
        std::uint32_t n = 0;
        for (std::size_t i = from; i < entries.size() && i < from + perRecord; ++i, ++n) {
            P16(offsets, std::uint32_t(record.size()));
            record.push_back(char(entries[i].name.size()));
            record += entries[i].name;
            record.push_back(char(entries[i].control));
            for (const auto v : entries[i].values) record += Varint(v);
        }
        while (record.size() % 4) record.push_back('\0');
        Set32(record, 20, std::uint32_t(record.size()));
        Set32(record, 24, n);
        data.push_back(record + offsets);
    }
    std::string main("INDX");
    main.resize(192, '\0');
    Set32(main, 4, 192);
    Set32(main, 24, std::uint32_t(data.size()));
    Set32(main, 28, 65001);
    Set32(main, 36, std::uint32_t(entries.size()));
    main += "TAGX";
    P32(main, std::uint32_t(12 + 4 * tags.size()));
    P32(main, 1);
    for (const auto& t : tags) for (const int v : t) main.push_back(char(v));
    data.insert(data.begin(), main);
    return data;
}

struct KfFile { std::string skeleton; std::vector<std::pair<std::uint32_t, std::string>> fragments; }; // insertion offset in the growing file, text
struct Book {
    std::string type = "BOOKMOBI", name = "Palm_Name", title = "Sample";
    int compression = 2, encryption = 0;
    std::uint32_t codepage = 1252, version = 6, flags = 3, headerLength = 232;
    std::size_t recordSize = 4096;
    std::vector<std::pair<std::uint32_t, std::string>> exth;
    std::string text;
    std::vector<KfFile> files;          // KF8: replaces text.
    std::vector<std::string> flows;     // KF8: further flows behind the first.
    std::vector<std::string> resources;
    bool cyclicPhrase = false;
};
inline std::string Trailing(const std::string& all, std::size_t end, std::uint32_t flags, std::uint32_t codepage) {
    std::string out;
    if (flags & 1) { // Bytes of a character cut by the record end.
        std::string rest;
        if (codepage == 65001)
            while (end + rest.size() < all.size() && rest.size() < 3 && (static_cast<unsigned char>(all[end + rest.size()]) & 0xc0) == 0x80) rest.push_back(all[end + rest.size()]);
        out += rest + char(rest.size());
    }
    for (std::uint32_t bit = 15; bit > 0; --bit) // Stripped from bit 1 upwards, so bit 1 is outermost.
        if (flags >> bit & 1) out += std::string("\x01\x02") + char(0x83);
    return out;
}
inline std::vector<std::string> Part(const Book& b) {
    std::string text = b.text;
    std::vector<Entry> skeletons, fragments;
    std::string fdst("FDST");
    if (!b.files.empty()) {
        text.clear();
        int n = 0;
        for (const auto& f : b.files) {
            const auto start = std::uint32_t(text.size()), length = std::uint32_t(f.skeleton.size()), count = std::uint32_t(f.fragments.size());
            char name[32];
            std::snprintf(name, sizeof name, "SKEL%010d", n);
            skeletons.push_back({name, 0x0a, {count, count, start, length, start, length}});
            text += f.skeleton;
            std::uint32_t inside = 0;
            for (const auto& [at, piece] : f.fragments) {
                std::snprintf(name, sizeof name, "%010u", start + at);
                fragments.push_back({name, 0x0f, {0, std::uint32_t(n), std::uint32_t(fragments.size()), inside, std::uint32_t(piece.size())}});
                inside += std::uint32_t(piece.size());
                text += piece;
            }
            ++n;
        }
        P32(fdst, 12); P32(fdst, std::uint32_t(1 + b.flows.size()));
        P32(fdst, 0); P32(fdst, std::uint32_t(text.size()));
        for (const auto& flow : b.flows) { P32(fdst, std::uint32_t(text.size())); text += flow; P32(fdst, std::uint32_t(text.size())); }
    }
    std::vector<std::string> records{""};
    const Huff huff;
    for (std::size_t p = 0; p < text.size(); p += b.recordSize) {
        const auto piece = text.substr(p, b.recordSize);
        records.push_back((b.compression == 1 ? piece : b.compression == 2 ? Lz77(piece) : huff.Encode(piece))
            + Trailing(text, std::min(text.size(), p + b.recordSize), b.type == "BOOKMOBI" && b.version >= 5 ? b.flags : 0, b.codepage));
    }
    const auto textRecords = records.size() - 1;
    std::string h;
    P16(h, std::uint32_t(b.compression)); P16(h, 0); P32(h, std::uint32_t(text.size())); P16(h, std::uint32_t(textRecords)); P16(h, std::uint32_t(b.recordSize));
    P16(h, std::uint32_t(b.encryption)); P16(h, 0);
    if (b.type == "BOOKMOBI") {
        h += "MOBI";
        h.resize(16 + b.headerLength, '\0');
        Set32(h, 20, b.headerLength); Set32(h, 24, 2); Set32(h, 28, b.codepage); Set32(h, 36, b.version);
        for (std::size_t at = 40; at < 80; at += 4) Set32(h, at, 0xffffffffu);
        if (b.compression == 17480) {
            Set32(h, 112, std::uint32_t(records.size()));
            const auto extra = huff.Records(b.cyclicPhrase);
            Set32(h, 116, std::uint32_t(extra.size()));
            records.insert(records.end(), extra.begin(), extra.end());
        }
        if (b.headerLength >= 228) Set32(h, 240, b.flags);
        if (b.headerLength >= 248) {
            for (std::size_t at = 192; at < 200; at += 4) Set32(h, at, 0xffffffffu);
            for (std::size_t at = 244; at < 16 + b.headerLength; at += 4) Set32(h, at, 0xffffffffu);
        }
        if (!b.files.empty()) {
            const auto add = [&](std::size_t field, const std::vector<std::string>& extra) {
                Set32(h, field, std::uint32_t(records.size()));
                records.insert(records.end(), extra.begin(), extra.end());
            };
            if (!fragments.empty()) add(248, Index({{2, 1, 1, 0}, {3, 1, 2, 0}, {4, 1, 4, 0}, {6, 2, 8, 0}, {0, 0, 0, 1}}, fragments, 2));
            add(252, Index({{1, 1, 3, 0}, {6, 2, 12, 0}, {0, 0, 0, 1}}, skeletons));
            add(192, {fdst});
            Set32(h, 196, std::uint32_t(1 + b.flows.size()));
        }
        if (!b.exth.empty()) {
            Set32(h, 128, 0x40);
            std::string items;
            for (const auto& [t, v] : b.exth) { P32(items, t); P32(items, std::uint32_t(v.size() + 8)); items += v; }
            h += "EXTH"; P32(h, std::uint32_t(12 + items.size())); P32(h, std::uint32_t(b.exth.size())); h += items;
            while (h.size() % 4) h.push_back('\0');
        }
        Set32(h, 84, std::uint32_t(h.size())); Set32(h, 88, std::uint32_t(b.title.size()));
        h += b.title + std::string(2, '\0');
    }
    records[0] = h;
    records.insert(records.end(), b.resources.begin(), b.resources.end());
    return records;
}
inline const std::string eof("\xe9\x8e\r\n", 4);
inline std::string File(const Book& b) {
    auto records = Part(b);
    if (b.type == "BOOKMOBI") records.push_back(eof);
    return Palm(b.type, b.name, records);
}
inline std::string Joint(const Book& old, const Book& kf8) {
    auto records = Part(old);
    records.push_back("BOUNDARY");
    const auto more = Part(kf8);
    records.insert(records.end(), more.begin(), more.end());
    records.push_back(eof);
    return Palm("BOOKMOBI", old.name, records);
}
} // namespace build
