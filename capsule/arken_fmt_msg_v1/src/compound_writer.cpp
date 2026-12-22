#include "detail.hpp"
#include <algorithm>

// Minimal version 3 compound-file writer: turns the storage of an embedded message (or OLE object)
// into a file of its own. Layout: streams, mini stream, mini FAT, directory, FAT, DIFAT.
namespace arken::fmt::msg::detail {
namespace {
constexpr std::uint32_t endOfChain = 0xfffffffeu, freeSector = 0xffffffffu, fatSector = 0xfffffffdu, difatSector = 0xfffffffcu;
constexpr std::uint64_t sector = 512, mini = 64, cutoff = 4096;

std::u16string Wide(std::string_view utf8) {
    std::u16string out;
    for (std::size_t i = 0; i < utf8.size();) { // names come from the reader, so this is valid UTF-8
        const auto lead = static_cast<unsigned char>(utf8[i]);
        const unsigned extra = lead < 0x80 ? 0 : lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        std::uint32_t value = extra == 0 ? lead : lead & (0x3fu >> extra);
        for (unsigned k = 1; k <= extra && i + k < utf8.size(); ++k) value = value << 6 | (static_cast<unsigned char>(utf8[i + k]) & 0x3fu);
        i += extra + 1;
        if (value >= 0x10000) {
            out.push_back(static_cast<char16_t>(0xd800 + ((value - 0x10000) >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + ((value - 0x10000) & 0x3ff)));
        } else {
            out.push_back(static_cast<char16_t>(value));
        }
    }
    if (out.size() > 31) out.resize(31);
    return out;
}
bool Before(const std::u16string& a, const std::u16string& b) {
    if (a.size() != b.size()) return a.size() < b.size();
    const auto upper = [](char16_t c) { return c >= u'a' && c <= u'z' ? static_cast<char16_t>(c - 32) : c; };
    for (std::size_t i = 0; i < a.size(); ++i)
        if (upper(a[i]) != upper(b[i])) return upper(a[i]) < upper(b[i]);
    return false;
}
std::uint64_t Up(std::uint64_t value, std::uint64_t unit) { return (value + unit - 1) / unit; }
}

std::vector<std::byte> WriteCompound(const std::vector<Node>& nodes, const cfb::File* file, Budget& budget) {
    const std::size_t count = nodes.size();
    std::vector<std::uint64_t> sizes(count, 0);
    std::uint64_t large = 0, miniUnits = 0; // sectors and mini sectors of the streams
    for (std::size_t i = 0; i < count; ++i) {
        if (nodes[i].storage) continue;
        sizes[i] = nodes[i].source == cfb::noEntry ? nodes[i].data.size() : file->entries()[nodes[i].source].size;
        // Declared sizes may exceed the file: read() reports that, but not before the layout is allocated.
        if (file && nodes[i].source != cfb::noEntry && sizes[i] > file->sourceBytes())
            throw Error{"corrupt_chain", "A stream of an embedded message declares more bytes than the file holds."};
        budget.charge(sizes[i] + 256);
        if (sizes[i] >= cutoff) large += Up(sizes[i], sector);
        else miniUnits += Up(sizes[i], mini);
    }
    const auto miniStream = Up(miniUnits * mini, sector), miniFat = Up(miniUnits * 4, sector), directory = Up(count * 128, sector);
    const auto content = large + miniStream + miniFat + directory;
    std::uint64_t fat = 0, difat = 0;
    for (;;) {
        const auto needFat = Up((content + fat + difat) * 4, sector);
        const auto needDifat = needFat > 109 ? Up(needFat - 109, 127) : 0;
        if (needFat == fat && needDifat == difat) break;
        fat = std::max(fat, needFat);
        difat = std::max(difat, needDifat);
    }
    const auto total = content + fat + difat;
    budget.charge(total * 4); // the table below; the streams were charged above
    std::vector<std::byte> out((total + 1) * sector);
    const auto put = [&](std::uint64_t at, std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) out[at + i] = static_cast<std::byte>(value >> (8 * i) & 0xff);
    };
    const auto offset = [&](std::uint64_t index) { return (index + 1) * sector; };
    std::vector<std::uint32_t> table(fat * 128, freeSector);
    const auto chain = [&](std::uint64_t first, std::uint64_t length) {
        for (std::uint64_t i = 0; i < length; ++i)
            table[first + i] = i + 1 == length ? endOfChain : static_cast<std::uint32_t>(first + i + 1);
        return length ? static_cast<std::uint32_t>(first) : endOfChain;
    };
    const auto miniStreamAt = large, miniFatAt = miniStreamAt + miniStream, directoryAt = miniFatAt + miniFat;
    const auto fatAt = directoryAt + directory, difatAt = fatAt + fat;

    // Streams.
    std::vector<std::uint32_t> starts(count, 0);
    std::uint64_t nextLarge = 0, nextMini = 0;
    for (std::uint64_t i = 0; i < miniFat * 128; ++i) put(offset(miniFatAt) + i * 4, freeSector, 4);
    for (std::size_t i = 0; i < count; ++i) {
        if (nodes[i].storage) continue;
        starts[i] = endOfChain;
        if (!sizes[i]) continue;
        std::uint64_t to = 0;
        if (sizes[i] >= cutoff) {
            to = offset(nextLarge);
            starts[i] = chain(nextLarge, Up(sizes[i], sector));
            nextLarge += Up(sizes[i], sector);
        } else {
            to = offset(miniStreamAt) + nextMini * mini;
            starts[i] = static_cast<std::uint32_t>(nextMini);
            for (std::uint64_t k = Up(sizes[i], mini); k; --k, ++nextMini)
                put(offset(miniFatAt) + nextMini * 4, k == 1 ? endOfChain : nextMini + 1, 4);
        }
        if (nodes[i].source == cfb::noEntry) {
            std::copy(nodes[i].data.begin(), nodes[i].data.end(), out.begin() + static_cast<std::ptrdiff_t>(to));
        } else {
            const auto read = file->read(nodes[i].source);
            if (!read) throw Error{cfb::ErrorCode(read.error), cfb::ErrorMessage(read.error)};
            if (read.bytes.size() != sizes[i]) throw Error{"corrupt_chain", "A stream of an embedded message is damaged."};
            std::copy(read.bytes.begin(), read.bytes.end(), out.begin() + static_cast<std::ptrdiff_t>(to));
        }
    }
    const auto miniStart = chain(miniStreamAt, miniStream);
    const auto miniFatStart = chain(miniFatAt, miniFat);
    const auto directoryStart = chain(directoryAt, directory);
    for (std::uint64_t i = 0; i < fat; ++i) table[fatAt + i] = fatSector;
    for (std::uint64_t i = 0; i < difat; ++i) table[difatAt + i] = difatSector;

    // Directory: siblings form a balanced tree; an incomplete lowest level is red.
    std::vector<std::u16string> names(count);
    for (std::size_t i = 0; i < count; ++i) names[i] = Wide(nodes[i].name);
    const auto entryAt = [&](std::size_t i) { return offset(directoryAt) + i * 128; };
    for (std::size_t i = 0; i < directory * 4; ++i)
        for (const unsigned link : {68u, 72u, 76u}) put(entryAt(i) + link, freeSector, 4);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& node = nodes[i];
        const auto at = entryAt(i);
        const std::u16string name = i ? names[i] : std::u16string(u"Root Entry");
        for (std::size_t k = 0; k < name.size(); ++k) put(at + k * 2, name[k], 2);
        put(at + 64, (name.size() + 1) * 2, 2);
        put(at + 66, i == 0 ? 5 : node.storage ? 1 : 2, 1);
        put(at + 67, 1, 1);
        for (std::size_t k = 0; k < 16; ++k) put(at + 80 + k, node.classId[k], 1);
        put(at + 96, node.stateBits, 4);
        if (node.storage && i) {
            put(at + 100, node.created, 8);
            put(at + 108, node.modified, 8);
        }
        put(at + 116, i ? starts[i] : miniStart, 4);
        put(at + 120, i ? sizes[i] : miniUnits * mini, 8);
    }
    struct Range {
        std::size_t low, high, linkAt;
        unsigned depth;
    };
    std::vector<Range> work;
    for (std::size_t i = 0; i < count; ++i) {
        auto order = nodes[i].children;
        std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return Before(names[a], names[b]); });
        unsigned levels = 0;
        while ((std::size_t(1) << levels) <= order.size()) ++levels;
        const bool full = (std::size_t(1) << levels) == order.size() + 1;
        work.push_back({0, order.size(), entryAt(i) + 76, 1});
        while (!work.empty()) {
            const auto range = work.back();
            work.pop_back();
            if (range.low >= range.high) continue;
            const auto middle = range.low + (range.high - range.low) / 2;
            const auto at = entryAt(order[middle]);
            put(range.linkAt, order[middle], 4);
            if (range.depth == levels && !full) put(at + 67, 0, 1);
            work.push_back({range.low, middle, at + 68, range.depth + 1});
            work.push_back({middle + 1, range.high, at + 72, range.depth + 1});
        }
    }

    // Allocation tables and header.
    for (std::size_t i = 0; i < table.size(); ++i) put(offset(fatAt) + i * 4, table[i], 4);
    put(0, 0xe11ab1a1e011cfd0ull, 8);
    put(24, 0x3e, 2);
    put(26, 3, 2);
    put(28, 0xfffe, 2);
    put(30, 9, 2);
    put(32, 6, 2);
    put(44, fat, 4);
    put(48, directoryStart, 4);
    put(56, cutoff, 4);
    put(60, miniFatStart, 4);
    put(64, miniFat, 4);
    put(68, difat ? difatAt : endOfChain, 4);
    put(72, difat, 4);
    for (std::uint64_t i = 0; i < 109; ++i) put(76 + i * 4, i < fat ? fatAt + i : freeSector, 4);
    for (std::uint64_t d = 0; d < difat; ++d) {
        for (std::uint64_t k = 0; k < 127; ++k) {
            const auto index = 109 + d * 127 + k;
            put(offset(difatAt + d) + k * 4, index < fat ? fatAt + index : freeSector, 4);
        }
        put(offset(difatAt + d) + 508, d + 1 < difat ? difatAt + d + 1 : endOfChain, 4);
    }
    return out;
}
} // namespace arken::fmt::msg::detail
