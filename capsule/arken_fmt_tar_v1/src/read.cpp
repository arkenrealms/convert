#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <new>

namespace arken::fmt::tar {
namespace {
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;
using Bytes = std::span<const std::byte>;
constexpr std::size_t block = 512;
constexpr std::size_t skippedEntry = std::numeric_limits<std::size_t>::max();
// TAR writers commonly root member names at the current directory. Hard
// links use the same namespace. Symlink text must remain byte-preserving.
void StripCurrentDirectory(std::string& path) {
    std::size_t offset = 0;
    while (std::string_view(path).substr(offset).starts_with("./")) offset += 2;
    if (offset) path.erase(0, offset);
}

std::string_view Text(Bytes header, std::size_t at, std::size_t size) {
    return {reinterpret_cast<const char*>(header.data()) + at, size};
}
std::string_view UntilNul(std::string_view field) { return field.substr(0, std::min(field.find('\0'), field.size())); }
bool AllZero(Bytes bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte b) { return b == std::byte{0}; });
}
// Octal (spaces, digits, then space/NUL to the end) or GNU/star base-256. A blank field is 0.
bool Number(std::string_view field, std::int64_t& out, bool* blank = nullptr) {
    if (blank) *blank = false;
    const auto lead = static_cast<unsigned char>(field[0]);
    if (lead & 0x80) {
        const bool negative = (lead & 0x40) != 0;
        std::uint64_t value = negative ? (~std::uint64_t{0} << 6) | (lead & 0x3f) : (lead & 0x3f);
        for (std::size_t i = 1; i < field.size(); ++i) {
            const auto top = value >> 55; // must stay sign extension so that eight more bits fit
            if (top != (negative ? 0x1ffu : 0u)) return false;
            value = (value << 8) | static_cast<unsigned char>(field[i]);
        }
        out = static_cast<std::int64_t>(value);
        return true;
    }
    std::size_t at = 0;
    while (at < field.size() && field[at] == ' ') ++at;
    std::uint64_t value = 0;
    const auto first = at;
    for (; at < field.size() && field[at] >= '0' && field[at] <= '7'; ++at) value = value * 8 + static_cast<unsigned>(field[at] - '0');
    if (blank) *blank = at == first;
    if (at < field.size() && field[at] != ' ' && field[at] != '\0') return false;
    out = static_cast<std::int64_t>(value); // at most 12 octal digits
    return true;
}
bool ChecksumMatches(Bytes header) {
    std::int64_t stored = 0;
    bool blank = false;
    if (!Number(Text(header, 148, 8), stored, &blank) || blank) return false;
    std::int64_t plain = 0, asSigned = 0; // some historic writers summed signed chars
    for (std::size_t i = 0; i < block; ++i) {
        const auto value = (i >= 148 && i < 156) ? 0x20u : std::to_integer<unsigned>(header[i]);
        plain += value;
        asSigned += static_cast<signed char>(value);
    }
    return stored == plain || stored == asSigned;
}
bool Decimal(std::string_view text, std::uint64_t& out) {
    while (text.size() > 1 && text.front() == '0') text.remove_prefix(1);
    if (text.empty() || text.size() > 19) return false;
    std::uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    out = value;
    return true;
}
// "[-]seconds[.fraction]", floored to whole seconds.
bool PaxTime(std::string_view text, std::int64_t& out, bool& fractional) {
    const bool negative = text.starts_with('-');
    if (negative) text.remove_prefix(1);
    const auto dot = text.find('.');
    std::uint64_t seconds = 0;
    if (!Decimal(text.substr(0, dot), seconds) || seconds > 0x7ffffffffffffffeull) return false;
    fractional = false;
    if (dot != std::string_view::npos)
        for (const char c : text.substr(dot + 1)) {
            if (c < '0' || c > '9') return false;
            fractional = fractional || c != '0';
        }
    out = negative ? -static_cast<std::int64_t>(seconds) - (fractional ? 1 : 0) : static_cast<std::int64_t>(seconds);
    return true;
}
struct Extended {
    std::optional<std::string> path, link;
    std::optional<std::uint64_t> size;
    std::optional<std::int64_t> modified;
    bool fractional = false, any = false;
};
Error ParsePax(std::string_view records, bool global, Extended& extended, ReadStatistics& statistics) {
    while (!records.empty()) {
        const auto space = records.find(' ');
        std::uint64_t length = 0;
        if (space == std::string_view::npos || space > 10 || !Decimal(records.substr(0, space), length)
            || length > records.size() || length < space + 3 || records[length - 1] != '\n')
            return Error::invalid_extended_header;
        const auto record = records.substr(space + 1, length - space - 2);
        records.remove_prefix(length);
        const auto equals = record.find('=');
        if (equals == std::string_view::npos || equals == 0) return Error::invalid_extended_header;
        const auto key = record.substr(0, equals), value = record.substr(equals + 1);
        if (key.starts_with("GNU.sparse.") || key == "SCHILY.realsize" || key == "SUN.holesdata")
            return global ? Error::unsupported_global_header : Error::sparse_file;
        const bool structural = key == "path" || key == "linkpath" || key == "size";
        if (global) {
            if (structural) return Error::unsupported_global_header;
            continue; // the whole header is counted as ignored
        }
        // An empty value removes the keyword: the header field applies again.
        if (key == "path") extended.path = value.empty() ? std::nullopt : std::optional<std::string>(value);
        else if (key == "linkpath") extended.link = value.empty() ? std::nullopt : std::optional<std::string>(value);
        else if (key == "size") {
            extended.size.reset();
            std::uint64_t size = 0;
            if (!value.empty()) {
                if (!Decimal(value, size)) return Error::invalid_extended_header;
                extended.size = size;
            }
        } else if (key == "mtime") {
            extended.modified.reset();
            extended.fractional = false;
            std::int64_t modified = 0;
            if (!value.empty()) {
                if (!PaxTime(value, modified, extended.fractional)) return Error::invalid_extended_header;
                extended.modified = modified;
            }
        } else ++statistics.paxRecordsDropped;
    }
    return Error::none;
}

class Reader {
public:
    Reader(Bytes source, const Limits& limits) : source_(source), limits_(limits) {}
    ReadResult run() {
        const auto error = read();
        if (error != Error::none) {
            ReadResult failed;
            failed.error = error;
            failed.entry = number_;
            return failed;
        }
        number_ = 0;
        const auto tree = FromTreeError(archive_rules::CheckTree(result_.archive.entries));
        if (tree != Error::none) {
            ReadResult failed;
            failed.error = tree;
            return failed;
        }
        return std::move(result_);
    }

private:
    Error read() {
        if (source_.size() > limits_.maximumSourceBytes) return Error::source_limit;
        if (source_.size() < block) return Error::not_tar;
        auto& statistics = result_.statistics;
        Extended extended;
        for (;;) {
            if (source_.size() - at_ < block) return Error::truncated;
            const auto header = source_.subspan(at_, block);
            if (AllZero(header)) {
                if (extended.any) return Error::invalid_extended_header;
                // An empty tar is only zero blocks; one short zero run is not evidence of a tar.
                if (number_ == 0 && (source_.size() < 2 * block || !AllZero(source_))) return Error::not_tar;
                const auto rest = source_.subspan(at_);
                // One zero block with another header right behind it is damage, not the end: stopping would lose entries.
                if (rest.size() >= 2 * block && !AllZero(rest.subspan(block, block)) && ChecksumMatches(rest.subspan(block, block))) {
                    ++number_;
                    return Error::invalid_header;
                }
                const auto extra = std::find_if(rest.begin(), rest.end(), [](std::byte b) { return b != std::byte{0}; });
                statistics.trailingBytesIgnored = static_cast<std::uint64_t>(rest.end() - extra);
                return Error::none;
            }
            ++number_;
            if (!ChecksumMatches(header)) return number_ == 1 ? Error::not_tar : Error::invalid_checksum;
            if (number_ > limits_.maximumEntries) return Error::entry_limit;
            at_ += block;
            const char type = Text(header, 156, 1)[0];
            std::int64_t declared = 0;
            if (!Number(Text(header, 124, 12), declared) || declared < 0) return Error::invalid_header;
            std::uint64_t size = static_cast<std::uint64_t>(declared);

            const bool metadata = type == 'x' || type == 'X' || type == 'g' || type == 'L' || type == 'K';
            if (metadata) {
                if (size > limits_.maximumMetadataBytes) return Error::invalid_extended_header;
                Bytes body;
                if (!take(size, body)) return Error::truncated;
                const auto text = Text(body, 0, body.size());
                if (type == 'g') {
                    ++statistics.globalHeadersIgnored;
                    Extended unused;
                    const auto error = ParsePax(text, true, unused, statistics);
                    if (error != Error::none) return error;
                    continue;
                }
                extended.any = true;
                if (type == 'L') extended.path = std::string(UntilNul(text));
                else if (type == 'K') extended.link = std::string(UntilNul(text));
                else {
                    const auto error = ParsePax(text, false, extended, statistics);
                    if (error != Error::none) return error;
                }
                continue;
            }
            const auto error = entry(header, type, size, extended);
            if (error != Error::none) return error;
            extended = {};
        }
    }
    bool take(std::uint64_t size, Bytes& body) {
        const std::uint64_t left = source_.size() - at_;
        const std::uint64_t padded = size > left ? size : (size + block - 1) / block * block;
        if (padded > left) return false;
        body = source_.subspan(at_, static_cast<std::size_t>(size));
        at_ += static_cast<std::size_t>(padded);
        return true;
    }
    bool charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - used_) return false;
        used_ += bytes;
        return true;
    }
    Error entry(Bytes header, char type, std::uint64_t size, Extended& extended) {
        auto& statistics = result_.statistics;
        if (type == 'S') return Error::sparse_file;
        if (type == 'M') return Error::multi_volume;
        if (extended.size) size = *extended.size;
        // Links, directories, devices and FIFOs are header-only: a size there is informative.
        const bool headerOnly = type >= '1' && type <= '6';
        Bytes body;
        if (!headerOnly && !take(size, body)) return Error::truncated;
        if (type == 'V' || type == 'A') { ++statistics.metadataEntriesSkipped; return Error::none; }

        const bool posix = Text(header, 257, 6) == std::string_view("ustar\0", 6);
        std::string path;
        if (extended.path) path = std::move(*extended.path);
        else {
            path = UntilNul(Text(header, 0, 100));
            if (posix) {
                // star keeps atime/ctime in the last 24 prefix bytes and marks the block with "tar\0".
                const bool star = Text(header, 508, 4) == std::string_view("tar\0", 4);
                const auto prefix = UntilNul(Text(header, 345, star ? 131 : 155));
                if (!prefix.empty()) path = std::string(prefix) + "/" + path;
            } else if (Text(header, 257, 8) == std::string_view("ustar  \0", 8)) {
                // GNU keeps atime and ctime here, but Go before 1.8 wrote a ustar prefix under this magic.
                std::int64_t time = 0;
                if (!Number(Text(header, 345, 12), time) || !Number(Text(header, 357, 12), time))
                    path = std::string(UntilNul(Text(header, 345, 155))) + "/" + path;
            }
        }
        const bool slash = path.ends_with('/');
        ArchiveEntry made;
        switch (type) {
            case '\0': case '0': case '7': // v7 marks a directory with a trailing slash only
                made.kind = slash ? ArchiveEntryKind::directory : ArchiveEntryKind::file;
                if (slash && size) return Error::invalid_header;
                break;
            case '1': break;
            case '2': made.kind = ArchiveEntryKind::symlink; break;
            case 'D': if (size) ++statistics.metadataEntriesSkipped;
                [[fallthrough]];
            case '5': made.kind = ArchiveEntryKind::directory; break;
            case '3': case '4': case '6': break;
            default: return Error::unsupported_entry_type;
        }
        if (slash && made.kind == ArchiveEntryKind::directory) path.pop_back();
        if (path.size() > archive_rules::maximumPathBytes) return Error::path_limit;
        StripCurrentDirectory(path);
        if (made.kind == ArchiveEntryKind::directory && path == ".") {
            ++statistics.metadataEntriesSkipped;
            return Error::none;
        }
        const auto pathError = FromPathError(archive_rules::CheckPath(path));
        if (pathError != Error::none) return pathError;
        if (index_.find(path) != index_.end()) return Error::duplicate_path;
        // The model entry, its path and the duplicate index.
        if (!charge(sizeof(ArchiveEntry) + 2 * path.size() + 64)) return Error::model_limit;

        std::int64_t mode = 0, uid = 0, gid = 0, modified = 0;
        bool blankTime = false;
        if (!Number(Text(header, 100, 8), mode) || !Number(Text(header, 108, 8), uid) || !Number(Text(header, 116, 8), gid)
            || !Number(Text(header, 136, 12), modified, &blankTime))
            return Error::invalid_header;
        made.mode = static_cast<std::uint32_t>(mode & 07777);
        made.hasModified = !blankTime;
        made.modifiedUnixSeconds = modified;
        if (extended.modified) {
            made.hasModified = true;
            made.modifiedUnixSeconds = *extended.modified;
        }
        if (type == '3' || type == '4' || type == '6') {
            ++statistics.specialEntriesSkipped;
            index_.emplace(std::move(path), skippedEntry);
            return Error::none;
        }
        if (type == '1' || type == '2') {
            std::string link = extended.link ? std::move(*extended.link) : std::string(UntilNul(Text(header, 157, 100)));
            if (type == '2') {
                if (!archive_rules::CheckLinkTarget(link)) return Error::invalid_link_target;
                if (!charge(link.size())) return Error::model_limit;
                made.linkTarget = std::move(link);
            } else {
                if (link.size() > archive_rules::maximumPathBytes) return Error::path_limit;
                StripCurrentDirectory(link);
                const auto target = index_.find(link);
                if (target == index_.end()) return Error::broken_hard_link;
                if (target->second == skippedEntry) {
                    ++statistics.specialEntriesSkipped;
                    index_.emplace(std::move(path), skippedEntry);
                    return Error::none;
                }
                const auto& original = result_.archive.entries[target->second];
                if (original.kind == ArchiveEntryKind::directory) return Error::broken_hard_link;
                if (!charge(original.data.size() + original.linkTarget.size())) return Error::model_limit;
                made.kind = original.kind;
                made.linkTarget = original.linkTarget;
                made.data = original.data;
                ++statistics.hardLinksCopied;
            }
        } else if (made.kind == ArchiveEntryKind::file) {
            if (!charge(body.size())) return Error::model_limit;
            made.data.assign(body.begin(), body.end());
        }
        if (made.kind == ArchiveEntryKind::file) ++statistics.files;
        else if (made.kind == ArchiveEntryKind::directory) ++statistics.directories;
        else ++statistics.symlinks;
        if (extended.modified && extended.fractional) ++statistics.subsecondTimesRounded;
        const bool named = Text(header, 257, 5) == "ustar" && (Text(header, 265, 1)[0] != '\0' || Text(header, 297, 1)[0] != '\0');
        if (uid || gid || named) ++statistics.ownershipDropped;
        index_.emplace(path, result_.archive.entries.size());
        made.path = std::move(path);
        result_.archive.entries.push_back(std::move(made));
        return Error::none;
    }

    Bytes source_;
    const Limits& limits_;
    std::size_t at_ = 0;
    std::uint64_t number_ = 0, used_ = 0;
    std::map<std::string, std::size_t, std::less<>> index_; // path -> entry, for hard links and duplicates
    ReadResult result_;
};
}

bool LooksLikeTar(Bytes source) noexcept {
    if (source.size() < block) return false;
    const auto header = source.first(block);
    std::int64_t size = 0;
    return !AllZero(header) && ChecksumMatches(header) && Number(Text(header, 124, 12), size) && size >= 0;
}
ReadResult TarRead(Bytes source, const Limits& limits) noexcept {
    try {
        return Reader(source, limits).run();
    } catch (...) {
        ReadResult failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
} // namespace arken::fmt::tar
