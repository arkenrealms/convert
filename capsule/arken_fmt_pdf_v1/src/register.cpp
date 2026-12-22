#include "arken_fmt_pdf_v1/pdf.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pdf = arken::fmt::pdf;
pdf::Limits Bounded(const registry::Limits& limits) {
    pdf::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumStreamBytes = std::min(bounded.maximumStreamBytes, limits.maximumModelBytes);
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes);
    bounded.maximumBlocks = std::min(bounded.maximumBlocks, limits.maximumItems);
    return bounded;
}
std::vector<std::byte> Sample() {
    std::string out = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;
    const auto object = [&](const std::string& body) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    const std::string content = "BT /F1 12 Tf 72 720 Td (Hello, PDF) Tj ET";
    object("<< /Type /Catalog /Pages 2 0 R >>");
    object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>");
    object("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream");
    object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    const auto start = out.size();
    out += "xref\n0 6\n0000000000 65535 f \n";
    for (const auto offset : offsets) {
        const auto digits = std::to_string(offset);
        out += std::string(10 - digits.size(), '0') + digits + " 00000 n \n";
    }
    out += "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    const auto* bytes = reinterpret_cast<const std::byte*>(out.data());
    return {bytes, bytes + out.size()};
}
}

void arken_fmt_pdf_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "pdf";
    info.name = "PDF";
    info.family = "document";
    info.extensions = {"pdf"};
    info.mediaType = "application/pdf";
    info.sniff = [](registry::Bytes bytes) {
        const std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 1024));
        return text.find("%PDF-") != std::string_view::npos;
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "pdf";
    decoder.model = std::string(registry::kind::document);
    decoder.options = {
        {"page_breaks", "boolean", "false", "Put a thematic break between pages."},
        {"detect_headings", "boolean", "true", "Turn short text set larger than the body into headings."},
        {"pages", "text", "", "Pages to read, counted from 1: \"7\", \"1-5\" or \"3-\"."}};
    decoder.notes = "Text extraction only, PDF 1.0-2.0: pages are never rendered, images are never decoded and scanned pages have no text. "
                    "Damaged cross-references are rebuilt. Encrypted files open only with an empty user password. Layout is reconstructed; "
                    "tables become tab-separated lines. Glyphs without a Unicode mapping become U+FFFD and are counted.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        pdf::DecodeOptions selected;
        const auto pages = options.text("pages");
        if (!options.boolean("page_breaks", selected.pageBreaks) || !options.boolean("detect_headings", selected.detectHeadings)
            || (pages && !pages->empty() && !pdf::ParsePageRange(*pages, selected)))
            return registry::DecodeFailure("invalid_options", std::string(pdf::ErrorMessage(pdf::Error::invalid_options)));
        auto decoded = pdf::Decode(source, selected, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(pdf::ErrorCode(decoded.error)), std::string(pdf::ErrorMessage(decoded.error)));
        const auto& s = decoded.statistics;
        registry::Decoded result;
        const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
        result.report = {{"pdf_version", s.version}, {"pages", std::to_string(s.pages)}, {"pages_read", std::to_string(s.pagesRead)},
            {"glyphs", std::to_string(s.glyphs)}, {"unmapped_glyphs", std::to_string(s.unmappedGlyphs)},
            {"paragraphs", std::to_string(s.paragraphs)}, {"detect_headings", flag(selected.detectHeadings)}, {"headings_detected", std::to_string(s.headings)},
            {"images_skipped", std::to_string(s.imagesSkipped)}, {"layout_reconstructed", "true"}};
        if (s.pagesRead != s.pages) result.report.push_back({"pages_selected", std::to_string(selected.firstPage) + "-" + (selected.lastPage ? std::to_string(std::min(selected.lastPage, s.pages)) : std::to_string(s.pages))});
        const auto truth = [&](const char* name, bool value) { if (value) result.report.push_back({name, "true"}); };
        const auto count = [&](const char* name, std::uint64_t value) { if (value) result.report.push_back({name, std::to_string(value)}); };
        truth("encrypted_with_empty_password", s.encrypted);
        truth("cross_reference_rebuilt", s.repaired);
        count("unmapped_predefined_cmap_glyphs", s.unmappedPredefinedCMap);
        count("assumed_encoding_glyphs", s.assumedEncodingGlyphs);
        count("glyphs_outside_page_dropped", s.outsidePageGlyphs);
        count("duplicate_glyphs_dropped", s.duplicateGlyphs);
        count("hidden_layer_glyphs_dropped", s.hiddenLayerGlyphs);
        count("control_characters_dropped", s.controlCharacters);
        count("invisible_glyphs_kept", s.invisibleGlyphs);
        count("annotations_read", s.annotationsRead);
        count("line_end_hyphens_joined", s.hyphensJoined);
        count("font_problems", s.fontProblems);
        count("font_table_glyphs", s.fontTableGlyphs);
        count("unfinished_streams", s.unfinishedStreams);
        count("missing_objects", s.missingObjects);
        count("content_issues", s.contentIssues);
        count("form_values_without_appearance_dropped", s.fieldsWithoutAppearance);
        count("annotation_comments_dropped", s.commentsDropped);
        truth("outline_dropped", s.outlineDropped);
        truth("attachments_dropped", s.attachmentsDropped);
        truth("xfa_form_dropped", s.xfaPresent);
        result.model = registry::MakeModel(registry::kind::document, std::move(decoded.document));
        return result;
    };
    target.addDecoder(std::move(decoder));

    target.addSample({"pdf", "one-line", Sample()});
}
