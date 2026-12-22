#include "arken_fmt_tar_v1/tar.hpp"
#include <algorithm>
#include <array>
#include <cstring>

namespace arken::fmt::tar {
namespace {
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;
constexpr std::size_t block = 512;
constexpr std::int64_t largestOctal = (std::int64_t(1) << 33) - 1; // eleven octal digits
using Header = std::array<char, block>;

void Octal(Header& header, std::size_t at, std::size_t digits, std::uint64_t value) {
    for (std::size_t i = digits; i-- > 0; value >>= 3) header[at + i] = static_cast<char>('0' + (value & 7));
}
void Copy(Header& header, std::size_t at, std::string_view text) { std::copy(text.begin(), text.end(), header.begin() + static_cast<std::ptrdiff_t>(at)); }
// ustar splits a path at a '/' into prefix (at most 155) and name (at most 100, not empty).
bool Split(std::string_view path, std::string_view& prefix, std::string_view& name) {
    prefix = {};
    name = path;
    if (path.size() <= 100) return true;
    if (path.size() > 256) return false;
    // Earliest split that lets the name fit, so the name keeps as many segments as possible.
    const auto slash = path.find('/', path.size() - 101);
    if (slash == std::string_view::npos || slash > 155 || slash == 0 || slash + 1 >= path.size()) return false;
    prefix = path.substr(0, slash);
    name = path.substr(slash + 1);
    return true;
}
// Placeholder for a field whose real value is in the pax header.
std::string Abbreviated(std::string_view text, std::size_t size) {
    std::string out(text.substr(0, size));
    for (auto& c : out)
        if (static_cast<unsigned char>(c) >= 0x80 || static_cast<unsigned char>(c) < 0x20) c = '_';
    return out;
}
std::string PaxRecord(std::string_view key, std::string_view value) {
    const std::size_t body = key.size() + value.size() + 3; // ' ', '=', '\n'
    std::size_t length = body + 1;
    while (body + std::to_string(length).size() != length) length = body + std::to_string(length).size();
    std::string record = std::to_string(length);
    record += ' ';
    record += key;
    record += '=';
    record += value;
    record += '\n';
    return record;
}
Header MakeHeader(std::string_view prefix, std::string_view name, char type, std::uint32_t mode, std::uint64_t size,
                  std::uint64_t modified, std::string_view link) {
    Header header{};
    Copy(header, 0, name);
    Octal(header, 100, 7, mode);
    Octal(header, 108, 7, 0);
    Octal(header, 116, 7, 0);
    Octal(header, 124, 11, size);
    Octal(header, 136, 11, modified);
    std::fill_n(header.begin() + 148, 8, ' ');
    header[156] = type;
    Copy(header, 157, link);
    Copy(header, 257, std::string_view("ustar\00000", 8));
    Octal(header, 329, 7, 0);
    Octal(header, 337, 7, 0);
    Copy(header, 345, prefix);
    std::uint64_t sum = 0;
    for (const char c : header) sum += static_cast<unsigned char>(c);
    Octal(header, 148, 6, sum);
    header[154] = '\0';
    return header;
}
}

WriteResult TarWrite(const Archive& archive, const Limits& limits) noexcept {
    WriteResult result;
    const auto fail = [&](Error error, std::uint64_t entry) {
        WriteResult failed;
        failed.error = error;
        failed.entry = entry;
        return failed;
    };
    try {
        if (archive.entries.size() > limits.maximumEntries) return fail(Error::entry_limit, 0);
        std::uint64_t number = 0, total = 2 * block;
        // Validation and exact lower bound first, so the output is sized before it is written.
        for (const auto& entry : archive.entries) {
            ++number;
            const auto path = FromPathError(archive_rules::CheckPath(entry.path));
            if (path != Error::none) return fail(path, number);
            if (entry.kind != ArchiveEntryKind::file && !entry.data.empty()) return fail(Error::invalid_entry, number);
            if (entry.kind != ArchiveEntryKind::symlink && !entry.linkTarget.empty()) return fail(Error::invalid_entry, number);
            if (entry.kind == ArchiveEntryKind::symlink && !archive_rules::CheckLinkTarget(entry.linkTarget)) return fail(Error::invalid_link_target, number);
            if (entry.kind != ArchiveEntryKind::file && entry.kind != ArchiveEntryKind::directory && entry.kind != ArchiveEntryKind::symlink)
                return fail(Error::invalid_entry, number);
            const std::uint64_t padded = (std::uint64_t(entry.data.size()) + block - 1) / block * block;
            if (padded > limits.maximumOutputBytes) return fail(Error::output_limit, number);
            total += block + padded;
            if (total > limits.maximumOutputBytes) return fail(Error::output_limit, number);
        }
        const auto tree = FromTreeError(archive_rules::CheckTree(archive.entries));
        if (tree != Error::none) return fail(tree, 0);
        if (total > limits.maximumOutputBytes) return fail(Error::output_limit, 0);

        auto& out = result.bytes;
        out.reserve(static_cast<std::size_t>(total));
        const auto append = [&](const void* data, std::size_t size) {
            const auto* first = static_cast<const std::byte*>(data);
            out.insert(out.end(), first, first + size);
        };
        number = 0;
        for (const auto& entry : archive.entries) {
            ++number;
            const bool directory = entry.kind == ArchiveEntryKind::directory, symlink = entry.kind == ArchiveEntryKind::symlink;
            const std::string stored = directory ? entry.path + "/" : entry.path;
            std::string_view prefix, name;
            std::string records, shortName, shortLink;
            if (!archive_rules::IsAscii(stored) || !Split(stored, prefix, name)) {
                records += PaxRecord("path", stored);
                shortName = Abbreviated(stored, 100);
                prefix = {};
                name = shortName;
            }
            std::string_view link = entry.linkTarget;
            if (symlink && (!archive_rules::IsAscii(link) || link.size() > 100)) {
                records += PaxRecord("linkpath", link);
                shortLink = Abbreviated(link, 100);
                link = shortLink;
            }
            std::uint64_t size = entry.data.size();
            if (size > static_cast<std::uint64_t>(largestOctal)) {
                records += PaxRecord("size", std::to_string(size));
                size = 0;
            }
            std::int64_t modified = entry.hasModified ? entry.modifiedUnixSeconds : 0;
            if (modified < 0 || modified > largestOctal) {
                records += PaxRecord("mtime", std::to_string(modified));
                modified = 0;
            }
            if (!records.empty()) {
                ++result.paxHeaders;
                const std::uint64_t padded = (records.size() + block - 1) / block * block;
                total += block + padded;
                if (total > limits.maximumOutputBytes) return fail(Error::output_limit, number);
                const auto label = "PaxHeaders/" + Abbreviated(entry.path, 80);
                const auto header = MakeHeader({}, label, 'x', 0644, records.size(), 0, {});
                append(header.data(), block);
                append(records.data(), records.size());
                out.resize(out.size() + static_cast<std::size_t>(padded - records.size()));
            }
            const std::uint32_t mode = entry.mode & 07777 ? entry.mode & 07777 : symlink ? 0777u : directory ? 0755u : 0644u;
            const auto header = MakeHeader(prefix, name, directory ? '5' : symlink ? '2' : '0', mode, size,
                static_cast<std::uint64_t>(modified), link);
            append(header.data(), block);
            append(entry.data.data(), entry.data.size());
            out.resize((out.size() + block - 1) / block * block);
        }
        out.resize(out.size() + 2 * block);
        return result;
    } catch (...) { return fail(Error::allocation_failed, 0); }
}
} // namespace arken::fmt::tar
