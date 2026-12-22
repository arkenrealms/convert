#include "zip.hpp"

// One tiny valid file per variant, written by this capsule's stored-ZIP writer.
namespace arken::fmt::officealias {
namespace {
using Members = std::vector<std::pair<std::string, std::string>>;
#define ARKEN_XML "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
#define ARKEN_RELS "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
constexpr const char* relationshipsHead = ARKEN_XML "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";

std::vector<std::byte> Zip(const Members& members) {
    detail::ZipWriter writer;
    for (const auto& [name, data] : members) writer.addStored(name, data);
    return writer.finish();
}
std::string Relationship(const std::string& id, const std::string& type, const std::string& target) {
    return "<Relationship Id=\"" + id + "\" Type=\"" ARKEN_RELS "/" + type + "\" Target=\"" + target + "\"/>";
}
std::vector<std::byte> Ooxml(const Variant& v, const std::string& main, const std::string& mainType, const std::string& mainXml,
                             const std::string& extraTypes, const std::string& extraRelationships, const Members& extra) {
    const auto slash = main.find('/');
    const auto directory = main.substr(0, slash), file = main.substr(slash + 1);
    std::string types = ARKEN_XML "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
    if (v.macroEnabled) types += "<Default Extension=\"bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/>";
    types += "<Override PartName=\"/" + main + "\" ContentType=\"" + mainType + "\"/>" + extraTypes + "</Types>";
    std::string relationships = relationshipsHead + extraRelationships;
    if (v.macroEnabled)
        relationships += "<Relationship Id=\"rIdV\" Type=\"http://schemas.microsoft.com/office/2006/relationships/vbaProject\" Target=\"vbaProject.bin\"/>";
    Members members{{"[Content_Types].xml", types},
        {"_rels/.rels", relationshipsHead + Relationship("rId1", "officeDocument", main) + "</Relationships>"},
        {main, ARKEN_XML + mainXml}, {directory + "/_rels/" + file + ".rels", relationships + "</Relationships>"}};
    members.insert(members.end(), extra.begin(), extra.end());
    if (v.macroEnabled) members.push_back({directory + "/vbaProject.bin", "placeholder, never read"});
    return Zip(members);
}
std::vector<std::byte> Word(const Variant& v) {
    const std::string type = v.macroEnabled
        ? (v.isTemplate ? "application/vnd.ms-word.template.macroEnabledTemplate.main+xml" : "application/vnd.ms-word.document.macroEnabled.main+xml")
        : "application/vnd.openxmlformats-officedocument.wordprocessingml.template.main+xml";
    return Ooxml(v, "word/document.xml", type,
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Quarterly letter</w:t></w:r></w:p>"
        "<w:p><w:r><w:t xml:space=\"preserve\">Dear </w:t></w:r><w:r><w:rPr><w:b/></w:rPr><w:t>customer</w:t></w:r></w:p>"
        "<w:sectPr/></w:body></w:document>", {}, {}, {});
}
std::vector<std::byte> Excel(const Variant& v) {
    const std::string type = v.macroEnabled
        ? (v.isTemplate ? "application/vnd.ms-excel.template.macroEnabled.main+xml" : "application/vnd.ms-excel.sheet.macroEnabled.main+xml")
        : "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml";
    const std::string ns = "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"";
    return Ooxml(v, "xl/workbook.xml", type,
        "<workbook " + ns + " xmlns:r=\"" ARKEN_RELS "\"><sheets><sheet name=\"Budget\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>",
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>",
        Relationship("rId1", "worksheet", "worksheets/sheet1.xml"),
        {{"xl/worksheets/sheet1.xml", ARKEN_XML "<worksheet " + ns + "><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>item</t></is></c><c r=\"B1\" t=\"inlineStr\"><is><t>amount</t></is></c></row>"
            "<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t>paper</t></is></c><c r=\"B2\"><f>6*7</f><v>42</v></c></row>"
            "</sheetData></worksheet>"}});
}
std::vector<std::byte> PowerPoint(const Variant& v) {
    const std::string kind = v.isTemplate ? "template" : v.id == "pptm" ? "presentation" : "slideshow";
    const std::string type = v.macroEnabled ? "application/vnd.ms-powerpoint." + kind + ".macroEnabled.main+xml"
        : "application/vnd.openxmlformats-officedocument.presentationml." + kind + ".main+xml";
    const std::string ns = "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"" ARKEN_RELS
        "\" xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\"";
    return Ooxml(v, "ppt/presentation.xml", type,
        "<p:presentation " + ns + "><p:sldIdLst><p:sldId id=\"256\" r:id=\"rId1\"/></p:sldIdLst></p:presentation>",
        "<Override PartName=\"/ppt/slides/slide1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>",
        Relationship("rId1", "slide", "slides/slide1.xml"),
        {{"ppt/slides/slide1.xml", ARKEN_XML "<p:sld " + ns + "><p:cSld><p:spTree><p:nvGrpSpPr/><p:grpSpPr/>"
            "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Title\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"title\"/></p:nvPr></p:nvSpPr><p:spPr/>"
            "<p:txBody><a:bodyPr/><a:p><a:r><a:t>Welcome</a:t></a:r></a:p></p:txBody></p:sp>"
            "<p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Body\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr/>"
            "<p:txBody><a:bodyPr/><a:p><a:r><a:t>First point</a:t></a:r></a:p></p:txBody></p:sp>"
            "</p:spTree></p:cSld></p:sld>"}});
}
std::string OdfBody(Application application) {
    switch (application) {
    case Application::word:
        return "<office:text><text:h text:outline-level=\"1\">Quarterly letter</text:h>"
               "<text:p>Dear <text:span text:style-name=\"T1\">customer</text:span></text:p></office:text>";
    case Application::excel:
        return "<office:spreadsheet><table:table table:name=\"Budget\"><table:table-row>"
               "<table:table-cell office:value-type=\"string\"><text:p>item</text:p></table:table-cell>"
               "<table:table-cell office:value-type=\"string\"><text:p>amount</text:p></table:table-cell></table:table-row><table:table-row>"
               "<table:table-cell office:value-type=\"string\"><text:p>paper</text:p></table:table-cell>"
               "<table:table-cell table:formula=\"of:=6*7\" office:value-type=\"float\" office:value=\"42\"><text:p>42</text:p></table:table-cell>"
               "</table:table-row></table:table></office:spreadsheet>";
    case Application::powerpoint: break;
    }
    return "<office:presentation><draw:page draw:name=\"page1\"><draw:frame presentation:class=\"title\"><draw:text-box><text:p>Welcome</text:p></draw:text-box></draw:frame>"
           "<draw:frame presentation:class=\"outline\"><draw:text-box><text:list><text:list-item><text:p>First point</text:p></text:list-item></text:list>"
           "</draw:text-box></draw:frame></draw:page></office:presentation>";
}
#define ARKEN_ODF "urn:oasis:names:tc:opendocument:xmlns:"
constexpr const char* odfNamespaces = " xmlns:office=\"" ARKEN_ODF "office:1.0\" xmlns:text=\"" ARKEN_ODF "text:1.0\" xmlns:table=\"" ARKEN_ODF "table:1.0\""
    " xmlns:draw=\"" ARKEN_ODF "drawing:1.0\" xmlns:style=\"" ARKEN_ODF "style:1.0\" xmlns:presentation=\"" ARKEN_ODF "presentation:1.0\""
    " xmlns:fo=\"" ARKEN_ODF "xsl-fo-compatible:1.0\" office:version=\"1.3\"";
constexpr const char* boldStyle = "<office:automatic-styles><style:style style:name=\"T1\" style:family=\"text\">"
    "<style:text-properties fo:font-weight=\"bold\"/></style:style></office:automatic-styles>";
std::vector<std::byte> OdfTemplate(const Variant& v) {
    const std::string type(v.mediaType);
    return Zip({{"mimetype", type},
        {"content.xml", ARKEN_XML "<office:document-content" + std::string(odfNamespaces) + ">" + boldStyle + "<office:body>" + OdfBody(v.application)
            + "</office:body></office:document-content>"},
        {"META-INF/manifest.xml", ARKEN_XML "<manifest:manifest xmlns:manifest=\"" ARKEN_ODF "manifest:1.0\" manifest:version=\"1.3\">"
            "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"" + type + "\"/>"
            "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/></manifest:manifest>"}});
}
std::vector<std::byte> Flat(const Variant& v) {
    const std::string type(v.mediaType.substr(0, v.mediaType.size() - std::string_view("-flat-xml").size()));
    const auto xml = std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document") + odfNamespaces + " office:mimetype=\"" + type + "\">"
        + boldStyle + "<office:body>" + OdfBody(v.application) + "</office:body></office:document>\n";
    const auto* begin = reinterpret_cast<const std::byte*>(xml.data());
    return {begin, begin + xml.size()};
}
}
std::vector<registry::Sample> Samples() {
    std::vector<registry::Sample> samples;
    for (const auto& v : Variants()) {
        registry::Sample sample;
        sample.format = std::string(v.id);
        sample.name = "minimal";
        if (v.container == Container::flat_odf) sample.bytes = Flat(v);
        else if (v.container == Container::odf_template) sample.bytes = OdfTemplate(v);
        else if (v.application == Application::word) sample.bytes = Word(v);
        else if (v.application == Application::excel) sample.bytes = Excel(v);
        else sample.bytes = PowerPoint(v);
        samples.push_back(std::move(sample));
    }
    return samples;
}
}
