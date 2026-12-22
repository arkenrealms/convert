#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "zip.hpp"
#include <algorithm>
#include <limits>

namespace arken::fmt::officealias {
namespace {
namespace document = arken::document::v1;
namespace tabular = arken::document::v1::tabular;
using registry::Decoded;
using registry::DecodeFailure;
constexpr std::uint64_t MiB = 1024ull * 1024;
constexpr std::size_t maximumSheets = 4096, maximumListedSheets = 64;

std::string Number(std::uint64_t value) { return std::to_string(value); }
std::string Flag(bool value) { return value ? "true" : "false"; }

// One extraction attempt: a decoded model, or a failure that `macroRefusal` marks as
// "only because the package is macro-enabled".
struct Attempt {
    Decoded decoded;
    bool macroRefusal = false;
};
// The built-in formats' budgets (32 MiB source, 16 MiB per package member). An adapted
// package is bounded by its own size, which the already checked source bounds.
template <class Zip> void Budget(Zip& zip, std::uint64_t memberBytes) {
    zip.maximumEntryCompressedBytes = zip.maximumEntryExpandedBytes = memberBytes;
    zip.maximumTotalExpandedBytes = std::max<std::uint64_t>(zip.maximumTotalExpandedBytes, 2 * memberBytes);
}
struct Budgets {
    std::uint64_t source, member;
};

void AppendBlocks(const document::Document& model, registry::Report& report) {
    std::uint64_t paragraphs = 0, headings = 0, listItems = 0, tables = 0, rows = 0;
    for (const auto& block : model.blocks) {
        using K = document::BlockKind;
        if (block.kind == K::heading) ++headings;
        else if (block.kind == K::list_item) ++listItems;
        else if (block.kind == K::table) { ++tables; rows += block.rows.size(); }
        else ++paragraphs; // these sources produce no other kinds
    }
    report.insert(report.end(), {{"paragraphs", Number(paragraphs)}, {"headings", Number(headings)}, {"list_items", Number(listItems)},
        {"tables", Number(tables)}, {"table_rows", Number(rows)}});
}
document::ExtractOptions ExtractSettings(const Budgets& budgets, const registry::Limits& limits) {
    document::ExtractOptions settings;
    settings.maximumSourceBytes = budgets.source;
    Budget(settings.zip, budgets.member);
    settings.maximumTextBytes = std::min(settings.maximumTextBytes, limits.maximumModelBytes);
    settings.maximumBlocks = std::min(settings.maximumBlocks, limits.maximumItems);
    settings.xml.maximumAttributes = 256; // flat files declare every namespace on the root
    return settings;
}
Attempt ExtractWord(Bytes bytes, const Budgets& budgets, const registry::Limits& limits) {
    auto extracted = document::ExtractDocx(bytes, ExtractSettings(budgets, limits));
    if (!extracted)
        return {DecodeFailure(std::string(document::ErrorCode(extracted.error)), std::string(document::ErrorMessage(extracted.error))),
            extracted.error == document::Error::docx_macro_enabled};
    Attempt result;
    AppendBlocks(extracted.document, result.decoded.report);
    result.decoded.model = registry::MakeModel(registry::kind::document, std::move(extracted.document));
    return result;
}
Attempt ExtractText(document::TextDocumentFormat format, Bytes bytes, bool includeNotes, const Budgets& budgets, const registry::Limits& limits) {
    document::TextDocumentOptions settings;
    settings.extract = ExtractSettings(budgets, limits);
    settings.includeNotes = includeNotes;
    auto extracted = document::ExtractTextDocument(format, bytes, settings);
    if (!extracted)
        return {DecodeFailure(std::string(document::ErrorCode(extracted.error)), std::string(document::ErrorMessage(extracted.error))),
            extracted.error == document::TextDocumentError::pptx_macro_enabled};
    Attempt result;
    auto& report = result.decoded.report;
    AppendBlocks(extracted.document, report);
    const auto& r = extracted.report;
    if (format != document::TextDocumentFormat::odt)
        report.insert(report.end(), {{"slides", Number(r.slides)}, {"notes_included", Number(r.notesIncluded)},
            {"excluded_placeholders", Number(r.excluded.placeholders)}});
    report.insert(report.end(), {{"excluded_images", Number(r.excluded.images)}, {"excluded_graphics", Number(r.excluded.graphics)},
        {"excluded_notes", Number(r.excluded.notes)}});
    if (format != document::TextDocumentFormat::pptx)
        report.insert(report.end(), {{"excluded_annotations", Number(r.excluded.annotations)}, {"excluded_deletions", Number(r.excluded.deletions)}});
    result.decoded.model = registry::MakeModel(registry::kind::document, std::move(extracted.document));
    return result;
}
Attempt ExtractTable(tabular::TableFormat format, Bytes bytes, const tabular::SheetSelector& sheet, const Budgets& budgets, const registry::Limits& limits) {
    tabular::ReadOptions settings;
    settings.maximumSourceBytes = budgets.source;
    Budget(settings.zip, budgets.member);
    settings.sheet = sheet;
    settings.table.maximumCells = std::min(settings.table.maximumCells, limits.maximumItems);
    settings.table.maximumTextBytes = std::min(settings.table.maximumTextBytes, limits.maximumModelBytes);
    settings.xml.maximumAttributes = 256;
    auto read = tabular::ReadTable(format, bytes, settings);
    if (!read)
        return {DecodeFailure(std::string(tabular::ErrorCode(read.error)), std::string(tabular::ErrorMessage(read.error))),
            read.error == tabular::Error::package_macro_enabled};
    const auto& r = read.report;
    if (r.sheets.size() > maximumSheets) return {DecodeFailure("sheet_limit", "The workbook holds more than 4096 sheets."), false};
    Attempt result;
    auto& report = result.decoded.report;
    report = {{"rows", Number(r.rows)}, {"columns", Number(r.columns)}, {"ragged_rows", Number(r.raggedRows)},
        {"sheet_count", Number(r.sheets.size())}, {"selected_sheet", Number(r.selectedSheet)},
        {"merged_ranges", Number(r.mergedRanges.size())}, {"formulas", Number(r.formulas)},
        {"formulas_without_value", Number(r.formulasWithoutValue)}, {"trimmed_repeated_rows", Number(r.trimmedRepeatedRows)},
        {"trimmed_repeated_cells", Number(r.trimmedRepeatedCells)}};
    for (std::size_t i = 0; i < r.sheets.size() && i < maximumListedSheets; ++i) report.push_back({"sheet_names", r.sheets[i].name});
    result.decoded.model = registry::MakeModel(registry::kind::table, std::move(read.table));
    return result;
}

std::optional<registry::Failure> ReadSelector(const registry::Options& options, tabular::SheetSelector& sheet) {
    const auto name = options.text("sheet_name");
    const bool index = options.has("sheet_index");
    if (name && index) return detail::Fail("invalid_options", "sheet_index and sheet_name are exclusive.");
    std::int64_t value = 0;
    if (!options.integer("sheet_index", 0, std::numeric_limits<std::uint32_t>::max(), value))
        return detail::Fail("invalid_options", "sheet_index must be a zero-based whole number.");
    if (index) sheet = {tabular::SheetSelection::index, static_cast<std::uint32_t>(value), {}};
    if (name && (name->empty() || name->size() > 1024)) return detail::Fail("invalid_options", "sheet_name must hold 1 to 1024 bytes.");
    if (name) sheet = {tabular::SheetSelection::name, 0, std::string(*name)};
    return std::nullopt;
}

void AppendPackageFacts(const PackageFacts& f, const Variant& variant, registry::Report& report) {
    report.insert(report.end(), {{"package_type", f.packageType}, {"macros_present", Flag(f.macroParts > 0)},
        {"macro_parts_dropped", Number(f.macroParts)}, {"vba_project_bytes", Number(f.vbaProjectBytes)}});
    if (variant.application == Application::word)
        report.insert(report.end(), {{"excluded_headers_footers", Number(f.headersFooters)}, {"excluded_note_parts", Number(f.notes)},
            {"excluded_media", Number(f.media)}, {"excluded_building_blocks", Number(f.glossaries)}});
    if (variant.application == Application::excel) report.push_back({"excluded_media", Number(f.media)});
    if (variant.application == Application::powerpoint)
        report.insert(report.end(), {{"excluded_slide_layouts", Number(f.slideLayouts)}, {"excluded_slide_masters", Number(f.slideMasters)}});
    report.insert(report.end(), {{"excluded_comment_parts", Number(f.comments)}, {"excluded_charts", Number(f.charts)},
        {"excluded_embedded_objects", Number(f.embeddings)}});
}
// Basic modules live in Basic/<library>/<module>.xml beside the script-lb/lc.xml indexes,
// scripts of other languages under Scripts/.
void AppendTemplateFacts(Bytes bytes, Application application, registry::Report& report) {
    detail::Directory directory;
    std::string mimetype;
    std::uint64_t macros = 0, pictures = 0;
    if (detail::ReadDirectory(bytes, directory)) { // the extractor has already accepted the directory
        for (const auto& m : directory.members) {
            const auto& name = m.name;
            if (name.ends_with('/')) continue;
            if (name.starts_with("Scripts/") || (name.starts_with("Basic/") && !name.ends_with("script-lb.xml") && !name.ends_with("script-lc.xml")
                && !name.ends_with("dialog-lb.xml") && !name.ends_with("dialog-lc.xml")))
                ++macros;
            if (name.starts_with("Pictures/")) ++pictures;
        }
        if (const auto* member = detail::Find(directory, "mimetype"); member && !detail::ReadMember(bytes, directory, *member, 256, mimetype)) mimetype.clear();
    }
    report.insert(report.end(), {{"source_media_type", mimetype}, {"macros_present", Flag(macros > 0)}, {"macro_parts_dropped", Number(macros)}});
    if (application == Application::excel) report.push_back({"excluded_media", Number(pictures)});
}
void AppendFlatFacts(const FlatFacts& f, Application application, registry::Report& report) {
    report.insert(report.end(), {{"source_media_type", f.mediaType.empty() ? std::string("missing") : f.mediaType},
        {"macros_present", Flag(f.macroModules > 0)}, {"macro_parts_dropped", Number(f.macroModules)},
        {"embedded_binary_objects", Number(f.binaryObjects)}, {"embedded_binary_text_bytes", Number(f.binaryTextBytes)},
        {"excluded_headers_footers", Number(f.headersFooters)}, {"content_controls", Number(f.contentControls)}});
    if (application == Application::excel)
        report.insert(report.end(), {{"repaired_cells", Number(f.repairedCells)}, {"excluded_frames", Number(f.frames)}, {"excluded_annotations", Number(f.annotations)}});
}
}

Decoded Decode(const Variant& variant, Bytes source, const registry::Options& options, const registry::Limits& limits) {
    const std::uint64_t sourceLimit = std::min(limits.maximumSourceBytes, 32 * MiB);
    bool includeNotes = false;
    if (!options.boolean("include_notes", includeNotes)) return DecodeFailure("invalid_options", "include_notes must be true or false.");
    tabular::SheetSelector sheet;
    if (auto failure = ReadSelector(options, sheet)) return DecodeFailure(std::move(failure->code), std::move(failure->message));
    if (source.empty()) return DecodeFailure("empty_source", "The source file is empty.");
    if (source.size() > sourceLimit) return DecodeFailure("source_limit", "The source file is larger than this conversion admits.");
    const bool ooxml = variant.container == Container::ooxml;
    const auto extract = [&](Bytes bytes, const Budgets& budgets) {
        switch (variant.application) {
        case Application::word:
            return ooxml ? ExtractWord(bytes, budgets, limits) : ExtractText(document::TextDocumentFormat::odt, bytes, false, budgets, limits);
        case Application::excel:
            return ExtractTable(ooxml ? tabular::TableFormat::xlsx : tabular::TableFormat::ods, bytes, sheet, budgets, limits);
        case Application::powerpoint: break;
        }
        return ExtractText(ooxml ? document::TextDocumentFormat::pptx : document::TextDocumentFormat::odp, bytes, includeNotes, budgets, limits);
    };
    const Budgets standard{sourceLimit, 16 * MiB};
    if (variant.container == Container::flat_odf) {
        auto wrapped = WrapFlat(source, variant.application);
        if (!wrapped) return DecodeFailure(wrapped.failure->code, wrapped.failure->message);
        auto attempt = extract(wrapped.bytes, {wrapped.bytes.size(), wrapped.bytes.size()});
        const bool assume = !attempt.decoded && attempt.decoded.failure->code == "xml_malformed";
        if (assume) {
            // The file's own failure stands unless undeclared conventional prefixes were the reason.
            wrapped = WrapFlat(source, variant.application, true);
            if (wrapped) {
                auto second = extract(wrapped.bytes, {wrapped.bytes.size(), wrapped.bytes.size()});
                if (second.decoded) attempt = std::move(second);
            }
        }
        if (attempt.decoded) attempt.decoded.report.push_back({"namespace_prefixes_assumed", Flag(assume)});
        if (attempt.decoded) AppendFlatFacts(wrapped.facts, variant.application, attempt.decoded.report);
        return std::move(attempt.decoded);
    }
    auto attempt = extract(source, standard);
    std::uint64_t moduleSheets = 0;
    if (attempt.macroRefusal) {
        const auto adapted = AdaptMacroPackage(source, variant.application);
        if (!adapted) return DecodeFailure(adapted.failure->code, adapted.failure->message);
        moduleSheets = adapted.moduleSheets;
        attempt = extract(adapted.bytes, {std::max<std::uint64_t>(adapted.bytes.size(), 1), standard.member});
        if (attempt.macroRefusal)
            return DecodeFailure("unsupported_variant", "The package declares its macro-enabled content in a form that is not supported.");
    }
    if (!attempt.decoded) return std::move(attempt.decoded);
    if (!ooxml) {
        AppendTemplateFacts(source, variant.application, attempt.decoded.report);
        return std::move(attempt.decoded);
    }
    const auto inspection = InspectPackage(source, variant.application);
    if (!inspection) return DecodeFailure(inspection.failure->code, inspection.failure->message);
    AppendPackageFacts(inspection.facts, variant, attempt.decoded.report);
    if (variant.application == Application::excel) attempt.decoded.report.push_back({"module_sheets_dropped", Number(moduleSheets)});
    return std::move(attempt.decoded);
}
}
