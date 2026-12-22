#include "detail.hpp"

// PalmDB record table, PalmDOC/MOBI/EXTH headers and text encodings.
namespace arken::fmt::mobi::detail {
Database ReadDatabase(std::string_view source) {
    const auto starts = [&](std::string_view magic) { return source.substr(0, magic.size()) == magic; };
    Database db;
    if (source.size() >= 68) db.type = source.substr(60, 8);
    if (db.type != "BOOKMOBI" && !EqualsNoCase(db.type, "TEXtREAd")) {
        // Only now: a PalmDB starts with its name, which may well be "CONTACT".
        if (starts("TPZ")) Fail(Error::unsupported_topaz);
        if (starts("CONT") || starts("\xeaKFXION") || starts("\xea" "DRMION\xee")) Fail(Error::unsupported_kfx);
        for (const std::string_view other : {"PNRdPPrs", "PDctPPrs", "zTXTGPlm", "TlDcTlPt", "ToGoToGo", "DataPlkr", "SDocSilX", "BVokBDIC"})
            if (db.type == other) Fail(Error::unsupported_ereader);
        Fail(Error::wrong_magic);
    }
    if (source.size() < 78) Fail(Error::truncated);
    const auto name = source.substr(0, 32);
    db.name = std::string(name.substr(0, name.find('\0')));
    const std::size_t count = Be16(source, 76, Error::truncated);
    if (count == 0) Fail(Error::invalid_container);
    const std::size_t table = 78 + 8 * count;
    if (table > source.size()) Fail(Error::truncated);
    db.records.reserve(count);
    std::size_t start = Be32(source, 78, Error::truncated);
    if (start < table) Fail(Error::invalid_container);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t end = i + 1 < count ? Be32(source, 78 + 8 * (i + 1), Error::truncated) : source.size();
        if (start > source.size() || end > source.size()) Fail(Error::truncated);
        if (end < start) Fail(Error::invalid_container);
        db.records.push_back(source.substr(start, end - start));
        start = end;
    }
    // Every MOBI writer ends with a four-byte end-of-file record; a shorter last record
    // means that the file was cut inside it.
    if (db.records.back().empty() || (db.type == "BOOKMOBI" && db.records.back().size() < 4)) Fail(Error::truncated);
    return db;
}

namespace {
void ReadExth(std::string_view record, std::size_t at, Header& header) {
    constexpr auto bad = Error::invalid_header;
    if (Slice(record, at, 4, bad) != "EXTH") Fail(bad);
    const std::uint32_t count = Be32(record, at + 8, bad);
    std::size_t p = at + 12;
    if (count > (record.size() - p) / 8) Fail(bad);
    header.hasExth = true;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto type = Be32(record, p, bad), length = Be32(record, p + 4, bad);
        if (length < 8) Fail(bad);
        const auto value = Slice(record, p + 8, length - 8, bad);
        // 100 author, 101 publisher, 103 description, 104 ISBN, 106 date, 121 KF8 boundary, 503 title, 524 language.
        if (type == 100 || type == 101 || type == 103 || type == 104 || type == 106 || type == 121 || type == 503 || type == 524)
            header.exth.entries.emplace_back(type, std::string(value));
        p += length;
    }
}
}

Header ReadHeader(const Database& db, std::size_t base) {
    constexpr auto bad = Error::invalid_header;
    if (base >= db.records.size()) Fail(bad);
    const auto record = db.records[base];
    Header h;
    h.base = base;
    const auto compression = Be16(record, 0, bad);
    h.textLength = Be32(record, 4, bad);
    h.textRecords = Be16(record, 8, bad);
    const auto encryption = Be16(record, 12, bad);
    h.mobi = record.size() >= 24 && record.substr(16, 4) == "MOBI";
    if (db.type == "BOOKMOBI" && !h.mobi) Fail(bad);
    // PalmDOC without a MOBI header keeps a reading position here instead.
    if (encryption != 0 && (h.mobi || encryption <= 2)) Fail(Error::drm);
    switch (compression) {
        case 1: h.compression = Compression::stored; break;
        case 2: h.compression = Compression::lz77; break;
        case 17480: h.compression = Compression::huff; break;
        default: Fail(Error::unsupported_compression);
    }
    if (h.textRecords == 0 || h.textRecords >= db.records.size() - base) Fail(bad);
    if (!h.mobi) {
        if (h.compression == Compression::huff) Fail(Error::unsupported_compression);
        return h;
    }
    const std::uint64_t length = Be32(record, 20, bad), end = 16 + length;
    if (length < 24 || end > record.size()) Fail(bad);
    const auto field = [&](std::size_t at, std::uint32_t absent) { return at + 4 <= end ? Be32(record, at, bad) : absent; };
    h.type = field(24, 0);
    h.codepage = field(28, 0);
    h.version = field(36, 0);
    if (h.codepage != 1252 && h.codepage != 65001) Fail(Error::unsupported_encoding);
    h.orthographic = field(40, none32);
    const auto nameAt = field(84, 0), nameLength = field(88, 0);
    if (nameAt && nameLength) {
        if (nameLength > 65536) Fail(bad);
        h.fullName = std::string(Slice(record, nameAt, nameLength, bad));
    }
    if (h.compression == Compression::huff) {
        h.huffRecord = field(112, none32);
        h.huffCount = field(116, 0);
    }
    // The flags exist from header length 228 on and are meaningful from version 5 on.
    if (length >= 228 && h.version >= 5) h.extraFlags = Be16(record, 242, bad);
    if (h.version == 8) {
        h.fdst = field(192, none32);
        h.flows = field(196, 0);
        h.fragment = field(248, none32);
        h.skeleton = field(252, none32);
    }
    if (field(128, 0) & 0x40) ReadExth(record, static_cast<std::size_t>(end), h);
    return h;
}

void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 63)); }
    else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
    else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 63)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
}

std::string ToUtf8(std::string_view raw, std::uint32_t codepage, CharacterCounts& counts) {
    static constexpr std::uint16_t high[32] = {0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
        0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        const auto b = U8(raw, i);
        if (b < 0x80) {
            if (b == '\r') { // Line ends become LF.
                if (i + 1 == raw.size() || raw[i + 1] != '\n') out.push_back('\n');
                ++i;
                continue;
            }
            if ((b < 0x20 && b != '\t' && b != '\n') || b == 0x7f) ++counts.controls;
            else out.push_back(raw[i]);
            ++i;
            continue;
        }
        if (codepage == 1252) {
            const std::uint32_t c = b < 0xa0 ? high[b - 0x80] : b;
            if (!c) ++counts.replaced;
            AppendUtf8(out, c ? c : 0xfffd);
            ++i;
            continue;
        }
        const std::size_t length = b >= 0xc2 && b <= 0xdf ? 2 : b >= 0xe0 && b <= 0xef ? 3 : b >= 0xf0 && b <= 0xf4 ? 4 : 0;
        std::size_t good = length ? 1 : 0;
        while (good && good < length && i + good < raw.size()) {
            const auto t = U8(raw, i + good);
            std::uint32_t low = 0x80, top = 0xbf;
            if (good == 1) {
                if (b == 0xe0) low = 0xa0;
                if (b == 0xed) top = 0x9f;
                if (b == 0xf0) low = 0x90;
                if (b == 0xf4) top = 0x8f;
            }
            if (t < low || t > top) break;
            ++good;
        }
        if (length && good == length) {
            out.append(raw.substr(i, length));
            i += length;
        } else {
            ++counts.replaced;
            AppendUtf8(out, 0xfffd);
            i += good ? good : 1;
        }
    }
    return out;
}
} // namespace arken::fmt::mobi::detail
