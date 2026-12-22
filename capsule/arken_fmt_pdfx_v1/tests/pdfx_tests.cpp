#include "arken_fmt_pdfx_v1/pdfx.hpp"
#include "arken_fmt_pdf_v1/pdf.hpp"
#include "arken_fmt_pdf_v1/src/object.hpp" // written files are read back object by object
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
namespace registry = arken::file_conversion::v1::registry;
namespace pdfx = arken::fmt::pdfx;
// Oracle support, not part of the qualification: --apply IN OUT [name=value ...] through the registry.
int Apply(int argc, char** argv) {
    std::ifstream file(argv[2], std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(file), {}};
    registry::Registry formats;
    arken_fmt_pdf_register(formats);
    arken_fmt_pdfx_register(formats);
    registry::Options options;
    for (int i = 4; i < argc; ++i) {
        const std::string text = argv[i];
        const auto equals = text.find('=');
        if (equals == std::string::npos) return 64;
        options.set(text.substr(0, equals), text.substr(equals + 1));
    }
    const auto converted = formats.convert("pdf", "pdf", std::as_bytes(std::span(data)), options);
    if (!converted) {
        std::printf("code=%s %s\n", converted.failure->code.c_str(), converted.failure->message.c_str());
        return 2;
    }
    for (const auto& [name, value] : converted.report) std::printf("%s=%s ", name.c_str(), value.c_str());
    std::printf("\n");
    std::ofstream out(argv[3], std::ios::binary);
    out.write(reinterpret_cast<const char*>(converted.bytes.data()), static_cast<std::streamsize>(converted.bytes.size()));
    return out ? 0 : 1;
}
namespace {
#include "sealed.inc"
using Bytes = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::string Text(const Bytes& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
pdfx::Result Run(const std::string& data, const std::string& pages, unsigned rotate = 0, bool metadata = false, const pdfx::Limits& limits = {}) {
    pdfx::Operations operations;
    if (!pages.empty()) Check(pdfx::ParsePages(pages, operations.pages), "page list " + pages);
    operations.rotate = rotate;
    operations.removeMetadata = metadata;
    return pdfx::Rewrite(std::as_bytes(std::span(data)), operations, limits);
}
void Fails(const std::string& data, const std::string& code, const std::string& what, const std::string& pages = "1-", const pdfx::Limits& limits = {}) {
    const auto result = Run(data, pages, 0, false, limits);
    Check(result.code == code && result.bytes.empty() && !result.message.empty(), what + ": got '" + result.code + "', expected '" + code + "'");
}
std::string Good(const pdfx::Result& result, const std::string& what) {
    Check(bool(result) && !result.bytes.empty(), what + ": " + result.code + " " + result.message);
    return Text(result.bytes);
}
// Text of one page through the PDF text capsule.
std::string PageText(const std::string& data, std::uint32_t page) {
    arken::fmt::pdf::DecodeOptions options;
    options.firstPage = options.lastPage = page;
    const auto result = arken::fmt::pdf::Decode(std::as_bytes(std::span(data)), options);
    if (!result) return "<" + std::string(arken::fmt::pdf::ErrorCode(result.error)) + ">";
    std::string out;
    for (const auto& block : result.document.blocks)
        for (const auto& run : block.runs) out += run.text;
    return out;
}
std::size_t Count(const std::string& text, std::string_view part) {
    std::size_t count = 0;
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
    return count;
}
bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

// Objects of a written file: strict, by its own cross-reference table, without repair.
class Written {
public:
    explicit Written(std::string data) : data_(std::move(data)), document_(data_, limits_, statistics_) {
        Check(data_.starts_with("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n") && data_.ends_with("\n%%EOF\n"), "file frame");
        document_.open();
        const auto start = std::stoull(data_.substr(data_.rfind("startxref\n") + 10));
        Check(data_.compare(start, 7, "xref\n0 ") == 0, "startxref");
        const auto size = std::stoull(data_.substr(start + 7));
        auto entry = data_.find('\n', start + 5) + 1;
        Check(data_.compare(entry, 20, "0000000000 65535 f \n") == 0, "free entry");
        for (std::size_t i = 1; i < size; ++i) {
            const auto offset = std::stoull(data_.substr(entry + 20 * i, 10));
            Check(data_.compare(entry + 20 * i + 10, 10, " 00000 n \n") == 0 && data_.compare(offset, std::to_string(i).size() + 7, std::to_string(i) + " 0 obj\n") == 0, "offset of object " + std::to_string(i));
        }
        Check(data_.compare(entry + 20 * size, 8, "trailer\n") == 0, "table size");
        Check(document_.get(document_.trailer(), "Size").integer == static_cast<std::int64_t>(size) && !Has(data_, "/Encrypt"), "trailer");
    }
    using Object = arken::fmt::pdf::detail::Object;
    [[nodiscard]] Object catalog() { return document_.catalog(); }
    [[nodiscard]] Object get(const Object& o, std::string_view key) { return document_.get(o, key); }
    [[nodiscard]] Object resolve(const Object& o) { return document_.resolve(o); }
    [[nodiscard]] Object page(std::size_t index) { return resolve(kids().at(index)); }
    [[nodiscard]] std::vector<Object> kids() { return get(get(catalog(), "Pages"), "Kids").items(); }
    [[nodiscard]] Object annotation(std::size_t page_, std::size_t index) { return resolve(get(page(page_), "Annots").items().at(index)); }
    [[nodiscard]] bool info() { return get(document_.trailer(), "Info").isDict(); }
    [[nodiscard]] std::string title() { return std::string(get(get(document_.trailer(), "Info"), "Title").text()); }
    [[nodiscard]] std::string stored(const Object& stream) const { return data_.substr(stream.payload->streamOffset, stream.payload->streamLength); }

private:
    std::string data_;
    arken::fmt::pdf::Limits limits_;
    arken::fmt::pdf::Statistics statistics_;
    arken::fmt::pdf::detail::Document document_;
};

std::string Pad(std::size_t v, std::size_t width) {
    const auto s = std::to_string(v);
    return std::string(width - s.size(), '0') + s;
}
std::string Stream(const std::string& data, const std::string& extra = "") {
    return "<< /Length " + std::to_string(data.size()) + " " + extra + " >>\nstream\n" + data + "\nendstream";
}
std::string Show(const std::string& text) { return Stream("BT /F1 12 Tf 72 720 Td (" + text + ") Tj ET"); }
std::string Assemble(const std::vector<std::string>& bodies, const std::string& trailer = "") {
    std::string out = "%PDF-1.6\n";
    std::vector<std::size_t> offsets;
    for (const auto& body : bodies) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    }
    const auto start = out.size();
    out += "xref\n0 " + std::to_string(bodies.size() + 1) + "\n0000000000 65535 f \n";
    for (const auto offset : offsets) out += Pad(offset, 10) + " 00000 n \n";
    return out + "trailer\n<< /Size " + std::to_string(bodies.size() + 1) + " /Root 1 0 R " + trailer + " >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
}
// Four pages in two branches with every document-level part the profile names.
std::string Rich() {
    return Assemble({
        /* 1 */ "<< /Type /Catalog /Pages 2 0 R /Outlines 12 0 R /Names << /Dests 15 0 R /JavaScript << /Names [(s) << /S /JavaScript /JS (1) >>] >> /EmbeddedFiles << /Names [(a.txt) 33 0 R] >> >> "
                "/Dests << /old [5 0 R /Fit] >> /AcroForm << /Fields [16 0 R 18 0 R] /SigFlags 3 /DA (/F1 0 Tf) >> /StructTreeRoot 20 0 R /MarkInfo << /Marked true >> "
                "/PageLabels << /Nums [0 << /S /r >>] >> /OpenAction [3 0 R /Fit] /Metadata 21 0 R /Lang (en) /PageMode /UseOutlines /Threads [31 0 R] "
                "/OCProperties << /OCGs [22 0 R] /D << /ON [22 0 R] >> >> /Perms << /DocMDP 19 0 R >> /ViewerPreferences << /PrintPageRange [0 1] /HideMenubar true >> >>",
        /* 2 */ "<< /Type /Pages /Count 4 /Kids [3 0 R 30 0 R] /MediaBox [0 0 612 792] /Resources << /Font << /F1 11 0 R >> /Properties << /OC1 22 0 R >> >> >>",
        /* 3 */ "<< /Type /Page /Parent 2 0 R /Contents [7 0 R 29 0 R] /StructParents 0 /B [32 0 R] /Annots [23 0 R 24 0 R 25 0 R 26 0 R 27 0 R 17 0 R 28 0 R 34 0 R 35 0 R] >>",
        /* 4 */ "<< /Type /Page /Parent 30 0 R /Contents 8 0 R /Rotate 270 /CropBox [10 10 200.5 300] /Annots [18 0 R] >>",
        /* 5 */ "<< /Type /Page /Parent 30 0 R /Contents 9 0 R /MediaBox [0 0 300 800] /Rotate -90 /Annots 36 0 R >>",
        /* 6 */ "<< /Type /Page /Parent 30 0 R /Contents 10 0 R /Metadata 21 0 R >>",
        /* 7 */ Show("Alpha"), /* 8 */ Show("Bravo"), /* 9 */ Show("Charlie"), /* 10 */ Show("Delta"),
        /* 11 */ "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        /* 12 */ "<< /Type /Outlines /First 13 0 R /Last 14 0 R /Count 2 >>",
        /* 13 */ "<< /Title (One) /Parent 12 0 R /Next 14 0 R /Dest [3 0 R /Fit] >>",
        /* 14 */ "<< /Title (Two) /Parent 12 0 R /Prev 13 0 R /Dest (named) >>",
        /* 15 */ "<< /Names [(gone) [6 0 R /Fit] (named) << /D [4 0 R /XYZ 1.5 2 null] >>] >>",
        /* 16 */ "<< /T (group) /FT /Tx /V (value) /DA (/F1 9 Tf) /Kids [17 0 R 37 0 R] >>",
        /* 17 */ "<< /Type /Annot /Subtype /Widget /Parent 16 0 R /Rect [0 0 1 1] /P 3 0 R >>",
        /* 18 */ "<< /Type /Annot /Subtype /Widget /FT /Sig /T (sig) /V 19 0 R /Rect [0 0 1 1] >>",
        /* 19 */ "<< /Type /Sig /Filter /Adobe.PPKLite /ByteRange [0 1 2 3] /Contents <0011> >>",
        /* 20 */ "<< /Type /StructTreeRoot /K 38 0 R >>",
        /* 21 */ Stream("<x:xmpmeta/>", "/Type /Metadata /Subtype /XML"),
        /* 22 */ "<< /Type /OCG /Name (Layer) >>",
        /* 23 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /Dest [6 0 R /Fit] >>",
        /* 24 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /Dest (named) >>",
        /* 25 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /A << /S /GoTo /D /old /SD [38 0 R /Fit] >> >>",
        /* 26 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /A << /S /URI /URI (http://example.com/) /Next << /S /GoTo /D (gone) >> >> >>",
        /* 27 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /Dest (nowhere) >>",
        /* 28 */ "<< /Type /Annot /Subtype /Text /Contents (note \\(1\\)) /Popup 34 0 R /StructParent 4 /Rect [0 0 1 1] >>",
        /* 29 */ Stream("", "/Marker (second part)"),
        /* 30 */ "<< /Type /Pages /Parent 2 0 R /Count 3 /Kids [4 0 R 5 0 R 6 0 R] >>",
        /* 31 */ "<< /F 32 0 R >>",
        /* 32 */ "<< /T 31 0 R /P 3 0 R /R [0 0 1 1] >>",
        /* 33 */ "<< /Type /Filespec /F (a.txt) >>",
        /* 34 */ "<< /Type /Annot /Subtype /Popup /Parent 28 0 R /Rect [0 0 1 1] >>",
        /* 35 */ "<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /Dest [1 /Fit] >>",
        /* 36 */ "[<< /Type /Annot /Subtype /Link /Rect [0 0 1 1] /Dest [5 0 R /Fit] >>]",
        /* 37 */ "<< /Type /Annot /Subtype /Widget /Parent 16 0 R /Rect [0 0 1 1] /P 6 0 R >>",
        /* 38 */ "<< /Type /StructElem /S /P /P 20 0 R /Pg 3 0 R /K 0 >>",
        /* 39 */ "<< /Title (Rich) /Author <FEFF00E9> /Scale 0.1 /Big 12345678.25 /Odd#20Key /A#23B /Flag true /Small -.00012345 >>"}, "/Info 39 0 R");
}
std::string FromBase64(const std::string& text) {
    std::string out;
    std::uint32_t v = 0;
    int have = 0;
    for (const char c : text) {
        const auto at = std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/").find(c);
        if (at == std::string_view::npos) continue;
        v = (v << 6 | static_cast<std::uint32_t>(at)) & 0xffffff;
        if ((have += 6) >= 8) { have -= 8; out.push_back(static_cast<char>((v >> have) & 255)); }
    }
    return out;
}

void PageLists() {
    std::vector<pdfx::PageRange> ranges;
    Check(pdfx::ParsePages("1-3, 7,10-", ranges) && ranges.size() == 3 && ranges[0].last == 3 && ranges[1].first == 7 && ranges[1].last == 7 && ranges[2].first == 10 && ranges[2].last == 0, "page list");
    for (const char* bad : {"", " ", ",", "1,", ",1", "0", "1-0", "-3", "a", "1-2-3", "1;2", "1 2", "1--2", "9999999999", "1-9999999999", "+1", "1.5"})
        Check(!pdfx::ParsePages(bad, ranges), std::string("bad page list ") + bad);
    std::string many = "1";
    for (int i = 1; i < 100'000; ++i) many += ",1";
    Check(pdfx::ParsePages(many, ranges) && !pdfx::ParsePages(many + ",1", ranges), "range count limit");
}
void WholeDocument() {
    const auto source = Rich();
    const auto result = Run(source, "", 90);
    Written file(Good(result, "rotate all"));
    const auto& s = result.statistics;
    Check(s.wholeDocument && s.sourcePages == 4 && s.writtenPages == 4 && s.version == "1.6" && !s.encryptionRemoved && !s.crossReferenceRebuilt, "whole document statistics");
    Check(s.outlineItemsDropped + s.namedDestinationsDropped + s.formFieldsDropped + s.linksRemoved + s.pageReferencesRemoved + s.missingObjects == 0 && !s.structureTreeDropped, "nothing dropped");
    Check(s.signaturesRemoved == 1 && s.signaturePermissionsRemoved, "signature removed");
    const auto catalog = file.catalog();
    for (const char* key : {"Outlines", "Names", "Dests", "AcroForm", "StructTreeRoot", "MarkInfo", "PageLabels", "OpenAction", "Metadata", "Lang", "PageMode", "Threads", "OCProperties", "ViewerPreferences"})
        Check(!catalog.raw(key).is(arken::fmt::pdf::detail::Type::null), std::string("catalog keeps ") + key);
    Check(catalog.raw("Perms").is(arken::fmt::pdf::detail::Type::null) && file.get(catalog, "AcroForm").raw("SigFlags").is(arken::fmt::pdf::detail::Type::null), "signature entries");
    const std::int64_t rotations[] = {90, 0, 0, 90};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto page = file.page(i);
        Check(file.get(page, "Rotate").whole(0) == rotations[i], "rotation of page " + std::to_string(i + 1));
        Check(page.raw("Parent").integer == 2 && file.get(page, "Resources").isDict() && file.get(page, "MediaBox").items().size() == 4, "explicit attributes");
    }
    Check(file.page(1).raw("Rotate").is(arken::fmt::pdf::detail::Type::null), "270 and 90 make zero");
    Check(file.get(file.page(1), "CropBox").items()[2].number() == 200.5 && file.get(file.page(2), "MediaBox").items()[2].integer == 300, "own boxes");
    // References between parts still meet: outline, destination, structure and form.
    const auto first = file.get(file.get(catalog, "Outlines"), "First");
    Check(file.get(first, "Dest").items()[0].integer == file.kids()[0].integer, "outline target");
    Check(file.get(file.get(catalog, "StructTreeRoot"), "K").raw("Pg").integer == file.kids()[0].integer, "structure page");
    const auto field = file.get(file.get(catalog, "AcroForm"), "Fields").items()[0];
    Check(file.annotation(0, 5).raw("Parent").integer == field.integer && file.get(file.resolve(field), "Kids").items()[0].integer == file.get(file.page(0), "Annots").items()[5].integer, "widget and field");
    Check(file.get(file.page(0), "Annots").items().size() == 9, "all annotations kept");
    // The inherited dictionary is written once.
    Check(file.page(0).raw("Resources").integer == file.page(3).raw("Resources").integer, "shared resources");
    // Contents keep their array and bytes.
    const auto contents = file.get(file.page(0), "Contents");
    Check(contents.items().size() == 2 && file.stored(file.resolve(contents.items()[0])) == "BT /F1 12 Tf 72 720 Td (Alpha) Tj ET" && file.stored(file.resolve(contents.items()[1])).empty()
        && file.get(contents.items()[1], "Marker").is(arken::fmt::pdf::detail::Type::null) && file.get(file.resolve(contents.items()[1]), "Marker").text() == "second part", "content streams");
    const auto text = Good(result, "rotate all");
    for (const char* part : {"(Rich)", "<FEFF00E9>", "/Scale 0.1\n", "/Big 12345678.25\n", "/Odd#20Key /A#23B\n", "/Flag true\n", "/Small -0.00012345\n", "(note \\(1\\))"}) Check(Has(text, part), std::string("written value ") + part);
    for (std::uint32_t page = 1; page <= 4; ++page) Check(PageText(text, page) == PageText(source, page), "text of page " + std::to_string(page));
    // Rewriting the output again changes nothing.
    const auto again = Good(Run(text, "1-"), "again");
    Check(Good(Run(again, "1-"), "third") == again && Good(Run(again, "1,2-3,4"), "identity by list") == again, "fixed point");
    Check(Good(Run(source, "", 90), "repeat") == text, "deterministic");
}
void Selections() {
    const auto source = Rich();
    const auto result = Run(source, "3,1-2");
    const auto text = Good(result, "selection");
    Written file(text);
    const auto& s = result.statistics;
    const auto& null = arken::fmt::pdf::detail::Type::null;
    Check(!s.wholeDocument && s.writtenPages == 3 && s.linksRemoved == 1 && s.unresolvedLinksRemoved == 1 && s.actionsRemoved == 1, "link counts");
    Check(s.outlineItemsDropped == 2 && s.namedDestinationsDropped == 3 && s.formFieldsDropped == 2 && s.attachmentsDropped == 1 && s.documentScriptsDropped == 1
        && s.structureTreeDropped && s.pageLabelsDropped && s.openActionDropped && s.articleBeadListsDropped == 1 && s.catalogEntriesDropped == 2, "document-level counts");
    Check(s.signaturesRemoved == 1 && s.signaturePermissionsRemoved && s.pageReferencesRemoved == 0 && s.formReferencesRemoved == 0 && s.structureReferencesRemoved == 0, "reference counts");
    Check(PageText(text, 1) == "Charlie" && PageText(text, 2) == "Alpha" && PageText(text, 3) == "Bravo" && !Has(text, "Delta"), "pages in the requested order");
    const auto catalog = file.catalog();
    for (const char* key : {"Outlines", "Names", "Dests", "AcroForm", "StructTreeRoot", "MarkInfo", "PageLabels", "OpenAction", "PageMode", "Threads", "Perms"}) Check(catalog.raw(key).is(null), std::string("catalog drops ") + key);
    for (const char* key : {"Metadata", "Lang", "OCProperties", "ViewerPreferences"}) Check(!catalog.raw(key).is(null), std::string("selection keeps ") + key);
    Check(!Has(text, "StructParent") && !Has(text, "PrintPageRange") && Has(text, "/HideMenubar true") && file.title() == "Rich", "page-bound entries");
    const auto annotations = file.get(file.page(1), "Annots").items();
    Check(annotations.size() == 7, "kept annotations");
    const auto kids = file.kids();
    const auto named = file.get(file.annotation(1, 0), "Dest");
    Check(named.items().size() == 5 && named.items()[0].integer == kids[2].integer && named.items()[2].number() == 1.5 && named.items()[4].is(null), "a named destination becomes explicit");
    const auto action = file.get(file.annotation(1, 1), "A");
    Check(file.get(action, "D").items()[0].integer == kids[0].integer && action.raw("SD").is(null), "a go-to action becomes explicit");
    const auto next = file.get(file.get(file.annotation(1, 2), "A"), "Next");
    Check(next.isDict() && next.raw("D").is(null), "a dead chained action loses its target");
    const auto widget = file.annotation(1, 3);
    Check(widget.raw("Parent").is(null) && widget.raw("FT").isName("Tx") && widget.raw("V").text() == "value" && widget.raw("P").integer == kids[1].integer, "widget takes field attributes");
    Check(file.annotation(1, 4).raw("Popup").integer == annotations[5].integer && file.annotation(1, 5).raw("Parent").integer == annotations[4].integer, "note and popup");
    Check(file.get(file.annotation(1, 6), "Dest").items()[0].integer == kids[2].integer, "page index becomes a reference");
    Check(file.get(file.annotation(0, 0), "Dest").items()[0].integer == kids[0].integer, "direct annotation in an indirect array");

    const auto twice = Good(Run(source, "1,1,4-3"), "repeats");
    Written repeated(twice);
    Check(repeated.kids().size() == 4 && repeated.kids()[0].integer != repeated.kids()[1].integer && PageText(twice, 3) == "Delta" && PageText(twice, 4) == "Charlie", "repeated and descending pages");
    const auto a = repeated.get(repeated.page(0), "Annots").items(), b = repeated.get(repeated.page(1), "Annots").items();
    Check(a.size() == b.size() && a[0].integer != b[0].integer && repeated.annotation(1, 0).raw("P").integer == repeated.kids()[1].integer, "each copy owns its annotations");
    std::size_t popup = 0;
    for (; popup < b.size() && !repeated.annotation(1, popup).raw("Subtype").isName("Popup"); ++popup) {}
    Check(repeated.annotation(1, popup).raw("Parent").integer == b[popup - 1].integer, "a copy's popup belongs to its note");
    Check(Count(twice, "(Alpha)") == 1, "copies share their content");
    Check(Good(Run(source, "1,2,3,4"), "whole by list") == Good(Run(source, "1-"), "whole"), "a complete list is the whole document");
    Fails(source, "page_range", "page beyond the end", "5");
    Fails(source, "page_range", "range beyond the end", "2-5");
    Fails(source, "page_range", "open range beyond the end", "5-");
    Check(Run(source, "9").message.find("4 pages") != std::string::npos, "the message names the page count");
}
void Metadata() {
    const auto source = Rich();
    const auto result = Run(source, "", 0, true);
    const auto text = Good(result, "remove metadata");
    Written file(text);
    Check(!file.info() && !Has(text, "xmpmeta") && !Has(text, "/Metadata") && !Has(text, "(Rich)") && result.statistics.infoRemoved && result.statistics.metadataStreamsRemoved == 1, "metadata removed");
    // An XMP stream without its Type is still the metadata; an XML attachment and a resource of that name are not.
    const auto untyped = Assemble({"<< /Type /Catalog /Pages 2 0 R /Metadata 5 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 9 9] >>",
        "<< /Type /Page /Contents 4 0 R /Metadata 5 0 R /AF [6 0 R] /Resources << /Pattern << /Metadata 8 0 R >> >> >>", Show("x"), Stream("<x>private</x>"),
        "<< /Type /Filespec /F (a) /EF << /F 7 0 R >> >>", Stream("<data/>", "/Type /EmbeddedFile /Subtype /XML"), Stream("0 g", "/PatternType 1")});
    for (const char* pages : {"1-", "1,1"}) {
        const auto cleaned = Run(untyped, pages, 0, true);
        const auto bytes = Good(cleaned, "untyped metadata");
        Check(!Has(bytes, "private") && Has(bytes, "<data/>") && Has(bytes, "0 g") && cleaned.statistics.metadataStreamsRemoved == 1, "metadata is known by its key");
    }
    Check(Has(Good(Run(untyped, "1-"), "untyped kept"), "private"), "untyped metadata kept");
    const auto kept = Good(Run(source, "", 180), "keep metadata");
    Check(Written(kept).title() == "Rich" && Has(kept, "xmpmeta"), "metadata kept");
}
void Encryption() {
    for (const auto& sealed : kSealed) {
        const std::string name = sealed.name;
        const auto data = FromBase64(sealed.base64);
        if (name.ends_with("-user")) { Fails(data, "encrypted", name); continue; }
        const auto result = Run(data, "2,1");
        const auto text = Good(result, name);
        Written file(text);
        Check(result.statistics.encryptionRemoved == (name != "linear") && !result.statistics.crossReferenceRebuilt, name + " report");
        Check(PageText(text, 1) == "Second sealed" && PageText(text, 2) == "Sealed words" && file.title() == "Sealed title", name + " pages");
        Check(file.stored(file.get(file.catalog(), "Metadata")) == "<x:xmpmeta>plain packet</x:xmpmeta>", name + " metadata stream");
        Check(result.statistics.damagedEncryptedStreams == 0 && !Has(text, "ObjStm") && !Has(text, "/XRef"), name + " unpacked");
        for (std::size_t cut = 0; cut < data.size(); ++cut) {
            const auto partial = Run(data.substr(0, cut), "2,1");
            Check(partial ? Text(partial.bytes) == text : partial.bytes.empty(), name + " truncated at " + std::to_string(cut));
        }
        if (name != "aes128-clear") continue;
        // An explicit Identity crypt filter; the changed offsets are rebuilt.
        auto crypt = data;
        const auto at = crypt.find("/Type /Metadata");
        crypt.insert(at, "/Filter [/Crypt /ASCIIHexDecode] /DecodeParms [<< /Name /Identity >> null] ");
        const auto identity = Run(crypt, "1-");
        const auto plain = Good(identity, "crypt filter");
        Check(identity.statistics.crossReferenceRebuilt && Has(plain, "plain packet") && !Has(plain, "/Crypt") && !Has(plain, "DecodeParms") && Has(plain, "/Filter [/ASCIIHexDecode]"), "crypt filter removed");
        crypt.replace(crypt.find("/Name /Identity"), 15, "/Name /Vendored");
        Fails(crypt, "unsupported_encryption", "foreign crypt filter");
    }
    // Attachments sealed on their own are refused with or without their optional Type.
    const auto attached = [](const std::string& type) {
        return Assemble({"<< /Type /Catalog /Pages 2 0 R /Names << /EmbeddedFiles << /Names [(a) 5 0 R] >> >> >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 9 9] >>",
            "<< /Type /Page /Contents 4 0 R >>", Show("x"), "<< /Type /Filespec /F (a) /EF << /F 6 0 R >> >>", Stream("0123456789abcdef0123456789abcdef", type),
            "<< /Filter /Standard /V 4 /R 4 /Length 128 /P -4 /O <00> /U <00> /StmF /Identity /StrF /Identity /EFF /StdCF /CF << /StdCF << /CFM /AESV2 /Length 16 >> >> >>"}, "/Encrypt 7 0 R");
    };
    for (const char* type : {"", "/Type /EmbeddedFile"}) {
        Fails(attached(type), "unsupported_encryption", std::string("sealed attachment ") + type);
        const auto dropped = Run(attached(type), "1,1");
        Check(bool(dropped) && dropped.statistics.attachmentsDropped == 1, "a selection drops the sealed attachment");
    }
    auto other = FromBase64(kSealed[0].base64);
    other.replace(other.find("/Standard"), 9, "/Vendored");
    Fails(other, "unsupported_encryption", "unknown handler");
}
void Structure() {
    // Hybrid damage: a wrong offset is rebuilt, and the pass starts again from the rebuilt file.
    const auto source = Rich();
    auto shifted = source;
    shifted.insert(shifted.find("8 0 obj"), "      ");
    const auto rebuilt = Run(shifted, "1-");
    Check(rebuilt.statistics.crossReferenceRebuilt && Good(rebuilt, "rebuilt") == Good(Run(source, "1-"), "original"), "a rebuilt file gives the same output");
    const std::string page = "<< /Type /Page /Parent 2 0 R /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>";
    const std::string font = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    const auto small = [&](const std::string& tree, const std::string& leaf, const std::string& content) {
        return Assemble({"<< /Type /Catalog /Pages 2 0 R >>", tree, leaf, content, font});
    };
    const std::string tree = "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 9 9] >>";
    const auto cyclic = Run(small("<< /Type /Pages /Kids [3 0 R 2 0 R] /Count 1 >>", page, Show("x")), "1-");
    Check(bool(cyclic) && cyclic.statistics.writtenPages == 1 && cyclic.statistics.replacedPageValues == 1, "page tree cycle and default media box");
    const auto missing = Run(small("<< /Type /Pages /Kids [9 0 R 3 0 R] /Count 2 /MediaBox [0 0 9 9] >>", page, Show("x")), "1");
    Check(bool(missing) && missing.statistics.missingPages == 1, "absent page object");
    const auto dangling = Run(small(tree, "<< /Type /Page /Contents [4 0 R 9 0 R] /Group 9 0 R /Rotate 45 /CropBox [1 2] /Resources 9 0 R >>", Show("x")), "1");
    Check(bool(dangling) && dangling.statistics.missingObjects == 2 && dangling.statistics.replacedPageValues == 3 && !Has(Text(dangling.bytes), "/Group"), "dangling references and bad values are counted");
    Fails(small("<< /Type /Pages /Kids [] /Count 0 >>", page, Show("x")), "damaged_structure", "no pages");
    // A branch without its children, or one listed twice, is counted.
    const auto branch = [&](const std::string& kids, const std::string& node) {
        return Assemble({"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [" + kids + "] /Count 4 /MediaBox [0 0 9 9] >>", "<< /Type /Page /Contents 4 0 R >>", Show("x"), node});
    };
    for (const char* node : {"<< /Type /Pages /Kids 77 0 R /Count 3 >>", "<< /Type /Pages /Count 3 >>"}) {
        const auto lost = Run(branch("3 0 R 5 0 R", node), "1-");
        Check(bool(lost) && lost.statistics.writtenPages == 1 && lost.statistics.missingPages == 1, std::string("lost branch ") + node);
    }
    const auto empty = Run(branch("3 0 R 5 0 R", "<< /Type /Pages /Count 0 >>"), "1-");
    Check(bool(empty) && empty.statistics.missingPages == 0, "an empty branch is no defect");
    const auto listed = Run(branch("5 0 R 5 0 R", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>"), "1-");
    Check(bool(listed) && listed.statistics.writtenPages == 1 && listed.statistics.missingPages == 1, "a repeated branch is counted");
    // A signature value written directly in its field is counted like an indirect one.
    const auto direct = Assemble({"<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [5 0 R] >> >>", tree, "<< /Type /Page /Contents 4 0 R /Annots [5 0 R] >>", Show("x"),
        "<< /Subtype /Widget /FT /Sig /T (s) /Rect [0 0 1 1] /V << /Type /Sig /ByteRange [0 1 2 3] /Contents <00> >> >>"});
    for (const char* pages : {"1-", "1,1"}) {
        const auto unsignedCopy = Run(direct, pages);
        Check(bool(unsignedCopy) && unsignedCopy.statistics.signaturesRemoved == Count(pages, "1") && !Has(Text(unsignedCopy.bytes), "/ByteRange"), "direct signature counted");
    }
    // A cycle between ordinary objects, and repeated keys.
    const auto loop = Run(Assemble({"<< /Type /Catalog /Pages 2 0 R >>", tree, "<< /Type /Page /Contents 4 0 R /PieceInfo 5 0 R /Tabs /R /Tabs /S >>", Show("x"), "<< /Self 5 0 R /Next 6 0 R >>", "[5 0 R 6 0 R 3 0 R]"}), "1");
    Check(bool(loop) && loop.statistics.objects == 6 && Count(Text(loop.bytes), "/Tabs") == 1 && Has(Text(loop.bytes), "/Tabs /S"), "object cycle and repeated key");
    // Binary stream data, a stored filter chain and a wrong Length are carried through.
    std::string binary;
    for (int i = 0; i < 1024; ++i) binary.push_back(static_cast<char>(i * 7));
    auto image = small(tree, "<< /Type /Page /Contents 4 0 R /Thumb 5 0 R >>", Show("x"));
    image = Assemble({"<< /Type /Catalog /Pages 2 0 R >>", tree, "<< /Type /Page /Contents 4 0 R /Thumb 5 0 R >>", Show("x"), Stream(binary, "/Filter [/FlateDecode /DCTDecode] /DecodeParms [null << /Colors 3 >>]")});
    const auto carried = Good(Run(image, "1"), "binary stream");
    Check(Has(carried, "stream\n" + binary + "\nendstream") && Has(carried, "/Filter [/FlateDecode /DCTDecode]") && Has(carried, "/Length 1024\n"), "stream bytes verbatim");
    auto wrong = image;
    wrong.replace(wrong.find("/Length 1024"), 12, "/Length 1000");
    Check(Good(Run(wrong, "1"), "wrong length") == carried, "a wrong Length is corrected");
    // Nesting: refused before anything the reader cut off could be lost.
    const auto nested = [&](int depth) {
        return small(tree, "<< /Type /Page /Contents 4 0 R /X " + std::string(static_cast<std::size_t>(depth), '[') + "7" + std::string(static_cast<std::size_t>(depth), ']') + " >>", Show("x"));
    };
    Check(Has(Good(Run(nested(62), "1"), "nested"), "[[7]]"), "deep nesting kept");
    for (const int depth : {63, 64, 65, 5000}) Fails(nested(depth), "nesting_limit", "nesting " + std::to_string(depth));
    std::string deep = "<< /Type /Catalog /Pages 2 0 R >>";
    std::vector<std::string> bodies{deep};
    for (int i = 0; i < 140; ++i) bodies.push_back("<< /Type /Pages /Count 1 /Kids [" + std::to_string(i + 3) + " 0 R] >>");
    bodies.push_back("<< /Type /Page >>");
    Fails(Assemble(bodies), "nesting_limit", "deep page tree");
    // An unfinished incremental update is a truncated file, not its older revision.
    Fails(source + "40 0 obj\n<< /A 1 >>\nendobj\n", "truncated", "update without its cross-reference");
    Fails(source + "40 0 obj\n<< /A", "truncated", "update cut inside an object");
    for (const char* cut : {"4", "40", "40 ", "40 0", "40 0 ", "40 0 o", "40 0 ob"}) Fails(source + cut, "truncated", std::string("update cut at ") + cut);
    for (const char* tail : {"\r\n", "%%EOF\n", "junk 12", "40 0 junk"}) Check(Good(Run(source + tail, "1-"), "tail") == Good(Run(source, "1-"), "no tail"), "bytes after the end");
    Fails(source.substr(0, source.rfind("trailer")), "truncated", "no trailer");
    Fails("plain text", "wrong_magic", "not a PDF");
    Fails("%PDF-1.4\n", "damaged_structure", "empty PDF");
}
void LimitsAndSweeps() {
    const auto source = Rich();
    const auto whole = Run(source, "1-");
    const auto full = Good(whole, "limits");
    pdfx::Limits limits;
    limits.maximumSourceBytes = source.size();
    limits.maximumOutputBytes = full.size();
    limits.maximumPages = 4;
    limits.maximumObjects = 40; // 39 entries and the free one; fewer are written
    Check(Good(Run(source, "1-", 0, false, limits), "at the limits") == full, "limits at their boundary");
    limits.maximumOutputBytes = full.size() - 1;
    Fails(source, "output_limit", "output limit", "1-", limits);
    limits = {};
    limits.maximumSourceBytes = source.size() - 1;
    Fails(source, "source_limit", "source limit", "1-", limits);
    limits = {};
    limits.maximumPages = 3;
    Fails(source, "page_limit", "source page limit", "1-", limits);
    limits.maximumPages = 4;
    Fails(source, "page_limit", "selected page limit", "1-,1", limits);
    limits = {};
    limits.maximumObjects = 39;
    Fails(source, "object_limit", "source object limit", "1-", limits);
    limits.maximumObjects = 40;
    Fails(source, "object_limit", "written object limit", "1-,1-,1-", limits);
    limits = {};
    limits.maximumWorkBytes = 4096;
    Fails(source, "work_limit", "work limit", "1-", limits);
    limits = {};
    limits.maximumExpandedBytes = 16;
    Fails(FromBase64(kSealed[4].base64), "expansion_limit", "expanded object streams", "1-", limits);
    pdfx::Operations none;
    Check(pdfx::Rewrite(std::as_bytes(std::span(source)), none).code == "operation_required", "an operation is required");
    none.rotate = 45;
    Check(pdfx::Rewrite(std::as_bytes(std::span(source)), none).code == "invalid_options", "rotation by 45");
    none.rotate = 0;
    none.pages = {{0, 1}};
    Check(pdfx::Rewrite(std::as_bytes(std::span(source)), none).code == "invalid_options", "page zero");

    for (std::size_t cut = 0; cut < source.size(); ++cut) {
        const auto partial = Run(source.substr(0, cut), "1-");
        Check(partial ? Text(partial.bytes) == full : partial.bytes.empty(), "truncation at " + std::to_string(cut));
    }
    unsigned accepted = 0;
    std::uint32_t state = 2463534242u;
    const auto random = [&] { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; };
    for (const auto& seed : {source, FromBase64(kSealed[0].base64), FromBase64(kSealed[1].base64), FromBase64(kSealed[4].base64)})
        for (int round = 0; round < 1500; ++round) {
            auto mutated = seed;
            for (unsigned n = 1 + random() % 6; n > 0; --n) {
                const std::size_t at = random() % mutated.size();
                switch (random() % 4) {
                    case 0: mutated[at] = static_cast<char>(random() & 255); break;
                    case 1: mutated[at] = static_cast<char>('0' + random() % 10); break;
                    case 2: mutated.erase(at, 1 + random() % 8); break;
                    default: mutated.insert(at, mutated.substr(random() % mutated.size(), random() % 32)); break;
                }
                if (mutated.empty()) mutated = "%";
            }
            const auto result = Run(mutated, round % 2 ? "1-" : "1", round % 3 ? 90 : 0, round % 5 == 0);
            Check(bool(result) != result.bytes.empty() && (result || !result.message.empty()), "mutation: failure and output exclude each other");
            if (!result) continue;
            ++accepted;
            Written(Text(result.bytes)); // every accepted result is a well-formed file
        }
    Check(accepted > 1000, "some mutations remain readable: " + std::to_string(accepted));
}
void Registry() {
    registry::Registry formats;
    arken_fmt_pdf_register(formats);
    const auto before = formats.samples().size();
    arken_fmt_pdfx_register(formats);
    Check(formats.formats().size() == 1 && formats.transcoders().size() == 1 && formats.samples().size() == before + 1, "registration");
    const auto convert = [&](const Bytes& bytes, std::initializer_list<std::pair<const char*, const char*>> values, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert("pdf", "pdf", bytes, options, limits);
    };
    for (const auto& sample : formats.samples()) {
        Check(formats.format("pdf")->sniff(sample.bytes), "sniff");
        for (const auto& [name, value] : {std::pair<const char*, const char*>{"pages", "1"}, {"pages", "1-"}, {"rotate", "90"}, {"rotate", "180"}, {"rotate", "270"}, {"remove_metadata", "true"}}) {
            const auto converted = convert(sample.bytes, {{name, value}});
            Check(bool(converted) && converted.route == "transcode" && converted.mediaType == "application/pdf" && !converted.lossy, std::string("route with ") + name);
            Written(Text(converted.bytes));
            Check(convert(sample.bytes, {{name, value}}).bytes == converted.bytes, "registry route is deterministic");
        }
        Check(convert(sample.bytes, {}).failure->code == "operation_required" && convert(sample.bytes, {{"remove_metadata", "false"}}).failure->code == "operation_required", "no operation");
        for (const auto& [name, value] : {std::pair<const char*, const char*>{"pages", "x"}, {"pages", ""}, {"rotate", "45"}, {"rotate", ""}, {"remove_metadata", "yes"}, {"dpi", "72"}})
            Check(convert(sample.bytes, {{name, value}}).failure->code == "invalid_options", std::string("bad option ") + name);
        registry::Limits limits;
        limits.maximumSourceBytes = 16;
        Check(convert(sample.bytes, {{"rotate", "90"}}, limits).failure->code == "source_limit", "source limit");
        limits = {};
        limits.maximumOutputBytes = 64;
        Check(convert(sample.bytes, {{"rotate", "90"}}, limits).failure->code == "output_limit", "output limit");
        limits = {};
        limits.maximumItems = 3;
        Check(convert(sample.bytes, {{"rotate", "90"}}, limits).failure->code == "object_limit", "item limit");
    }
    const auto& sample = formats.samples().back();
    const auto picked = convert(sample.bytes, {{"pages", "2,1"}, {"rotate", "90"}});
    const auto reported = [&](std::string_view name) {
        for (const auto& [key, value] : picked.report)
            if (key == name) return value;
        return std::string();
    };
    Check(reported("source_pages") == "3" && reported("written_pages") == "2" && reported("links_to_dropped_pages_removed") == "1" && reported("rotation_added") == "90"
        && reported("lossy_output") == "true" && reported("document_level_parts_kept") == "false", "report");
    Written file(Text(picked.bytes));
    Check(file.get(file.page(0), "Rotate").integer == 180 && file.get(file.page(1), "Rotate").integer == 90 && PageText(Text(picked.bytes), 1) == "Page two", "sample pages");
}
}
int main(int argc, char** argv) {
    if (argc >= 4 && !std::strcmp(argv[1], "--apply")) return Apply(argc, argv);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(pdfx::revision).c_str()); return 0; }
    try {
        PageLists(); WholeDocument(); Selections(); Metadata(); Encryption(); Structure(); LimitsAndSweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    } catch (const arken::fmt::pdf::detail::PdfError& error) {
        std::fprintf(stderr, "FAILED: the reader refused a written file: %s\n", std::string(arken::fmt::pdf::ErrorCode(error.error)).c_str());
        return 1;
    }
    std::printf("PDF page operation checks passed: %u\n", checks);
    return 0;
}
