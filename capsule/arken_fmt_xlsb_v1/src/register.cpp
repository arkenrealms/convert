#include "arken_document_extraction_v1/kit.hpp"
#include "arken_fmt_xlsb_v1/xlsb.hpp"
#include <algorithm>
#include <limits>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace xlsb = arken::fmt::xlsb;
namespace kit = arken::document::v1::kit;

xlsb::Limits Bounded(const registry::Limits& limits) {
    xlsb::Limits bounded;
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumExpandedBytes = std::min(bounded.maximumExpandedBytes, limits.maximumModelBytes);
    bounded.maximumModelBytes = std::min(bounded.maximumModelBytes, limits.maximumModelBytes);
    for (auto* count : {&bounded.maximumCells, &bounded.maximumSharedStrings, &bounded.maximumStyles, &bounded.maximumMergedRanges})
        *count = std::min(*count, limits.maximumItems);
    return bounded;
}
registry::Decoded Misuse(std::string message) { return registry::DecodeFailure("invalid_options", std::move(message)); }

registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    xlsb::SheetSelector selector;
    using By = xlsb::SheetSelector::By;
    if (int(options.has("sheet")) + int(options.has("sheet_index")) + int(options.has("sheet_name")) > 1)
        return Misuse("sheet, sheet_index and sheet_name are exclusive.");
    if (options.has("sheet_index")) {
        std::int64_t index = 0;
        if (!options.integer("sheet_index", 0, std::numeric_limits<std::uint32_t>::max(), index)) return Misuse("sheet_index must be a zero-based whole number.");
        selector.by = By::index;
        selector.index = static_cast<std::uint32_t>(index);
    }
    for (const std::string_view name : {"sheet", "sheet_name"})
        if (const auto text = options.text(name)) {
            if (text->empty() || text->size() > 1024) return Misuse(std::string(name) + " must hold 1 to 1024 bytes.");
            selector.by = name == "sheet" ? By::any : By::name;
            selector.text = *text;
        }
    auto decoded = xlsb::Decode(source, selector, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(xlsb::ErrorCode(decoded)), std::string(xlsb::ErrorMessage(decoded)));

    const auto& r = decoded.report;
    registry::Decoded result;
    const auto count = [&](const char* name, std::uint64_t value) { result.report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { result.report.push_back({name, value ? "true" : "false"}); };
    std::uint64_t hidden = 0;
    for (const auto& sheet : r.sheets) hidden += sheet.state != xlsb::tabular::SheetState::visible;
    count("rows", r.rows);
    count("columns", r.columns);
    count("sheet_count", r.sheets.size());
    count("hidden_sheets", hidden);
    count("selected_sheet", r.selectedSheet);
    result.report.push_back({"selected_sheet_name", r.sheets[r.selectedSheet].name});
    count("formulas", r.formulas);
    count("merged_ranges", r.mergedRanges.size());
    count("dates", r.dates);
    count("dates_not_representable", r.datesNotRepresentable);
    flag("date_1904", r.date1904);
    count("hidden_rows_included", r.hiddenRows);
    count("hidden_columns_included", r.hiddenColumns);
    count("rich_text_flattened", r.richTextCells);
    count("phonetic_guides_dropped", r.phoneticCells);
    count("hyperlinks_dropped", r.hyperlinks);
    count("comments_dropped", r.comments);
    count("drawings_dropped", r.drawings);
    count("defined_names_dropped", r.definedNames);
    flag("macros_dropped", r.macros);
    count("replaced_characters", r.replacedCharacters);
    // Lists are cut at 64 entries, as for the other workbook formats; the counts above are complete.
    for (std::size_t i = 0; i < r.sheets.size() && i < 64; ++i) result.report.push_back({"sheet_names", r.sheets[i].name});
    for (std::size_t i = 0; i < r.mergedRanges.size() && i < 64; ++i) result.report.push_back({"merged_range_names", xlsb::RangeName(r.mergedRanges[i])});
    result.model = registry::MakeModel(registry::kind::table, std::move(decoded.table));
    return result;
}

// ---- Samples: written record by record, so the source needs no binary fixture. ----
struct Stream {
    std::string bytes;
    static std::string Le(std::uint64_t value, int width) {
        std::string out;
        for (int i = 0; i < width; ++i) out.push_back(static_cast<char>(static_cast<unsigned char>(i < 8 ? value >> (8 * i) : 0)));
        return out;
    }
    static std::string Wide(std::string_view ascii) {
        auto out = Le(ascii.size(), 4);
        for (const char c : ascii) { out.push_back(c); out.push_back('\0'); }
        return out;
    }
    static std::string Cell(std::uint32_t column, std::uint32_t style) { return Le(column, 4) + Le(style, 4); }
    Stream& Add(std::uint32_t type, const std::string& data = {}) { // Data below 128 bytes.
        if (type < 128) bytes += Le(type, 1);
        else bytes += Le((type & 0x7f) | 0x80, 1) + Le(type >> 7, 1);
        bytes += Le(data.size(), 1) + data;
        return *this;
    }
};
std::vector<std::byte> SampleWorkbook() {
    const std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
    const std::string office = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    const auto relationships = [&](std::initializer_list<std::pair<const char*, const char*>> items) {
        std::string out = xml + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
        int id = 0;
        for (const auto& [type, target] : items)
            out += "<Relationship Id=\"rId" + std::to_string(++id) + "\" Type=\"" + office + type + "\" Target=\"" + target + "\"/>";
        return out + "</Relationships>";
    };
    const auto le = Stream::Le;
    const auto wide = Stream::Wide;
    const auto cell = [](std::uint32_t column, std::uint32_t style = 0) { return Stream::Cell(column, style); };
    const auto row = [&](std::uint32_t index) { return le(index, 4) + le(0, 4) + le(300, 2) + le(0, 3) + le(0, 4); };
    Stream book, strings, styles, sheet;
    book.Add(131).Add(153, le(0, 8) + wide("")).Add(143)
        .Add(156, le(0, 4) + le(1, 4) + wide("rId1") + wide("Data")).Add(144).Add(132);
    strings.Add(159, le(3, 4) + le(3, 4));
    for (const char* text : {"item", "qty", "bolt"}) strings.Add(19, le(0, 1) + wide(text));
    strings.Add(160);
    styles.Add(278).Add(615, le(1, 4)).Add(44, le(164, 2) + wide("yyyy\\-mm\\-dd")).Add(616)
        .Add(617, le(2, 4)).Add(47, le(0xffff, 2) + le(0, 14)).Add(47, le(0xffff, 2) + le(164, 2) + le(0, 12)).Add(618).Add(279);
    sheet.Add(129).Add(148, le(0, 4) + le(1, 4) + le(0, 4) + le(2, 4)).Add(145)
        .Add(0, row(0)).Add(7, cell(0) + le(0, 4)).Add(7, cell(1) + le(1, 4)).Add(6, cell(2) + wide("date"))
        .Add(0, row(1)).Add(7, cell(0) + le(2, 4)).Add(2, cell(1) + le((250u << 2) | 3u, 4)).Add(2, cell(2, 1) + le((45292u << 2) | 2u, 4))
        .Add(146).Add(130);
    kit::ZipWriter zip;
    zip.Add("[Content_Types].xml", xml + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"bin\" ContentType=\"application/vnd.ms-excel.sheet.binary.macroEnabled.main\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.bin\" ContentType=\"application/vnd.ms-excel.worksheet\"/>"
        "<Override PartName=\"/xl/styles.bin\" ContentType=\"application/vnd.ms-excel.styles\"/>"
        "<Override PartName=\"/xl/sharedStrings.bin\" ContentType=\"application/vnd.ms-excel.sharedStrings\"/></Types>");
    zip.Add("_rels/.rels", relationships({{"officeDocument", "xl/workbook.bin"}}));
    zip.Add("xl/workbook.bin", book.bytes);
    zip.Add("xl/_rels/workbook.bin.rels", relationships({{"worksheet", "worksheets/sheet1.bin"}, {"styles", "styles.bin"}, {"sharedStrings", "sharedStrings.bin"}}));
    zip.Add("xl/worksheets/sheet1.bin", sheet.bytes);
    zip.Add("xl/styles.bin", styles.bytes);
    zip.Add("xl/sharedStrings.bin", strings.bytes);
    return zip.Finish().bytes;
}
}

void arken_fmt_xlsb_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "xlsb"; info.name = "Excel binary workbook"; info.family = "table";
    info.extensions = {"xlsb"}; info.mediaType = "application/vnd.ms-excel.sheet.binary.macroEnabled.12";
    info.sniff = [](registry::Bytes bytes) { return xlsb::LooksLikeXlsb(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "xlsb"; decoder.model = std::string(registry::kind::table);
    decoder.options = {
        {"sheet", "text", "", "Sheet name, or zero-based index when no sheet has that name; the first visible worksheet when absent."},
        {"sheet_index", "integer:0..4294967295", "", "Zero-based sheet, hidden sheets included; exclusive with sheet and sheet_name."},
        {"sheet_name", "text", "", "Exact sheet name; exclusive with sheet and sheet_index."}};
    decoder.notes = "One worksheet. Cached values only: formulas are never evaluated. Dates become ISO 8601; merged ranges are reported, not expanded; "
        "formatting, comments, drawings and macros are not carried. Password-protected files and chart, dialog and macro sheets are rejected.";
    decoder.run = Run;
    target.addDecoder(std::move(decoder));

    target.addSample({"xlsb", "one-sheet", SampleWorkbook()});
}
