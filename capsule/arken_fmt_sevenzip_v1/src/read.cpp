#include "arken_fmt_tar_v1/archive_rules.hpp"
#include "internal.hpp"
#include <7zCrc.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

namespace arken::fmt::sevenzip {
namespace detail {
std::uint32_t Crc(const void* data, std::size_t size) noexcept {
    static const bool ready = (CrcGenerateTable(), true);
    (void)ready;
    return CrcCalc(data, size);
}

Arena::Arena(std::uint64_t budget) noexcept : gate_{{&Arena::Allocate, &Arena::Free}, this}, budget_(budget) {}
Arena::~Arena() {
    while (blocks_) {
        auto* next = blocks_->next;
        std::free(blocks_);
        blocks_ = next;
    }
}
void* Arena::Allocate(ISzAllocPtr base, std::size_t size) noexcept {
    auto& self = *reinterpret_cast<const Gate*>(base)->self; // vt is the first member
    if (size > self.budget_ - self.used_) { self.refused_ = true; return nullptr; }
    if (size > static_cast<std::size_t>(-1) - sizeof(Block)) { self.refused_ = true; return nullptr; }
    auto* block = static_cast<Block*>(std::malloc(sizeof(Block) + size));
    if (!block) return nullptr;
    *block = Block{nullptr, self.blocks_, size};
    if (self.blocks_) self.blocks_->previous = block;
    self.blocks_ = block;
    self.used_ += size;
    return block + 1;
}
void Arena::Free(ISzAllocPtr base, void* address) noexcept {
    if (!address) return;
    auto& self = *reinterpret_cast<const Gate*>(base)->self;
    auto* block = static_cast<Block*>(address) - 1;
    (block->previous ? block->previous->next : self.blocks_) = block->next;
    if (block->next) block->next->previous = block->previous;
    self.used_ -= block->size;
    std::free(block);
}
}

namespace {
using namespace detail;
namespace rules = arken::fmt::archive_rules;
namespace models = arken::file_conversion::v1::models;

std::uint32_t Le32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
std::uint64_t Le64(const std::uint8_t* p) noexcept { return Le32(p) | (std::uint64_t(Le32(p + 4)) << 32); }

// Seekable view of three consecutive parts: a rewritten start header, the archive's packed
// area, and its (decoded) header. The SDK reads it as one archive with a plain header.
class PartsStream {
public:
    explicit PartsStream(std::array<Bytes, 3> parts) noexcept : gate_{{&Look, &Skip, &Read, &Seek}, this}, parts_(parts) {
        for (const auto part : parts_) size_ += part.size();
    }
    PartsStream(const PartsStream&) = delete;
    PartsStream& operator=(const PartsStream&) = delete;
    [[nodiscard]] ILookInStreamPtr get() const noexcept { return &gate_.vt; }

private:
    struct Gate { ILookInStream vt; PartsStream* self; };
    static PartsStream& Self(ILookInStreamPtr base) noexcept { return *reinterpret_cast<const Gate*>(base)->self; }
    static SRes Look(ILookInStreamPtr base, const void** buffer, std::size_t* size) noexcept {
        auto& self = Self(base);
        auto offset = self.position_;
        for (const auto part : self.parts_) {
            if (offset < part.size()) {
                *buffer = part.data() + offset;
                *size = std::min(*size, part.size() - static_cast<std::size_t>(offset));
                return SZ_OK;
            }
            offset -= part.size();
        }
        *buffer = self.parts_[0].data();
        *size = 0;
        return SZ_OK;
    }
    static SRes Skip(ILookInStreamPtr base, std::size_t offset) noexcept { // only after a Look of at least this size
        Self(base).position_ += offset;
        return SZ_OK;
    }
    static SRes Read(ILookInStreamPtr base, void* buffer, std::size_t* size) noexcept {
        const void* source = nullptr;
        (void)Look(base, &source, size);
        if (*size) std::memcpy(buffer, source, *size);
        return Skip(base, *size);
    }
    static SRes Seek(ILookInStreamPtr base, Int64* position, ESzSeek origin) noexcept {
        auto& self = Self(base);
        const auto from = origin == SZ_SEEK_SET ? 0 : static_cast<std::int64_t>(origin == SZ_SEEK_CUR ? self.position_ : self.size_);
        const auto size = static_cast<std::int64_t>(self.size_);
        if (*position < -from || *position > size - from) return SZ_ERROR_READ;
        self.position_ = static_cast<std::uint64_t>(from + *position);
        *position = from + *position;
        return SZ_OK;
    }
    Gate gate_;
    std::array<Bytes, 3> parts_;
    std::uint64_t size_ = 0, position_ = 0;
};
struct OpenArchive { // CSzArEx whose blocks belong to an Arena
    explicit OpenArchive(std::uint64_t budget) noexcept : arena(budget) { SzArEx_Init(&db); }
    Arena arena;
    CSzArEx db;
};

// Packed streams of one folder, bounds-checked. firstStream is the folder's index into packSizes.
Error PackedParts(const Streams& streams, const Folder& folder, std::uint64_t packPosition, Bytes area, std::vector<Bytes>& out) {
    out.clear();
    for (std::uint32_t i = 0; i < folder.packs; ++i) {
        const auto size = streams.packSizes[folder.firstPack + i];
        if (packPosition > area.size() || size > area.size() - packPosition) return Error::invalid_header;
        out.push_back(area.subspan(static_cast<std::size_t>(packPosition), static_cast<std::size_t>(size)));
        packPosition += size;
    }
    return Error::none;
}

// UTF-16LE name without its terminator.
Error DecodeName(const std::uint8_t* p, std::size_t units, std::string& out) {
    if (units > rules::maximumPathBytes) return Error::path_limit; // UTF-8 is never shorter
    for (std::size_t i = 0; i < units; ++i) {
        std::uint32_t c = std::uint32_t(p[2 * i]) | (std::uint32_t(p[2 * i + 1]) << 8);
        if (c >= 0xd800 && c <= 0xdfff) {
            if (c >= 0xdc00 || i + 1 == units) return Error::invalid_path_encoding;
            const std::uint32_t low = std::uint32_t(p[2 * i + 2]) | (std::uint32_t(p[2 * i + 3]) << 8);
            if (low < 0xdc00 || low > 0xdfff) return Error::invalid_path_encoding;
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            ++i;
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 63)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xe0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (c & 63)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (c & 63)));
        }
    }
    return Error::none;
}
Error FromPath(rules::PathError error) noexcept {
    switch (error) {
    case rules::PathError::none: return Error::none;
    case rules::PathError::dot_segment: return Error::dot_segment_path;
    case rules::PathError::invalid_utf8: return Error::invalid_path_encoding;
    case rules::PathError::too_long: return Error::path_limit;
    default: return Error::unsafe_path;
    }
}
ReadResult Fail(Error error, std::uint64_t entry = 0, std::uint64_t method = 0) {
    ReadResult result;
    result.error = error;
    result.entry = entry;
    result.method = method;
    return result;
}
constexpr std::uint64_t entryCost = sizeof(models::ArchiveEntry);

ReadResult ReadArchive(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
    const auto prefix = std::min(source.size(), sizeof signature);
    if (prefix == 0 || !std::equal(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(prefix), signature)) return Fail(Error::not_sevenzip);
    if (source.size() < startHeaderBytes) return Fail(Error::truncated);
    if (source[6] != 0) return Fail(Error::unsupported_version);
    if (Crc(source.data() + 12, 20) != Le32(source.data() + 8)) return Fail(Error::invalid_checksum);
    const std::uint64_t headerOffset = Le64(source.data() + 12), headerSize = Le64(source.data() + 20);
    const Bytes area = source.subspan(startHeaderBytes);
    ReadResult result;
    if (headerSize == 0) { // an archive without entries has no header at all
        if (headerOffset != 0) return Fail(Error::invalid_header);
        result.statistics.trailingBytesIgnored = area.size();
        return result;
    }
    if (headerOffset > area.size() || headerSize > area.size() - headerOffset) return Fail(Error::truncated);
    const auto headerLimit = std::min(limits.maximumHeaderBytes, limits.maximumModelBytes);
    if (headerSize > headerLimit) return Fail(Error::header_limit);
    Bytes header = area.subspan(static_cast<std::size_t>(headerOffset), static_cast<std::size_t>(headerSize));
    result.statistics.trailingBytesIgnored = area.size() - headerOffset - headerSize;
    if (Crc(header.data(), header.size()) != Le32(source.data() + 28)) return Fail(Error::invalid_checksum);
    const Bytes packedArea = area.first(static_cast<std::size_t>(headerOffset));

    // Encoded header: a folder of its own whose content is the real header. 7-Zip writes one level.
    std::vector<std::uint8_t> decodedHeader;
    std::vector<Bytes> parts;
    if (header[0] == idEncodedHeader) {
        Streams streams;
        if (const auto error = WalkEncodedHeader(header.subspan(1), limits, streams); error != Error::none) return Fail(error);
        const auto& folder = streams.folders[0];
        Work work;
        if (auto checked = CheckFolder(streams, folder, limits, work); checked.error != Error::none) return Fail(checked.error, 0, checked.method);
        if (streams.unpackSizes[folder.mainCoder] > headerLimit) return Fail(Error::header_limit);
        if (const auto error = PackedParts(streams, folder, streams.packOffset, packedArea, parts); error != Error::none) return Fail(error);
        auto decoded = RunFolder(streams, folder, parts, limits);
        if (decoded.error != Error::none) return Fail(decoded.error, 0, decoded.method);
        decodedHeader = std::move(decoded.bytes);
        if (streams.folderCrcDefined[0] && Crc(decodedHeader.data(), decodedHeader.size()) != streams.folderCrcs[0]) return Fail(Error::invalid_checksum);
        header = decodedHeader;
        if (header.empty()) return Fail(Error::invalid_header);
    }
    if (header[0] != idHeader) return Fail(header[0] == idEncodedHeader ? Error::unsupported_header : Error::invalid_header);

    HeaderFacts facts;
    if (const auto error = WalkHeader(header.subspan(1), limits, facts); error != Error::none) return Fail(error);
    const auto& streams = facts.streams;
    // Every folder is checked, and the sum of their sizes bounded, before anything is expanded.
    std::uint64_t used = facts.files * entryCost;
    if (used > limits.maximumModelBytes) return Fail(Error::model_limit);
    for (const auto& folder : streams.folders)
        for (std::uint32_t i = 0; i < folder.coders; ++i)
            if (Classify(streams.coders[folder.firstCoder + i].method) == MethodClass::encrypted) return Fail(Error::encrypted);
    std::vector<std::uint64_t> methodsSeen;
    Work work;
    for (const auto& folder : streams.folders) {
        if (auto checked = CheckFolder(streams, folder, limits, work); checked.error != Error::none) return Fail(checked.error, 0, checked.method);
        const auto size = streams.unpackSizes[folder.firstCoder + folder.mainCoder];
        if (size > limits.maximumModelBytes - used) return Fail(Error::model_limit);
        used += size;
        for (std::uint32_t i = 0; i < folder.coders; ++i) {
            const auto method = streams.coders[folder.firstCoder + i].method;
            if (std::find(methodsSeen.begin(), methodsSeen.end(), method) == methodsSeen.end()) methodsSeen.push_back(method);
        }
    }
    for (const auto method : methodsSeen) {
        if (!result.statistics.methods.empty()) result.statistics.methods += '+';
        result.statistics.methods += MethodName(method);
    }

    // The SDK's own parse is the authority on the header's structure.
    std::array<std::uint8_t, startHeaderBytes> start{};
    std::copy(source.begin(), source.begin() + 8, start.begin());
    const auto put = [&start](std::size_t at, std::uint64_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) start[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    };
    put(12, packedArea.size(), 8);
    put(20, header.size(), 8);
    put(28, Crc(header.data(), header.size()), 4);
    put(8, Crc(start.data() + 12, 20), 4);
    PartsStream stream({Bytes(start), packedArea, header});
    OpenArchive archive(limits.maximumModelBytes);
    auto& db = archive.db;
    if (const auto code = SzArEx_Open(&db, stream.get(), archive.arena.get(), archive.arena.get()); code != SZ_OK) {
        if (code == SZ_ERROR_MEM) return Fail(archive.arena.refused() ? Error::model_limit : Error::allocation_failed);
        return Fail(code == SZ_ERROR_UNSUPPORTED ? Error::unsupported_header : Error::invalid_header);
    }
    result.statistics.propertiesDropped = facts.propertiesDropped;
    if (!db.FolderToFile) { // streams but no files record: nothing owns the content
        for (UInt32 f = 0; f < db.db.NumFolders; ++f)
            if (SzAr_GetFolderUnpackSize(&db.db, f)) return Fail(Error::unsupported_header);
        result.statistics.folders = db.db.NumFolders;
        return result;
    }
    if (db.NumFiles != facts.files || db.db.NumFolders != streams.folders.size()) return Fail(Error::invalid_header);

    auto& statistics = result.statistics;
    statistics.accessTimesDropped = facts.accessTimes;
    statistics.folders = streams.folders.size();
    auto& entries = result.archive.entries;
    entries.reserve(db.NumFiles);
    const auto defined = [](const auto& list, UInt32 i) { return list.Defs != nullptr && SzBitArray_Check(list.Defs, i); };

    // Names and attributes first, so an inadmissible archive is refused before any expansion.
    std::vector<UInt32> sourceIndex; // archive index of each model entry
    sourceIndex.reserve(db.NumFiles);
    for (UInt32 i = 0; i < db.NumFiles; ++i) {
        models::ArchiveEntry entry;
        const bool directory = SzArEx_IsDir(&db, i) != 0;
        if (db.FileNameOffsets) {
            const auto first = db.FileNameOffsets[i], units = db.FileNameOffsets[i + 1] - first - 1;
            if (const auto error = DecodeName(db.FileNames + first * 2, units, entry.path); error != Error::none) return Fail(error, i + 1);
        }
        if (entry.path.empty()) {
            if (db.FileNameOffsets && db.NumFiles != 1) return Fail(Error::missing_name, i + 1);
            entry.path = db.NumFiles == 1 ? "data" : "data-" + std::to_string(i + std::uint64_t(1));
            ++statistics.unnamedEntries;
        }
        if (directory && entry.path.back() == '/') entry.path.pop_back();
        if (const auto error = FromPath(rules::CheckPath(entry.path)); error != Error::none) return Fail(error, i + 1);
        if (entry.path.size() > limits.maximumModelBytes - used) return Fail(Error::model_limit, i + 1);
        used += entry.path.size();
        entry.kind = directory ? models::ArchiveEntryKind::directory : models::ArchiveEntryKind::file;
        const UInt32 attributes = defined(db.Attribs, i) ? db.Attribs.Vals[i] : 0;
        if (attributes & 0x8000u) { // Unix extension: st_mode in the high half
            const auto mode = attributes >> 16;
            const auto type = mode & 0170000u;
            if (type == 0120000u && !directory) entry.kind = models::ArchiveEntryKind::symlink;
            else if (type == 0020000u || type == 0060000u || type == 0010000u || type == 0140000u) {
                ++statistics.specialEntriesSkipped;
                continue;
            }
            entry.mode = mode & 07777u;
        } else {
            if (attributes & 0x7u) ++statistics.windowsAttributesDropped;
            if ((attributes & 0x400u) && !directory) ++statistics.reparsePointsAsFiles;
        }
        if (defined(db.MTime, i)) {
            const auto ticks = std::uint64_t(db.MTime.Vals[i].Low) | (std::uint64_t(db.MTime.Vals[i].High) << 32);
            entry.hasModified = true;
            entry.modifiedUnixSeconds = static_cast<std::int64_t>(ticks / 10'000'000u) - 11'644'473'600;
            if (ticks % 10'000'000u) ++statistics.subsecondTimesRounded;
        }
        if (defined(db.CTime, i)) ++statistics.creationTimesDropped;
        if (entry.kind == models::ArchiveEntryKind::symlink && SzArEx_GetFileSize(&db, i) > rules::maximumPathBytes) return Fail(Error::invalid_link_target, i + 1);
        entries.push_back(std::move(entry));
        sourceIndex.push_back(i);
    }
    if (const auto tree = rules::CheckTree(entries); tree != rules::TreeError::none)
        return Fail(tree == rules::TreeError::duplicate ? Error::duplicate_path : Error::path_conflict);

    std::size_t next = 0; // model entry being filled; entries and folders are both in archive order
    std::uint64_t packPosition = 0;
    for (UInt32 f = 0; f < db.db.NumFolders; ++f) {
        const auto& folder = streams.folders[f];
        const auto folderPack = packPosition;
        for (std::uint32_t i = 0; i < folder.packs; ++i) packPosition += streams.packSizes[folder.firstPack + i]; // the SDK checked the sum
        const auto size = static_cast<std::size_t>(SzAr_GetFolderUnpackSize(&db.db, f));
        std::vector<std::uint8_t> bytes;
        bytes.reserve(size + 1); // never a null pointer for the SDK
        bytes.resize(size);
        SRes code = SZ_ERROR_UNSUPPORTED;
        const auto* coders = streams.coders.data() + folder.firstCoder;
        // The SDK's folder decoder refuses PPMd properties longer than five bytes; RunFolder reads them as 7-Zip does.
        if (std::none_of(coders, coders + folder.coders, [](const Coder& coder) { return Classify(coder.method) == MethodClass::ppmd && coder.propsSize != 5; })) {
            // Largest demand besides PPMd's model: BCJ2's side streams, admitted by CheckFolder.
            Arena memory(std::max<std::uint64_t>(limits.maximumMethodMemoryBytes, limits.maximumModelBytes * 2 + 16u * 1024 * 1024));
            code = SzAr_DecodeFolder(&db.db, f, stream.get(), db.dataPos, bytes.data(), size, memory.get());
            if (code == SZ_ERROR_MEM) return Fail(memory.refused() ? Error::model_limit : Error::allocation_failed);
        }
        if (code == SZ_ERROR_UNSUPPORTED) { // a coder order that the SDK's folder decoder does not run
            bytes = {};
            if (const auto error = PackedParts(streams, folder, streams.packOffset + folderPack, packedArea, parts); error != Error::none) return Fail(error);
            auto decoded = RunFolder(streams, folder, parts, limits);
            if (decoded.error != Error::none) return Fail(decoded.error, 0, decoded.method);
            bytes = std::move(decoded.bytes);
            if (bytes.size() != size) return Fail(Error::corrupt_data);
            code = streams.folderCrcDefined[f] && Crc(bytes.data(), bytes.size()) != streams.folderCrcs[f] ? SZ_ERROR_CRC : SZ_OK;
        }
        if (code != SZ_OK) return Fail(code == SZ_ERROR_CRC ? Error::invalid_checksum : Error::corrupt_data);
        const bool folderCrc = streams.folderCrcDefined[f] != 0;
        for (UInt32 i = db.FolderToFile[f]; i < db.FolderToFile[f + 1]; ++i) {
            const auto offset = db.UnpackPositions[i] - db.UnpackPositions[db.FolderToFile[f]];
            const auto length = SzArEx_GetFileSize(&db, i);
            if (offset > size || length > size - offset) return Fail(Error::invalid_header, i + 1);
            const Bytes content = Bytes(bytes).subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(length));
            if (defined(db.CRCs, i)) {
                if (Crc(content.data(), content.size()) != db.CRCs.Vals[i]) return Fail(Error::invalid_checksum, i + 1);
            } else if (length && !folderCrc) {
                ++statistics.entriesWithoutChecksum;
            }
            while (next < entries.size() && sourceIndex[next] < i) ++next;
            if (next == entries.size() || sourceIndex[next] != i) continue; // skipped special entry
            auto& entry = entries[next];
            if (entry.kind == models::ArchiveEntryKind::symlink) {
                entry.linkTarget.assign(content.begin(), content.end());
            } else if (entry.kind == models::ArchiveEntryKind::file) {
                const auto data = std::as_bytes(content);
                entry.data.assign(data.begin(), data.end());
                statistics.dataBytes += length;
            } else if (length) {
                return Fail(Error::invalid_entry, i + 1);
            }
        }
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (entry.kind == models::ArchiveEntryKind::directory) ++statistics.directories;
        else if (entry.kind == models::ArchiveEntryKind::file) ++statistics.files;
        else if (!rules::CheckLinkTarget(entry.linkTarget)) return Fail(Error::invalid_link_target, sourceIndex[i] + std::uint64_t(1));
        else ++statistics.symlinks;
    }
    return result;
}
}

bool LooksLikeSevenZip(std::span<const std::byte> bytes) noexcept {
    return bytes.size() >= sizeof signature && std::memcmp(bytes.data(), signature, sizeof signature) == 0;
}
ReadResult Read(std::span<const std::byte> source, const Limits& limits) noexcept {
    ReadResult failure; // built outside the handlers: they must not allocate
    try {
        return ReadArchive({reinterpret_cast<const std::uint8_t*>(source.data()), source.size()}, limits);
    } catch (const std::bad_alloc&) {
        failure.error = Error::allocation_failed;
    } catch (...) {
        failure.error = Error::internal_error;
    }
    return failure;
}
} // namespace arken::fmt::sevenzip
