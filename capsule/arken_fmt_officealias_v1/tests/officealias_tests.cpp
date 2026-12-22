#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_document_extraction_v1/test_support/package_fixtures.hpp"
#include "arken_fmt_officealias_v1/officealias.hpp"
#include "fixtures.inc"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

void arken_fmt_officealias_register(arken::file_conversion::v1::registry::Registry&);

namespace {
namespace office = arken::fmt::officealias;
namespace registry = arken::file_conversion::v1::registry;
namespace document = arken::document::v1;
namespace tabular = arken::document::v1::tabular;
namespace pf = package_fixture;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> View(const std::string& s) { return {reinterpret_cast<const std::byte*>(s.data()), s.size()}; }
std::string Replace(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    if (at == std::string::npos) throw std::runtime_error("fixture text not found: " + std::string(from));
    return text.replace(at, from.size(), to);
}
const office::Variant& Of(std::string_view id) { return *office::FindVariant(id); }
registry::Decoded Decode(std::string_view id, const std::string& bytes, const registry::Options& options = {}, const registry::Limits& limits = {}) {
    return office::Decode(Of(id), View(bytes), options, limits);
}
std::string Render(const registry::Decoded& decoded) {
    if (!decoded) return "FAILED " + decoded.failure->code + ": " + decoded.failure->message;
    if (decoded.model.kind == registry::kind::table) return tabular::WriteCsv(registry::ModelAs<tabular::Table>(decoded.model)).text;
    return document::SerializeMarkdown(registry::ModelAs<document::Document>(decoded.model)).text;
}
std::string ReportText(const registry::Decoded& decoded, std::string_view name) {
    for (const auto& [key, value] : decoded.report)
        if (key == name) return value;
    return "<absent>";
}
void Expect(std::string_view id, const std::string& bytes, const std::string& text, std::initializer_list<std::pair<std::string_view, std::string_view>> report = {},
            const registry::Options& options = {}) {
    const auto decoded = Decode(id, bytes, options);
    const auto actual = Render(decoded);
    Check(actual == text, std::string(id) + " gave: " + actual);
    for (const auto& [name, value] : report)
        Check(ReportText(decoded, name) == value, std::string(id) + " report " + std::string(name) + " is " + ReportText(decoded, name));
}
void Rejects(std::string_view id, const std::string& bytes, std::string_view code, const registry::Options& options = {}, const registry::Limits& limits = {}) {
    const auto decoded = Decode(id, bytes, options, limits);
    Check(!decoded, std::string(id) + " accepted input that must fail with " + std::string(code));
    Check(decoded.failure->code == code && !decoded.failure->message.empty() && !decoded.model.value,
        std::string(id) + " failed with " + decoded.failure->code + " instead of " + std::string(code));
}
std::string Doc(std::string_view type, std::vector<std::pair<std::string, std::string>> extra = {}, std::string_view moreTypes = "") {
    // docx_fixture::Docx with another main content type.
    std::vector<std::pair<std::string, std::string>> members{
        {"[Content_Types].xml", std::string(pf::xmlDecl) + std::string(pf::typesHead) + "<Override PartName=\"/word/document.xml\" ContentType=\""
            + std::string(type) + "\"/>" + std::string(moreTypes) + "</Types>"},
        {"_rels/.rels", pf::Rels(pf::Rel("rId1", "officeDocument", "word/document.xml"))},
        {"word/document.xml", "<w:document xmlns:w=\"" + std::string(docx_fixture::wordNamespace) + "\"><w:body><w:p><w:r><w:t>Hello</w:t></w:r></w:p></w:body></w:document>"}};
    for (auto& m : extra) members.push_back(std::move(m));
    return docx_fixture::StoredZip(members);
}
constexpr std::string_view docmType = "application/vnd.ms-word.document.macroEnabled.main+xml", dotmType = "application/vnd.ms-word.template.macroEnabledTemplate.main+xml",
    dotxType = "application/vnd.openxmlformats-officedocument.wordprocessingml.template.main+xml",
    docxType = "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml",
    vbaOverride = "<Override PartName=\"/word/vbaProject.bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/>";

void Packages() {
    Expect("docm", Doc(docmType, {{"word/vbaProject.bin", "xyz"}, {"word/vbaData.xml", "<broken"}, {"word/media/image1.png", "p"}}), "Hello\n",
        {{"package_type", "docm"}, {"macros_present", "true"}, {"macro_parts_dropped", "2"}, {"vba_project_bytes", "3"}, {"excluded_media", "1"}});
    Expect("docm", Doc(docmType), "Hello\n", {{"macros_present", "false"}}); // the type alone holds no macro
    Expect("docm", Doc(docmType, {{"word/other.bin", "xyz"}}, "<Override PartName=\"/word/other.bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/>"),
        "Hello\n", {{"macros_present", "true"}, {"macro_parts_dropped", "1"}}); // a project under another name
    Expect("dotx", Doc(dotxType), "Hello\n", {{"package_type", "dotx"}, {"macros_present", "false"}});
    Expect("dotm", Doc(dotmType, {{"word/vbaProject.bin", "x"}}, vbaOverride), "Hello\n", {{"package_type", "dotm"}, {"macro_parts_dropped", "1"}});
    Expect("docm", Doc(docxType), "Hello\n", {{"package_type", "docx"}}); // renamed file: read, and reported as what it is
    // Excluded parts whose content types are Microsoft extensions.
    const auto facts = office::InspectPackage(View(Doc("application/vnd.ms-powerpoint.presentation.macroEnabled.main+xml", {},
        "<Override PartName=\"/ppt/comments/modernComment_1.xml\" ContentType=\"application/vnd.ms-powerpoint.comments+xml\"/>"
        "<Override PartName=\"/ppt/comments/comment1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.comments+xml\"/>"
        "<Override PartName=\"/ppt/charts/chartEx1.xml\" ContentType=\"application/vnd.ms-office.chartex+xml\"/>"
        "<Override PartName=\"/ppt/charts/chart1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawingml.chart+xml\"/>")), office::Application::powerpoint).facts;
    Check(facts.comments == 2 && facts.charts == 2, "extension comment or chart parts not counted");
    // The main part's type declared through the extension default (Open XML SDK writes this).
    auto viaDefault = docx_fixture::StoredZip({{"[Content_Types].xml", "<Types xmlns='http://schemas.openxmlformats.org/package/2006/content-types'>"
        "<!-- <Default Extension='xml' ContentType='no'/> --><Default Extension='rels' ContentType='application/vnd.openxmlformats-package.relationships+xml'/>"
        "<Default ContentType = '" + std::string(docmType) + "' Extension='xml' ></Default></Types>"},
        {"_rels/.rels", pf::Rels(pf::Rel("rId1", "officeDocument", "word/document.xml"))},
        {"word/document.xml", "<w:document xmlns:w=\"" + std::string(docx_fixture::wordNamespace) + "\"><w:body><w:p><w:r><w:t>Hi</w:t></w:r></w:p></w:body></w:document>"}});
    Expect("docm", viaDefault, "Hi\n", {{"package_type", "docm"}});
    // Written by CPython's zipfile: deflated members, data descriptors, an archive comment.
    const std::string deflated(reinterpret_cast<const char*>(deflatedDocm), sizeof deflatedDocm);
    Expect("docm", deflated, "# Title\n\nHello **bold**\n", {{"macros_present", "true"}, {"vba_project_bytes", "4096"}});

    const std::string sheet = "<sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\"><f>1+1</f><v>2</v></c></row></sheetData>";
    for (const auto& [id, type] : std::map<std::string, std::string>{{"xlsm", "application/vnd.ms-excel.sheet.macroEnabled.main+xml"},
             {"xltm", "application/vnd.ms-excel.template.macroEnabled.main+xml"}, {"xltx", "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml"}}) {
        const auto book = pf::Xlsx({{"One", "", sheet}, {"Two", "hidden", "<sheetData><row><c><v>7</v></c></row></sheetData>"}}, {"a"}, type);
        Expect(id, book, "a,2\n", {{"package_type", id}, {"sheet_count", "2"}, {"formulas", "1"}, {"sheet_names", "One"}});
        registry::Options options;
        options.set("sheet_index", "1");
        Expect(id, book, "7\n", {{"selected_sheet", "1"}}, options);
        options = {};
        options.set("sheet_name", "Two");
        Expect(id, book, "7\n", {}, options);
        options.set("sheet_index", "1");
        Rejects(id, book, "invalid_options", options);
        options = {};
        options.set("sheet_index", "9");
        Rejects(id, book, "sheet_not_found", options);
    }
    // An Excel 95 module sheet kept by a converted workbook: an entry without a part. Same-length
    // edits, so only the CRC fields of the stored member have to follow.
    auto module = pf::Xlsx({{"One", "", sheet}, {"Two", "", sheet}}, {"a"}, "application/vnd.ms-excel.sheet.macroEnabled.main+xml");
    const std::string before = "<sheet name=\"One\" sheetId=\"1\" r:id=\"rId1\"/>", after = "<sheet name=\"One\" sheetId=\"1\" r:id=\"\"    />";
    {
        const auto start = module.find("<workbook"), head = module.rfind("PK\x03\x04", start), text = module.rfind("<?xml", start);
        const auto length = module.find("</workbook>") + 11 - text;
        const auto old = docx_fixture::StoredZip({{"m", module.substr(text, length)}}).substr(14, 4);
        module.replace(module.find(before), before.size(), after);
        const auto fresh = docx_fixture::StoredZip({{"m", module.substr(text, length)}}).substr(14, 4);
        Check(module.substr(head + 14, 4) == old, "fixture CRC not found");
        for (auto at = module.find(old); at != std::string::npos; at = module.find(old, at + 4)) module.replace(at, 4, fresh);
    }
    Expect("xlsm", module, "a,2\n", {{"module_sheets_dropped", "1"}, {"sheet_count", "1"}, {"sheet_names", "Two"}});
    Rejects("xlsm", pf::Xlsx({{"One", "", sheet}}, {"a"}, "application/vnd.ms-excel.addin.macroEnabled.main+xml"), "unsupported_variant");
    Rejects("xlsm", pf::Xlsx({{"One", "", sheet}}, {"a"}, "application/vnd.ms-excel.sheet.binary.macroEnabled.main"), "not_spreadsheet");
    Rejects("xlsm", pf::Xlsx({{"One", "", sheet}}, {"a"}, "application/vnd.ms-excel.sheet.macroEnabled.main&#43;xml"), "unsupported_variant");

    const auto deck = pf::Pptx({{pf::PptxShape("<p:ph type=\"title\"/>", pf::PptxPara("Top")) + pf::PptxShape("", pf::PptxPara("Body")), pf::PptxPara("Say this")}});
    for (const auto& [id, type] : std::map<std::string, std::string>{{"pptm", "application/vnd.ms-powerpoint.presentation.macroEnabled.main+xml"},
             {"ppsm", "application/vnd.ms-powerpoint.slideshow.macroEnabled.main+xml"}, {"potm", "application/vnd.ms-powerpoint.template.macroEnabled.main+xml"},
             {"ppsx", "application/vnd.openxmlformats-officedocument.presentationml.slideshow.main+xml"},
             {"potx", "application/vnd.openxmlformats-officedocument.presentationml.template.main+xml"}}) {
        // Same package, other main type: rebuilt member by member through the stored-ZIP fixture.
        auto types = std::string(pf::xmlDecl) + std::string(pf::typesHead) + "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"" + type + "\"/>"
            "<Override PartName=\"/ppt/slides/slide1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>"
            "<Override PartName=\"/ppt/notesSlides/notesSlide1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.notesSlide+xml\"/></Types>";
        const std::string bytes = [&] {
            std::vector<std::pair<std::string, std::string>> members;
            for (std::size_t at = 0; deck.compare(at, 4, "PK\x03\x04") == 0;) {
                const auto u = [&](std::size_t p) { return static_cast<std::size_t>(static_cast<unsigned char>(deck[p])); };
                const auto size = u(at + 18) | u(at + 19) << 8 | u(at + 20) << 16, name = u(at + 26) | u(at + 27) << 8;
                members.push_back({deck.substr(at + 30, name), deck.substr(at + 30 + name, size)});
                if (members.back().first == "[Content_Types].xml") members.back().second = types;
                at += 30 + name + size;
            }
            if (Of(id).macroEnabled) members.push_back({"ppt/vbaProject.bin", "x"});
            return docx_fixture::StoredZip(members);
        }();
        Expect(id, bytes, "# Slide 1\n\n## Top\n\nBody\n", {{"package_type", id}, {"slides", "1"}, {"excluded_notes", "1"},
            {"macros_present", Of(id).macroEnabled ? "true" : "false"}});
        registry::Options options;
        options.set("include_notes", "true");
        Expect(id, bytes, "# Slide 1\n\n## Top\n\nBody\n\n**Notes:** Say this\n", {{"notes_included", "1"}}, options);
        options.set("include_notes", "yes");
        Rejects(id, bytes, "invalid_options", options);
    }
    // Adapting keeps every other byte and is deterministic.
    const auto source = Doc(docmType, {{"word/vbaProject.bin", "xyz"}});
    const auto once = office::AdaptMacroPackage(View(source), office::Application::word), twice = office::AdaptMacroPackage(View(source), office::Application::word);
    Check(once && once.bytes == twice.bytes, "adapting is not deterministic");
    Check(bool(document::ExtractDocx(once.bytes)), "adapted package refused");
    Check(document::ExtractDocx(View(source)).error == document::Error::docx_macro_enabled, "the built-in extractor now accepts macro packages: revisit this capsule");
}
void PackageRejections() {
    Rejects("docm", docx_fixture::EncryptedDocx(), "docx_encrypted");
    Rejects("pptm", docx_fixture::EncryptedDocx(), "pptx_encrypted");
    Rejects("xlsm", docx_fixture::EncryptedDocx(), "package_encrypted");
    Rejects("docm", std::string("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) + std::string(600, 'x'), "docx_encrypted");
    Rejects("xlsm", std::string("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) + std::string(600, 'x'), "ole_compound_file");
    Rejects("docm", "", "empty_source");
    Rejects("docm", "plain text, not a package", "zip_not_archive");
    Rejects("docm", docx_fixture::StoredZip({{"word/vbaProject.bin", "x"}}), "package_invalid");
    Rejects("docm", docx_fixture::StoredZip({{"word/vbaProject.bin", "x"}, {"[Content_Types].xml", "<Types"}}), "xml_malformed");
    Rejects("docm", docx_fixture::StoredZip({{"word/vbaProject.bin", "x"}, {"[Content_Types].xml", "<!DOCTYPE Types []><Types/>"}}), "xml_doctype");
    Rejects("xlsm", Doc(docmType, {{"word/vbaProject.bin", "x"}}), "not_spreadsheet");
    Rejects("docm", pf::Xlsx({{"One", "", "<sheetData/>"}}, {}, "application/vnd.ms-excel.sheet.macroEnabled.main+xml"), "docx_not_wordprocessing");
    // Damage to a member that is kept is still found by the extractor's CRC check.
    auto damaged = Doc(docmType, {{"word/vbaProject.bin", "x"}});
    damaged[damaged.find("Hello")] = 'J';
    Rejects("docm", damaged, "zip_crc_mismatch");
    damaged = Doc(docmType, {{"word/vbaProject.bin", "x"}});
    damaged[damaged.find("macroEnabled")] = 'M';
    Rejects("docm", damaged, "zip_corrupt_data");
    // Limits at their boundary.
    const auto source = Doc(docmType, {{"word/vbaProject.bin", "x"}});
    registry::Limits limits;
    limits.maximumSourceBytes = source.size();
    Check(bool(Decode("docm", source, {}, limits)), "source at the limit refused");
    limits.maximumSourceBytes = source.size() - 1;
    Rejects("docm", source, "source_limit", {}, limits);
    limits = {};
    limits.maximumModelBytes = 5;
    Check(bool(Decode("docm", source, {}, limits)), "text at the limit refused");
    limits.maximumModelBytes = 4;
    Rejects("docm", source, "text_limit", {}, limits);
    // 4 MiB of [Content_Types].xml is the most that is opened.
    const auto padded = [&](std::size_t size) {
        auto types = std::string(pf::xmlDecl) + std::string(pf::typesHead) + "<Override PartName=\"/word/document.xml\" ContentType=\"" + std::string(docmType) + "\"/></Types>";
        types.append(size - types.size(), '\n');
        return docx_fixture::StoredZip({{"[Content_Types].xml", types}, {"_rels/.rels", pf::Rels(pf::Rel("rId1", "officeDocument", "word/document.xml"))},
            {"word/document.xml", "<w:document xmlns:w=\"" + std::string(docx_fixture::wordNamespace) + "\"><w:body/></w:document>"}});
    };
    Check(bool(Decode("docm", padded(4u << 20))), "[Content_Types].xml at its limit refused");
    Rejects("docm", padded((4u << 20) + 1), "zip_corrupt_data");
}
void Templates() {
    const std::string t = "-template";
    Expect("ott", pf::Odf(std::string(pf::odtType) + t, "text", "<text:p>Letter</text:p>"), "Letter\n",
        {{"source_media_type", std::string_view("application/vnd.oasis.opendocument.text-template")}, {"macros_present", "false"}});
    Expect("ots", pf::Odf(std::string(pf::odsType) + t, "spreadsheet",
        "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"float\" office:value=\"3\"/></table:table-row></table:table>"), "3\n", {{"sheet_names", "S"}});
    Expect("otp", pf::Odf(std::string(pf::odpType) + t, "presentation", "<draw:page><draw:frame><draw:text-box><text:p>T</text:p></draw:text-box></draw:frame></draw:page>"),
        "# Slide 1\n\nT\n", {{"slides", "1"}});
    const std::string type = std::string(pf::odtType) + t;
    const auto content = "<office:document-content" + pf::odfNamespaces + "><office:body><office:text><text:p>M</text:p></office:text></office:body></office:document-content>";
    Expect("ott", docx_fixture::StoredZip({{"mimetype", type}, {"META-INF/manifest.xml", pf::OdfManifest(type)}, {"content.xml", content},
        {"Basic/script-lc.xml", "<x/>"}, {"Basic/Standard/script-lb.xml", "<x/>"}, {"Basic/Standard/Module1.xml", "<x/>"}}), "M\n",
        {{"macros_present", "true"}, {"macro_parts_dropped", "1"}});
    Rejects("ott", pf::EncryptedOdt(), "odf_encrypted");
    Rejects("ott", pf::Ods("<table:table/>"), "odf_wrong_kind");
    Rejects("ots", pf::Odt("<text:p/>"), "not_spreadsheet");
}

std::string FlatFile(std::string_view kind, std::string_view body, std::string_view before = "", std::string_view mimetype = "") {
    const auto type = mimetype.empty() ? "application/vnd.oasis.opendocument." + std::string(kind) : std::string(mimetype);
    return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document") + pf::odfNamespaces + " xmlns:ooo=\"http://openoffice.org/2004/office\""
        " office:version=\"1.3\"" + (type == "none" ? std::string() : " office:mimetype=\"" + type + "\"") + ">" + std::string(before) + "<office:body><office:"
        + std::string(kind) + ">" + std::string(body) + "</office:" + std::string(kind) + "></office:body></office:document>";
}
void Flat() {
    const std::string styles = "<office:styles><style:style style:name=\"Strong\" style:family=\"text\"><style:text-properties fo:font-weight=\"bold\"/></style:style>"
        "<draw:fill-image draw:name=\"f\"><office:binary-data>QUJD</office:binary-data></draw:fill-image></office:styles>"
        "<office:automatic-styles><style:style style:name=\"T1\" style:family=\"text\" style:parent-style-name=\"Strong\"/></office:automatic-styles>"
        "<office:master-styles><style:master-page style:name=\"Standard\"><style:header><text:p>Page head</text:p></style:header><style:footer><text:p/></style:footer>"
        "</style:master-page></office:master-styles>";
    // A named style reaches the text through an automatic style: both parts are kept.
    Expect("fodt", FlatFile("text", "<text:h text:outline-level=\"2\">H</text:h><text:p>a <text:span text:style-name=\"T1\">b</text:span></text:p>"
        "<text:p><draw:frame><draw:image><office:binary-data>QUJD\nREVG</office:binary-data></draw:image></draw:frame>c</text:p>", styles),
        "## H\n\na **b**\n\nc\n", {{"embedded_binary_objects", "2"}, {"embedded_binary_text_bytes", "13"}, {"excluded_headers_footers", "1"}, {"excluded_images", "1"}, {"macros_present", "false"}});
    const std::string scripts = "<office:scripts><office:script><ooo:libraries><ooo:library-embedded ooo:name=\"Standard\"><ooo:module ooo:name=\"M\"><ooo:source-code>Sub Main</ooo:source-code>"
        "</ooo:module></ooo:library-embedded></ooo:libraries></office:script></office:scripts>";
    const auto withMacro = FlatFile("text", "<text:p>x</text:p>", scripts);
    Expect("fodt", withMacro, "x\n", {{"macros_present", "true"}, {"macro_parts_dropped", "1"}});
    // Code without a module: directly in office:script, and in a script field of the text.
    Expect("fodt", FlatFile("text", "<text:p>x</text:p>", "<office:scripts> <office:script>alert(1)</office:script><office:script/><office:script> <![CDATA[run()]]></office:script></office:scripts>"),
        "x\n", {{"macros_present", "true"}, {"macro_parts_dropped", "2"}});
    Expect("fodt", FlatFile("text", "<text:p>a<text:script>secret(<text:script>1</text:script><office:binary-data>QQ</office:binary-data>)</text:script>b</text:p>"),
        "ab\n", {{"macros_present", "true"}, {"macro_parts_dropped", "1"}});
    Rejects("fodt", FlatFile("text", "<text:p>a<text:script>x</text:p>"), "xml_malformed");
    const auto wrapped = office::WrapFlat(View(withMacro), office::Application::word);
    const std::string package(reinterpret_cast<const char*>(wrapped.bytes.data()), wrapped.bytes.size());
    Check(package.find("Sub Main") == std::string::npos, "macro source reached the wrapped package");
    Check(wrapped.bytes == office::WrapFlat(View(withMacro), office::Application::word).bytes, "wrapping is not deterministic");
    Expect("fods", FlatFile("spreadsheet", "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"string\"><office:annotation><text:p>n</text:p></office:annotation>"
        "<text:p>v</text:p></table:table-cell><table:table-cell office:value-type=\"date\" office:date-value=\"2024-02-29\"><text:p>29.2.</text:p></table:table-cell></table:table-row></table:table>"),
        "v,2024-02-29\n", {{"sheet_count", "1"}, {"excluded_annotations", "1"}});
    // Typed cells as LibreOffice wrote and reads them: a number under a boolean type, in either
    // attribute order, and a type without a value.
    Expect("fods", FlatFile("spreadsheet", "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"boolean\" office:boolean-value=\"17.75\"/>"
        "<table:table-cell office:boolean-value=\"-1\" office:value-type=\"boolean\"/><table:table-cell office:value-type=\"float\"><text:p>shown</text:p></table:table-cell>"
        "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"true\"/></table:table-row></table:table>"), "17.75,-1,shown,TRUE\n", {{"repaired_cells", "3"}});
    Rejects("fods", FlatFile("spreadsheet", "<table:table table:name=\"S\"><table:table-row><table:table-cell office:value-type=\"float\" office:value=\"abc\"/></table:table-row></table:table>"), "ods_malformed");
    Expect("fodp", FlatFile("presentation", "<draw:page><draw:frame presentation:class=\"title\"><draw:text-box><text:p>T</text:p></draw:text-box></draw:frame></draw:page>"), "# Slide 1\n\n## T\n");
    Expect("fodt", FlatFile("text", "<text:p>t</text:p>", "", "application/vnd.oasis.opendocument.text-template"), "t\n");
    Expect("fodt", FlatFile("text", "<text:p>t</text:p>", "", "none"), "t\n", {{"source_media_type", "missing"}});
    Expect("fodt", "\xEF\xBB\xBF" + FlatFile("text", "<text:p>\xC3\xA9 &amp; &#233; <![CDATA[<b>]]></text:p>"), "\xC3\xA9 \\& \xC3\xA9 \\<b\\>\n");
    // The office namespace as default, and under another prefix; comments and white space around the root.
    Expect("fodt", "<!-- c --><document xmlns=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:t=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\"><body><text><t:p>d</t:p></text></body></document >\n", "d\n");
    Expect("fodt", "<o:document xmlns:o='urn:oasis:names:tc:opendocument:xmlns:office:1.0' xmlns:t='urn:oasis:names:tc:opendocument:xmlns:text:1.0' o:mimetype='application/vnd.oasis.opendocument.text'>"
        "<o:body><o:text><t:p>e</t:p></o:text></o:body></o:document>", "e\n");

    Expect("fodt", Replace(FlatFile("text", "<text:p>a <loext:content-control><text:span>field</text:span></loext:content-control> b</text:p>"), " xmlns:ooo",
        " xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\" xmlns:ooo"), "a field b\n", {{"content_controls", "1"}, {"namespace_prefixes_assumed", "false"}});
    // Conventional prefixes left undeclared (LibreOffice opens such files); unknown ones stay errors.
    Expect("fodt", FlatFile("text", "<text:p loext:x=\"1\">u</text:p>", styles), "u\n", {{"namespace_prefixes_assumed", "true"}});
    Rejects("fodt", FlatFile("text", "<text:p mine:x=\"1\">u</text:p>"), "xml_malformed");

    const auto good = FlatFile("text", "<text:p>x</text:p>");
    Rejects("fodt", Replace(good, "?>\n", "?>\n<!DOCTYPE office:document>"), "xml_doctype");
    Rejects("fodt", Replace(good, "?>\n", "?>\n<!DOCTYPE d [<!ENTITY e \"x\">]>"), "xml_doctype");
    Rejects("fodt", Replace(good, "<text:p>x", "<text:p>&e;"), "xml_entity");
    Rejects("fodt", Replace(good, "encoding=\"UTF-8\"", "encoding=\"ISO-8859-1\""), "xml_encoding");
    Rejects("fodt", std::string("\xFF\xFE<\0", 4), "xml_encoding");
    Rejects("fodt", Replace(good, "<text:p>x", "<text:p>\xE9"), "xml_encoding");
    Rejects("fodt", pf::Odt("<text:p>x</text:p>"), "not_flat_opendocument");
    Rejects("fodt", "just text", "not_flat_opendocument");
    Rejects("fodt", "<html/>", "not_flat_opendocument");
    Rejects("fodt", "<office:document xmlns:office=\"http://openoffice.org/2000/office\"/>", "unsupported_variant");
    Rejects("fods", good, "wrong_kind");
    Rejects("fodt", FlatFile("spreadsheet", "", "", "application/vnd.oasis.opendocument.text"), "wrong_kind");
    Rejects("fodt", FlatFile("text", "<office:binary-data><x/></office:binary-data>"), "odf_invalid_package");
    Rejects("fodt", Replace(good, "</text:p>", "</text:q>"), "xml_malformed");
    Rejects("fodt", good + "<x/>", "xml_malformed");
    const auto nested = [&](std::size_t levels) { // three ancestors
        std::string open, close;
        for (std::size_t i = 0; i < levels; ++i) { open += "<text:x>"; close += "</text:x>"; }
        return FlatFile("text", open + close + "<text:p>n</text:p>");
    };
    Expect("fodt", nested(253), "n\n");
    Rejects("fodt", nested(254), "xml_limit");
    // A picture larger than the extractor's 4 MiB token bound does not block the text.
    Expect("fodt", FlatFile("text", "<text:p><draw:frame><draw:image><office:binary-data>" + std::string(5u << 20, 'A') + "</office:binary-data></draw:image></draw:frame>big</text:p>"), "big\n",
        {{"embedded_binary_text_bytes", "5242880"}});
    // More than 16 MiB of content is admitted: the bound is the source limit.
    std::string rows;
    while (rows.size() < (17u << 20)) rows += "<text:p>" + std::string(1000, 'z') + "</text:p>";
    registry::Limits limits;
    limits.maximumModelBytes = 64;
    Rejects("fodt", FlatFile("text", rows), "text_limit", {}, limits);
    Rejects("fodt", FlatFile("text", rows + rows), "source_limit");
}

registry::Registry Assemble() {
    registry::Registry formats;
    arken_fmt_officealias_register(formats);
    formats.addFormat({"txt", "Text", "document", {"txt"}, "text/plain", {}});
    formats.addFormat({"csv", "CSV", "table", {"csv"}, "text/csv", {}});
    formats.addEncoder({"txt", "document", {}, [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto text = document::SerializeText(registry::ModelAs<document::Document>(model)).text;
        return registry::Encoded{std::nullopt, {View(text).begin(), View(text).end()}, {}};
    }, "", true});
    formats.addEncoder({"csv", "table", {}, [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto text = tabular::WriteCsv(registry::ModelAs<tabular::Table>(model)).text;
        return registry::Encoded{std::nullopt, {View(text).begin(), View(text).end()}, {}};
    }, "", true});
    return formats;
}
std::string Sample(const registry::Registry& formats, std::string_view id) {
    for (const auto& sample : formats.samples())
        if (sample.format == id) return {reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size()};
    throw std::runtime_error("no sample for " + std::string(id));
}
void Registry() {
    const auto formats = Assemble();
    Check(formats.samples().size() == 17 && formats.formats().size() == 19, "a format or sample is missing");
    for (const auto& variant : office::Variants()) {
        const std::string id(variant.id);
        const auto bytes = Sample(formats, id);
        const bool table = variant.application == office::Application::excel;
        const auto* info = formats.format(id);
        Check(info && formats.formatForFileName("A." + id) == info && !info->mediaType.empty() && info->family == (table ? "table" : "document"), id + " is not registered");
        const auto converted = formats.convert(id, table ? "csv" : "txt", View(bytes));
        Check(bool(converted), id + " sample failed: " + (converted.failure ? converted.failure->message : ""));
        const std::string text(reinterpret_cast<const char*>(converted.bytes.data()), converted.bytes.size());
        const std::string expected = table ? "item,amount\npaper,42\n" : variant.application == office::Application::word ? "Quarterly letter\n\nDear customer\n" : "Slide 1\n\nWelcome\n\n";
        Check(text.starts_with(expected) && (variant.application != office::Application::powerpoint || text.find("First point") != std::string::npos), id + " sample gave: " + text);
        Check(formats.convert(id, table ? "csv" : "txt", View(bytes)).bytes == converted.bytes, id + " is not deterministic");
        for (const auto& other : formats.formats())
            if (other.sniff) Check(other.sniff(View(bytes)) == (other.id == id), other.id + " sniffing the " + id + " sample");
        registry::Options options;
        options.set("quality", "5");
        Check(formats.convert(id, table ? "csv" : "txt", View(bytes), options).failure->code == "invalid_options", "unknown option accepted");
        registry::Limits limits;
        limits.maximumSourceBytes = 8;
        Check(formats.convert(id, table ? "csv" : "txt", View(bytes), {}, limits).failure->code == "source_limit", "source limit ignored");
        const auto decoded = Decode(id, bytes);
        Check(ReportText(decoded, "macros_present") == (variant.macroEnabled ? "true" : "false"), id + " macros_present");
        if (variant.container == office::Container::ooxml) Check(ReportText(decoded, "package_type") == id, id + " package_type");
    }
    Check(!office::Sniff(View("<office:document"), Of("fodt")) && !office::Sniff({}, Of("fodt")) && !office::Sniff({}, Of("docm")), "sniffed nothing as something");
}
void Damage() {
    const auto formats = Assemble();
    std::uint32_t seed = 20240229;
    const auto random = [&](std::size_t bound) {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return static_cast<std::size_t>(seed) % bound;
    };
    for (const auto& variant : office::Variants()) {
        const std::string id(variant.id);
        const auto bytes = id == "docm" ? std::string(reinterpret_cast<const char*>(deflatedDocm), sizeof deflatedDocm) : Sample(formats, id);
        // A complete flat file may lose its final line end; every other prefix is incomplete.
        const auto complete = variant.container == office::Container::flat_odf ? bytes.size() - 1 : bytes.size();
        for (std::size_t cut = 0; cut < complete; ++cut) {
            const std::string prefix = bytes.substr(0, cut);
            const auto decoded = Decode(id, prefix);
            Check(!decoded && !decoded.model.value && !decoded.failure->code.empty(), id + " accepted a truncated file of " + std::to_string(cut) + " bytes");
            (void)office::Sniff(View(prefix), variant);
        }
        for (unsigned round = 0; round < 3000; ++round) {
            auto mutant = bytes;
            for (auto edits = 1 + random(4); edits; --edits) {
                const auto at = random(mutant.size());
                switch (random(4)) {
                case 0: mutant[at] = static_cast<char>(random(256)); break;
                case 1: mutant[at] = static_cast<char>(mutant[at] ^ (1 << random(8))); break;
                case 2: mutant.erase(at, 1 + random(8)); break;
                default: mutant.insert(at, mutant.substr(random(mutant.size()), 1 + random(16))); break;
                }
                if (mutant.empty()) mutant = "x";
            }
            const auto decoded = Decode(id, mutant);
            Check(decoded ? bool(decoded.model.value) : !decoded.failure->code.empty() && !decoded.failure->message.empty(), id + " mutant gave no result");
            (void)office::Sniff(View(mutant), variant);
            // The adapters are public: they must hold on input no extractor has checked.
            (void)office::InspectPackage(View(mutant), variant.application);
            (void)office::AdaptMacroPackage(View(mutant), variant.application);
            (void)office::WrapFlat(View(mutant), variant.application);
        }
    }
}
// Corpus and oracle runs: --decode FORMAT FILE prints the report on stderr and Markdown or CSV on stdout.
int DecodeFile(const char* id, const char* path, const char* sheet) {
    const auto* variant = office::FindVariant(id);
    std::ifstream input(path, std::ios::binary);
    if (!variant || !input) return 2;
    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    registry::Options options;
    if (sheet) options.set("sheet_index", sheet);
    const auto decoded = Decode(id, bytes, options);
    if (!decoded) {
        std::fprintf(stderr, "failure=%s: %s\n", decoded.failure->code.c_str(), decoded.failure->message.c_str());
        return 3;
    }
    for (const auto& [name, value] : decoded.report) std::fprintf(stderr, "%s=%s\n", name.c_str(), value.c_str());
    std::fprintf(stderr, "sniffed=%s\n", office::Sniff(View(bytes), *variant) ? "true" : "false");
    const auto text = Render(decoded);
    std::fwrite(text.data(), 1, text.size(), stdout);
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(office::revision).c_str()); return 0; }
    try {
        if (argc >= 4 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv[2], argv[3], argc > 4 ? argv[4] : nullptr);
        Packages(); PackageRejections(); Templates(); Flat(); Registry(); Damage();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, error.what());
        return 1;
    }
    std::printf("Office variant checks passed: %u\n", checks);
    return 0;
}
