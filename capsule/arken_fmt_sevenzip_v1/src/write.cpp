#include "arken_fmt_tar_v1/archive_rules.hpp"
#include "internal.hpp"
#include <Lzma2Enc.h>
#include <algorithm>
#include <cstring>
#include <new>

namespace arken::fmt::sevenzip {
namespace {
using namespace detail;
namespace rules = arken::fmt::archive_rules;
namespace models = arken::file_conversion::v1::models;
using Kind = models::ArchiveEntryKind;
constexpr UInt32 maximumDictionary = 32u * 1024 * 1024; // encoder memory is about 11.5 times this

WriteResult Fail(Error error, std::uint64_t entry = 0) {
    WriteResult result;
    result.error = error;
    result.entry = entry;
    return result;
}
std::span<const std::byte> Content(const models::ArchiveEntry& entry) noexcept {
    if (entry.kind == Kind::symlink) return std::as_bytes(std::span(entry.linkTarget));
    return entry.data;
}
// The solid stream: every non-empty content, one after the other.
struct Source {
    ISeqInStream vt;
    const std::vector<models::ArchiveEntry>* entries;
    std::size_t index, offset;
    static SRes Read(ISeqInStreamPtr base, void* buffer, std::size_t* size) noexcept {
        auto& self = *reinterpret_cast<Source*>(const_cast<ISeqInStream*>(base)); // vt is the first member
        std::size_t done = 0;
        while (done < *size && self.index < self.entries->size()) {
            const auto content = Content((*self.entries)[self.index]);
            const auto part = std::min(*size - done, content.size() - self.offset);
            if (part) std::memcpy(static_cast<std::byte*>(buffer) + done, content.data() + self.offset, part);
            done += part;
            self.offset += part;
            if (self.offset == content.size()) { ++self.index; self.offset = 0; }
        }
        *size = done;
        return SZ_OK;
    }
};
struct Sink {
    ISeqOutStream vt;
    std::vector<std::byte>* out;
    std::uint64_t maximum;
    Error error;
    static std::size_t Write(ISeqOutStreamPtr base, const void* data, std::size_t size) noexcept {
        auto& self = *reinterpret_cast<Sink*>(const_cast<ISeqOutStream*>(base));
        if (size > self.maximum - self.out->size()) { self.error = Error::output_limit; return 0; }
        try {
            const auto* bytes = static_cast<const std::byte*>(data);
            self.out->insert(self.out->end(), bytes, bytes + size);
        } catch (...) { // no exception may cross the C frames
            self.error = Error::allocation_failed;
            return 0;
        }
        return size;
    }
};
struct EncoderCloser { void operator()(CLzma2Enc* encoder) const noexcept { Lzma2Enc_Destroy(encoder); } };

class Buffer {
public:
    std::vector<std::byte> bytes;
    void byte(std::uint64_t value) { bytes.push_back(static_cast<std::byte>(value & 0xff)); }
    void little(std::uint64_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) byte(value >> (8 * i));
    }
    void number(std::uint64_t value) {
        std::uint8_t first = 0, mask = 0x80;
        unsigned extra = 0;
        for (; extra < 8; ++extra, mask = static_cast<std::uint8_t>(mask >> 1)) {
            if (value < (std::uint64_t(1) << (7 * (extra + 1)))) {
                first = static_cast<std::uint8_t>(first | (value >> (8 * extra)));
                break;
            }
            first |= mask;
        }
        byte(first);
        little(value, extra);
    }
    void bits(const std::vector<bool>& values) { // most significant bit first
        for (std::size_t i = 0; i < values.size(); i += 8) {
            unsigned value = 0;
            for (std::size_t j = 0; j < 8 && i + j < values.size(); ++j)
                if (values[i + j]) value |= 0x80u >> j;
            byte(value);
        }
    }
    void property(std::uint64_t id, const Buffer& content) {
        byte(id);
        number(content.bytes.size());
        bytes.insert(bytes.end(), content.bytes.begin(), content.bytes.end());
    }
    void utf16(std::string_view utf8) { // validated by CheckPath
        for (std::size_t i = 0; i < utf8.size();) {
            const auto lead = static_cast<unsigned char>(utf8[i]);
            const unsigned length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
            std::uint32_t c = length == 1 ? lead : lead & (0xffu >> (length + 1));
            for (unsigned j = 1; j < length; ++j) c = (c << 6) | (static_cast<unsigned char>(utf8[i + j]) & 63u);
            i += length;
            if (c >= 0x10000) {
                c -= 0x10000;
                little(0xd800 + (c >> 10), 2);
                c = 0xdc00 + (c & 0x3ff);
            }
            little(c, 2);
        }
        little(0, 2);
    }
};
Error FromPath(rules::PathError error) noexcept {
    switch (error) {
    case rules::PathError::none: return Error::none;
    case rules::PathError::dot_segment: return Error::dot_segment_path;
    case rules::PathError::invalid_utf8: return Error::invalid_path_encoding;
    case rules::PathError::too_long: return Error::path_limit;
    default: return Error::unsafe_path;
    }
}
constexpr std::int64_t epochShift = 11'644'473'600; // seconds from 1601 to 1970
constexpr std::int64_t maximumSeconds = static_cast<std::int64_t>(~std::uint64_t(0) / 10'000'000u) - epochShift;

std::uint32_t Attributes(const models::ArchiveEntry& entry) noexcept {
    std::uint32_t type = 0100000, mode = 0644, windows = 0x20; // FILE_ATTRIBUTE_ARCHIVE
    if (entry.kind == Kind::directory) { type = 0040000; mode = 0755; windows = 0x10; }
    if (entry.kind == Kind::symlink) { type = 0120000; mode = 0777; }
    if (entry.mode) mode = entry.mode & 07777;
    if (!(mode & 0200)) windows |= 1; // read-only, as 7-Zip does
    return windows | 0x8000u | ((type | mode) << 16);
}

WriteResult WriteArchive(const Archive& archive, int level, const Limits& limits) {
    if (level < 0 || level > 9) return Fail(Error::invalid_level);
    const auto& entries = archive.entries;
    if (entries.size() > limits.maximumEntries) return Fail(Error::entry_limit);
    std::uint64_t total = 0, streams = 0, times = 0;
    std::vector<bool> empty(entries.size()), emptyFile, timed(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (const auto error = FromPath(rules::CheckPath(entry.path)); error != Error::none) return Fail(error, i + 1);
        if ((entry.kind != Kind::file && !entry.data.empty()) || (entry.kind != Kind::symlink && !entry.linkTarget.empty())) return Fail(Error::invalid_entry, i + 1);
        if (entry.kind == Kind::symlink && !rules::CheckLinkTarget(entry.linkTarget)) return Fail(Error::invalid_link_target, i + 1);
        if (entry.hasModified) {
            if (entry.modifiedUnixSeconds < -epochShift || entry.modifiedUnixSeconds > maximumSeconds) return Fail(Error::time_range, i + 1);
            timed[i] = true;
            ++times;
        }
        const auto size = Content(entry).size();
        if (size > limits.maximumModelBytes - total) return Fail(Error::model_limit, i + 1);
        total += size;
        if (size) ++streams;
        else {
            empty[i] = true;
            emptyFile.push_back(entry.kind == Kind::file);
        }
    }
    if (const auto tree = rules::CheckTree(entries); tree != rules::TreeError::none)
        return Fail(tree == rules::TreeError::duplicate ? Error::duplicate_path : Error::path_conflict);
    if (limits.maximumOutputBytes < startHeaderBytes) return Fail(Error::output_limit);

    WriteResult result;
    auto& out = result.bytes;
    out.resize(startHeaderBytes);
    Byte dictionary = 0;
    if (streams) {
        // Bounded by the dictionary, not by the source: ample for every level and refused before allocation.
        Arena arena(1024ull * 1024 * 1024);
        const std::unique_ptr<CLzma2Enc, EncoderCloser> encoder(Lzma2Enc_Create(arena.get(), arena.get()));
        if (!encoder) return Fail(Error::allocation_failed);
        CLzma2EncProps props;
        Lzma2EncProps_Init(&props);
        props.lzmaProps.level = level;
        props.lzmaProps.numThreads = 1;
        props.lzmaProps.reduceSize = total;
        if (level >= 5) props.lzmaProps.dictSize = maximumDictionary; // reduced to the data size by the SDK
        props.blockSize = LZMA2_ENC_PROPS_BLOCK_SIZE_SOLID;
        props.numBlockThreads_Max = 1;
        props.numTotalThreads = 1;
        if (Lzma2Enc_SetProps(encoder.get(), &props) != SZ_OK) return Fail(Error::internal_error);
        dictionary = Lzma2Enc_WriteProperties(encoder.get());
        Source source{{&Source::Read}, &entries, 0, 0};
        Sink sink{{&Sink::Write}, &out, limits.maximumOutputBytes, Error::none};
        const auto code = Lzma2Enc_Encode2(encoder.get(), &sink.vt, nullptr, nullptr, &source.vt, nullptr, 0, nullptr);
        if (code != SZ_OK) {
            if (sink.error != Error::none) return Fail(sink.error);
            return Fail(code == SZ_ERROR_MEM ? Error::allocation_failed : Error::internal_error);
        }
    }
    const std::uint64_t packed = out.size() - startHeaderBytes;
    Buffer header;
    if (!entries.empty()) {
        header.byte(idHeader);
        if (streams) {
            header.byte(idMainStreams);
            header.byte(idPackInfo); header.number(0); header.number(1);
            header.byte(idSize); header.number(packed);
            header.byte(idEnd);
            header.byte(idUnpackInfo);
            header.byte(idFolder); header.number(1); header.byte(0); // one folder, not external
            header.number(1);                                        // one coder: id size 1, has properties
            header.byte(0x21); header.byte(0x21); header.number(1); header.byte(dictionary);
            header.byte(idCodersUnpackSize); header.number(total);
            header.byte(idEnd);
            header.byte(idSubStreams);
            header.byte(idNumUnpackStream); header.number(streams);
            if (streams > 1) {
                header.byte(idSize);
                std::uint64_t left = streams;
                for (std::size_t i = 0; i < entries.size(); ++i)
                    if (!empty[i] && --left) header.number(Content(entries[i]).size()); // the last one is implied
            }
            header.byte(idCrc); header.byte(1); // all defined
            for (std::size_t i = 0; i < entries.size(); ++i)
                if (!empty[i]) header.little(Crc(Content(entries[i]).data(), Content(entries[i]).size()), 4);
            header.byte(idEnd);
            header.byte(idEnd);
        }
        header.byte(idFiles);
        header.number(entries.size());
        if (!emptyFile.empty()) {
            Buffer content;
            content.bits(empty);
            header.property(idEmptyStream, content);
            if (std::find(emptyFile.begin(), emptyFile.end(), true) != emptyFile.end()) {
                Buffer files;
                files.bits(emptyFile);
                header.property(idEmptyFile, files);
            }
        }
        Buffer names;
        names.byte(0);
        for (const auto& entry : entries) names.utf16(entry.path);
        header.property(idNames, names);
        if (times) {
            Buffer content;
            content.byte(times == entries.size());
            if (times != entries.size()) content.bits(timed);
            content.byte(0);
            for (const auto& entry : entries)
                if (entry.hasModified) content.little(static_cast<std::uint64_t>(entry.modifiedUnixSeconds + epochShift) * 10'000'000u, 8);
            header.property(idModificationTime, content);
        }
        Buffer attributes;
        attributes.byte(1);
        attributes.byte(0);
        for (const auto& entry : entries) attributes.little(Attributes(entry), 4);
        header.property(idAttributes, attributes);
        header.byte(idEnd);
        header.byte(idEnd);
    }
    if (header.bytes.size() > limits.maximumOutputBytes - out.size()) return Fail(Error::output_limit);
    out.insert(out.end(), header.bytes.begin(), header.bytes.end());
    Buffer next;
    next.little(packed, 8);
    next.little(header.bytes.size(), 8);
    next.little(Crc(header.bytes.data(), header.bytes.size()), 4);
    Buffer start;
    for (const auto b : signature) start.byte(b);
    start.byte(0); // format version 0.4
    start.byte(4);
    start.little(Crc(next.bytes.data(), next.bytes.size()), 4);
    std::copy(start.bytes.begin(), start.bytes.end(), out.begin());
    std::copy(next.bytes.begin(), next.bytes.end(), out.begin() + 12);
    return result;
}
}

WriteResult Write(const Archive& archive, int level, const Limits& limits) noexcept {
    WriteResult failure;
    try {
        return WriteArchive(archive, level, limits);
    } catch (const std::bad_alloc&) {
        failure.error = Error::allocation_failed;
    } catch (...) {
        failure.error = Error::internal_error;
    }
    return failure;
}
} // namespace arken::fmt::sevenzip
