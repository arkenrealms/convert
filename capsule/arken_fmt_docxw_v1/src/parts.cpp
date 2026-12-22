#include "detail.hpp"

// The parts that do not depend on the document's text. Child elements follow the order the
// WordprocessingML schema requires; Word treats another order as corruption.
namespace arken::fmt::docxw::detail {
namespace {
std::uint32_t HalfPoints(const Options& options, std::uint32_t percent) {
    return (options.fontSize * 2 * percent + 50) / 100;
}
void Size(Part& part, std::uint32_t halfPoints) {
    part.raw("<w:sz w:val=\"").number(halfPoints).raw("\"/><w:szCs w:val=\"").number(halfPoints).raw("\"/>");
}
void Open(Part& part, std::string_view type, std::string_view id, std::string_view name, bool custom = false) {
    part.raw("<w:style w:type=\"").raw(type).raw("\"");
    if (custom) part.raw(" w:customStyle=\"1\"");
    part.raw(" w:styleId=\"").raw(id).raw("\"><w:name w:val=\"").raw(name).raw("\"/>");
}
}

Geometry PageGeometry(PageSize size) noexcept {
    return size == PageSize::letter ? Geometry{12240, 15840, 1440} : Geometry{11906, 16838, 1440};
}

void WriteStyles(Part& part, const Options& options) {
    part.raw("<w:styles xmlns:w=\"").raw(wordNamespace).raw("\"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"");
    part.attribute(options.font).raw("\" w:eastAsia=\"").attribute(options.font).raw("\" w:hAnsi=\"");
    part.attribute(options.font).raw("\" w:cs=\"").attribute(options.font).raw("\"/>");
    Size(part, HalfPoints(options, 100));
    // Spacing sits in the defaults, not in Normal, so that the table style can override it.
    part.raw("</w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"259\" w:lineRule=\"auto\"/>"
             "</w:pPr></w:pPrDefault></w:docDefaults>");
    part.raw("<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>");
    static constexpr std::uint32_t scale[6] = {180, 145, 125, 110, 100, 100};
    static constexpr std::uint32_t before[6] = {360, 280, 240, 200, 200, 200};
    for (std::uint32_t level = 1; level <= 6; ++level) {
        const auto digit = std::to_string(level);
        Open(part, "paragraph", "Heading" + digit, "heading " + digit);
        part.raw("<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"9\"/>");
        if (level > 1) part.raw("<w:unhideWhenUsed/>");
        part.raw("<w:qFormat/><w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"").number(before[level - 1]);
        part.raw("\" w:after=\"80\"/><w:outlineLvl w:val=\"").number(level - 1).raw("\"/></w:pPr><w:rPr><w:b/><w:bCs/>");
        if (level == 6) part.raw("<w:color w:val=\"595959\"/>");
        Size(part, HalfPoints(options, scale[level - 1]));
        part.raw("</w:rPr></w:style>");
    }
    Open(part, "paragraph", "Title", "Title");
    part.raw("<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"10\"/><w:qFormat/>"
             "<w:pPr><w:spacing w:after=\"240\" w:line=\"240\" w:lineRule=\"auto\"/><w:contextualSpacing/></w:pPr><w:rPr>");
    Size(part, HalfPoints(options, 240));
    part.raw("</w:rPr></w:style>");
    Open(part, "paragraph", "ListParagraph", "List Paragraph");
    part.raw("<w:basedOn w:val=\"Normal\"/><w:uiPriority w:val=\"34\"/><w:qFormat/>"
             "<w:pPr><w:ind w:left=\"720\"/><w:contextualSpacing/></w:pPr></w:style>");
    Open(part, "paragraph", "Quote", "Quote");
    part.raw("<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"29\"/><w:qFormat/>"
             "<w:pPr><w:pBdr><w:left w:val=\"single\" w:sz=\"18\" w:space=\"12\" w:color=\"BFBFBF\"/></w:pBdr>"
             "<w:ind w:left=\"567\" w:right=\"567\"/></w:pPr><w:rPr><w:color w:val=\"404040\"/></w:rPr></w:style>");
    // The names Pandoc gives a code block, so its reader recognises ours.
    Open(part, "paragraph", "SourceCode", "Source Code", true);
    part.raw("<w:basedOn w:val=\"Normal\"/><w:qFormat/><w:pPr><w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"F2F2F2\"/>"
             "<w:spacing w:line=\"240\" w:lineRule=\"auto\"/></w:pPr><w:rPr><w:rFonts w:ascii=\"Courier New\""
             " w:eastAsia=\"Courier New\" w:hAnsi=\"Courier New\" w:cs=\"Courier New\"/><w:noProof/>");
    Size(part, HalfPoints(options, 90));
    part.raw("</w:rPr></w:style>");
    Open(part, "paragraph", "HorizontalRule", "Horizontal Rule", true);
    part.raw("<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\""
             " w:space=\"1\" w:color=\"A6A6A6\"/></w:pBdr><w:spacing w:after=\"240\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr></w:style>");
    part.raw("<w:style w:type=\"character\" w:default=\"1\" w:styleId=\"DefaultParagraphFont\"><w:name w:val=\"Default Paragraph Font\"/>"
             "<w:uiPriority w:val=\"1\"/><w:semiHidden/><w:unhideWhenUsed/></w:style>");
    Open(part, "character", "Hyperlink", "Hyperlink");
    part.raw("<w:basedOn w:val=\"DefaultParagraphFont\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/>"
             "<w:rPr><w:color w:val=\"0563C1\"/><w:u w:val=\"single\"/></w:rPr></w:style>");
    part.raw("<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/><w:uiPriority w:val=\"99\"/>"
             "<w:semiHidden/><w:unhideWhenUsed/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar><w:top w:w=\"0\" w:type=\"dxa\"/>"
             "<w:left w:w=\"108\" w:type=\"dxa\"/><w:bottom w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style>");
    Open(part, "table", "TableGrid", "Table Grid");
    part.raw("<w:basedOn w:val=\"TableNormal\"/><w:uiPriority w:val=\"39\"/><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
             "<w:tblPr><w:tblBorders>");
    for (const std::string_view side : {"top", "left", "bottom", "right", "insideH", "insideV"})
        part.raw("<w:").raw(side).raw(" w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"A6A6A6\"/>");
    part.raw("</w:tblBorders></w:tblPr><w:tblStylePr w:type=\"firstRow\"><w:rPr><w:b/><w:bCs/></w:rPr><w:tblPr/><w:tcPr>"
             "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"F2F2F2\"/></w:tcPr></w:tblStylePr></w:style>");
    part.raw("<w:style w:type=\"numbering\" w:default=\"1\" w:styleId=\"NoList\"><w:name w:val=\"No List\"/><w:uiPriority w:val=\"99\"/>"
             "<w:semiHidden/><w:unhideWhenUsed/></w:style></w:styles>");
}

void WriteNumbering(Part& part, const std::vector<Sequence>& sequences) {
    part.raw("<w:numbering xmlns:w=\"").raw(wordNamespace).raw("\">");
    static constexpr std::string_view bullets[3] = {"\u2022", "\u25e6", "\u25aa"};
    for (std::uint32_t kind = 0; kind < 2; ++kind) { // 0 bullets, 1 decimal
        part.raw("<w:abstractNum w:abstractNumId=\"").number(kind).raw("\"><w:nsid w:val=\"4A524B0").number(kind + 1);
        part.raw("\"/><w:multiLevelType w:val=\"multilevel\"/>");
        for (std::uint32_t level = 0; level < 9; ++level) {
            part.raw("<w:lvl w:ilvl=\"").number(level).raw("\"><w:start w:val=\"1\"/><w:numFmt w:val=\"").raw(kind ? "decimal" : "bullet");
            part.raw("\"/><w:lvlText w:val=\"");
            if (kind) part.raw("%").number(level + 1).raw(".");
            else part.raw(bullets[level % 3]);
            part.raw("\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"").number(720 + 360 * level).raw("\" w:hanging=\"360\"/></w:pPr></w:lvl>");
        }
        part.raw("</w:abstractNum>");
    }
    part.raw("<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
    std::uint64_t id = 2;
    for (const auto& sequence : sequences) {
        part.raw("<w:num w:numId=\"").number(id++).raw("\"><w:abstractNumId w:val=\"1\"/><w:lvlOverride w:ilvl=\"").number(sequence.level);
        part.raw("\"><w:startOverride w:val=\"1\"/></w:lvlOverride></w:num>");
    }
    part.raw("</w:numbering>");
}

void WriteSettings(Part& part) {
    part.raw("<w:settings xmlns:w=\"").raw(wordNamespace).raw("\"><w:zoom w:percent=\"100\"/><w:defaultTabStop w:val=\"720\"/>"
        "<w:characterSpacingControl w:val=\"doNotCompress\"/><w:compat>");
    // Word 2013 or later layout; without it Word opens the file in compatibility mode.
    part.raw("<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/>"
        "</w:compat><w:decimalSymbol w:val=\".\"/><w:listSeparator w:val=\",\"/></w:settings>");
}

void WriteCoreProperties(Part& part, const Options& options) {
    part.raw("<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\""
        " xmlns:dc=\"http://purl.org/dc/elements/1.1/\">");
    if (!options.title.empty()) {
        part.raw("<dc:title>");
        (void)part.text(options.title);
        part.raw("</dc:title>");
    }
    if (!options.author.empty()) {
        part.raw("<dc:creator>");
        (void)part.text(options.author);
        part.raw("</dc:creator>");
    }
    part.raw("</cp:coreProperties>");
}

void WriteContentTypes(Part& part) {
    part.raw("<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>");
    static constexpr std::string_view word = "application/vnd.openxmlformats-officedocument.wordprocessingml.";
    for (const auto& [name, type] : {std::pair<std::string_view, std::string_view>{"document", "document.main"}, {"styles", "styles"},
             {"numbering", "numbering"}, {"settings", "settings"}})
        part.raw("<Override PartName=\"/word/").raw(name).raw(".xml\" ContentType=\"").raw(word).raw(type).raw("+xml\"/>");
    part.raw("<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>");
}

namespace {
constexpr std::string_view relationshipsRoot = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
}
void WritePackageRelationships(Part& part) {
    part.raw(relationshipsRoot).raw("<Relationship Id=\"rId1\" Type=\"").raw(officeRelationships).raw("/officeDocument\" Target=\"word/document.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\""
        " Target=\"docProps/core.xml\"/></Relationships>");
}
void WriteDocumentRelationships(Part& part, const std::vector<std::string_view>& links) {
    part.raw(relationshipsRoot);
    std::uint64_t id = 1;
    for (const std::string_view name : {"styles", "numbering", "settings"})
        part.raw("<Relationship Id=\"rId").number(id++).raw("\" Type=\"").raw(officeRelationships).raw("/").raw(name)
            .raw("\" Target=\"").raw(name).raw(".xml\"/>");
    for (const auto link : links)
        part.raw("<Relationship Id=\"rId").number(id++).raw("\" Type=\"").raw(officeRelationships).raw("/hyperlink\" Target=\"")
            .attribute(link).raw("\" TargetMode=\"External\"/>");
    part.raw("</Relationships>");
}
} // namespace arken::fmt::docxw::detail
