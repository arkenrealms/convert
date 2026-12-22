#include "parts.hpp"

namespace arken::fmt::pptxw::detail {
namespace {
std::string N(std::int64_t value) { return std::to_string(value); }
std::string Open(std::string_view element, std::string_view attributes = {}) {
    std::string out(xmlHeader);
    out += '<';
    out += element;
    out += mainNamespaces;
    out += attributes;
    out += '>';
    return out;
}
std::string Relationships(std::string_view entries) {
    return std::string(xmlHeader) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        + std::string(entries) + "</Relationships>";
}
std::string Relationship(std::string_view id, std::string_view type, std::string_view target) {
    return "<Relationship Id=\"" + std::string(id) + "\" Type=\"" + std::string(officeRelationship) + std::string(type)
        + "\" Target=\"" + std::string(target) + "\"/>";
}
// A placeholder shape of the master or a layout. An empty box inherits its position.
std::string Placeholder(int id, std::string_view name, std::string_view placeholder, const Box* box, std::string_view body,
                        std::string_view levels, std::string_view prompt) {
    std::string out = "<p:sp><p:nvSpPr><p:cNvPr id=\"" + N(id) + "\" name=\"" + std::string(name)
        + "\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph" + std::string(placeholder) + "/></p:nvPr></p:nvSpPr>";
    if (box) out += "<p:spPr>" + Transform("a", *box) + "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr>";
    else out += "<p:spPr/>";
    out += "<p:txBody>";
    out += body;
    out += levels.empty() ? "<a:lstStyle/>" : "<a:lstStyle>" + std::string(levels) + "</a:lstStyle>";
    out += "<a:p><a:r><a:rPr lang=\"en-US\"/><a:t>" + std::string(prompt) + "</a:t></a:r></a:p></p:txBody></p:sp>";
    return out;
}
std::string Body(std::string_view anchor) {
    return "<a:bodyPr vert=\"horz\" lIns=\"" + N(insetX) + "\" tIns=\"" + N(insetY) + "\" rIns=\"" + N(insetX) + "\" bIns=\"" + N(insetY)
        + "\" rtlCol=\"0\" anchor=\"" + std::string(anchor) + "\"><a:normAutofit/></a:bodyPr>";
}
constexpr std::string_view fonts = "<a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill><a:latin typeface=\"+mn-lt\"/><a:ea typeface=\"+mn-ea\"/><a:cs typeface=\"+mn-cs\"/>";
constexpr std::string_view colorMap = "<p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>";
} // namespace

Geometry GeometryFor(Aspect aspect) noexcept {
    Geometry g;
    g.height = 6858000;
    g.width = aspect == Aspect::wide ? 12192000 : 9144000;
    const std::int64_t margin = aspect == Aspect::wide ? 838200 : 628650;
    g.title = {margin, 320040, g.width - 2 * margin, 1005840};
    g.body = {margin, 1417320, g.width - 2 * margin, 4937760};
    g.centerTitle = {g.width / 8, 1122363, g.width / 4 * 3, 2387600};
    g.subtitle = {g.width / 8, 3602038, g.width / 4 * 3, 1655762};
    return g;
}
std::string Transform(std::string_view prefix, const Box& box) {
    const std::string name = std::string(prefix) + ":xfrm";
    return "<" + name + "><a:off x=\"" + N(box.x) + "\" y=\"" + N(box.y) + "\"/><a:ext cx=\"" + N(box.width) + "\" cy=\"" + N(box.height)
        + "\"/></" + name + ">";
}
std::string BodyLevels() {
    std::string out;
    for (std::size_t i = 0; i < bodySizes.size(); ++i) {
        const auto name = "a:lvl" + std::to_string(i + 1) + "pPr";
        out += "<" + name + " marL=\"" + N(levelIndent * static_cast<std::int64_t>(i + 1)) + "\" indent=\"-" + N(levelIndent)
            + "\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:lnSpc><a:spcPct val=\"100000\"/></a:lnSpc>"
              "<a:spcBef><a:spcPts val=\"600\"/></a:spcBef><a:buFont typeface=\"Arial\"/><a:buChar char=\"" "\xe2\x80\xa2" "\"/><a:defRPr sz=\""
            + N(bodySizes[i]) + "\" kern=\"1200\">" + std::string(fonts) + "</a:defRPr></" + name + ">";
    }
    return out;
}
std::string ContentTypes(std::size_t slides) {
    std::string out(xmlHeader);
    out += "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
           "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
           "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
    const auto part = [&](std::string_view name, std::string_view type) {
        out += "<Override PartName=\"/";
        out += name;
        out += "\" ContentType=\"application/vnd.openxmlformats-";
        out += type;
        out += "+xml\"/>";
    };
    part("ppt/presentation.xml", "officedocument.presentationml.presentation.main");
    part("ppt/slideMasters/slideMaster1.xml", "officedocument.presentationml.slideMaster");
    part("ppt/slideLayouts/slideLayout1.xml", "officedocument.presentationml.slideLayout");
    part("ppt/slideLayouts/slideLayout2.xml", "officedocument.presentationml.slideLayout");
    part("ppt/theme/theme1.xml", "officedocument.theme");
    part("ppt/presProps.xml", "officedocument.presentationml.presProps");
    part("ppt/tableStyles.xml", "officedocument.presentationml.tableStyles");
    for (std::size_t i = 1; i <= slides; ++i) part("ppt/slides/slide" + std::to_string(i) + ".xml", "officedocument.presentationml.slide");
    part("docProps/core.xml", "package.core-properties");
    part("docProps/app.xml", "officedocument.extended-properties");
    return out + "</Types>";
}
std::string PackageRelationships() {
    return Relationships(Relationship("rId1", "officeDocument", "ppt/presentation.xml")
        + "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
        + Relationship("rId3", "extended-properties", "docProps/app.xml"));
}
std::string Presentation(const Geometry& g, Aspect aspect, std::size_t slides) {
    auto out = Open("p:presentation", " saveSubsetFonts=\"1\"");
    out += "<p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>";
    for (std::size_t i = 0; i < slides; ++i) out += "<p:sldId id=\"" + std::to_string(256 + i) + "\" r:id=\"rId" + std::to_string(5 + i) + "\"/>";
    out += "</p:sldIdLst><p:sldSz cx=\"" + N(g.width) + "\" cy=\"" + N(g.height) + "\"" + (aspect == Aspect::standard ? " type=\"screen4x3\"" : "")
        + "/><p:notesSz cx=\"6858000\" cy=\"9144000\"/><p:defaultTextStyle><a:defPPr><a:defRPr lang=\"en-US\"/></a:defPPr></p:defaultTextStyle></p:presentation>";
    return out;
}
std::string PresentationRelationships(std::size_t slides) {
    auto entries = Relationship("rId1", "slideMaster", "slideMasters/slideMaster1.xml") + Relationship("rId2", "presProps", "presProps.xml")
        + Relationship("rId3", "theme", "theme/theme1.xml") + Relationship("rId4", "tableStyles", "tableStyles.xml");
    for (std::size_t i = 0; i < slides; ++i)
        entries += Relationship("rId" + std::to_string(5 + i), "slide", "slides/slide" + std::to_string(i + 1) + ".xml");
    return Relationships(entries);
}
std::string PresentationProperties() { return Open("p:presentationPr") + "</p:presentationPr>"; }
std::string TableStyles() {
    return std::string(xmlHeader) + "<a:tblStyleLst xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" def=\"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}\"/>";
}
std::string Theme() {
    std::string out(xmlHeader);
    out += "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Arken\"><a:themeElements><a:clrScheme name=\"Arken\">"
           "<a:dk1><a:sysClr val=\"windowText\" lastClr=\"000000\"/></a:dk1><a:lt1><a:sysClr val=\"window\" lastClr=\"FFFFFF\"/></a:lt1>";
    const std::pair<std::string_view, std::string_view> colors[] = {{"dk2", "1F3A5F"}, {"lt2", "EEF1F5"}, {"accent1", "2F5D8C"},
        {"accent2", "C8602B"}, {"accent3", "6B7785"}, {"accent4", "B8902A"}, {"accent5", "3E8A8A"}, {"accent6", "5B8A3C"},
        {"hlink", "0B5CAD"}, {"folHlink", "6B4C9A"}};
    for (const auto& [name, value] : colors)
        out += "<a:" + std::string(name) + "><a:srgbClr val=\"" + std::string(value) + "\"/></a:" + std::string(name) + ">";
    out += "</a:clrScheme><a:fontScheme name=\"Arken\">";
    for (const std::string_view role : {"majorFont", "minorFont"})
        out += "<a:" + std::string(role) + "><a:latin typeface=\"Calibri\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:" + std::string(role) + ">";
    out += "</a:fontScheme><a:fmtScheme name=\"Arken\">";
    constexpr std::string_view fill = "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>";
    const auto thrice = [&](std::string_view list, std::string_view item) {
        out += "<a:" + std::string(list) + ">";
        for (int i = 0; i < 3; ++i) out += item;
        out += "</a:" + std::string(list) + ">";
    };
    thrice("fillStyleLst", fill);
    out += "<a:lnStyleLst>";
    for (const int width : {6350, 12700, 19050})
        out += "<a:ln w=\"" + N(width) + "\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\">" + std::string(fill) + "<a:prstDash val=\"solid\"/><a:miter lim=\"800000\"/></a:ln>";
    out += "</a:lnStyleLst>";
    thrice("effectStyleLst", "<a:effectStyle><a:effectLst/></a:effectStyle>");
    thrice("bgFillStyleLst", fill);
    return out + "</a:fmtScheme></a:themeElements><a:objectDefaults/><a:extraClrSchemeLst/></a:theme>";
}
std::string Master(const Geometry& g) {
    auto out = Open("p:sldMaster");
    out += "<p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg><p:spTree>";
    out += groupProperties;
    out += Placeholder(2, "Title Placeholder 1", " type=\"title\"", &g.title, Body("ctr"), {}, "Click to edit Master title style");
    out += Placeholder(3, "Text Placeholder 2", " type=\"body\" idx=\"1\"", &g.body, Body("t"), {}, "Click to edit Master text styles");
    out += "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\""
           " accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>"
           "<p:sldLayoutIdLst><p:sldLayoutId id=\"2147483649\" r:id=\"rId1\"/><p:sldLayoutId id=\"2147483650\" r:id=\"rId2\"/></p:sldLayoutIdLst>"
           "<p:txStyles><p:titleStyle><a:lvl1pPr algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:lnSpc><a:spcPct val=\"90000\"/></a:lnSpc>"
           "<a:spcBef><a:spcPct val=\"0\"/></a:spcBef><a:buNone/><a:defRPr sz=\"" + N(titleSize)
        + "\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx2\"/></a:solidFill><a:latin typeface=\"+mj-lt\"/><a:ea typeface=\"+mj-ea\"/><a:cs typeface=\"+mj-cs\"/></a:defRPr></a:lvl1pPr></p:titleStyle>"
           "<p:bodyStyle>" + BodyLevels() + "</p:bodyStyle><p:otherStyle><a:defPPr><a:defRPr lang=\"en-US\"/></a:defPPr>";
    for (std::size_t i = 0; i < 9; ++i) {
        const auto name = "a:lvl" + std::to_string(i + 1) + "pPr";
        out += "<" + name + " marL=\"" + N(457200 * static_cast<std::int64_t>(i)) + "\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:defRPr sz=\"1800\" kern=\"1200\">"
            + std::string(fonts) + "</a:defRPr></" + name + ">";
    }
    return out + "</p:otherStyle></p:txStyles></p:sldMaster>";
}
std::string MasterRelationships() {
    return Relationships(Relationship("rId1", "slideLayout", "../slideLayouts/slideLayout1.xml")
        + Relationship("rId2", "slideLayout", "../slideLayouts/slideLayout2.xml") + Relationship("rId3", "theme", "../theme/theme1.xml"));
}
std::string TitleLayout(const Geometry& g) {
    auto out = Open("p:sldLayout", " type=\"title\" preserve=\"1\"");
    out += "<p:cSld name=\"Title Slide\"><p:spTree>";
    out += groupProperties;
    out += Placeholder(2, "Title 1", " type=\"ctrTitle\"", &g.centerTitle, "<a:bodyPr anchor=\"b\"><a:normAutofit/></a:bodyPr>",
        "<a:lvl1pPr algn=\"ctr\"><a:defRPr sz=\"" + N(centerTitleSize) + "\"/></a:lvl1pPr>", "Click to edit Master title style");
    std::string levels;
    for (int i = 1; i <= 9; ++i)
        levels += "<a:lvl" + N(i) + "pPr marL=\"0\" indent=\"0\" algn=\"ctr\"><a:buNone/><a:defRPr sz=\"" + N(i == 1 ? subtitleSize : 1800) + "\"/></a:lvl" + N(i) + "pPr>";
    out += Placeholder(3, "Subtitle 2", " type=\"subTitle\" idx=\"1\"", &g.subtitle, "<a:bodyPr><a:normAutofit/></a:bodyPr>", levels, "Click to edit Master subtitle style");
    return out + "</p:spTree></p:cSld>" + std::string(colorMap) + "</p:sldLayout>";
}
std::string ContentLayout(const Geometry&) {
    auto out = Open("p:sldLayout", " type=\"obj\" preserve=\"1\"");
    out += "<p:cSld name=\"Title and Content\"><p:spTree>";
    out += groupProperties;
    out += Placeholder(2, "Title 1", " type=\"title\"", nullptr, "<a:bodyPr/>", {}, "Click to edit Master title style");
    out += Placeholder(3, "Content Placeholder 2", " idx=\"1\"", nullptr, "<a:bodyPr/>", {}, "Click to edit Master text styles");
    return out + "</p:spTree></p:cSld>" + std::string(colorMap) + "</p:sldLayout>";
}
std::string LayoutRelationships() { return Relationships(Relationship("rId1", "slideMaster", "../slideMasters/slideMaster1.xml")); }
std::string CoreProperties(std::string_view escapedTitle) {
    return std::string(xmlHeader) + "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\""
        " xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        + (escapedTitle.empty() ? std::string() : "<dc:title>" + std::string(escapedTitle) + "</dc:title>") + "</cp:coreProperties>";
}
std::string AppProperties(std::size_t slides) {
    return std::string(xmlHeader) + "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>Arken Convert</Application><Slides>"
        + std::to_string(slides) + "</Slides></Properties>";
}
} // namespace arken::fmt::pptxw::detail
