#include "arken_fmt_cfb_v1/cfb.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

// No arguments: every check. --emit DIR: writes generated files for an external oracle. --dump FILE...: one line per file and stream for an external oracle.
namespace {
namespace cfb = arken::fmt::cfb;
namespace models = arken::file_conversion::v1::models;
namespace registry = arken::file_conversion::v1::registry;
using Data = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Is(cfb::Error actual, cfb::Error expected, const std::string& what) {
    Check(actual == expected, what + ": got " + std::string(cfb::ErrorCode(actual)));
}
constexpr std::uint32_t endMark = 0xfffffffeu, freeMark = 0xffffffffu, fatMark = 0xfffffffdu, difMark = 0xfffffffcu;

std::uint32_t Get(const Data& d, std::size_t at) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(d.at(at + i)) << (8 * i);
    return v;
}
void Put(Data& d, std::size_t at, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) d.at(at + i) = std::byte((value >> (8 * i)) & 0xff);
}
Data Pattern(std::size_t size, std::uint32_t seed) {
    Data out(size);
    for (auto& b : out) {
        seed = seed * 1664525u + 1013904223u;
        b = std::byte(seed >> 24);
    }
    return out;
}

// Independent writer used only to build test files.
struct Node {
    std::u16string name;
    bool storage = false;
    Data data;
    std::vector<Node> children;
    std::uint64_t modified = 0;
};
Node Stream(std::u16string name, Data data) { return Node{std::move(name), false, std::move(data), {}, 0}; }
Node Storage(std::u16string name, std::vector<Node> children) { return Node{std::move(name), true, {}, std::move(children), 0}; }
struct Built {
    Data bytes;
    std::uint32_t sectorSize = 0;
    std::vector<std::uint32_t> fatSectors, directory, miniFat, mini; // sector numbers
    [[nodiscard]] std::size_t at(std::uint32_t sector) const { return (std::size_t(sector) + 1) * sectorSize; }
    [[nodiscard]] std::size_t slot(std::size_t id) const { return at(directory[id * 128 / sectorSize]) + id * 128 % sectorSize; }
};
// scatter: chains run backwards through the file. balanced: sibling trees; otherwise right-linked lists.
Built Build(const std::vector<Node>& roots, bool v4 = false, bool scatter = false, bool balanced = true) {
    Built out;
    const std::uint32_t ss = out.sectorSize = v4 ? 4096 : 512;
    struct Slot { const Node* node; std::uint32_t left = freeMark, right = freeMark, child = freeMark, start = 0; };
    std::vector<Slot> slots{{nullptr}};
    std::vector<std::pair<std::size_t, const std::vector<Node>*>> queue{{0, &roots}};
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const auto [owner, children] = queue[q];
        if (children->empty()) continue;
        std::vector<std::uint32_t> ids;
        for (const auto& child : *children) {
            ids.push_back(static_cast<std::uint32_t>(slots.size()));
            slots.push_back({&child});
            if (child.storage) queue.push_back({ids.back(), &child.children});
        }
        std::sort(ids.begin(), ids.end(), [&](auto a, auto b) {
            const auto &x = slots[a].node->name, &y = slots[b].node->name;
            return x.size() != y.size() ? x.size() < y.size() : x < y;
        });
        std::function<std::uint32_t(std::size_t, std::size_t)> tree = [&](std::size_t first, std::size_t last) {
            if (first == last) return freeMark;
            const auto middle = balanced ? (first + last) / 2 : first;
            const auto id = ids[middle];
            if (balanced) slots[id].left = tree(first, middle);
            if (balanced) slots[id].right = tree(middle + 1, last);
            return id;
        };
        if (!balanced)
            for (std::size_t i = 0; i + 1 < ids.size(); ++i) slots[ids[i]].right = ids[i + 1];
        slots[owner].child = tree(0, ids.size());
    }
    std::vector<Data> sectors;
    std::vector<std::uint32_t> fat;
    const auto store = [&](const Data& data) {
        const std::size_t count = (data.size() + ss - 1) / ss, first = sectors.size();
        std::vector<std::uint32_t> chain;
        for (std::size_t i = 0; i < count; ++i) chain.push_back(static_cast<std::uint32_t>(first + (scatter ? count - 1 - i : i)));
        sectors.resize(first + count, Data(ss));
        fat.resize(first + count, endMark);
        for (std::size_t i = 0; i < count; ++i) {
            const auto size = std::min<std::size_t>(ss, data.size() - i * ss);
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(i * ss), size, sectors[chain[i]].begin());
            if (i + 1 < count) fat[chain[i]] = chain[i + 1];
        }
        return chain;
    };
    Data mini;
    std::vector<std::uint32_t> miniFat;
    for (auto& slot : slots) {
        if (!slot.node || slot.node->storage) continue;
        const auto& data = slot.node->data;
        slot.start = endMark;
        if (data.empty()) continue;
        if (data.size() >= 4096) {
            slot.start = store(data).front();
            continue;
        }
        const std::size_t count = (data.size() + 63) / 64, first = miniFat.size();
        mini.resize((first + count) * 64);
        for (std::size_t i = 0; i < count; ++i) {
            const auto target = scatter ? count - 1 - i : i;
            const auto size = std::min<std::size_t>(64, data.size() - i * 64);
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(i * 64), size, mini.begin() + static_cast<std::ptrdiff_t>((first + target) * 64));
            miniFat.push_back(endMark);
        }
        for (std::size_t i = 0; i + 1 < count; ++i) {
            const auto position = first + (scatter ? count - 1 - i : i);
            miniFat[position] = static_cast<std::uint32_t>(scatter ? position - 1 : position + 1);
        }
        slot.start = static_cast<std::uint32_t>(first + (scatter ? count - 1 : 0));
    }
    out.mini = store(mini);
    slots[0].start = out.mini.empty() ? endMark : out.mini.front();
    Data table((miniFat.size() * 4 + ss - 1) / ss * ss, std::byte{0xff});
    for (std::size_t i = 0; i < miniFat.size(); ++i) Put(table, i * 4, miniFat[i], 4);
    out.miniFat = store(table);
    Data directory((slots.size() * 128 + ss - 1) / ss * ss);
    for (std::size_t id = 0; id < directory.size() / 128; ++id) {
        const auto at = id * 128;
        for (const std::size_t link : {68u, 72u, 76u}) Put(directory, at + link, freeMark, 4);
        if (id >= slots.size()) continue;
        const auto& slot = slots[id];
        const std::u16string name = slot.node ? slot.node->name : u"Root Entry";
        for (std::size_t i = 0; i < name.size(); ++i) Put(directory, at + i * 2, name[i], 2);
        Put(directory, at + 64, name.size() * 2 + 2, 2);
        Put(directory, at + 66, !slot.node ? 5 : slot.node->storage ? 1 : 2, 1);
        Put(directory, at + 67, 1, 1);
        Put(directory, at + 68, slot.left, 4);
        Put(directory, at + 72, slot.right, 4);
        Put(directory, at + 76, slot.child, 4);
        if (slot.node) Put(directory, at + 108, slot.node->modified, 8);
        Put(directory, at + 116, slot.start, 4);
        Put(directory, at + 120, slot.node ? slot.node->data.size() : mini.size(), 8);
    }
    out.directory = store(directory);
    // FAT and DIFAT sectors describe themselves: grow until they fit.
    const std::size_t per = ss / 4, used = sectors.size();
    std::size_t fats = 1, difats = 0;
    while (fats * per < used + fats + difats || 109 + difats * (per - 1) < fats) {
        if (109 + difats * (per - 1) < fats) ++difats;
        else ++fats;
    }
    sectors.resize(used + fats + difats, Data(ss, std::byte{0xff}));
    fat.resize(used, endMark);
    for (std::size_t i = 0; i < fats; ++i) {
        out.fatSectors.push_back(static_cast<std::uint32_t>(used + i));
        fat.push_back(fatMark);
    }
    fat.resize(used + fats + difats, difMark);
    for (std::size_t i = 0; i < fat.size(); ++i) Put(sectors[used + i / per], i % per * 4, fat[i], 4);
    out.bytes.assign(ss, std::byte{0});
    auto& h = out.bytes;
    Put(h, 0, 0xe11ab1a1e011cfd0ull, 8);
    Put(h, 24, 0x3e, 2);
    Put(h, 26, v4 ? 4 : 3, 2);
    Put(h, 28, 0xfffe, 2);
    Put(h, 30, v4 ? 12 : 9, 2);
    Put(h, 32, 6, 2);
    Put(h, 40, v4 ? out.directory.size() : 0, 4);
    Put(h, 44, fats, 4);
    Put(h, 48, out.directory.front(), 4);
    Put(h, 56, 4096, 4);
    Put(h, 60, out.miniFat.empty() ? endMark : out.miniFat.front(), 4);
    Put(h, 64, out.miniFat.size(), 4);
    Put(h, 68, difats ? used + fats : endMark, 4);
    Put(h, 72, difats, 4);
    for (std::size_t i = 0; i < 109; ++i) Put(h, 76 + i * 4, i < fats ? out.fatSectors[i] : freeMark, 4);
    for (std::size_t d = 0; d < difats; ++d) {
        auto& sector = sectors[used + fats + d];
        for (std::size_t i = 0; i < per - 1; ++i) {
            const auto index = 109 + d * (per - 1) + i;
            if (index < fats) Put(sector, i * 4, out.fatSectors[index], 4);
        }
        Put(sector, ss - 4, d + 1 < difats ? used + fats + d + 1 : endMark, 4);
    }
    for (const auto& sector : sectors) h.insert(h.end(), sector.begin(), sector.end());
    return out;
}

std::vector<Node> Tree() {
    std::vector<Node> many;
    for (int i = 0; i < 60; ++i) many.push_back(Stream(u"item" + std::u16string(1, char16_t(u'A' + i % 26)) + char16_t(u'0' + i / 26), Pattern(std::size_t(i), std::uint32_t(i))));
    auto deep = Storage(u"Deep", {Storage(u"er", {Stream(u"leaf", Pattern(4095, 7)), Stream(u"edge", Pattern(4096, 8))}), Storage(u"empty", {})});
    deep.modified = 116444736000000000ull + 86400ull * 10'000'000; // 1970-01-02
    return {Stream(u"WordDocument", Pattern(20'001, 1)), Stream(u"\u0005SummaryInformation", Pattern(300, 2)), Stream(u"none", {}),
            Stream(u"big", Pattern(65'536, 3)), Storage(u"Many", std::move(many)), std::move(deep),
            Stream(u"\u00c4\u0416\u4e2d\U0001f600", Pattern(64, 4)), Stream(u"50%:a\\b", Pattern(65, 5))};
}
std::string Utf8(std::u8string_view text) { return std::string(text.begin(), text.end()); }

void Verify(const std::vector<Node>& nodes, const cfb::File& file, std::uint32_t parent) {
    const auto& entry = file.entries().at(parent);
    Check(entry.children.size() == nodes.size(), "child count differs");
    std::map<std::pair<std::size_t, std::u16string>, const Node*> sorted;
    for (const auto& node : nodes) sorted[{node.name.size(), node.name}] = &node;
    std::size_t i = 0;
    for (const auto& [key, node] : sorted) { // in-order equals the format's sort order
        const auto id = entry.children[i++];
        const auto& child = file.entries()[id];
        Check(child.parent == parent && id > parent && child.depth == entry.depth + 1, "tree links differ");
        Check((child.kind == cfb::EntryKind::storage) == node->storage && child.modified == node->modified, "entry differs");
        Check(file.find(child.name, parent) == id && file.find(file.path(id)) == id, "lookup differs");
        if (node->storage) {
            Is(file.read(id).error, cfb::Error::not_a_stream, "storage read");
            Verify(node->children, file, id);
        } else {
            const auto read = file.read(id);
            Check(bool(read) && read.bytes == node->data && child.size == node->data.size(), "stream bytes differ");
        }
    }
}
void Structures() {
    const auto tree = Tree();
    for (const bool v4 : {false, true})
        for (const bool scatter : {false, true})
            for (const bool balanced : {false, true}) {
                const auto built = Build(tree, v4, scatter, balanced);
                const auto opened = cfb::Open(built.bytes);
                Is(opened.error, cfb::Error::none, "open");
                const auto& file = opened.file;
                Check(file.majorVersion() == (v4 ? 4u : 3u) && file.sectorSize() == (v4 ? 4096u : 512u), "version differs");
                Check(file.anomalies() == 0 && file.orphanEntries() == 0, "clean file reported anomalies");
                Verify(tree, file, 0);
                Check(file.contains("worddocument") && file.contains("DEEP/Er/LEAF"), "case-insensitive lookup");
                Check(file.contains(Utf8(u8"ä\u0436中\U0001f600")), "non-ASCII case-insensitive lookup");
                Check(!file.contains("Deep/") && !file.contains("/Deep") && !file.contains("Deep//er") && !file.contains("\xc3"), "bad path found");
                Check(file.find("") == 0 && file.find("x", 9999) == cfb::noEntry, "base lookup");
                Is(file.read("missing").error, cfb::Error::not_found, "missing stream");
                Is(file.read(cfb::noEntry).error, cfb::Error::not_found, "missing index");
                Is(file.read("").error, cfb::Error::not_a_stream, "root read");
                const auto archive = cfb::ToArchive(file, 1 << 24);
                Check(bool(archive) && archive.streams == 68 && archive.storages == 4 && archive.namesEscaped == 2 && archive.timestampsRounded == 0, "archive counts");
                bool escaped = false, dated = false;
                for (const auto& entry : archive.archive.entries) {
                    escaped |= entry.path == "50%25%3Aa%5Cb";
                    dated |= entry.path == "Deep" && entry.hasModified && entry.modifiedUnixSeconds == 86400;
                }
                Check(escaped && dated, "archive entries differ");
            }
    // More than 109 FAT sectors: the table continues through DIFAT sectors.
    const std::vector<Node> large{Stream(u"huge", Pattern(16'000'000, 9)), Stream(u"small", Pattern(10, 1))};
    const auto built = Build(large, false, true);
    Check(Get(built.bytes, 72) >= 2, "DIFAT chain not exercised");
    const auto opened = cfb::Open(built.bytes);
    Is(opened.error, cfb::Error::none, "DIFAT open");
    Check(opened.file.anomalies() == 0, "DIFAT anomalies");
    Verify(large, opened.file, 0);
    auto bad = built.bytes; // the DIFAT chain loops
    const auto difat = (std::size_t(Get(bad, 68)) + 1) * 512;
    Put(bad, difat + 508, Get(bad, 68), 4);
    Is(cfb::Open(bad).error, cfb::Error::corrupt_fat, "cyclic DIFAT");
    bad = built.bytes;
    Put(bad, difat + 508, 0x00fffff0, 4);
    Is(cfb::Open(bad).error, cfb::Error::truncated, "DIFAT past the end");
    // Empty container.
    const auto empty = Build({});
    const auto none = cfb::Open(empty.bytes);
    Check(bool(none) && none.file.entries().size() == 1, "empty container");
}
void Helpers() {
    Check(cfb::EscapeName(".") == "%2E" && cfb::EscapeName("..") == "%2E%2E" && cfb::EscapeName("") == "%", "dot names");
    Check(cfb::EscapeName(std::string_view("a\0b/\x7f", 5)) == "a%00b%2F%7F", "control names");
    Check(cfb::EscapeName("\xc2\x85\xc2\xa0\xc3\x85") == "%C2%85\xc2\xa0\xc3\x85", "C1 names");
    Check(cfb::ClassIdText({6, 9, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46}) == "00020906-0000-0000-C000-000000000046", "class id");
    for (std::uint32_t i = 0; i <= std::uint32_t(cfb::Error::allocation_failed); ++i)
        Check(cfb::ErrorCode(cfb::Error(i)) != "unknown" && !cfb::ErrorMessage(cfb::Error(i)).empty(), "error text");
}
void Rejections() {
    const auto built = Build(Tree());
    const auto with = [&](std::size_t at, std::uint64_t value, unsigned width) {
        auto copy = built.bytes;
        Put(copy, at, value, width);
        return copy;
    };
    const auto rejects = [&](std::size_t at, std::uint64_t value, unsigned width, cfb::Error error, const char* what) {
        const auto bytes = with(at, value, width);
        Is(cfb::Open(bytes).error, error, what);
    };
    rejects(0, 0x50, 1, cfb::Error::wrong_magic, "magic");
    rejects(28, 0xfeff, 2, cfb::Error::invalid_header, "byte order");
    rejects(30, 10, 2, cfb::Error::unsupported_version, "sector size");
    rejects(32, 7, 2, cfb::Error::unsupported_version, "mini sector size");
    rejects(76, freeMark, 4, cfb::Error::corrupt_fat, "no FAT");
    rejects(76, 0x7fffffff, 4, cfb::Error::truncated, "FAT past the end");
    rejects(48, endMark, 4, cfb::Error::corrupt_directory, "no directory");
    rejects(48, freeMark, 4, cfb::Error::corrupt_chain, "free directory");
    rejects(48, 0x7fffffff, 4, cfb::Error::truncated, "directory past the end");
    const auto fat = built.at(built.fatSectors[0]);
    rejects(fat + built.directory[1] * 4, built.directory[0], 4, cfb::Error::corrupt_chain, "cyclic directory chain");
    rejects(fat + built.miniFat[0] * 4, built.miniFat[0], 4, cfb::Error::corrupt_chain, "cyclic mini FAT chain");
    rejects(fat + built.mini[1] * 4, built.mini[0], 4, cfb::Error::corrupt_chain, "cyclic mini stream chain");
    const auto root = built.slot(0), first = built.slot(1); // slot 1 is WordDocument
    rejects(root + 66, 1, 1, cfb::Error::corrupt_directory, "root type");
    rejects(first + 66, 0, 1, cfb::Error::corrupt_directory, "linked free slot");
    rejects(first + 66, 3, 1, cfb::Error::corrupt_directory, "unknown entry type");
    rejects(first + 66, 5, 1, cfb::Error::corrupt_directory, "second root");
    rejects(first + 64, 66, 2, cfb::Error::corrupt_directory, "long name");
    rejects(first + 64, 25, 2, cfb::Error::corrupt_directory, "odd name length");
    rejects(root + 76, 0, 4, cfb::Error::corrupt_directory, "root is its own child");
    rejects(root + 76, 100'000, 4, cfb::Error::corrupt_directory, "child out of range");
    const auto top = Get(built.bytes, root + 76);
    rejects(built.slot(top) + 68, top, 4, cfb::Error::corrupt_directory, "sibling cycle");
    rejects(built.slot(top) + 72, Get(built.bytes, built.slot(top) + 68), 4, cfb::Error::corrupt_directory, "shared sibling");

    const auto reads = [&](const Data& bytes, const char* path, cfb::Error error, const char* what) {
        const auto opened = cfb::Open(bytes);
        Is(opened.error, cfb::Error::none, what);
        const auto read = opened.file.read(path);
        Is(read.error, error, what);
        Check(read.bytes.empty() == (error != cfb::Error::none), "failed read returned bytes");
        if (error != cfb::Error::none) Is(cfb::ToArchive(opened.file, 1 << 24).error, error, what);
    };
    const auto word = Get(built.bytes, first + 116);
    reads(with(fat + (word + 3) * 4, word, 4), "WordDocument", cfb::Error::corrupt_chain, "cyclic stream");
    reads(with(fat + (word + 3) * 4, endMark, 4), "WordDocument", cfb::Error::corrupt_chain, "short stream");
    reads(with(fat + (word + 3) * 4, 0x00ffffff, 4), "WordDocument", cfb::Error::truncated, "stream past the end");
    reads(with(first + 120, 0x7fffffff, 4), "WordDocument", cfb::Error::truncated, "stream larger than the file");
    reads(with(first + 124, 0xdeadbeef, 4), "WordDocument", cfb::Error::none, "garbage in the high size half of version 3");
    const auto miniFat = built.at(built.miniFat[0]);
    const auto summary = Get(built.bytes, built.slot(2) + 116);
    reads(with(miniFat + summary * 4, summary, 4), "\005SummaryInformation", cfb::Error::corrupt_chain, "cyclic mini stream");
    reads(with(built.slot(2) + 116, 0x00ffffff, 4), "\005SummaryInformation", cfb::Error::corrupt_chain, "mini sector out of range");
    const auto fourth = Build(Tree(), true);
    auto big = fourth.bytes;
    Put(big, fourth.slot(1) + 124, 1, 4);
    reads(big, "WordDocument", cfb::Error::truncated, "version 4 uses the high size half");

    // Tolerated deviations are counted.
    const auto anomalies = [&](std::size_t at, std::uint64_t value, unsigned width) {
        const auto bytes = with(at, value, width);
        const auto opened = cfb::Open(bytes);
        Check(bool(opened) && opened.file.anomalies() == 1, "deviation not counted at " + std::to_string(at));
        Verify(Tree(), opened.file, 0);
    };
    anomalies(26, 4, 2);
    anomalies(56, 512, 4);
    anomalies(44, 99, 4);
    anomalies(64, 77, 4);
    // The first FAT sector is described by a later one: its marker is still checked.
    Check(built.fatSectors.size() > 1 && built.fatSectors[0] >= 128, "test file needs a FAT sector past the first table part");
    anomalies(built.at(built.fatSectors[built.fatSectors[0] / 128]) + built.fatSectors[0] % 128 * 4, endMark, 4);
    // A FAT sector listed twice would map streams to the wrong sectors without any broken link.
    {
        const std::vector<Node> two{Stream(u"a", Pattern(80'000, 1)), Stream(u"b", Pattern(9'000, 2))};
        auto repeated = Build(two);
        // Move the directory to sector 0 (the start of "a", emptied) so that it stays readable.
        std::copy_n(repeated.bytes.begin() + static_cast<std::ptrdiff_t>(repeated.at(repeated.directory[0])), 512, repeated.bytes.begin() + 512);
        Put(repeated.bytes, 48, 0, 4);
        Put(repeated.bytes, repeated.at(repeated.fatSectors[0]), endMark, 4);
        Put(repeated.bytes, 512 + 128 + 120, 0, 4);
        {
            const auto moved = cfb::Open(repeated.bytes);
            Check(moved.file.read("b").bytes == two[1].data, "moved directory");
        }
        Put(repeated.bytes, 80, repeated.fatSectors[0], 4);
        Is(cfb::Open(repeated.bytes).error, cfb::Error::corrupt_fat, "FAT sector listed twice");
    }
    // Orphans, repaired names, duplicates.
    const auto cut = with(built.slot(top) + 68, freeMark, 4);
    const auto orphan = cfb::Open(cut);
    Check(bool(orphan) && orphan.file.orphanEntries() > 0, "orphans not counted");
    auto fraction = Storage(u"f", {});
    fraction.modified = 116444736000000000ull + 15'000'000; // 1970-01-01 00:00:01.5
    const auto fractionBytes = Build({fraction}).bytes;
    const auto rounded = cfb::ToArchive(cfb::Open(fractionBytes).file, 1 << 20);
    Check(bool(rounded) && rounded.timestampsRounded == 1 && rounded.archive.entries[0].modifiedUnixSeconds == 1, "rounded time not counted");
    const auto odd = Build({Stream(u"a\xd800" u"b", {})});
    const auto repaired = cfb::Open(odd.bytes);
    Check(bool(repaired) && repaired.file.entries()[1].name == "a\xef\xbf\xbd" "b" && repaired.file.entries()[1].nameRepaired, "surrogate");
    const auto twice = Build({Stream(u"same", Pattern(3, 1)), Stream(u"same", Pattern(3, 2))}, false, false, false);
    const auto opened = cfb::Open(twice.bytes);
    Check(bool(opened), "duplicates do not block reading by index");
    Is(cfb::ToArchive(opened.file, 1 << 20).error, cfb::Error::duplicate_path, "duplicate names");
}
void Boundaries() {
    const auto built = Build(Tree());
    const auto test = [&](auto cfb::Limits::* member, std::uint64_t exact, cfb::Error error, const char* what) {
        cfb::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(exact);
        Is(cfb::Open(built.bytes, limits).error, cfb::Error::none, what);
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(exact - 1);
        Is(cfb::Open(built.bytes, limits).error, error, what);
    };
    test(&cfb::Limits::maximumSourceBytes, built.bytes.size(), cfb::Error::source_limit, "source limit");
    test(&cfb::Limits::maximumSectors, built.bytes.size() / 512 - 1, cfb::Error::sector_limit, "sector limit");
    test(&cfb::Limits::maximumEntries, 72, cfb::Error::entry_limit, "entry limit");
    test(&cfb::Limits::maximumDepth, 3, cfb::Error::depth_limit, "depth limit");
    cfb::Limits limits;
    limits.maximumStreamBytes = 65'536;
    Check(bool(cfb::Open(built.bytes, limits).file.read("big")), "stream at the limit");
    limits.maximumStreamBytes = 65'535;
    Is(cfb::Open(built.bytes, limits).file.read("big").error, cfb::Error::stream_limit, "stream limit");
    const auto file = cfb::Open(built.bytes).file;
    std::uint64_t cost = 0;
    for (const auto& entry : cfb::ToArchive(file, 1 << 24).archive.entries)
        cost += sizeof(models::ArchiveEntry) + entry.data.size() + entry.path.size() + (entry.path.find('/') == std::string::npos ? 1 : 0);
    Check(bool(cfb::ToArchive(file, cost)), "archive at the limit");
    Is(cfb::ToArchive(file, cost - 1).error, cfb::Error::stream_limit, "archive limit");
    // A very long right-linked sibling list and deep nesting use no call stack.
    std::vector<Node> many;
    for (int i = 0; i < 40'000; ++i) many.push_back(Stream(std::u16string{char16_t(0x4e00 + i % 20'000), char16_t(u'a' + i / 20'000)}, {}));
    const auto list = Build(many, false, false, false);
    const auto opened = cfb::Open(list.bytes);
    Check(bool(opened) && opened.file.entries().size() == 40'001, "long sibling list");
    Node nest = Storage(u"n", {});
    for (int i = 1; i < 129; ++i) {
        Node outer = Storage(u"n", {});
        outer.children.push_back(std::move(nest));
        nest = std::move(outer);
    }
    const auto over = Build({nest}), exact = Build(nest.children);
    Is(cfb::Open(over.bytes).error, cfb::Error::depth_limit, "129 levels");
    Is(cfb::Open(exact.bytes).error, cfb::Error::none, "128 levels");
}
// Archive -> flat text, so that the registry can run a complete conversion.
Data Flatten(const models::Archive& archive) {
    std::string text;
    for (const auto& entry : archive.entries) {
        text += entry.path + (entry.kind == models::ArchiveEntryKind::directory ? "/" : "=" + std::to_string(entry.data.size()) + ":");
        for (const auto b : entry.data) text += static_cast<char>(std::to_integer<unsigned char>(b));
        text += '\n';
    }
    Data out;
    for (const char c : text) out.push_back(std::byte(static_cast<unsigned char>(c)));
    return out;
}
void Damage() {
    for (const bool v4 : {false, true}) {
        const auto built = Build(Tree(), v4);
        const auto run = [](std::span<const std::byte> bytes) {
            const auto opened = cfb::Open(bytes);
            if (!opened) {
                Check(opened.file.entries().empty(), "failed open returned entries");
                return false;
            }
            const auto archive = cfb::ToArchive(opened.file, 1 << 24);
            Check(bool(archive) || archive.archive.entries.empty(), "failed archive returned entries");
            return bool(archive);
        };
        // The FAT is written last, so every shorter file must fail.
        for (std::size_t cut = 0; cut < built.bytes.size(); cut += cut < 1100 ? 1 : 257)
            Check(!run(Data(built.bytes.begin(), built.bytes.begin() + static_cast<std::ptrdiff_t>(cut))), "truncated file accepted");
        std::vector<std::pair<std::size_t, std::size_t>> hot{{0, 512}, {0, built.bytes.size()}}; // structure gets most hits
        for (const auto* sectors : {&built.fatSectors, &built.directory, &built.miniFat})
            for (const auto sector : *sectors) hot.push_back({built.at(sector), built.sectorSize});
        std::uint32_t seed = 0x1234567;
        const auto next = [&] {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed;
        };
        unsigned survived = 0;
        for (int round = 0; round < 20'000; ++round) {
            auto bytes = built.bytes;
            for (std::uint32_t n = 1 + next() % 4; n; --n) {
                const auto [start, size] = hot[next() % hot.size()];
                const auto at = start + next() % (size - 3);
                if (next() % 2) Put(bytes, at / 4 * 4, next() % 3 ? next() % 300 : freeMark - next() % 6, 4);
                else bytes[at] = std::byte(next() & 0xff);
            }
            survived += run(bytes);
        }
        Check(survived > 100 && survived < 19'900, "mutation sweep is not discriminating");
    }
    // A writer may omit the padding of the last sector.
    std::vector<Node> only{Stream(u"tail", Pattern(5000, 1))};
    auto built = Build(only);
    const auto fatAt = built.at(built.fatSectors[0]);
    const auto start = Get(built.bytes, built.slot(1) + 116), last = std::uint32_t(built.bytes.size() / 512 - 1);
    Put(built.bytes, fatAt + (start + 8) * 4, last, 4);
    Put(built.bytes, fatAt + last * 4, endMark, 4);
    const auto tail = std::span(only[0].data).subspan(9 * 512);
    built.bytes.insert(built.bytes.end(), tail.begin(), tail.end());
    const auto opened = cfb::Open(built.bytes);
    Check(bool(opened) && opened.file.read("tail").bytes == only[0].data, "short last sector");
    built.bytes.pop_back();
    Is(cfb::Open(built.bytes).file.read("tail").error, cfb::Error::truncated, "missing last byte");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_cfb_register(formats);
    registry::FormatInfo flat;
    flat.id = "flat";
    formats.addFormat(flat);
    registry::Encoder encoder;
    encoder.format = "flat";
    encoder.model = std::string(registry::kind::archive);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        result.bytes = Flatten(registry::ModelAs<models::Archive>(model));
        return result;
    };
    formats.addEncoder(std::move(encoder));
    const auto* info = formats.format("cfb");
    Check(info && formats.formatForFileName("Thing.OLE") == info && formats.formatForFileName("a.cfb") == info, "format lookup");
    Check(!info->sniff(Data(8)) && !info->sniff(Data(3)), "sniff accepts anything");
    Check(formats.samples().size() == 1, "sample count");
    const std::string expected = "Hello=26:hello from a compound file\nNotes/\nNotes/%05Info=4:info\n";
    for (const auto& sample : formats.samples()) {
        Check(info->sniff(sample.bytes), "sniff rejected its own sample");
        const auto converted = formats.convert("cfb", "flat", sample.bytes);
        Check(bool(converted) && converted.route == "decode:archive:encode", "sample route");
        Check(converted.bytes.size() == expected.size() && !std::memcmp(converted.bytes.data(), expected.data(), expected.size()), "sample content");
        Check(formats.convert("cfb", "flat", sample.bytes).bytes == converted.bytes, "not deterministic");
        for (const auto& [name, value] : converted.report)
            Check(name != "header_anomalies" || value == "0", "sample has anomalies");
        registry::Options options;
        options.set("quality", "5");
        Check(formats.convert("cfb", "flat", sample.bytes, options).failure->code == "invalid_options", "unknown option accepted");
        registry::Limits limits;
        limits.maximumItems = 3;
        Check(bool(formats.convert("cfb", "flat", sample.bytes, {}, limits)), "item limit too strict");
        limits.maximumItems = 2;
        Check(formats.convert("cfb", "flat", sample.bytes, {}, limits).failure->code == "entry_limit", "item limit ignored");
        limits = {};
        limits.maximumModelBytes = 40;
        Check(formats.convert("cfb", "flat", sample.bytes, {}, limits).failure->code == "stream_limit", "model limit ignored");
    }
}

std::uint32_t Crc32(const Data& data) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : data) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
void Dump(const char* name) {
    std::ifstream stream(name, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(stream)), {});
    const auto bytes = std::as_bytes(std::span(text));
    const auto opened = cfb::Open(bytes);
    std::printf("file\t%s\t%s\t%u\t%u\n", name, std::string(cfb::ErrorCode(opened.error)).c_str(), opened.file.anomalies(), opened.file.orphanEntries());
    if (!opened) return;
    const auto& file = opened.file;
    for (std::uint32_t i = 1; i < file.entries().size(); ++i) {
        std::string hex;
        for (auto at = i; at != 0; at = file.entries()[at].parent) {
            std::string part;
            for (const unsigned char c : file.entries()[at].name) {
                char digits[3];
                std::snprintf(digits, sizeof digits, "%02x", c);
                part += digits;
            }
            hex = hex.empty() ? part : part + "/" + hex;
        }
        if (file.entries()[i].kind == cfb::EntryKind::storage) {
            std::printf("storage\t%s\n", hex.c_str());
            continue;
        }
        const auto read = file.read(i);
        std::printf("stream\t%s\t%s\t%zu\t%08x\n", hex.c_str(), std::string(cfb::ErrorCode(read.error)).c_str(), read.bytes.size(), Crc32(read.bytes));
    }
    std::printf("archive\t%s\n", std::string(cfb::ErrorCode(cfb::ToArchive(file, 1ull << 30).error)).c_str());
}
void Emit(const std::string& directory) {
    const auto write = [&](const std::string& name, const Built& built) {
        std::ofstream out(directory + "/" + name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(built.bytes.data()), static_cast<std::streamsize>(built.bytes.size()));
    };
    for (int i = 0; i < 8; ++i) write("tree-" + std::to_string(i) + ".cfb", Build(Tree(), i & 1, i & 2, i & 4));
    write("difat-v3.cfb", Build({Stream(u"huge", Pattern(16'000'000, 9))}, false, true));
    write("large-v4.cfb", Build({Stream(u"huge", Pattern(16'000'000, 9))}, true, true));
    write("empty.cfb", Build({}));
}
}
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) {
        std::printf("%s\n", std::string(cfb::revision).c_str());
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--dump")) {
        for (int i = 2; i < argc; ++i) Dump(argv[i]);
        return 0;
    }
    if (argc == 3 && !std::strcmp(argv[1], "--emit")) {
        Emit(argv[2]);
        return 0;
    }
    try {
        Structures();
        Helpers();
        Rejections();
        Boundaries();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("CFB format checks passed: %u\n", checks);
    return 0;
}
