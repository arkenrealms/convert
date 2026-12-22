#include "internal.hpp"

// KMZ: the KML document of a ZIP archive, read by the KML reader of the geo capsule.
namespace arken::fmt::geo2 {
DecodeResult DecodeKmz(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        const auto members = ReadZipDirectory(source, limits.maximumItems);
        const ZipMember* chosen = nullptr;
        std::uint64_t documents = 0, directories = 0;
        for (const auto& member : members) {
            if (member.name.ends_with('/')) {
                ++directories;
                continue;
            }
            const auto name = LowerAscii(member.name);
            if (!name.ends_with(".kml") || name.starts_with("__macosx/")) continue;
            ++documents;
            if (!chosen || (name == "doc.kml" && LowerAscii(chosen->name) != "doc.kml")) chosen = &member;
        }
        if (!chosen) Fail("no_kml", "The archive holds no .kml file.");
        // The document is bounded like a KML file that is converted on its own.
        const auto document = ReadZipMember(source, *chosen, limits.maximumSourceBytes);
        result = geo::DecodeKml(document, limits, options);
        if (result.failure) return;
        Counts counts;
        counts.add("other_kml_members_ignored", documents - 1);
        counts.add("other_members_ignored", members.size() - documents - directories);
        const auto more = counts.report();
        result.report.emplace_back("kml_bytes", std::to_string(document.size()));
        result.report.insert(result.report.end(), more.begin(), more.end());
    });
}
} // namespace arken::fmt::geo2
