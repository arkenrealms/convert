#include "arken_fmt_libarchive_v1/libarchive.hpp"
#include <array>

// Small stored archives assembled field by field, so every format has a sample without a
// writer in the product. All hold docs/hello.txt; formats that have symlinks add "latest".
namespace arken::fmt::libarchive {
namespace {
using Bytes = std::vector<std::byte>;
constexpr std::string_view body = "Hello, archive.\n";
constexpr std::uint32_t modified = 1700000000;      // 2023-11-14T22:13:20Z
constexpr std::uint32_t dosTime = 0x576eb1aa;       // the same instant as a DOS date and time

void Text(Bytes& out, std::string_view text) { for (const char c : text) out.push_back(static_cast<std::byte>(c)); }
void Le(Bytes& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.push_back(static_cast<std::byte>(value >> (8 * i) & 0xff));
}
void Be(Bytes& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = bytes; i-- > 0;) out.push_back(static_cast<std::byte>(value >> (8 * i) & 0xff));
}
void Append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }
std::uint32_t Crc32(const Bytes& bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    return ~crc;
}
std::uint32_t Crc16(std::string_view text) {
    std::uint32_t crc = 0;
    for (const char c : text) {
        crc ^= static_cast<unsigned char>(c);
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (crc & 1 ? 0xa001u : 0);
    }
    return crc;
}
std::string Fixed(std::string_view text, std::size_t width) {
    std::string out(text);
    out.resize(width, ' ');
    return out;
}

Bytes Rar() {
    Bytes out;
    Text(out, std::string_view("Rar!\x1a\x07\x01\x00", 8));
    const auto block = [&](const Bytes& header) {
        Bytes sized;
        Le(sized, header.size(), 1); // every header here is shorter than 128 bytes
        Append(sized, header);
        Le(out, Crc32(sized), 4);
        Append(out, sized);
    };
    Bytes main;
    Le(main, 0x000001, 3); // type 1, no flags, no archive flags
    block(main);
    Bytes content;
    Text(content, body);
    Bytes file;
    Le(file, 0x0202, 2); // file header with a data area
    Le(file, body.size(), 1);
    Le(file, 0x06, 1); // modification time and CRC-32
    Le(file, body.size(), 1);
    Le(file, 0x0283a4, 3); // attributes 0100644, as a variable-length number
    Le(file, modified, 4);
    Le(file, Crc32(content), 4);
    Le(file, 0x0100, 2); // stored; host Unix
    Le(file, 14, 1);
    Text(file, "docs/hello.txt");
    block(file);
    Append(out, content);
    Bytes link;
    Le(link, 0x0302, 2); // file header with an extra area and an empty data area
    Le(link, 19, 1); Le(link, 0, 1);
    Le(link, 0x02, 1); // modification time only
    Le(link, 0, 1);
    Le(link, 0x02c3ff, 3); // attributes 0120777
    Le(link, modified, 4);
    Le(link, 0x0100, 2);
    Le(link, 6, 1);
    Text(link, "latest");
    Le(link, 18, 1);
    Le(link, 0x000105, 3); // redirection record, Unix symlink, no flags
    Le(link, 14, 1);
    Text(link, "docs/hello.txt");
    block(link);
    Bytes end;
    Le(end, 0x000005, 3);
    block(end);
    return out;
}
Bytes Cab() {
    constexpr std::uint32_t folder = 36, files = folder + 8, data = files + 16 + 15, end = data + 8 + body.size();
    Bytes out;
    Text(out, "MSCF");
    Le(out, 0, 4); Le(out, end, 4); Le(out, 0, 4); Le(out, files, 4); Le(out, 0, 4);
    Le(out, 0x0103, 2); Le(out, 1, 2); Le(out, 1, 2); Le(out, 0, 2); Le(out, 0, 2); Le(out, 0, 2);
    Le(out, data, 4); Le(out, 1, 2); Le(out, 0, 2); // one stored data block
    Le(out, body.size(), 4); Le(out, 0, 4); Le(out, 0, 2);
    Le(out, dosTime >> 16, 2); Le(out, dosTime & 0xffff, 2); Le(out, 0x20, 2);
    Text(out, std::string_view("docs\\hello.txt\0", 15));
    Le(out, 0, 4); // no checksum
    Le(out, body.size(), 2); Le(out, body.size(), 2);
    Text(out, body);
    return out;
}
Bytes Lha() { // header level 1 with a directory extension
    Bytes header;
    Text(header, "-lh0-");
    Le(header, body.size() + 8, 4); Le(header, body.size(), 4); Le(header, dosTime, 4);
    Le(header, 0x20, 1); Le(header, 1, 1);
    Le(header, 9, 1); Text(header, "hello.txt");
    Le(header, Crc16(body), 2); Text(header, "M"); Le(header, 8, 2);
    std::uint32_t sum = 0;
    for (const auto b : header) sum += std::to_integer<std::uint32_t>(b);
    Bytes out;
    Le(out, header.size(), 1); Le(out, sum & 0xff, 1);
    Append(out, header);
    Le(out, 2, 1); Text(out, "docs\xff"); Le(out, 0, 2);
    Text(out, body);
    Le(out, 0, 1);
    return out;
}
Bytes Cpio() {
    Bytes out;
    std::uint32_t inode = 0;
    const auto add = [&](std::string_view name, std::uint32_t mode, std::string_view data) {
        const auto hex = [&](std::uint32_t value) {
            for (int shift = 28; shift >= 0; shift -= 4) Text(out, std::string_view("0123456789abcdef").substr(value >> shift & 15, 1));
        };
        Text(out, "070701");
        const bool trailer = name == "TRAILER!!!";
        for (const auto value : std::array<std::uint32_t, 13>{trailer ? 0 : ++inode, mode, 0, 0, 1, trailer ? 0 : modified,
                 static_cast<std::uint32_t>(data.size()), 0, 0, 0, 0, static_cast<std::uint32_t>(name.size() + 1), 0}) hex(value);
        Text(out, name);
        do out.push_back(std::byte{0});
        while (out.size() % 4);
        Text(out, data);
        while (out.size() % 4) out.push_back(std::byte{0});
    };
    add("docs", 0040755, "");
    add("docs/hello.txt", 0100644, body);
    add("latest", 0120777, "docs/hello.txt");
    add("TRAILER!!!", 0, "");
    return out;
}
Bytes Ar() { // GNU long names; ar has no directories in practice, so the name is flat
    Bytes out;
    Text(out, "!<arch>\n");
    Text(out, Fixed("//", 48) + Fixed("28", 10) + "`\n" + "a-longer-member-name.txt/\n\n\n");
    const auto add = [&](std::string_view name) {
        Text(out, Fixed(name, 16) + Fixed("1700000000", 12) + Fixed("0", 6) + Fixed("0", 6) + Fixed("100644", 8)
            + Fixed(std::to_string(body.size()), 10) + "`\n");
        Text(out, body);
    };
    add("hello.txt/");
    add("/0");
    return out;
}
Bytes Iso() { // ISO 9660 level 1: volume descriptor, terminator, path tables, two directories, one file
    constexpr std::size_t sector = 2048, sectors = 24; // libarchive reads no image below 24 sectors
    Bytes out(16 * sector, std::byte{0});
    const auto pad = [&](std::size_t end) { out.resize(end * sector, std::byte{0}); };
    const auto both16 = [](Bytes& to, std::uint32_t value) { Le(to, value, 2); Be(to, value, 2); };
    const auto both32 = [](Bytes& to, std::uint32_t value) { Le(to, value, 4); Be(to, value, 4); };
    const auto record = [&](Bytes& to, std::uint32_t extent, std::uint32_t size, bool directory, std::string_view name) {
        const auto length = 33 + name.size() + (name.size() % 2 ? 0 : 1);
        Le(to, length, 1); Le(to, 0, 1);
        both32(to, extent); both32(to, size);
        for (const int part : {123, 11, 14, 22, 13, 20, 0}) Le(to, static_cast<std::uint64_t>(part), 1);
        Le(to, directory ? 2 : 0, 1); Le(to, 0, 2);
        both16(to, 1);
        Le(to, name.size(), 1); Text(to, name);
        if (name.size() % 2 == 0) Le(to, 0, 1);
    };
    constexpr std::string_view self{"\0", 1}, parent{"\1", 1};
    Le(out, 1, 1); Text(out, "CD001"); Le(out, 1, 1); Le(out, 0, 1);
    Text(out, Fixed("", 32) + Fixed("SAMPLE", 32)); Le(out, 0, 8);
    both32(out, sectors);
    out.resize(out.size() + 32, std::byte{0});
    both16(out, 1); both16(out, 1); both16(out, sector);
    both32(out, 24); // path table size
    Le(out, 18, 4); Le(out, 0, 4); Be(out, 19, 4); Be(out, 0, 4);
    record(out, 20, sector, true, self);
    Text(out, Fixed("", 623));
    for (int i = 0; i < 4; ++i) { Text(out, std::string(16, '0')); Le(out, 0, 1); }
    Le(out, 1, 1);
    pad(17);
    Le(out, 255, 1); Text(out, "CD001"); Le(out, 1, 1);
    pad(18);
    Le(out, 1, 1); Le(out, 0, 1); Le(out, 20, 4); Le(out, 1, 2); Le(out, 0, 2);
    Le(out, 4, 1); Le(out, 0, 1); Le(out, 21, 4); Le(out, 1, 2); Text(out, "DOCS");
    pad(19);
    Le(out, 1, 1); Le(out, 0, 1); Be(out, 20, 4); Be(out, 1, 2); Le(out, 0, 2);
    Le(out, 4, 1); Le(out, 0, 1); Be(out, 21, 4); Be(out, 1, 2); Text(out, "DOCS");
    pad(20);
    record(out, 20, sector, true, self); record(out, 20, sector, true, parent); record(out, 21, sector, true, "DOCS");
    pad(21);
    record(out, 21, sector, true, self); record(out, 20, sector, true, parent);
    record(out, 22, static_cast<std::uint32_t>(body.size()), false, "HELLO.TXT;1");
    pad(22);
    Text(out, body);
    pad(sectors);
    return out;
}
}

std::vector<std::byte> SampleArchive(Format format) {
    switch (format) {
        case Format::rar: return Rar();
        case Format::cab: return Cab();
        case Format::lha: return Lha();
        case Format::cpio: return Cpio();
        case Format::ar: return Ar();
        case Format::iso: return Iso();
    }
    return {};
}
} // namespace arken::fmt::libarchive
