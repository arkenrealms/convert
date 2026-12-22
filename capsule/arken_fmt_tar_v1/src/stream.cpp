#include "arken_fmt_tar_v1/tar.hpp"

namespace arken::fmt::tar {
using arken::file_conversion::v1::models::ArchiveEntry;
using arken::file_conversion::v1::models::ArchiveEntryKind;

StreamArchive StreamToArchive(std::vector<std::byte> payload, std::string_view storedName, std::optional<std::int64_t> modified,
                              bool expandTar, const Limits& limits) noexcept {
    StreamArchive result;
    try {
        if (expandTar && LooksLikeTar(payload)) {
            Limits inner = limits;
            inner.maximumSourceBytes = payload.size(); // the caller bounded the expansion
            auto read = TarRead(payload, inner);
            result.error = read.error;
            result.entry = read.entry;
            result.archive = std::move(read.archive);
            result.statistics = read.statistics;
            result.tarPayload = true;
            return result;
        }
        if (limits.maximumEntries == 0) { result.error = Error::entry_limit; return result; }
        if (payload.size() > limits.maximumModelBytes) { result.error = Error::model_limit; return result; }
        ArchiveEntry entry;
        entry.path = "data";
        if (!storedName.empty()) {
            if (archive_rules::CheckPath(storedName) == archive_rules::PathError::none) entry.path = std::string(storedName);
            else result.storedNameIgnored = true;
        }
        entry.hasModified = modified.has_value();
        entry.modifiedUnixSeconds = modified.value_or(0);
        entry.data = std::move(payload);
        result.archive.entries.push_back(std::move(entry));
        return result;
    } catch (...) {
        StreamArchive failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
StreamPayload ArchiveToStream(const Archive& archive, bool forceTar, const Limits& limits) noexcept {
    StreamPayload result;
    try {
        if (!forceTar && archive.entries.size() == 1 && archive.entries.front().kind == ArchiveEntryKind::file) {
            const auto& entry = archive.entries.front();
            result.error = FromPathError(archive_rules::CheckPath(entry.path));
            result.entry = result.error == Error::none ? 0 : 1;
            if (result.error != Error::none) return result;
            const auto slash = entry.path.rfind('/');
            result.fileName = slash == std::string::npos ? entry.path : entry.path.substr(slash + 1);
            result.metadataDropped = slash != std::string::npos || entry.mode != 0 || entry.hasModified;
            result.payload = entry.data;
            return result;
        }
        auto written = TarWrite(archive, limits);
        result.error = written.error;
        result.entry = written.entry;
        result.storage = std::move(written.bytes);
        result.payload = result.storage;
        result.tarPayload = true;
        return result;
    } catch (...) {
        StreamPayload failed;
        failed.error = Error::allocation_failed;
        return failed;
    }
}
} // namespace arken::fmt::tar
