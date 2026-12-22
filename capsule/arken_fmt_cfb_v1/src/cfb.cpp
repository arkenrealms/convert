#include "arken_fmt_cfb_v1/cfb.hpp"
#include <algorithm>
#include <new>
#include <set>
#include <utility>

namespace arken::fmt::cfb {
namespace {
constexpr std::uint32_t maximumRegularSector = 0xfffffffau, fatSector = 0xfffffffdu;
constexpr std::uint32_t endOfChain = 0xfffffffeu, freeSector = 0xffffffffu;
constexpr std::uint32_t miniCutoff = 4096, miniSectorSize = 64;
constexpr std::array<std::uint8_t, 8> signature{0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1};

std::uint32_t Le(Bytes b, std::uint64_t at, unsigned width) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= std::to_integer<std::uint32_t>(b[static_cast<std::size_t>(at + i)]) << (8 * i);
    return value;
}
std::uint32_t Le16(Bytes b, std::uint64_t at) { return Le(b, at, 2); }
std::uint32_t Le32(Bytes b, std::uint64_t at) { return Le(b, at, 4); }
std::uint64_t Le64(Bytes b, std::uint64_t at) { return Le32(b, at) | (std::uint64_t(Le32(b, at + 4)) << 32); }

void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xc0 | (c >> 6));
        put(0x80 | (c & 63));
    } else if (c < 0x10000) {
        put(0xe0 | (c >> 12));
        put(0x80 | ((c >> 6) & 63));
        put(0x80 | (c & 63));
    } else {
        put(0xf0 | (c >> 18));
        put(0x80 | ((c >> 12) & 63));
        put(0x80 | ((c >> 6) & 63));
        put(0x80 | (c & 63));
    }
}
// `text` is always well-formed for stored names; caller-supplied text may not be, so any
// malformed byte is returned as a value no code point can equal.
std::uint32_t NextCodePoint(std::string_view text, std::size_t& at) {
    const auto byte = [&](std::size_t i) { return std::uint32_t(static_cast<unsigned char>(text[i])); };
    const std::uint32_t first = byte(at++);
    if (first < 0x80) return first;
    const unsigned extra = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc0 ? 1 : 0;
    if (extra == 0 || first >= 0xf8 || text.size() - at < extra) return 0x80000000u | first;
    std::uint32_t value = first & (0x3fu >> extra);
    for (unsigned i = 0; i < extra; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return 0x80000000u | first;
        value = (value << 6) | (byte(at + i) & 63);
    }
    at += extra;
    return value;
}
// Simple upper-casing for ASCII, Latin-1, basic Greek and Cyrillic.
std::uint32_t Upper(std::uint32_t c) {
    if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7)) return c - 32;
    if (c == 0xff) return 0x178;
    if ((c >= 0x3b1 && c <= 0x3c9 && c != 0x3c2) || (c >= 0x430 && c <= 0x44f)) return c - 32;
    if (c >= 0x450 && c <= 0x45f) return c - 80;
    return c;
}
bool SameIgnoringCase(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size())
        if (Upper(NextCodePoint(a, i)) != Upper(NextCodePoint(b, j))) return false;
    return i == a.size() && j == b.size();
}

// Collects a sector chain: exactly `wanted` links, or up to the end-of-chain mark when `wanted` is
// 0. Rejects a sector seen twice, a link outside the table and a premature end.
Error Chain(const std::vector<std::uint32_t>& table, std::uint32_t start, std::uint64_t sectors, bool mini,
            std::uint64_t wanted, std::vector<std::uint32_t>& out) {
    constexpr std::size_t smallChain = 64; // covers every mini-stream chain
    std::vector<bool> seen;
    if (wanted) out.reserve(static_cast<std::size_t>(wanted)); // the caller bounded it by `sectors`
    std::uint32_t at = start;
    while (wanted == 0 || out.size() < wanted) {
        if (at == endOfChain) return wanted == 0 ? Error::none : Error::corrupt_chain;
        if (at > maximumRegularSector) return Error::corrupt_chain;
        if (at >= sectors) return mini ? Error::corrupt_chain : Error::truncated;
        if (out.size() < smallChain) {
            if (std::find(out.begin(), out.end(), at) != out.end()) return Error::corrupt_chain;
        } else {
            if (seen.empty()) {
                seen.resize(static_cast<std::size_t>(sectors));
                for (const auto sector : out) seen[sector] = true;
            }
            if (seen[at]) return Error::corrupt_chain;
            seen[at] = true;
        }
        out.push_back(at);
        // The final link need not be readable when the length is already satisfied.
        if (wanted && out.size() == wanted) break;
        if (at >= table.size()) return Error::corrupt_chain;
        at = table[at];
    }
    return Error::none;
}
} // namespace

struct File::Parser {
    File& f;
    std::vector<std::uint32_t> directory; // sectors
    std::uint32_t miniFatStart = 0, miniFatCount = 0, directoryStart = 0;

    [[nodiscard]] std::uint64_t offset(std::uint32_t sector) const { return (std::uint64_t(sector) + 1) * f.sectorSize_; }
    [[nodiscard]] bool whole(std::uint32_t sector) const {
        return sector < f.sectorCount_ && offset(sector) + f.sectorSize_ <= f.source_.size();
    }

    Error header() {
        const auto source = f.source_;
        if (source.size() < signature.size()) return Error::truncated;
        if (!HasSignature(source)) return Error::wrong_magic;
        if (source.size() < 512) return Error::truncated;
        if (Le16(source, 28) != 0xfffe) return Error::invalid_header;
        f.majorVersion_ = Le16(source, 26);
        const auto sectorShift = Le16(source, 30), miniShift = Le16(source, 32);
        if ((sectorShift != 9 && sectorShift != 12) || miniShift != 6) return Error::unsupported_version;
        f.sectorSize_ = 1u << sectorShift;
        if (f.majorVersion_ != (sectorShift == 9 ? 3u : 4u)) ++f.anomalies_;
        if (Le32(source, 56) != miniCutoff) ++f.anomalies_; // every known reader uses 4096
        if (source.size() <= f.sectorSize_) return Error::truncated;
        f.sectorCount_ = (source.size() - 1) / f.sectorSize_; // the last sector may be short
        if (f.sectorCount_ > f.limits_.maximumSectors || f.sectorCount_ > maximumRegularSector) return Error::sector_limit;
        directoryStart = Le32(source, 48);
        miniFatStart = Le32(source, 60);
        miniFatCount = Le32(source, 64);
        return Error::none;
    }

    Error allocationTable() {
        const auto source = f.source_;
        const std::uint32_t declaredFat = Le32(source, 44), declaredDifat = Le32(source, 72);
        const std::uint32_t perSector = f.sectorSize_ / 4;
        std::vector<std::uint32_t> sectors;
        bool ended = false;
        const auto take = [&](std::uint64_t at, std::uint32_t count) {
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto sector = Le32(source, at + std::uint64_t(i) * 4);
                if (sector == freeSector || sector == endOfChain) {
                    ended = true;
                    continue;
                }
                if (ended || sector > maximumRegularSector) return Error::corrupt_fat;
                if (sector >= f.sectorCount_) return Error::truncated;
                if (sectors.size() >= f.sectorCount_) return Error::corrupt_fat;
                sectors.push_back(sector);
            }
            return Error::none;
        };
        if (const auto error = take(76, 109); error != Error::none) return error;
        std::uint32_t next = Le32(source, 68);
        std::uint64_t visited = 0;
        if (declaredDifat || declaredFat > 109)
            while (next != endOfChain && next != freeSector) {
                if (next > maximumRegularSector || ++visited > f.sectorCount_) return Error::corrupt_fat;
                if (!whole(next)) return Error::truncated;
                if (const auto error = take(offset(next), perSector - 1); error != Error::none) return error;
                next = Le32(source, offset(next) + f.sectorSize_ - 4);
            }
        if (visited != declaredDifat) ++f.anomalies_;
        if (sectors.size() != declaredFat) ++f.anomalies_;
        if (sectors.empty()) return Error::corrupt_fat;
        f.fat_.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(f.sectorCount_, std::uint64_t(sectors.size()) * perSector)));
        std::vector<bool> used(static_cast<std::size_t>(f.sectorCount_));
        for (const auto sector : sectors) {
            if (f.fat_.size() >= f.sectorCount_) break; // the rest describes sectors past the end of the file
            if (used[sector]) return Error::corrupt_fat; // a repeat maps streams to the wrong sectors
            used[sector] = true;
            if (!whole(sector)) return Error::truncated;
            for (std::uint32_t i = 0; i < perSector && f.fat_.size() < f.sectorCount_; ++i)
                f.fat_.push_back(Le32(source, offset(sector) + std::uint64_t(i) * 4));
        }
        // Checked once the table is complete: a FAT sector is often described by a later one.
        for (const auto sector : sectors)
            if (sector < f.fat_.size() && f.fat_[sector] != fatSector) ++f.anomalies_;
        return Error::none;
    }

    Error miniTable() {
        if (miniFatStart == endOfChain || miniFatStart == freeSector || miniFatCount == 0) return Error::none;
        std::vector<std::uint32_t> sectors;
        if (const auto error = Chain(f.fat_, miniFatStart, f.sectorCount_, false, 0, sectors); error != Error::none) return error;
        if (sectors.size() != miniFatCount) ++f.anomalies_;
        f.miniFat_.reserve(sectors.size() * (f.sectorSize_ / 4));
        for (const auto sector : sectors) {
            if (!whole(sector)) return Error::truncated;
            for (std::uint32_t i = 0; i < f.sectorSize_; i += 4) f.miniFat_.push_back(Le32(f.source_, offset(sector) + i));
        }
        return Error::none;
    }

    [[nodiscard]] std::uint64_t slots() const { return std::uint64_t(directory.size()) * (f.sectorSize_ / 128); }
    [[nodiscard]] std::uint64_t slot(std::uint32_t id) const {
        const auto perSector = f.sectorSize_ / 128;
        return offset(directory[id / perSector]) + std::uint64_t(id % perSector) * 128;
    }
    Error parse(std::uint32_t id, Entry& entry) const {
        const auto source = f.source_;
        const auto at = slot(id);
        const auto type = Le(source, at + 66, 1);
        if (type == 1) entry.kind = EntryKind::storage;
        else if (type == 2) entry.kind = EntryKind::stream;
        else if (type == 5 && id == 0) entry.kind = EntryKind::root;
        else return Error::corrupt_directory;
        const auto nameBytes = Le16(source, at + 64); // includes the terminator
        if (nameBytes > 64 || nameBytes % 2) return Error::corrupt_directory;
        const std::uint32_t units = nameBytes / 2 ? nameBytes / 2 - 1 : 0;
        for (std::uint32_t i = 0; i < units; ++i) {
            std::uint32_t c = Le16(source, at + std::uint64_t(i) * 2);
            if (c >= 0xd800 && c < 0xe000) {
                const std::uint32_t low = c < 0xdc00 && i + 1 < units ? Le16(source, at + std::uint64_t(i) * 2 + 2) : 0;
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    ++i;
                } else {
                    c = 0xfffd;
                    entry.nameRepaired = true;
                }
            }
            AppendUtf8(entry.name, c);
        }
        for (std::size_t i = 0; i < 16; ++i) entry.classId[i] = std::to_integer<std::uint8_t>(source[static_cast<std::size_t>(at + 80 + i)]);
        entry.stateBits = Le32(source, at + 96);
        entry.created = Le64(source, at + 100);
        entry.modified = Le64(source, at + 108);
        entry.startSector = Le32(source, at + 116);
        // Version 3 writers may leave garbage in the high half of the size.
        if (entry.kind == EntryKind::stream) entry.size = f.sectorSize_ == 512 ? Le32(source, at + 120) : Le64(source, at + 120);
        return Error::none;
    }

    Error walk() {
        if (const auto error = Chain(f.fat_, directoryStart, f.sectorCount_, false, 0, directory); error != Error::none) return error;
        if (directory.empty()) return Error::corrupt_directory;
        for (const auto sector : directory)
            if (!whole(sector)) return Error::truncated;
        const auto count = slots();
        std::vector<bool> reached(static_cast<std::size_t>(count));
        struct Pending { std::uint32_t id, parent; };
        std::vector<Pending> pending{{0, noEntry}};     // depth-first over storages
        std::vector<std::uint32_t> siblings, ancestors; // one storage's children in tree order
        reached[0] = true;
        std::uint64_t admitted = 0;
        while (!pending.empty()) {
            const auto [id, parent] = pending.back();
            pending.pop_back();
            Entry entry;
            if (const auto error = parse(id, entry); error != Error::none) return error;
            if ((entry.kind == EntryKind::root) != (id == 0)) return Error::corrupt_directory;
            const auto index = static_cast<std::uint32_t>(f.entries_.size());
            entry.parent = parent;
            if (parent != noEntry) {
                entry.depth = f.entries_[parent].depth + 1;
                if (entry.depth > f.limits_.maximumDepth) return Error::depth_limit;
                f.entries_[parent].children.push_back(index);
            }
            const bool container = entry.kind != EntryKind::stream;
            f.entries_.push_back(std::move(entry));
            if (!container) continue;
            // In-order walk of the sibling tree; `reached` stops cycles and shared nodes.
            siblings.clear();
            ancestors.clear();
            std::uint32_t node = Le32(f.source_, slot(id) + 76);
            while (node != noEntry || !ancestors.empty()) {
                if (node != noEntry) {
                    if (node >= count || reached[node]) return Error::corrupt_directory;
                    if (++admitted > f.limits_.maximumEntries) return Error::entry_limit;
                    reached[node] = true;
                    ancestors.push_back(node);
                    node = Le32(f.source_, slot(node) + 68);
                } else {
                    const auto current = ancestors.back();
                    ancestors.pop_back();
                    siblings.push_back(current);
                    node = Le32(f.source_, slot(current) + 72);
                }
            }
            for (auto it = siblings.rbegin(); it != siblings.rend(); ++it) pending.push_back({*it, index});
        }
        for (std::uint32_t id = 0; id < count; ++id)
            if (!reached[id] && Le(f.source_, slot(id) + 66, 1) != 0) ++f.orphans_;
        return Error::none;
    }

    Error miniStream() {
        const auto start = f.entries_[0].startSector;
        if (f.miniFat_.empty() || start == endOfChain || start == freeSector) return Error::none;
        return Chain(f.fat_, start, f.sectorCount_, false, 0, f.miniSectors_);
    }
    Error run() {
        for (const auto step : {&Parser::header, &Parser::allocationTable, &Parser::miniTable, &Parser::walk, &Parser::miniStream})
            if (const auto error = (this->*step)(); error != Error::none) return error;
        return Error::none;
    }
};

bool HasSignature(Bytes source) noexcept {
    if (source.size() < signature.size()) return false;
    for (std::size_t i = 0; i < signature.size(); ++i)
        if (std::to_integer<std::uint8_t>(source[i]) != signature[i]) return false;
    return true;
}

OpenResult Open(Bytes source, const Limits& limits) noexcept {
    const auto fail = [](Error error) {
        OpenResult result;
        result.error = error;
        return result;
    };
    if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
    try {
        OpenResult result;
        result.file.source_ = source;
        result.file.limits_ = limits;
        File::Parser parser{result.file, {}};
        if (const auto error = parser.run(); error != Error::none) return fail(error);
        return result;
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}

std::uint32_t File::find(std::string_view path, std::uint32_t base) const noexcept {
    if (base >= entries_.size()) return noEntry;
    std::uint32_t at = base;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto name = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
        if (slash != std::string_view::npos && path.empty()) return noEntry; // trailing slash
        std::uint32_t match = noEntry;
        for (const auto child : entries_[at].children) {
            if (entries_[child].name == name) {
                match = child;
                break;
            }
            if (match == noEntry && SameIgnoringCase(entries_[child].name, name)) match = child;
        }
        if (match == noEntry) return noEntry;
        at = match;
    }
    return at;
}

ReadResult File::read(std::string_view path, std::uint32_t base) const noexcept {
    return read(find(path, base));
}

ReadResult File::read(std::uint32_t index) const noexcept {
    const auto fail = [](Error error) {
        ReadResult result;
        result.error = error;
        return result;
    };
    if (index >= entries_.size()) return fail(Error::not_found);
    const auto& entry = entries_[index];
    if (entry.kind != EntryKind::stream) return fail(Error::not_a_stream);
    if (entry.size == 0) return {};
    if (entry.size > source_.size()) return fail(Error::truncated); // before sizing anything from it
    if (entry.size > limits_.maximumStreamBytes) return fail(Error::stream_limit);
    try {
        ReadResult result;
        const bool mini = entry.size < miniCutoff;
        const std::uint64_t unit = mini ? miniSectorSize : sectorSize_;
        const std::uint64_t available = mini ? std::uint64_t(miniSectors_.size()) * (sectorSize_ / miniSectorSize) : sectorCount_;
        const std::uint64_t wanted = (entry.size + unit - 1) / unit;
        if (wanted > available) return fail(mini ? Error::corrupt_chain : Error::truncated);
        std::vector<std::uint32_t> chain;
        if (const auto error = Chain(mini ? miniFat_ : fat_, entry.startSector, available, mini, wanted, chain); error != Error::none)
            return fail(error);
        result.bytes.reserve(static_cast<std::size_t>(entry.size));
        const std::uint32_t perSector = sectorSize_ / miniSectorSize;
        for (const auto sector : chain) {
            const std::uint64_t at = mini
                ? (std::uint64_t(miniSectors_[sector / perSector]) + 1) * sectorSize_ + std::uint64_t(sector % perSector) * miniSectorSize
                : (std::uint64_t(sector) + 1) * sectorSize_;
            const std::uint64_t take = std::min<std::uint64_t>(unit, entry.size - result.bytes.size());
            if (at > source_.size() || take > source_.size() - at) return fail(Error::truncated);
            const auto part = source_.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(take));
            result.bytes.insert(result.bytes.end(), part.begin(), part.end());
        }
        return result;
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}

std::string File::path(std::uint32_t index) const {
    std::vector<std::uint32_t> parts;
    while (index < entries_.size() && entries_[index].parent != noEntry) {
        parts.push_back(index);
        index = entries_[index].parent;
    }
    std::string result;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (it != parts.rbegin()) result += '/';
        result += entries_[*it].name;
    }
    return result;
}

std::string ClassIdText(const std::array<std::uint8_t, 16>& id) {
    constexpr std::array<std::uint8_t, 16> order{3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string text;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) text += '-';
        text += digits[id[order[i]] >> 4];
        text += digits[id[order[i]] & 15];
    }
    return text;
}

std::string EscapeName(std::string_view name) {
    if (name.empty()) return "%";
    constexpr std::string_view digits = "0123456789ABCDEF";
    const bool dots = name == "." || name == "..";
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        // U+0080..U+009F (C1 controls) are encoded C2 80..C2 9F.
        const auto next = i + 1 < name.size() ? static_cast<unsigned char>(name[i + 1]) : 0u;
        const auto previous = i ? static_cast<unsigned char>(name[i - 1]) : 0u;
        const bool c1 = (c == 0xc2 && next >= 0x80 && next < 0xa0) || (previous == 0xc2 && c >= 0x80 && c < 0xa0);
        if (dots || c < 0x20 || c == 0x7f || c1 || std::string_view("%/\\:*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos) {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

ArchiveResult ToArchive(const File& file, std::uint64_t maximumBytes) noexcept {
    namespace models = arken::file_conversion::v1::models;
    const auto fail = [](Error error) {
        ArchiveResult result;
        result.error = error;
        return result;
    };
    try {
        ArchiveResult result;
        const auto& entries = file.entries();
        std::uint64_t used = 0;
        // entries[i] is archive entry i - 1; a parent precedes its children.
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            const auto& entry = entries[i];
            if (std::any_of(entry.classId.begin(), entry.classId.end(), [](std::uint8_t b) { return b != 0; })) ++result.classIdsDropped;
            if (entry.stateBits) ++result.stateBitsDropped;
            if (entry.created) ++result.timestampsDropped;
            std::set<std::string_view> names; // unique siblings make unique paths
            for (const auto child : entry.children)
                if (!names.insert(entries[child].name).second) return fail(Error::duplicate_path);
            if (i == 0) {
                if (entry.modified) ++result.timestampsDropped;
                continue;
            }
            const auto escaped = EscapeName(entry.name);
            if (escaped != entry.name) ++result.namesEscaped;
            if (entry.nameRepaired) ++result.namesRepaired;
            static const std::string none;
            const auto& parent = entry.parent == 0 ? none : result.archive.entries[entry.parent - 1].path;
            const std::uint64_t cost = sizeof(models::ArchiveEntry) + parent.size() + 1 + escaped.size() + entry.size;
            if (entry.size > file.sourceBytes()) return fail(Error::truncated);
            if (cost > maximumBytes - used) return fail(Error::stream_limit); // no overflow: size is bounded above
            used += cost;
            models::ArchiveEntry out;
            out.path = parent.empty() ? escaped : parent + '/' + escaped;
            if (entry.kind == EntryKind::storage) {
                out.kind = models::ArchiveEntryKind::directory;
                ++result.storages;
            } else {
                auto data = file.read(i);
                if (!data) return fail(data.error);
                result.streamBytes += data.bytes.size();
                out.data = std::move(data.bytes);
                ++result.streams;
            }
            if (entry.modified) {
                out.hasModified = true;
                if (entry.modified % 10'000'000) ++result.timestampsRounded;
                out.modifiedUnixSeconds = static_cast<std::int64_t>(entry.modified / 10'000'000) - 11'644'473'600;
            }
            result.archive.entries.push_back(std::move(out));
        }
        return result;
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::wrong_magic: return "wrong_magic";
    case Error::invalid_header: return "invalid_header";
    case Error::unsupported_version: return "unsupported_version";
    case Error::sector_limit: return "sector_limit";
    case Error::corrupt_fat: return "corrupt_fat";
    case Error::corrupt_chain: return "corrupt_chain";
    case Error::corrupt_directory: return "corrupt_directory";
    case Error::entry_limit: return "entry_limit";
    case Error::depth_limit: return "depth_limit";
    case Error::stream_limit: return "stream_limit";
    case Error::not_found: return "not_found";
    case Error::not_a_stream: return "not_a_stream";
    case Error::duplicate_path: return "duplicate_path";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "The compound file was read.";
    case Error::source_limit: return "The compound file is larger than this conversion admits.";
    case Error::truncated: return "The compound file is truncated: it refers to data past its end.";
    case Error::wrong_magic: return "The file is not an OLE2 compound file.";
    case Error::invalid_header: return "The compound file header is invalid.";
    case Error::unsupported_version: return "Only compound files with 512 or 4096-byte sectors and 64-byte mini sectors are supported.";
    case Error::sector_limit: return "The compound file has more sectors than this conversion admits.";
    case Error::corrupt_fat: return "The compound file's sector allocation table is corrupt.";
    case Error::corrupt_chain: return "A sector chain in the compound file is cyclic, broken or shorter than its declared size.";
    case Error::corrupt_directory: return "The compound file's directory is corrupt.";
    case Error::entry_limit: return "The compound file has more streams and storages than this conversion admits.";
    case Error::depth_limit: return "The compound file's storages are nested deeper than this conversion admits.";
    case Error::stream_limit: return "The compound file's streams are larger than this conversion admits.";
    case Error::not_found: return "The compound file has no stream with that name.";
    case Error::not_a_stream: return "The named compound file entry is a storage, not a stream.";
    case Error::duplicate_path: return "Two entries of the compound file have the same name.";
    case Error::allocation_failed: return "Reading the compound file ran out of memory.";
    }
    return "Reading the compound file failed.";
}
} // namespace arken::fmt::cfb
