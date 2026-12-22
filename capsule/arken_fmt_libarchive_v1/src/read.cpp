#include "arken_fmt_tar_v1/archive_rules.hpp"
#include "scan.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <map>
#include <memory>
#include <new>
#include <unordered_map>

namespace arken::fmt::libarchive {
namespace {
namespace models = arken::file_conversion::v1::models;
namespace rules = arken::fmt::archive_rules;
using Kind = models::ArchiveEntryKind;

struct ReaderDelete { void operator()(struct ::archive* reader) const noexcept { archive_read_free(reader); } };
struct EntryDelete { void operator()(struct ::archive_entry* entry) const noexcept { archive_entry_free(entry); } };

// A DOS date and time of zero ("no time") lands here once its fields are normalised.
constexpr std::int64_t dosZeroTime = 312768000; // 1979-11-30T00:00:00Z

struct Stop { Error error; };
[[noreturn]] void Raise(Error error) { throw Stop{error}; }

// libarchive reports failures as English text, which may quote names from the source. Only the
// category leaves this function.
Error Classify(struct ::archive* reader, Format format, Error fallback) noexcept {
    const char* raw = archive_error_string(reader);
    const std::string_view text = raw ? raw : "";
    const auto says = [&](std::string_view part) { return text.find(part) != std::string_view::npos; };
    // The LHA reader stops without a message when a name is not in the assumed character set.
    if (text.empty() && format == Format::lha) return Error::invalid_path_encoding;
    if (archive_errno(reader) == ENOMEM || says("llocate") || says("ut of memory") || says("No memory") || says("ot enough memory"))
        return Error::allocation_failed;
    if (says("ncrypt")) return Error::encrypted;
    if (says("solid archive support")) return Error::solid_archive;
    if (says("ultivolume") || says("multi-volume")) return Error::multi_volume;
    if (says("ompression method") || says("CAB compression")) return Error::unsupported_compression;
    if (says("ilter")) return Error::unsupported_filter;
    if (says("ictionary size is not supported")) return Error::dictionary_limit;
    if (says("link cannot be converted") || says("inkname can")) return Error::invalid_link_target;
    if (says("cannot be converted") || says("can't be converted")) return Error::invalid_path_encoding;
    if (says("oo long")) return Error::path_limit;
    if (says("CRC") || says("hecksum error") || says("header sum error")) return Error::checksum_mismatch;
    if (says("runcated") || says("End of file") || says("end of stream") || says("end-of-media") || says("Failed to read"))
        return Error::truncated;
    if (says("nsupported") || says("not supported")) return Error::unsupported_variant;
    return fallback;
}
Error From(rules::PathError error) noexcept {
    switch (error) {
        case rules::PathError::none: return Error::none;
        case rules::PathError::dot_segment: return Error::dot_segment_path;
        case rules::PathError::invalid_utf8: return Error::invalid_path_encoding;
        case rules::PathError::too_long: return Error::path_limit;
        default: return Error::unsafe_path;
    }
}
bool IsSymbolTable(std::string_view path) noexcept {
    return path == "/" || path == "//" || path == "/SYM64/" || path == "/<ECSYMBOLS>/" || path == "/<XFGHASHMAP>/"
        || path == "__.SYMDEF" || path == "__.SYMDEF SORTED" || path == "__.SYMDEF_64" || path == "__.SYMDEF_64 SORTED";
}
std::string_view Variant(struct ::archive* reader, Format format) noexcept {
    switch (archive_format(reader)) {
        case ARCHIVE_FORMAT_RAR: return "rar4";
        case ARCHIVE_FORMAT_RAR_V5: return "rar5";
        case ARCHIVE_FORMAT_CPIO_POSIX: return "cpio-odc";
        case ARCHIVE_FORMAT_CPIO_BIN_LE: return "cpio-binary-little-endian";
        case ARCHIVE_FORMAT_CPIO_BIN_BE: return "cpio-binary-big-endian";
        case ARCHIVE_FORMAT_CPIO_SVR4_NOCRC: return "cpio-newc";
        case ARCHIVE_FORMAT_CPIO_SVR4_CRC: return "cpio-newc-crc";
        case ARCHIVE_FORMAT_CPIO_AFIO_LARGE: return "cpio-afio-large";
        case ARCHIVE_FORMAT_AR_GNU: return "ar-gnu";
        case ARCHIVE_FORMAT_AR_BSD: return "ar-bsd";
        case ARCHIVE_FORMAT_ISO9660_ROCKRIDGE: return "iso9660-rockridge";
        case ARCHIVE_FORMAT_ISO9660: {
            const char* name = archive_format_name(reader);
            return name && std::string_view(name).find("Joliet") != std::string_view::npos ? "iso9660-joliet" : "iso9660";
        }
        default: return format == Format::iso ? "iso9660" : "";
    }
}

struct Session {
    const Limits& limits;
    Format format;
    std::uint64_t used = 0; // charged against maximumModelBytes

    void charge(std::uint64_t bytes) {
        if (bytes > limits.maximumModelBytes - used) Raise(Error::model_limit);
        used += bytes;
    }
    // Reads one file. `declared` is known for every format here except a few LHA level 0 files.
    std::vector<std::byte> content(struct ::archive* reader, struct ::archive_entry* entry) {
        const bool sized = archive_entry_size_is_set(entry) != 0;
        if (!sized && format != Format::lha) Raise(Error::invalid_header);
        const std::int64_t stored = sized ? archive_entry_size(entry) : 0;
        if (stored < 0) Raise(Error::invalid_header);
        const auto declared = static_cast<std::uint64_t>(stored);
        // Every admitted entry must really expand to its declared size, so this also bounds the
        // window and table set-up a run of false declarations could cause.
        if (declared > limits.maximumEntryBytes) Raise(Error::entry_size_limit);
        if (declared > limits.maximumModelBytes - used) Raise(Error::model_limit);
        std::vector<std::byte> data;
        // Solid RAR 5 archives store empty files with a method but no block; there is nothing to unpack.
        if (sized && !declared && format == Format::rar) return data;
        data.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(declared, 1024 * 1024)));
        const std::uint64_t bound = sized ? declared : std::min(limits.maximumEntryBytes, limits.maximumModelBytes - used);
        unsigned idle = 0;
        for (;;) {
            const void* block = nullptr;
            std::size_t size = 0;
            la_int64_t offset = 0;
            const int status = archive_read_data_block(reader, &block, &size, &offset);
            if (status == ARCHIVE_EOF) break;
            if (status != ARCHIVE_OK) Raise(Classify(reader, format, Error::corrupt));
            if (!size) {
                if (++idle > 65536) Raise(Error::corrupt);
                continue;
            }
            idle = 0;
            if (!block || offset < 0 || static_cast<std::uint64_t>(offset) < data.size()) Raise(Error::corrupt);
            const auto start = static_cast<std::uint64_t>(offset);
            if (start > bound || size > bound - start) {
                if (sized) Raise(Error::size_mismatch);
                Raise(bound == limits.maximumEntryBytes ? Error::entry_size_limit : Error::model_limit);
            }
            if (start > data.size()) data.resize(static_cast<std::size_t>(start)); // a hole reads as zeros
            const auto* bytes = static_cast<const std::byte*>(block);
            data.insert(data.end(), bytes, bytes + size);
        }
        if (sized && data.size() != declared) Raise(Error::size_mismatch);
        charge(data.size());
        return data;
    }
};

std::uint32_t Crc32(std::span<const std::byte> bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            values[i] = i;
            for (int bit = 0; bit < 8; ++bit) values[i] = values[i] >> 1 ^ (values[i] & 1 ? 0xedb88320u : 0);
        }
        return values;
    }();
    std::uint32_t crc = 0xffffffffu;
    for (const auto b : bytes) crc = crc >> 8 ^ table[(crc ^ std::to_integer<std::uint32_t>(b)) & 255];
    return ~crc;
}
struct LinkGroup {
    std::vector<std::size_t> members; // every member has the same bytes once one of them has any
};

void ReadInto(Format format, std::span<const std::byte> source, const Limits& limits, ReadResult& result) {
    auto& statistics = result.statistics;
    auto& entries = result.archive.entries;
    auto scan = detail::ScanContainer(format, source, limits, statistics);
    if (scan.error != Error::none) {
        result.entry = scan.entry;
        Raise(scan.error);
    }
    std::unique_ptr<struct ::archive, ReaderDelete> reader(archive_read_new());
    std::unique_ptr<struct ::archive_entry, EntryDelete> entry(archive_entry_new());
    if (!reader || !entry) Raise(Error::allocation_failed);
    int supported = ARCHIVE_OK;
    switch (format) {
        case Format::rar: supported = archive_read_support_format_rar(reader.get());
            if (supported == ARCHIVE_OK) supported = archive_read_support_format_rar5(reader.get());
            break;
        case Format::cab: supported = archive_read_support_format_cab(reader.get()); break;
        case Format::lha: supported = archive_read_support_format_lha(reader.get()); break;
        case Format::cpio: supported = archive_read_support_format_cpio(reader.get()); break;
        case Format::ar: supported = archive_read_support_format_ar(reader.get()); break;
        case Format::iso: supported = archive_read_support_format_iso9660(reader.get()); break;
    }
    if (supported != ARCHIVE_OK) Raise(Error::allocation_failed);
    if (archive_read_open_memory(reader.get(), source.data(), source.size()) != ARCHIVE_OK)
        Raise(Classify(reader.get(), format, Error::invalid_header));

    Session session{limits, format};
    std::unordered_map<std::string, std::size_t> byPath;                   // named links: rar5, iso
    std::map<std::pair<std::uint64_t, std::int64_t>, LinkGroup> byInode;   // cpio
    auto redirection = scan.redirections.begin();
    std::uint64_t seen = 0;
    const bool dosTimes = format == Format::rar || format == Format::cab || format == Format::lha;
    for (;;) {
        const int status = archive_read_next_header2(reader.get(), entry.get());
        if (status == ARCHIVE_EOF) break;
        result.entry = seen + 1;
        if (archive_entry_is_encrypted(entry.get())) Raise(Error::encrypted);
        if (status != ARCHIVE_OK) Raise(Classify(reader.get(), format, Error::invalid_header));
        if (++seen > limits.maximumEntries) Raise(Error::entry_limit);

        const char* stored = archive_entry_pathname(entry.get());
        if (!stored) Raise(Error::invalid_path_encoding);
        std::string_view path = stored;
        if (format == Format::ar && IsSymbolTable(path)) { ++statistics.symbolTablesSkipped; continue; }

        const detail::Redirection* redirected = nullptr;
        if (redirection != scan.redirections.end() && redirection->file == seen - 1) redirected = &*redirection++;
        const char* hardLink = archive_entry_hardlink(entry.get());
        if (format == Format::iso) {
            // ISO records hold single names; a root record that names itself "." makes libarchive join it in front.
            if (path.size() > 2 && path.starts_with("./")) path.remove_prefix(2);
            if (hardLink && std::string_view(hardLink).starts_with("./")) hardLink += 2;
        }
        const auto type = archive_entry_filetype(entry.get());
        const bool slash = path.size() > 1 && path.back() == '/';
        Kind kind = Kind::file;
        if (redirected && redirected->kind == detail::Redirection::Kind::junction) kind = Kind::symlink;
        else if (hardLink || redirected || type == AE_IFREG) kind = Kind::file;
        else if (type == AE_IFDIR) kind = Kind::directory;
        else if (type == AE_IFLNK) kind = Kind::symlink;
        else if (type == AE_IFCHR || type == AE_IFBLK || type == AE_IFIFO || type == AE_IFSOCK) {
            ++statistics.specialEntriesSkipped;
            continue;
        } else if (type == 0 && format == Format::rar) kind = slash ? Kind::directory : Kind::file; // mode without a type
        else Raise(Error::unsupported_entry_type);
        if (kind == Kind::directory) {
            if (path == "." || path == "./") { ++statistics.rootEntriesSkipped; continue; }
            if (slash) path.remove_suffix(1);
            if (format == Format::cpio && archive_entry_size(entry.get()) > 0) Raise(Error::invalid_header); // bytes no directory can keep
        }
        if (const auto error = From(rules::CheckPath(path)); error != Error::none) Raise(error);

        models::ArchiveEntry item;
        item.path = path;
        item.kind = kind;
        session.charge(sizeof(models::ArchiveEntry) + path.size());
        item.mode = static_cast<std::uint32_t>(archive_entry_perm(entry.get())) & 07777u;
        if (archive_entry_mtime_is_set(entry.get())) {
            item.modifiedUnixSeconds = archive_entry_mtime(entry.get());
            item.hasModified = !(dosTimes && item.modifiedUnixSeconds == dosZeroTime);
            if (!item.hasModified) item.modifiedUnixSeconds = 0;
            else if (archive_entry_mtime_nsec(entry.get())) ++statistics.subsecondTimesRounded;
        }
        if (archive_entry_uid(entry.get()) || archive_entry_gid(entry.get()) || archive_entry_uname(entry.get()) || archive_entry_gname(entry.get()))
            ++statistics.ownershipDropped;
        if (archive_entry_fflags_text(entry.get())) ++statistics.attributesDropped;

        const std::size_t index = entries.size();
        if (kind == Kind::symlink) {
            const char* target = redirected ? redirected->target.c_str() : archive_entry_symlink(entry.get());
            if (!target || !rules::CheckLinkTarget(target) || (redirected && redirected->target.size() != std::string_view(target).size()))
                Raise(Error::invalid_link_target);
            item.linkTarget = target;
            session.charge(item.linkTarget.size());
            if (redirected) ++statistics.junctionsAsSymlinks;
            ++statistics.symlinks;
        } else if (kind == Kind::directory) {
            ++statistics.directories;
        } else {
            ++statistics.files;
            if (hardLink || redirected) {
                const auto target = byPath.find(redirected ? redirected->target : std::string(hardLink));
                if (target == byPath.end()) Raise(Error::broken_hard_link);
                const auto& data = entries[target->second].data;
                session.charge(data.size());
                item.data = data;
                ++statistics.hardLinksCopied;
            } else {
                item.data = session.content(reader.get(), entry.get());
                if (format == Format::cpio && archive_entry_nlink(entry.get()) > 1) {
                    // Writers store the bytes with every link (odc, binary) or only with the last one (newc).
                    auto& group = byInode[{static_cast<std::uint64_t>(archive_entry_dev(entry.get())), archive_entry_ino64(entry.get())}];
                    if (!group.members.empty()) {
                        ++statistics.hardLinksCopied;
                        auto& first = entries[group.members.front()].data;
                        if (item.data.empty()) {
                            session.charge(first.size());
                            item.data = first;
                        } else if (first.empty()) {
                            for (const auto member : group.members) {
                                session.charge(item.data.size());
                                entries[member].data = item.data;
                            }
                        }
                    }
                    group.members.push_back(index);
                }
            }
            if (format == Format::rar || format == Format::iso) byPath.emplace(item.path, index);
        }
        if (kind != Kind::directory && seen <= scan.checksums.size()) {
            const auto bytes = kind == Kind::symlink ? std::as_bytes(std::span(item.linkTarget)) : std::span<const std::byte>(item.data);
            if (Crc32(bytes) != scan.checksums[seen - 1]) Raise(Error::checksum_mismatch);
        }
        entries.push_back(std::move(item));
    }
    result.entry = 0;
    // libarchive ends quietly when some headers are cut short; the container scan knows the count.
    if (scan.entries && *scan.entries != seen) Raise(Error::corrupt);
    statistics.variant = Variant(reader.get(), format);
    if (format == Format::cpio || format == Format::lha) {
        const auto consumed = static_cast<std::uint64_t>(std::max<la_int64_t>(archive_filter_bytes(reader.get(), 0), 0));
        statistics.trailingBytesIgnored = detail::TrailingBytes(source, consumed);
        // The zero byte that ends an LHA file is often absent; its absence at the end is all a cut leaves behind.
        if (format == Format::lha) statistics.endMarkerMissing = consumed >= source.size();
    }
    if (format == Format::lha) statistics.localTimesReadAsUtc = statistics.files + statistics.directories + statistics.symlinks != 0;
    if (format == Format::rar && statistics.variant == "rar4") statistics.localTimesReadAsUtc = !entries.empty();
    switch (rules::CheckTree(entries)) {
        case rules::TreeError::none: break;
        case rules::TreeError::duplicate: Raise(Error::duplicate_path);
        case rules::TreeError::conflict: Raise(Error::path_conflict);
    }
}
}

ReadResult Read(Format format, std::span<const std::byte> source, const Limits& limits) noexcept {
    ReadResult result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.archive = {};
        result.statistics = {};
    };
    if (source.size() > limits.maximumSourceBytes) {
        fail(Error::source_limit);
        return result;
    }
    try {
        ReadInto(format, source, limits, result);
    } catch (const Stop& stop) {
        fail(stop.error);
    } catch (...) {
        fail(Error::allocation_failed);
    }
    return result;
}
} // namespace arken::fmt::libarchive
