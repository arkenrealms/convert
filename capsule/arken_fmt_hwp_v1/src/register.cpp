#include "arken_fmt_hwp_v1/hwp.hpp"
#include "samples.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace hwp = arken::fmt::hwp;

hwp::Limits Bounded(const registry::Limits& limits) {
    hwp::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumItems = limits.maximumItems;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    return bounded;
}
registry::Decoded Finish(hwp::Result&& result) {
    if (!result)
        return registry::DecodeFailure(std::string(hwp::ErrorCode(result.error)),
            std::string(result.detail.empty() ? hwp::ErrorMessage(result.error) : result.detail));
    registry::Decoded decoded;
    if (!result.version.empty()) {
        decoded.report.push_back({"version", result.version});
        decoded.report.push_back({"compressed", result.compressed ? "true" : "false"});
        if (result.trackedChanges) decoded.report.push_back({"tracked_changes_not_resolved", "true"});
        decoded.report.push_back({"text_from_preview_only", result.fromPreview ? "true" : "false"});
        if (result.fromPreview) decoded.report.push_back({"body_failure", std::string(hwp::ErrorCode(result.bodyError))});
        if (result.fromPreview) decoded.report.push_back({"lossy_output", "true"});
    }
    // The first counters describe the document; the rest appear only when something happened.
    std::size_t shown = 0;
    for (const auto& [name, value] : hwp::Entries(result.statistics))
        if (shown++ < 6 || value) decoded.report.push_back({std::string(name), std::to_string(value)});
    decoded.model = registry::MakeModel(registry::kind::document, std::move(result.document));
    return decoded;
}
}

void arken_fmt_hwp_register(registry::Registry& target) {
    registry::FormatInfo binary;
    binary.id = "hwp";
    binary.name = "Hangul document (HWP 5)";
    binary.family = "document";
    binary.extensions = {"hwp"};
    binary.mediaType = "application/x-hwp";
    binary.sniff = [](registry::Bytes bytes) { return hwp::LooksLikeHwp(bytes); };
    target.addFormat(std::move(binary));

    registry::FormatInfo package;
    package.id = "hwpx";
    package.name = "Hangul document (HWPX, OWPML)";
    package.family = "document";
    package.extensions = {"hwpx"};
    package.mediaType = "application/hwp+zip";
    package.sniff = [](registry::Bytes bytes) { return hwp::LooksLikeHwpx(bytes); };
    target.addFormat(std::move(package));

    registry::Decoder decoder;
    decoder.format = "hwp";
    decoder.model = std::string(registry::kind::document);
    decoder.options = {{"preview_fallback", "boolean", "false",
        "When the document body is damaged, return the text of the built-in preview (about the first page) instead of failing."}};
    decoder.notes = "HWP 5.x main story: paragraphs, outline headings, numbered and bulleted items, bold, italic, links, tables (merged "
                    "cells, captions), text boxes, equation source. Headers, footers, notes, comments, memos and graphics are left out "
                    "and counted. HWP 3.x, password-protected, distribution and DRM documents are rejected.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        hwp::Options selected;
        if (!options.boolean("preview_fallback", selected.previewFallback))
            return registry::DecodeFailure("invalid_options", "Option 'preview_fallback' must be true or false.");
        return Finish(hwp::DecodeHwp(source, Bounded(limits), selected));
    };
    target.addDecoder(std::move(decoder));

    registry::Decoder reader;
    reader.format = "hwpx";
    reader.model = std::string(registry::kind::document);
    reader.notes = "HWPX (OWPML) main story in package order, with the same content as the hwp reader; deleted ranges of tracked changes "
                   "are left out and counted. Encrypted, ZIP64 and damaged packages are rejected.";
    reader.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        return Finish(hwp::DecodeHwpx(source, Bounded(limits)));
    };
    target.addDecoder(std::move(reader));

    target.addSample({"hwp", "heading-table-compressed", hwp::samples::HwpSample()});
    target.addSample({"hwpx", "heading-table", hwp::samples::HwpxSample()});
}
