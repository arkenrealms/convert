#include "arken_fmt_libarchive_v1/libarchive.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace la = arken::fmt::libarchive;
struct Entry {
    la::Format format;
    const char* name;
    std::vector<std::string> extensions;
    const char* mediaType;
    const char* sample;
    const char* notes;
};
}

void arken_fmt_libarchive_register(registry::Registry& target) {
    const Entry entries[] = {
        {la::Format::rar, "RAR archive", {"rar"}, "application/vnd.rar", "rar5-stored-symlink",
            "Read only, through libarchive's independent BSD implementation (not unrar). RAR 5 (dictionary up to 64 MiB, solid, BLAKE2sp "
            "and CRC-32 verified) and RAR 1.5 to 4.x (stored, LZSS, PPMd, standard filters). Comments, recovery records, alternate streams, owners "
            "and DOS attributes are dropped and counted. Encrypted, multi-volume, self-extracting and solid RAR 4 archives, RAR 2.x "
            "and older compression, custom filter programs, unsafe and duplicate paths are rejected."},
        {la::Format::cab, "Microsoft Cabinet", {"cab"}, "application/vnd.ms-cab-compressed", "stored",
            "Read only. Stored, MSZIP and LZX folders, data block checksums verified. DOS local times are read as UTC. Quantum "
            "compression, cabinet sets (multi-volume), InstallShield cabinets and names that are not UTF-8 are rejected."},
        {la::Format::lha, "LHA/LZH archive", {"lha", "lzh"}, "application/x-lzh-compressed", "lh0-level1",
            "Read only. Header levels 0 to 3; methods lh0, lh4 (stored lz4), lh5, lh6, lh7 and directories, header checksums and "
            "CRC-16 verified. DOS local times are read as UTC. Methods lh1, lh2, lh3, lzs, lz5 and pm*, and names that are not UTF-8, are rejected."},
        {la::Format::cpio, "cpio archive", {"cpio"}, "application/x-cpio", "newc-directory-file-symlink",
            "Read only. newc, newc with checksums (verified), odc, old binary (both byte orders) and afio large headers. Hard links become copies; "
            "devices are skipped and counted. A './' prefix, absolute or '..' paths and duplicate paths are rejected."},
        {la::Format::ar, "ar archive", {"ar", "a"}, "application/x-archive", "gnu-long-name",
            "Read only. Common, GNU/SVR4 and BSD variants with long names; symbol tables are skipped and counted. Thin archives and "
            "archives with two members of the same name are rejected."},
        {la::Format::iso, "ISO 9660 image", {"iso"}, "application/x-iso9660-image", "level1-directory-file",
            "Read only. ISO 9660 with Rock Ridge (names, modes, links, relocated directories), Joliet and zisofs. Hard links become "
            "copies; devices are skipped and counted; a UDF file system or boot record beside it is ignored and reported. UDF-only images, raw 2352-byte "
            "sectors and later sessions are not read."},
    };
    for (const auto& entry : entries) {
        const auto format = entry.format;
        const std::string id(la::FormatId(format));
        registry::FormatInfo info;
        info.id = id; info.name = entry.name; info.family = "archive";
        info.extensions = entry.extensions; info.mediaType = entry.mediaType;
        info.sniff = [format](registry::Bytes bytes) { return la::LooksLike(format, bytes); };
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = id; decoder.model = std::string(registry::kind::archive);
        decoder.notes = entry.notes;
        decoder.run = [format](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
            auto read = la::Read(format, source, la::LimitsFrom(limits));
            registry::Decoded result;
            if (!read) { result.failure = la::MakeFailure(read.error, read.entry); return result; }
            la::AppendReport(result.report, read.statistics);
            result.model = registry::MakeModel(registry::kind::archive, std::move(read.archive));
            return result;
        };
        target.addDecoder(std::move(decoder));
        target.addSample({id, entry.sample, la::SampleArchive(format)});
    }
}
