#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

// A minimal workbook writer for the registered samples and the tests. Not a product encoder.
namespace arken::fmt::xls::fixture {
using Buffer = std::vector<std::byte>;
inline void Put(Buffer& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out.push_back(std::byte((value >> (8 * i)) & 0xff));
}
inline void PutDouble(Buffer& out, double value) { Put(out, std::bit_cast<std::uint64_t>(value), 8); }
inline void PutText(Buffer& out, std::string_view text) {
    for (const char c : text) out.push_back(std::byte(static_cast<unsigned char>(c)));
}
inline void PutWide(Buffer& out, std::u16string_view text) {
    for (const char16_t c : text) Put(out, c, 2);
}
inline Buffer Fields(std::initializer_list<std::uint32_t> halves) {
    Buffer out;
    for (const auto value : halves) Put(out, value, 2);
    return out;
}
inline void AddRecord(Buffer& out, std::uint32_t id, const Buffer& data = {}) {
    Put(out, id, 2);
    Put(out, data.size(), 2);
    out.insert(out.end(), data.begin(), data.end());
}
struct Sheet {
    std::string_view name;
    Buffer records;             // without BOF and EOF
    std::uint32_t state = 0;    // 0 visible, 1 hidden, 2 very hidden
    std::uint32_t type = 0;     // 0 worksheet, 1 macro, 2 chart
};
// Globals (BOF, `globals`, BOUNDSHEETs, EOF) and the sheet streams.
inline Buffer Stream(std::uint32_t version, const Buffer& globals, const std::vector<Sheet>& sheets) {
    const bool biff8 = version == 0x0600;
    const auto begin = [&](Buffer& out, std::uint32_t type) {
        auto data = Fields({version, type, 0x0dbb, 0x07cc});
        if (biff8) Put(data, 0x0600000000ull, 8);
        AddRecord(out, 0x809, data);
    };
    Buffer out;
    begin(out, 5);
    out.insert(out.end(), globals.begin(), globals.end());
    std::vector<std::size_t> positions;
    for (const auto& sheet : sheets) {
        Buffer data;
        Put(data, 0, 4);
        Put(data, sheet.state | sheet.type << 8, 2);
        Put(data, sheet.name.size(), 1);
        if (biff8) Put(data, 0, 1);
        PutText(data, sheet.name);
        positions.push_back(out.size() + 4);
        AddRecord(out, 0x85, data);
    }
    AddRecord(out, 0x0a);
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        for (unsigned b = 0; b < 4; ++b) out[positions[i] + b] = std::byte((out.size() >> (8 * b)) & 0xff);
        begin(out, sheets[i].type == 2 ? 0x20 : sheets[i].type == 1 ? 0x40 : 0x10);
        out.insert(out.end(), sheets[i].records.begin(), sheets[i].records.end());
        AddRecord(out, 0x0a);
    }
    return out;
}
// Version 3 compound file with one stream, zero-padded to the 4096 bytes that keep it out of the
// mini stream. One FAT sector: at most 126 sectors of data.
inline Buffer Compound(std::string_view name, Buffer stream) {
    if (stream.size() < 4096) stream.resize(4096);
    const std::size_t sectors = (stream.size() + 511) / 512;
    Buffer out;
    Put(out, 0xe11ab1a1e011cfd0ull, 8);
    out.resize(24);
    for (const std::uint32_t v : {0x3eu, 3u, 0xfffeu, 9u, 6u}) Put(out, v, 2);
    out.resize(44);
    for (const std::uint32_t v : {1u, 1u, 0u, 4096u, 0xfffffffeu, 0u, 0xfffffffeu, 0u, 0u}) Put(out, v, 4);
    while (out.size() < 512) Put(out, 0xffffffffu, 4);
    Put(out, 0xfffffffdu, 4); // sector 0 is the FAT, 1 the directory, 2.. the stream
    Put(out, 0xfffffffeu, 4);
    for (std::size_t i = 0; i < sectors; ++i) Put(out, i + 1 == sectors ? 0xfffffffeu : i + 3, 4);
    while (out.size() < 1024) Put(out, 0xffffffffu, 4);
    const auto entry = [&](std::string_view text, unsigned type, std::uint32_t child, std::uint32_t start, std::size_t size) {
        const auto at = out.size();
        for (const char c : text) Put(out, static_cast<unsigned char>(c), 2);
        out.resize(at + 64);
        Put(out, type ? (text.size() + 1) * 2 : 0, 2);
        Put(out, type | (type ? 0x100u : 0u), 2);
        Put(out, 0xffffffffffffffffull, 8);
        Put(out, child, 4);
        out.resize(at + 116);
        Put(out, start, 4);
        Put(out, size, 8);
    };
    entry("Root Entry", 5, 1, 0xfffffffeu, 0);
    entry(name, 2, 0xffffffffu, 2, stream.size());
    entry("", 0, 0xffffffffu, 0, 0);
    entry("", 0, 0xffffffffu, 0, 0);
    out.insert(out.end(), stream.begin(), stream.end());
    out.resize(1536 + sectors * 512);
    return out;
}
} // namespace arken::fmt::xls::fixture
