#include "samples.hpp"
#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::hwp::samples {
void Put(Buffer& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.push_back(static_cast<std::byte>(i < 8 ? (value >> (8 * i)) & 0xff : 0));
}
void PutUtf16(Buffer& out, std::u16string_view text) {
    for (const auto unit : text) Put(out, unit, 2);
}
void PutRecord(Buffer& out, std::uint32_t tag, std::uint32_t level, const Buffer& data) {
    const bool extended = data.size() >= 0xfff;
    Put(out, tag | (level << 10) | ((extended ? 0xfffu : static_cast<std::uint32_t>(data.size())) << 20), 4);
    if (extended) Put(out, data.size(), 4);
    out.insert(out.end(), data.begin(), data.end());
}
Buffer Deflate(const Buffer& data, bool trailer) {
    Buffer out;
    std::uint32_t bits = 0, count = 0;
    const auto put = [&](std::uint32_t value, unsigned width) {
        bits |= value << count;
        count += width;
        while (count >= 8) {
            out.push_back(static_cast<std::byte>(bits & 0xff));
            bits >>= 8;
            count -= 8;
        }
    };
    const auto code = [&](std::uint32_t value, unsigned width) { // Huffman codes go most significant bit first
        std::uint32_t reversed = 0;
        for (unsigned i = 0; i < width; ++i) reversed |= ((value >> i) & 1) << (width - 1 - i);
        put(reversed, width);
    };
    put(1, 1);
    put(1, 2);
    for (std::size_t i = 0; i < data.size();) {
        std::size_t run = 0;
        while (i && run < 258 && i + run < data.size() && data[i + run] == data[i - 1]) ++run;
        if (run == 258) { // length 258 (symbol 285), distance 1
            code(0xc0 + 285 - 280, 8);
            code(0, 5);
            i += 258;
            continue;
        }
        const auto value = std::to_integer<std::uint32_t>(data[i++]);
        if (value < 144) code(0x30 + value, 8);
        else code(0x190 + value - 144, 9);
    }
    code(0, 7);
    if (count) put(0, 8 - count);
    if (trailer) {
        Put(out, detail::Crc32(data), 4);
        Put(out, data.size(), 4);
    }
    return out;
}

Buffer BuildHwp(const Hwp& document) {
    constexpr std::size_t sector = 512, mini = 64;
    constexpr std::uint32_t end = 0xfffffffeu, none = 0xffffffffu;
    struct Entry {
        std::u16string name;
        std::uint32_t type = 2, right = none, child = none, start = end;
        Buffer data;
    };
    const auto stored = [&](const Buffer& data) { return (document.flags & 1) && !document.prepared ? Deflate(data, true) : data; };
    Buffer header;
    for (const char c : std::string_view("HWP Document File")) header.push_back(static_cast<std::byte>(c));
    header.resize(32);
    Put(header, document.version, 4);
    Put(header, document.flags, 4);
    header.resize(256);
    Buffer preview;
    PutUtf16(preview, document.preview);

    std::vector<Entry> entries;
    entries.push_back({u"Root Entry", 5, none, 1, end, {}});
    entries.push_back({u"DocInfo", 2, 2, none, end, stored(document.documentInfo)});
    entries.push_back({u"PrvText", 2, 3, none, end, preview});
    entries.push_back({u"BodyText", 1, 4, document.sections.empty() ? none : 5, 0, {}});
    entries.push_back({u"FileHeader", 2, none, none, end, header});
    for (std::size_t i = 0; i < document.sections.size(); ++i) {
        std::u16string name = u"Section";
        for (const char c : std::to_string(i)) name.push_back(static_cast<char16_t>(c));
        const bool last = i + 1 == document.sections.size();
        entries.push_back({name, 2, last ? none : static_cast<std::uint32_t>(entries.size() + 1), none, end, stored(document.sections[i])});
    }

    Buffer body, miniStream;
    std::vector<std::uint32_t> fat, miniFat;
    const auto place = [&](const Buffer& data, Buffer& target, std::vector<std::uint32_t>& table, std::size_t unit) {
        if (data.empty()) return end;
        const auto start = static_cast<std::uint32_t>(table.size());
        const auto count = (data.size() + unit - 1) / unit;
        for (std::size_t i = 0; i < count; ++i) table.push_back(i + 1 == count ? end : static_cast<std::uint32_t>(table.size() + 1));
        target.insert(target.end(), data.begin(), data.end());
        target.resize(table.size() * unit);
        return start;
    };
    for (std::size_t i = 1; i < entries.size(); ++i) {
        auto& entry = entries[i];
        if (entry.type != 2) continue;
        entry.start = entry.data.size() < 4096 ? place(entry.data, miniStream, miniFat, mini) : place(entry.data, body, fat, sector);
    }
    entries[0].start = place(miniStream, body, fat, sector);
    Buffer miniTable;
    for (const auto next : miniFat) Put(miniTable, next, 4);
    while (miniTable.size() % sector) Put(miniTable, none, 4);
    const auto miniSectors = miniTable.size() / sector;
    const auto miniStart = place(miniTable, body, fat, sector);

    Buffer directory;
    for (const auto& entry : entries) {
        const auto at = directory.size();
        PutUtf16(directory, entry.name);
        directory.resize(at + 64);
        Put(directory, (entry.name.size() + 1) * 2, 2);
        Put(directory, entry.type, 1);
        Put(directory, 1, 1);
        Put(directory, none, 4);
        Put(directory, entry.right, 4);
        Put(directory, entry.child, 4);
        directory.resize(at + 116);
        Put(directory, entry.start, 4);
        Put(directory, entry.type == 5 ? miniStream.size() : entry.data.size(), 8);
    }
    while (directory.size() % sector) {
        const auto at = directory.size();
        directory.resize(at + 68);
        for (int i = 0; i < 3; ++i) Put(directory, none, 4);
        directory.resize(at + 128);
    }
    const auto directoryStart = place(directory, body, fat, sector);
    std::size_t fatSectors = 1;
    while (fatSectors * 128 < fat.size() + fatSectors) ++fatSectors;
    const auto fatStart = fat.size();
    fat.insert(fat.end(), fatSectors, 0xfffffffdu);
    fat.resize(fatSectors * 128, none);
    for (const auto next : fat) Put(body, next, 4);

    Buffer out;
    Put(out, 0xe11ab1a1e011cfd0ull, 8);
    out.resize(24);
    Put(out, 0x3e, 2);
    Put(out, 3, 2);
    Put(out, 0xfffe, 2);
    Put(out, 9, 2);
    Put(out, 6, 2);
    out.resize(44);
    Put(out, fatSectors, 4);
    Put(out, directoryStart, 4);
    Put(out, 0, 4);
    Put(out, 4096, 4);
    Put(out, miniStart, 4);
    Put(out, miniSectors, 4);
    Put(out, end, 4);
    Put(out, 0, 4);
    for (std::size_t i = 0; i < 109; ++i) Put(out, i < fatSectors ? fatStart + i : none, 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Buffer DocumentInfo(std::uint32_t sections) {
    Buffer out, data;
    Put(data, sections, 2);
    data.resize(26);
    PutRecord(out, 0x10, 0, data);
    for (const std::uint32_t attributes : {0u, 2u}) {
        data.assign(46, std::byte{0});
        Put(data, attributes, 4);
        data.resize(72);
        PutRecord(out, 0x15, 1, data);
    }
    for (const std::uint32_t attributes : {0u, (1u << 23) | (1u << 25), 2u << 23, 3u << 23}) {
        data.clear();
        Put(data, attributes, 4);
        data.resize(54);
        PutRecord(out, 0x19, 1, data);
    }
    for (const auto& [name, english] : {std::pair(std::u16string_view(u"\ubc14\ud0d5\uae00"), std::u16string_view(u"Normal")),
                                        std::pair(std::u16string_view(u"\uac1c\uc694 1"), std::u16string_view(u"Outline 1"))}) {
        data.clear();
        Put(data, name.size(), 2);
        PutUtf16(data, name);
        Put(data, english.size(), 2);
        PutUtf16(data, english);
        data.resize(data.size() + 10);
        PutRecord(out, 0x1a, 1, data);
    }
    return out;
}
void PutParagraph(Buffer& out, std::uint32_t level, std::u16string_view text, std::uint32_t shape, std::uint32_t style,
                  std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> characterShapes) {
    Buffer data;
    Put(data, (text.size() + 1) | 0x80000000u, 4);
    Put(data, 0, 4);
    Put(data, shape, 2);
    Put(data, style, 1);
    Put(data, 0, 1);
    Put(data, characterShapes.size(), 2);
    data.resize(24);
    PutRecord(out, 0x42, level, data);
    if (!text.empty()) {
        data.clear();
        PutUtf16(data, text);
        Put(data, 13, 2);
        PutRecord(out, 0x43, level + 1, data);
    }
    data.clear();
    for (const auto& [position, id] : characterShapes) {
        Put(data, position, 4);
        Put(data, id, 4);
    }
    PutRecord(out, 0x44, level + 1, data);
}
std::u16string Control(char16_t code, std::string_view id) {
    const auto at = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(id[i])); };
    std::u16string out(8, u'\0');
    out[0] = out[7] = code;
    if (id.size() == 4) {
        out[1] = static_cast<char16_t>(at(3) | (at(2) << 8));
        out[2] = static_cast<char16_t>(at(1) | (at(0) << 8));
    }
    return out;
}
Buffer ControlId(std::string_view id) {
    Buffer out;
    for (std::size_t i = 4; i--;) out.push_back(static_cast<std::byte>(id[i]));
    return out;
}

Buffer HwpSample() {
    Hwp document;
    document.documentInfo = DocumentInfo(1);
    document.preview = u"\ud55c\uae00 sample\r\nName\r\n";
    Buffer section, data;
    PutParagraph(section, 0, u"\ud55c\uae00 sample", 0, 1);
    PutParagraph(section, 0, u"Plain and bold text", 0, 0, {{0, 0}, {10, 1}, {14, 0}});
    PutParagraph(section, 0, Control(11, "tbl "));
    PutRecord(section, 0x47, 1, ControlId("tbl "));
    Put(data, 0, 4);
    Put(data, 1, 2);
    Put(data, 2, 2);
    data.resize(22);
    PutRecord(section, 0x4d, 2, data);
    const std::u16string_view cells[] = {u"Name", u"\uac12"};
    for (std::uint32_t column = 0; column < 2; ++column) {
        data.clear();
        Put(data, 1, 4);
        Put(data, 0, 4);
        Put(data, column, 2);
        Put(data, 0, 2);
        Put(data, 1, 2);
        Put(data, 1, 2);
        data.resize(47);
        PutRecord(section, 0x48, 2, data);
        PutParagraph(section, 2, cells[column]);
    }
    document.sections.push_back(section);
    return BuildHwp(document);
}

Buffer BuildZip(const std::vector<Member>& members) {
    Buffer out, directory;
    const auto append = [](Buffer& target, std::string_view text) {
        for (const char c : text) target.push_back(static_cast<std::byte>(c));
    };
    for (const auto& member : members) {
        Buffer content;
        append(content, member.content);
        const auto body = member.deflate ? Deflate(content, false) : content;
        const auto offset = out.size();
        const auto common = [&](Buffer& target) {
            Put(target, 20, 2);
            Put(target, 0, 2);
            Put(target, member.deflate ? 8 : 0, 2);
            Put(target, 0x00210000u, 4); // 1980-01-01
            Put(target, detail::Crc32(content), 4);
            Put(target, body.size(), 4);
            Put(target, content.size(), 4);
            Put(target, member.name.size(), 2);
            Put(target, 0, 2);
        };
        Put(out, 0x04034b50, 4);
        common(out);
        append(out, member.name);
        out.insert(out.end(), body.begin(), body.end());
        Put(directory, 0x02014b50, 4);
        Put(directory, 20, 2);
        common(directory);
        Put(directory, 0, 10); // comment length, disk, attributes
        Put(directory, offset, 4);
        append(directory, member.name);
    }
    const auto start = out.size();
    out.insert(out.end(), directory.begin(), directory.end());
    Put(out, 0x06054b50, 4);
    Put(out, 0, 4);
    Put(out, members.size(), 2);
    Put(out, members.size(), 2);
    Put(out, directory.size(), 4);
    Put(out, start, 4);
    Put(out, 0, 2);
    return out;
}
std::vector<Member> HwpxMembers(std::string_view sectionBody) {
    const std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\" ?>";
    std::vector<Member> members;
    members.push_back({"mimetype", "application/hwp+zip", false});
    members.push_back({"Contents/header.xml", xml +
        "<hh:head xmlns:hh=\"http://www.hancom.co.kr/hwpml/2011/head\" version=\"1.4\" secCnt=\"1\"><hh:refList>"
        "<hh:charProperties itemCnt=\"2\"><hh:charPr id=\"0\" height=\"1000\"/><hh:charPr id=\"1\" height=\"1000\"><hh:bold/></hh:charPr></hh:charProperties>"
        "<hh:paraProperties itemCnt=\"4\"><hh:paraPr id=\"0\"><hh:heading type=\"NONE\" idRef=\"0\" level=\"0\"/></hh:paraPr>"
        "<hh:paraPr id=\"1\"><hh:heading type=\"OUTLINE\" idRef=\"0\" level=\"1\"/></hh:paraPr>"
        "<hh:paraPr id=\"2\"><hh:heading type=\"NUMBER\" idRef=\"1\" level=\"0\"/></hh:paraPr>"
        "<hh:paraPr id=\"3\"><hh:heading type=\"BULLET\" idRef=\"1\" level=\"0\"/></hh:paraPr></hh:paraProperties>"
        "<hh:styles itemCnt=\"2\"><hh:style id=\"0\" type=\"PARA\" name=\"\xeb\xb0\x94\xed\x83\x95\xea\xb8\x80\" engName=\"Normal\"/>"
        "<hh:style id=\"1\" type=\"PARA\" name=\"\xea\xb0\x9c\xec\x9a\x94 1\" engName=\"Outline 1\"/></hh:styles></hh:refList></hh:head>"});
    members.push_back({"Contents/section0.xml", xml +
        "<hs:sec xmlns:hs=\"http://www.hancom.co.kr/hwpml/2011/section\" xmlns:hp=\"http://www.hancom.co.kr/hwpml/2011/paragraph\">" +
        std::string(sectionBody) + "</hs:sec>"});
    members.push_back({"Contents/content.hpf", xml +
        "<opf:package xmlns:opf=\"http://www.idpf.org/2007/opf/\"><opf:manifest>"
        "<opf:item id=\"header\" href=\"Contents/header.xml\" media-type=\"application/xml\"/>"
        "<opf:item id=\"section0\" href=\"Contents/section0.xml\" media-type=\"application/xml\"/></opf:manifest>"
        "<opf:spine><opf:itemref idref=\"header\"/><opf:itemref idref=\"section0\"/></opf:spine></opf:package>"});
    return members;
}
Buffer HwpxSample() {
    return BuildZip(HwpxMembers(
        "<hp:p id=\"0\" paraPrIDRef=\"0\" styleIDRef=\"1\"><hp:run charPrIDRef=\"0\"><hp:t>\xed\x95\x9c\xea\xb8\x80 sample</hp:t></hp:run></hp:p>"
        "<hp:p id=\"1\" paraPrIDRef=\"0\" styleIDRef=\"0\"><hp:run charPrIDRef=\"0\"><hp:t>Plain and </hp:t></hp:run>"
        "<hp:run charPrIDRef=\"1\"><hp:t>bold</hp:t></hp:run><hp:run charPrIDRef=\"0\"><hp:t> text</hp:t></hp:run></hp:p>"
        "<hp:p id=\"2\" paraPrIDRef=\"0\" styleIDRef=\"0\"><hp:run charPrIDRef=\"0\"><hp:tbl rowCnt=\"1\" colCnt=\"2\"><hp:tr>"
        "<hp:tc><hp:subList><hp:p paraPrIDRef=\"0\" styleIDRef=\"0\"><hp:run charPrIDRef=\"0\"><hp:t>Name</hp:t></hp:run></hp:p></hp:subList>"
        "<hp:cellAddr colAddr=\"0\" rowAddr=\"0\"/><hp:cellSpan colSpan=\"1\" rowSpan=\"1\"/></hp:tc>"
        "<hp:tc><hp:subList><hp:p paraPrIDRef=\"0\" styleIDRef=\"0\"><hp:run charPrIDRef=\"0\"><hp:t>\xea\xb0\x92</hp:t></hp:run></hp:p></hp:subList>"
        "<hp:cellAddr colAddr=\"1\" rowAddr=\"0\"/><hp:cellSpan colSpan=\"1\" rowSpan=\"1\"/></hp:tc>"
        "</hp:tr></hp:tbl></hp:run></hp:p>"));
}
} // namespace arken::fmt::hwp::samples
