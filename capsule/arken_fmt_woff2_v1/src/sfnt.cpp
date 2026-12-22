#include "sfnt.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::woff2::sfnt {
const Table* Face::find(std::uint32_t tag) const noexcept {
    const auto it = std::lower_bound(tables.begin(), tables.end(), tag, [](const Table& t, std::uint32_t v) { return t.tag < v; });
    return it != tables.end() && it->tag == tag ? &*it : nullptr;
}
Table* Face::find(std::uint32_t tag) noexcept { return const_cast<Table*>(static_cast<const Face*>(this)->find(tag)); }

bool SupportedFlavor(std::uint32_t flavor) noexcept {
    return flavor == 0x00010000u || flavor == Tag('O','T','T','O') || flavor == Tag('t','r','u','e');
}
bool PrintableTag(std::uint32_t tag) noexcept {
    for (int shift = 24; shift >= 0; shift -= 8) {
        const auto c = (tag >> shift) & 0xff;
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}

Error Parse(Bytes file, std::size_t offset, const Limits& limits, Face& out) {
    out.tables.clear();
    if (offset > file.size() || file.size() - offset < 12) return Error::invalid_sfnt;
    out.flavor = Be32(file, offset);
    if (!SupportedFlavor(out.flavor)) return Error::unsupported_flavor;
    const std::size_t count = Be16(file, offset + 4);
    if (count == 0) return Error::invalid_sfnt;
    if (count > limits.maximumTables) return Error::table_limit;
    if ((file.size() - offset - 12) / 16 < count) return Error::invalid_sfnt;
    out.tables.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = offset + 12 + 16 * i;
        const std::uint32_t tag = Be32(file, at), start = Be32(file, at + 8), length = Be32(file, at + 12);
        if (!PrintableTag(tag)) return Error::invalid_sfnt;
        if (start > file.size() || length > file.size() - start) return Error::invalid_sfnt;
        if (length && start < offset + 12) return Error::invalid_sfnt; // inside a header
        out.tables.push_back(Table{tag, file.subspan(start, length)});
    }
    std::sort(out.tables.begin(), out.tables.end(), [](const Table& a, const Table& b) { return a.tag < b.tag; });
    for (std::size_t i = 1; i < out.tables.size(); ++i)
        if (out.tables[i].tag == out.tables[i - 1].tag) return Error::invalid_sfnt;
    return Error::none;
}

Error Check(const Face& face) noexcept {
    const auto* head = face.find(headTag);
    const auto* maxp = face.find(maxpTag);
    const auto* hhea = face.find(hheaTag);
    const auto* hmtx = face.find(hmtxTag);
    if (!head || !maxp || !hhea || !hmtx || !face.find(cmapTag)) return Error::missing_table;
    const auto* glyf = face.find(glyfTag);
    const auto* loca = face.find(locaTag);
    if ((glyf == nullptr) != (loca == nullptr)) return Error::missing_table;
    // Outlines, or the strikes of a bitmap-only font.
    if (!glyf && !face.find(Tag('C','F','F',' ')) && !face.find(Tag('C','F','F','2')) && !face.find(Tag('C','B','D','T'))
        && !face.find(Tag('E','B','D','T')) && !face.find(Tag('s','b','i','x')) && !face.find(Tag('b','d','a','t')))
        return Error::missing_table;
    if (head->data.size() < 54 || Be32(head->data, 12) != 0x5F0F3CF5u) return Error::invalid_head;
    if (maxp->data.size() < 6) return Error::invalid_maxp;
    const std::uint64_t glyphs = Be16(maxp->data, 4);
    if (glyphs == 0) return Error::invalid_maxp;
    if (hhea->data.size() < 36) return Error::invalid_hmtx;
    const std::uint64_t metrics = Be16(hhea->data, 34);
    if (metrics == 0 || metrics > glyphs) return Error::invalid_hmtx;
    if (hmtx->data.size() < 4 * metrics + 2 * (glyphs - metrics)) return Error::invalid_hmtx;
    if (glyf) {
        const std::uint32_t format = Be16(head->data, 50);
        if (format > 1) return Error::invalid_head;
        const std::uint64_t width = format ? 4 : 2;
        if (loca->data.size() / width < glyphs + 1) return Error::invalid_loca;
        std::uint64_t previous = 0;
        for (std::uint64_t i = 0; i <= glyphs; ++i) {
            const auto at = static_cast<std::size_t>(i * width);
            const std::uint64_t value = format ? Be32(loca->data, at) : std::uint64_t(Be16(loca->data, at)) * 2;
            if (value < previous || value > glyf->data.size()) return Error::invalid_loca;
            previous = value;
        }
    }
    return Error::none;
}

std::uint64_t SizeOf(const Face& face) noexcept {
    std::uint64_t size = 12 + 16 * std::uint64_t(face.tables.size());
    for (const auto& table : face.tables) size += Align4(table.data.size());
    return size;
}
void Put16(std::vector<std::byte>& out, std::size_t at, std::uint32_t v) noexcept {
    out[at] = std::byte((v >> 8) & 0xff);
    out[at + 1] = std::byte(v & 0xff);
}
void Put32(std::vector<std::byte>& out, std::size_t at, std::uint32_t v) noexcept {
    Put16(out, at, v >> 16);
    Put16(out, at + 2, v & 0xffff);
}
void PutHeader(std::vector<std::byte>& out, std::size_t at, std::uint32_t flavor, std::size_t tables) noexcept {
    std::uint32_t power = 0;
    while ((std::size_t(2) << power) <= tables) ++power;
    const std::uint32_t range = 16u << power;
    Put32(out, at, flavor);
    Put16(out, at + 4, static_cast<std::uint32_t>(tables));
    Put16(out, at + 6, range);
    Put16(out, at + 8, power);
    Put16(out, at + 10, static_cast<std::uint32_t>(tables) * 16 - range);
}
namespace {
std::uint32_t Sum(const std::vector<std::byte>& bytes, std::size_t at, std::size_t size) { // size is a multiple of 4
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < size; i += 4) sum += Be32(bytes, at + i);
    return sum;
}
}
std::vector<std::byte> Write(const Face& face) {
    std::vector<std::byte> out(static_cast<std::size_t>(SizeOf(face)));
    PutHeader(out, 0, face.flavor, face.tables.size());
    std::size_t entry = 12, at = 12 + 16 * face.tables.size(), head = 0;
    std::uint32_t total = 0;
    for (const auto& table : face.tables) {
        const auto padded = static_cast<std::size_t>(Align4(table.data.size()));
        if (!table.data.empty()) std::memcpy(out.data() + at, table.data.data(), table.data.size());
        if (table.tag == headTag && table.data.size() >= 12) {
            head = at;
            Put32(out, at + 8, 0);
        }
        const auto sum = Sum(out, at, padded);
        total += sum;
        Put32(out, entry, table.tag);
        Put32(out, entry + 4, sum);
        Put32(out, entry + 8, static_cast<std::uint32_t>(at));
        Put32(out, entry + 12, static_cast<std::uint32_t>(table.data.size()));
        entry += 16;
        at += padded;
    }
    total += Sum(out, 0, 12 + 16 * face.tables.size());
    if (head) Put32(out, head + 8, 0xB1B0AFBAu - total);
    return out;
}
} // namespace arken::fmt::woff2::sfnt
