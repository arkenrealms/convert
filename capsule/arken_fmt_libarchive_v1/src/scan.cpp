#include "scan.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::libarchive {
namespace {
using Bytes = std::span<const std::byte>;
bool Has(Bytes bytes, std::uint64_t at, std::string_view text) noexcept {
    return at <= bytes.size() && bytes.size() - at >= text.size() && !std::memcmp(bytes.data() + at, text.data(), text.size());
}
std::uint32_t At(Bytes bytes, std::uint64_t at) noexcept { return std::to_integer<std::uint32_t>(bytes[at]); }
std::uint32_t Le16(Bytes bytes, std::uint64_t at) noexcept { return At(bytes, at) | At(bytes, at + 1) << 8; }
std::uint32_t Le32(Bytes bytes, std::uint64_t at) noexcept { return Le16(bytes, at) | Le16(bytes, at + 2) << 16; }

constexpr std::string_view rar4{"Rar!\x1a\x07\x00", 7}, rar5{"Rar!\x1a\x07\x01\x00", 8};
constexpr std::uint64_t isoDescriptors = 32768;
}

bool LooksLike(Format format, Bytes bytes) noexcept {
    switch (format) {
        case Format::rar: return Has(bytes, 0, rar4) || Has(bytes, 0, rar5);
        case Format::cab: return Has(bytes, 0, std::string_view("MSCF\0\0\0\0", 8));
        case Format::lha:
            return bytes.size() >= 22 && Has(bytes, 2, "-l") && (At(bytes, 4) == 'h' || At(bytes, 4) == 'z')
                && At(bytes, 6) == '-' && At(bytes, 20) <= 3;
        case Format::cpio:
            return Has(bytes, 0, "070701") || Has(bytes, 0, "070702") || Has(bytes, 0, "070707") || Has(bytes, 0, "070727")
                || Has(bytes, 0, "\xc7\x71") || Has(bytes, 0, "\x71\xc7");
        case Format::ar: return Has(bytes, 0, "!<arch>\n");
        case Format::iso: return Has(bytes, isoDescriptors + 1, "CD001");
    }
    return false;
}

namespace detail {
std::uint64_t TrailingBytes(Bytes bytes, std::uint64_t from) noexcept {
    for (auto at = from; at < bytes.size(); ++at)
        if (bytes[at] != std::byte{0}) return bytes.size() - at;
    return 0;
}
namespace {
Scan Fail(Error error, std::uint64_t entry = 0) {
    Scan scan;
    scan.error = error; scan.entry = entry;
    return scan;
}
void CountService(ReadStatistics& statistics, std::string_view name) {
    if (name == "CMT") ++statistics.commentsDropped;
    else if (name == "STM") ++statistics.streamsDropped;
    else if (name != "QO") ++statistics.serviceRecordsDropped; // QO: a copy of the headers for quick listing
}
std::string_view Text(Bytes bytes, std::uint64_t at, std::uint64_t size) noexcept {
    return {reinterpret_cast<const char*>(bytes.data() + at), static_cast<std::size_t>(size)};
}

// RAR 1.5 to 4.x: blocks of crc16, type, flags, header size and an optional data size.
Scan ScanRar4(Bytes bytes, const Limits& limits, ReadStatistics& statistics) {
    Scan scan;
    std::uint64_t at = rar4.size(), files = 0;
    bool ended = false, modern = false;
    while (!ended && at < bytes.size()) {
        const std::uint64_t left = bytes.size() - at;
        if (left < 7) return Fail(Error::truncated);
        const auto type = At(bytes, at + 2), flags = Le16(bytes, at + 3), headerSize = Le16(bytes, at + 5);
        if (headerSize < 7) return Fail(Error::invalid_header, files + 1);
        if (headerSize > left) return Fail(Error::truncated);
        std::uint64_t data = 0;
        if (type == 0x73) {
            if (flags & 0x0080) return Fail(Error::encrypted);
            if (flags & 0x0001) return Fail(Error::multi_volume);
            if (flags & 0x0002) ++statistics.commentsDropped;
        } else if (type == 0x74 || type == 0x7a) {
            if (headerSize < 32) return Fail(Error::invalid_header, files + 1);
            data = Le32(bytes, at + 7);
            std::uint64_t name = 32;
            if (flags & 0x0100) {
                if (headerSize < 40) return Fail(Error::invalid_header, files + 1);
                data |= std::uint64_t(Le32(bytes, at + 32)) << 32;
                name = 40;
            }
            const std::uint64_t nameSize = Le16(bytes, at + 26);
            if (nameSize > headerSize - name) return Fail(Error::invalid_header, files + 1);
            if (type == 0x74) {
                if (!(flags & 0x0200) && Text(bytes, at + name, nameSize).find('\0') != std::string_view::npos) return Fail(Error::unsafe_path, files + 1);
                if (++files > limits.maximumEntries) return Fail(Error::entry_limit);
                if (flags & 0x0004) return Fail(Error::encrypted, files);
                if (flags & 0x0003) return Fail(Error::multi_volume, files);
                if (flags & 0x0010) return Fail(Error::solid_archive, files);
                if (flags & 0x0008) ++statistics.commentsDropped;
                // libarchive decodes only the RAR 2.9 to 4.x bit stream and would misread older ones.
                if (At(bytes, at + 24) < 29 && At(bytes, at + 25) != 0x30) return Fail(Error::unsupported_compression, files);
                if (At(bytes, at + 24) >= 29) modern = true;
                scan.checksums.push_back(Le32(bytes, at + 16));
            } else CountService(statistics, Text(bytes, at + name, nameSize));
        } else {
            if (flags & 0x8000) {
                if (headerSize < 11) return Fail(Error::invalid_header, files + 1);
                data = Le32(bytes, at + 7);
            }
            if (type == 0x7b) {
                if (flags & 0x0001) return Fail(Error::multi_volume);
                ended = true;
            } else if (type == 0x75) ++statistics.commentsDropped;
            else if (type >= 0x76 && type <= 0x79) ++statistics.serviceRecordsDropped;
            else return Fail(Error::invalid_header, files + 1);
        }
        if (data > left - headerSize) return Fail(Error::truncated, type == 0x74 ? files : 0);
        at += headerSize + data;
    }
    // RAR 3 and later always write the end block; without it such a file has lost its tail.
    if (!ended && (modern || !files)) return Fail(Error::truncated);
    statistics.endMarkerMissing = !ended;
    statistics.trailingBytesIgnored = TrailingBytes(bytes, at);
    scan.entries = files;
    return scan;
}

// Bounded reader over one RAR 5 header or extra area.
struct Cursor {
    Bytes bytes;
    std::uint64_t at = 0, end = 0;
    bool number(std::uint64_t& value) noexcept {
        value = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            if (at >= end) return false;
            const std::uint64_t byte = At(bytes, at++);
            if (shift == 63 && (byte & 0x7e)) return false;
            value |= (byte & 0x7f) << shift;
            if (!(byte & 0x80)) return true;
        }
        return false;
    }
    bool skip(std::uint64_t count) noexcept {
        if (count > end - at) return false;
        at += count;
        return true;
    }
};
Scan ScanRar5(Bytes bytes, const Limits& limits, ReadStatistics& statistics) {
    Scan scan;
    std::uint64_t at = rar5.size(), files = 0;
    for (;;) {
        Cursor cursor{bytes, at, bytes.size()};
        std::uint64_t headerSize = 0, type = 0, flags = 0, extra = 0, data = 0;
        if (!cursor.skip(4) || !cursor.number(headerSize)) return Fail(Error::truncated);
        if (!headerSize || headerSize > 2 * 1024 * 1024) return Fail(Error::invalid_header, files + 1);
        if (headerSize > cursor.end - cursor.at) return Fail(Error::truncated);
        cursor.end = cursor.at + headerSize;
        const auto next = cursor.end;
        if (!cursor.number(type) || !cursor.number(flags) || ((flags & 1) && !cursor.number(extra))
            || ((flags & 2) && !cursor.number(data)) || extra > cursor.end - cursor.at)
            return Fail(Error::invalid_header, files + 1);
        if (type == 4) return Fail(Error::encrypted);
        if (type == 1) {
            std::uint64_t archiveFlags = 0;
            if (!cursor.number(archiveFlags)) return Fail(Error::invalid_header);
            if (archiveFlags & 1) return Fail(Error::multi_volume);
        } else if (type == 2 || type == 3) {
            if (type == 2 && ++files > limits.maximumEntries) return Fail(Error::entry_limit);
            if (flags & 0x18) return Fail(Error::multi_volume, files);
            std::uint64_t fileFlags = 0, ignored = 0, nameSize = 0;
            if (!cursor.number(fileFlags) || !cursor.number(ignored) || !cursor.number(ignored)
                || !cursor.skip((fileFlags & 2 ? 4 : 0) + (fileFlags & 4 ? 4 : 0))
                || !cursor.number(ignored) || !cursor.number(ignored) || !cursor.number(nameSize)
                || nameSize > cursor.end - cursor.at)
                return Fail(Error::invalid_header, files);
            if (type == 3) CountService(statistics, Text(bytes, cursor.at, nameSize));
            else if (Text(bytes, cursor.at, nameSize).find('\0') != std::string_view::npos) return Fail(Error::unsafe_path, files);
            Cursor record{bytes, next - extra, next};
            while (extra && record.at < record.end) {
                std::uint64_t size = 0, id = 0;
                if (!record.number(size) || size > record.end - record.at) return Fail(Error::invalid_header, files);
                Cursor body{bytes, record.at, record.at + size};
                record.at += size;
                if (!body.number(id)) return Fail(Error::invalid_header, files);
                if (id == 1) return Fail(Error::encrypted, files);
                if (id != 5 || type != 2) continue;
                std::uint64_t kind = 0, targetSize = 0;
                if (!body.number(kind) || !body.number(ignored) || !body.number(targetSize) || targetSize > body.end - body.at)
                    return Fail(Error::invalid_header, files);
                if (kind == 0 || kind > 5) return Fail(Error::unsupported_entry_type, files);
                if (Text(bytes, body.at, targetSize).find('\0') != std::string_view::npos) return Fail(Error::invalid_link_target, files);
                if (kind == 3 || kind == 5) {
                    if (!scan.redirections.empty() && scan.redirections.back().file == files - 1) return Fail(Error::invalid_header, files);
                    scan.redirections.push_back({files - 1, kind == 3 ? Redirection::Kind::junction : Redirection::Kind::copy,
                        std::string(Text(bytes, body.at, targetSize))});
                }
            }
        } else if (type == 5) {
            std::uint64_t endFlags = 0;
            if (!cursor.number(endFlags)) return Fail(Error::invalid_header);
            if (endFlags & 1) return Fail(Error::multi_volume);
            if (data > bytes.size() - next) return Fail(Error::truncated);
            statistics.trailingBytesIgnored = TrailingBytes(bytes, next + data);
            scan.entries = files;
            return scan;
        } else if (flags & 4) ++statistics.serviceRecordsDropped;
        else return Fail(Error::unsupported_variant);
        if (data > bytes.size() - next) return Fail(Error::truncated, type == 2 ? files : 0);
        at = next + data;
    }
}

Scan ScanCab(Bytes bytes, const Limits& limits, ReadStatistics& statistics) {
    if (bytes.size() < 36) return Fail(Error::truncated);
    const std::uint64_t cabinetSize = Le32(bytes, 8), files = Le16(bytes, 28);
    if (Le16(bytes, 30) & 3) return Fail(Error::multi_volume);
    if (cabinetSize < 36) return Fail(Error::invalid_header);
    if (cabinetSize > bytes.size()) return Fail(Error::truncated);
    if (files > limits.maximumEntries) return Fail(Error::entry_limit);
    statistics.localTimesReadAsUtc = files != 0;
    statistics.trailingBytesIgnored = TrailingBytes(bytes, cabinetSize);
    Scan scan;
    scan.entries = files;
    return scan;
}

// SVR4 cpio: the "crc" headers hold the byte sum of the file, which libarchive leaves unchecked.
Scan ScanCpio(Bytes bytes) {
    Scan scan;
    if (!Has(bytes, 0, "070701") && !Has(bytes, 0, "070702")) return scan;
    std::uint64_t at = 0, entry = 0;
    const auto hex = [&](std::uint64_t from, std::uint32_t& value) {
        value = 0;
        for (auto i = from; i < from + 8; ++i) {
            const auto c = At(bytes, i);
            const auto digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 16;
            if (digit > 15) return false;
            value = value << 4 | digit;
        }
        return true;
    };
    const auto padded = [](std::uint64_t value) { return (value + 3) & ~std::uint64_t(3); };
    for (;;) {
        ++entry;
        if (bytes.size() - std::min<std::uint64_t>(at, bytes.size()) < 110) return Fail(Error::truncated);
        std::uint32_t mode = 0, size = 0, nameSize = 0, sum = 0;
        const bool summed = Has(bytes, at, "070702");
        if ((!summed && !Has(bytes, at, "070701")) || !hex(at + 14, mode) || !hex(at + 54, size) || !hex(at + 94, nameSize) || !hex(at + 102, sum))
            return Fail(Error::invalid_header, entry);
        const auto body = padded(at + 110 + nameSize);
        if (body > bytes.size() || size > bytes.size() - body) return Fail(Error::truncated, entry);
        if (nameSize == 11 && Has(bytes, at + 110, std::string_view("TRAILER!!!\0", 11))) return scan;
        if (summed && (mode & 0170000) == 0100000 && size) {
            std::uint32_t computed = 0;
            for (std::uint64_t i = 0; i < size; ++i) computed += At(bytes, body + i);
            if (computed != sum) return Fail(Error::checksum_mismatch, entry);
        }
        at = padded(body + size);
    }
}

// libarchive takes the end of the file for the end of the archive even inside a member header.
Scan ScanAr(Bytes bytes) {
    Scan scan;
    std::uint64_t at = 8, entry = 0;
    while (at < bytes.size()) {
        const auto left = bytes.size() - at;
        ++entry;
        if (left < 60) {
            for (auto i = at; i < bytes.size(); ++i)
                if (const auto c = At(bytes, i); c != 0 && c != '\n') return Fail(Error::truncated, entry);
            --entry;
            break;
        }
        const auto number = [&](std::uint64_t from, std::uint64_t to, std::uint64_t& value) {
            value = 0;
            while (from < to && At(bytes, from) == ' ') ++from;
            const auto first = from;
            for (; from < to && At(bytes, from) >= '0' && At(bytes, from) <= '9'; ++from) value = value * 10 + At(bytes, from) - '0';
            const bool digits = from != first;
            while (from < to && At(bytes, from) == ' ') ++from;
            return digits && from == to;
        };
        std::uint64_t size = 0, nameSize = 0;
        if (!Has(bytes, at + 58, "`\n") || !number(at + 48, at + 58, size)) return Fail(Error::invalid_header, entry);
        if (size > left - 60) return Fail(Error::truncated, entry);
        if (Has(bytes, at, "#1/")) {
            if (!number(at + 3, at + 16, nameSize) || nameSize > size) return Fail(Error::invalid_header, entry);
            const auto name = Text(bytes, at + 60, nameSize);
            if (const auto end = name.find('\0'); end != std::string_view::npos && name.find_first_not_of('\0', end) != std::string_view::npos)
                return Fail(Error::invalid_header, entry);
        }
        at += 60 + size + (size & 1);
    }
    scan.entries = entry;
    return scan;
}

// Counts file comments, which libarchive skips: text after the name's NUL (Amiga) and the extended
// headers 0x3f and 0x71. Anything malformed ends the walk; libarchive then rejects the archive.
void CountLhaComments(Bytes bytes, ReadStatistics& statistics) {
    std::uint64_t at = 0;
    while (at < bytes.size() && bytes.size() - at >= 28 && At(bytes, at) && At(bytes, at + 2) == '-' && At(bytes, at + 6) == '-') {
        const auto level = At(bytes, at + 20);
        std::uint64_t header = 0, packed = Le32(bytes, at + 7), extended = 0, width = level == 3 ? 4 : 2;
        if (level < 2) {
            header = At(bytes, at) + 2;
            extended = level ? header - 2 : 0;
            const std::uint64_t nameSize = At(bytes, at + 21);
            if (header < 24 || header > bytes.size() - at || nameSize > header - 22) return;
            const auto name = Text(bytes, at + 22, nameSize);
            if (const auto end = name.find('\0'); end != std::string_view::npos && name.find_first_not_of('\0', end) != std::string_view::npos)
                ++statistics.commentsDropped;
        } else if (level == 2) { header = Le16(bytes, at); extended = 24; }
        else if (level == 3) { header = Le32(bytes, at + 24); extended = 28; }
        else return;
        if (header < extended) return;
        while (extended) {
            const auto from = at + extended;
            if (from > bytes.size() || bytes.size() - from < width) return;
            const std::uint64_t size = width == 4 ? Le32(bytes, from) : Le16(bytes, from);
            if (!size) break;
            if (size <= width || size > bytes.size() - from) return;
            const auto type = At(bytes, from + width);
            if ((type == 0x3f || type == 0x71) && size > width + 1) ++statistics.commentsDropped;
            if (type == 0x42 && size == width + 17) packed = Le32(bytes, from + width + 1) | std::uint64_t(Le32(bytes, from + width + 5)) << 32;
            extended += size;
        }
        if (header > bytes.size() - at || packed > bytes.size() - at - header) return;
        const auto next = at + header + packed;
        if (next <= at) return;
        at = next;
    }
}

Scan ScanIso(Bytes bytes, ReadStatistics& statistics) {
    for (std::uint64_t at = isoDescriptors, i = 0; i < 64 && bytes.size() >= 2048 && at <= bytes.size() - 2048; at += 2048, ++i) {
        if (Has(bytes, at + 1, "NSR02") || Has(bytes, at + 1, "NSR03")) statistics.udfIgnored = true;
        else if (Has(bytes, at + 1, "CD001")) {
            if (At(bytes, at) == 0 && Has(bytes, at + 7, "EL TORITO SPECIFICATION")) statistics.bootRecordDropped = true;
        } else if (!Has(bytes, at + 1, "BEA01") && !Has(bytes, at + 1, "TEA01") && !Has(bytes, at + 1, "BOOT2")) break;
    }
    return {};
}
}

Scan ScanContainer(Format format, Bytes bytes, const Limits& limits, ReadStatistics& statistics) {
    if (!LooksLike(format, bytes)) {
        if (format == Format::rar && Has(bytes, 0, "RE~^")) return Fail(Error::unsupported_variant);  // RAR before 1.50
        if (format == Format::rar && Has(bytes, 0, "Rar!\x1a\x07")) return Fail(Error::unsupported_variant);
        if (format == Format::cab && Has(bytes, 0, "ISc(")) return Fail(Error::unsupported_variant);  // InstallShield
        if (format == Format::ar && Has(bytes, 0, "!<thin>\n")) return Fail(Error::unsupported_variant); // members live outside
        if (format == Format::iso && Has(bytes, isoDescriptors + 9, "CDROM")) return Fail(Error::unsupported_variant); // High Sierra
        return Fail(Error::wrong_format);
    }
    switch (format) {
        case Format::rar: return Has(bytes, 0, rar5) ? ScanRar5(bytes, limits, statistics) : ScanRar4(bytes, limits, statistics);
        case Format::cab: return ScanCab(bytes, limits, statistics);
        case Format::cpio: return ScanCpio(bytes);
        case Format::iso: return ScanIso(bytes, statistics);
        case Format::ar: return ScanAr(bytes);
        case Format::lha: CountLhaComments(bytes, statistics); break;
    }
    return {};
}
} // namespace detail
} // namespace arken::fmt::libarchive
