#include "arken_fmt_pdfx_v1/pdfx.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pdfx = arken::fmt::pdfx;
pdfx::Limits Bounded(const registry::Limits& limits) {
    pdfx::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumObjects = std::min(bounded.maximumObjects, limits.maximumItems);
    return bounded;
}
// Three pages with an inherited font, a link from the first page to the third and a title.
std::vector<std::byte> Sample() {
    std::string out = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;
    const auto object = [&](const std::string& body) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    object("<< /Type /Catalog /Pages 2 0 R >>");
    object("<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 /MediaBox [0 0 612 792] /Resources << /Font << /F1 6 0 R >> >> >>");
    object("<< /Type /Page /Parent 2 0 R /Contents 7 0 R /Annots [10 0 R] >>");
    object("<< /Type /Page /Parent 2 0 R /Contents 8 0 R /Rotate 90 >>");
    object("<< /Type /Page /Parent 2 0 R /Contents 9 0 R >>");
    object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    for (const char* text : {"Page one", "Page two", "Page three"}) {
        const std::string content = "BT /F1 12 Tf 72 720 Td (" + std::string(text) + ") Tj ET";
        object("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream");
    }
    object("<< /Type /Annot /Subtype /Link /Rect [72 700 140 740] /Dest [5 0 R /Fit] >>");
    object("<< /Title (Three pages) >>");
    const auto start = out.size();
    out += "xref\n0 12\n0000000000 65535 f \n";
    for (const auto offset : offsets) {
        const auto digits = std::to_string(offset);
        out += std::string(10 - digits.size(), '0') + digits + " 00000 n \n";
    }
    out += "trailer\n<< /Size 12 /Root 1 0 R /Info 11 0 R >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    const auto* bytes = reinterpret_cast<const std::byte*>(out.data());
    return {bytes, bytes + out.size()};
}
}

void arken_fmt_pdfx_register(registry::Registry& target) {
    registry::Transcoder transcoder;
    transcoder.from = "pdf";
    transcoder.to = "pdf";
    transcoder.exclusive = true;
    transcoder.options = {
        {"pages", "text", "", "Pages to write, counted from 1, in this order: \"1-3,7,10-\". Repeats are allowed; \"5-2\" descends."},
        {"rotate", "choice:90|180|270", "", "Degrees clockwise added to the rotation of each written page."},
        {"remove_metadata", "boolean", "false", "Remove the Info dictionary and all XMP metadata."}};
    transcoder.notes = "Page operations without rendering: at least one of pages, rotate and remove_metadata is required. Page content is copied byte for byte. "
                       "Encryption that opens with an empty user password is removed (pages \"1-\" does only that); other passwords are not accepted. "
                       "A selection of pages drops the outline, named destinations, form, structure tree, page labels and attachments, and links to pages "
                       "that are not kept, all counted. Digital signatures are removed. Output is PDF 1.7 with a plain cross-reference table.";
    transcoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        pdfx::Operations operations;
        std::string rotate;
        const auto pages = options.text("pages");
        if (pages && !pdfx::ParsePages(*pages, operations.pages))
            return registry::EncodeFailure("invalid_options", "pages must be a list such as 1-3,7,10-.");
        if (!options.choice("rotate", {"90", "180", "270"}, rotate)) return registry::EncodeFailure("invalid_options", "rotate must be 90, 180 or 270.");
        if (!options.boolean("remove_metadata", operations.removeMetadata)) return registry::EncodeFailure("invalid_options", "remove_metadata must be true or false.");
        if (!rotate.empty()) operations.rotate = rotate == "90" ? 90 : rotate == "180" ? 180 : 270;
        auto rewritten = pdfx::Rewrite(source, operations, Bounded(limits));
        if (!rewritten) return registry::EncodeFailure(rewritten.code, rewritten.message);
        const auto& s = rewritten.statistics;
        registry::Encoded result;
        result.bytes = std::move(rewritten.bytes);
        result.report = {{"source_pdf_version", s.version}, {"source_pages", std::to_string(s.sourcePages)}, {"written_pages", std::to_string(s.writtenPages)},
            {"objects", std::to_string(s.objects)}, {"page_content_unchanged", "true"}, {"document_level_parts_kept", s.wholeDocument ? "true" : "false"}};
        if (operations.rotate) result.report.push_back({"rotation_added", rotate});
        bool lost = false;
        const auto note = [&](const char* name, bool value) { if (value) result.report.push_back({name, "true"}); };
        const auto count = [&](const char* name, std::uint64_t value) { if (value) result.report.push_back({name, std::to_string(value)}); };
        const auto dropped = [&](const char* name, std::uint64_t value) { count(name, value); lost = lost || value; };
        const auto droppedFlag = [&](const char* name, bool value) { note(name, value); lost = lost || value; };
        note("encryption_removed", s.encryptionRemoved);
        note("cross_reference_rebuilt", s.crossReferenceRebuilt);
        note("info_removed", s.infoRemoved);
        count("metadata_streams_removed", s.metadataStreamsRemoved);
        dropped("signatures_removed", s.signaturesRemoved);
        droppedFlag("signature_permissions_removed", s.signaturePermissionsRemoved);
        dropped("links_to_dropped_pages_removed", s.linksRemoved);
        dropped("links_without_target_removed", s.unresolvedLinksRemoved);
        dropped("actions_to_dropped_pages_removed", s.actionsRemoved);
        dropped("page_references_removed", s.pageReferencesRemoved);
        dropped("form_references_removed", s.formReferencesRemoved);
        dropped("structure_references_removed", s.structureReferencesRemoved);
        dropped("outline_items_dropped", s.outlineItemsDropped);
        dropped("named_destinations_dropped", s.namedDestinationsDropped);
        dropped("form_fields_dropped", s.formFieldsDropped);
        dropped("attachments_dropped", s.attachmentsDropped);
        dropped("document_scripts_dropped", s.documentScriptsDropped);
        dropped("article_bead_lists_dropped", s.articleBeadListsDropped);
        dropped("other_document_entries_dropped", s.catalogEntriesDropped);
        droppedFlag("structure_tree_dropped", s.structureTreeDropped);
        droppedFlag("page_labels_dropped", s.pageLabelsDropped);
        droppedFlag("open_action_dropped", s.openActionDropped);
        count("missing_objects", s.missingObjects);
        count("missing_pages", s.missingPages);
        count("unusable_page_values_replaced", s.replacedPageValues);
        count("damaged_encrypted_streams", s.damagedEncryptedStreams);
        note("lossy_output", lost);
        return result;
    };
    target.addTranscoder(std::move(transcoder));
    target.addSample({"pdf", "three-pages", Sample()});
}
