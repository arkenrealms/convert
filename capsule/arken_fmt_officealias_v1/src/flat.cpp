#include "xml_scan.hpp"
#include "zip.hpp"
#include <algorithm>
#include <limits>

namespace arken::fmt::officealias {
namespace {
using namespace detail;
constexpr std::string_view officeNamespace = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
constexpr std::string_view legacyOfficeNamespace = "http://openoffice.org/2000/office";
constexpr std::string_view contentControl = "loext:content-control";
#define ARKEN_ODF "urn:oasis:names:tc:opendocument:xmlns:"
constexpr std::pair<std::string_view, std::string_view> knownPrefixes[] = {
    {"style", ARKEN_ODF "style:1.0"}, {"text", ARKEN_ODF "text:1.0"}, {"table", ARKEN_ODF "table:1.0"},
    {"draw", ARKEN_ODF "drawing:1.0"}, {"fo", ARKEN_ODF "xsl-fo-compatible:1.0"}, {"meta", ARKEN_ODF "meta:1.0"},
    {"number", ARKEN_ODF "datastyle:1.0"}, {"presentation", ARKEN_ODF "presentation:1.0"}, {"svg", ARKEN_ODF "svg-compatible:1.0"},
    {"chart", ARKEN_ODF "chart:1.0"}, {"dr3d", ARKEN_ODF "dr3d:1.0"}, {"form", ARKEN_ODF "form:1.0"},
    {"script", ARKEN_ODF "script:1.0"}, {"config", ARKEN_ODF "config:1.0"}, {"db", ARKEN_ODF "database:1.0"},
    {"anim", ARKEN_ODF "animation:1.0"}, {"smil", ARKEN_ODF "smil-compatible:1.0"}, {"of", ARKEN_ODF "of:1.2"},
    {"xlink", "http://www.w3.org/1999/xlink"}, {"dc", "http://purl.org/dc/elements/1.1/"},
    {"math", "http://www.w3.org/1998/Math/MathML"}, {"xforms", "http://www.w3.org/2002/xforms"},
    {"xsd", "http://www.w3.org/2001/XMLSchema"}, {"xsi", "http://www.w3.org/2001/XMLSchema-instance"},
    {"xhtml", "http://www.w3.org/1999/xhtml"}, {"grddl", "http://www.w3.org/2003/g/data-view#"},
    {"dom", "http://www.w3.org/2001/xml-events"}, {"css3t", "http://www.w3.org/TR/css3-text/"},
    {"ooo", "http://openoffice.org/2004/office"}, {"ooow", "http://openoffice.org/2004/writer"},
    {"oooc", "http://openoffice.org/2004/calc"}, {"rpt", "http://openoffice.org/2005/report"},
    {"officeooo", "http://openoffice.org/2009/office"}, {"tableooo", "http://openoffice.org/2009/table"},
    {"drawooo", "http://openoffice.org/2010/draw"},
    {"calcext", "urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0"},
    {"loext", "urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0"},
    {"field", "urn:openoffice:names:experimental:ooo-ms-interop:xmlns:field:1.0"},
    {"formx", "urn:openoffice:names:experimental:ooxml-odf-interop:xmlns:form:1.0"},
};
#undef ARKEN_ODF
constexpr std::string_view xmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

struct Kind {
    std::string_view mediaType; // of the package handed to the extractor
    std::string_view body;      // local name of the element inside office:body
};
constexpr Kind KindOf(Application application) {
    switch (application) {
    case Application::word: return {"application/vnd.oasis.opendocument.text", "text"};
    case Application::excel: return {"application/vnd.oasis.opendocument.spreadsheet", "spreadsheet"};
    case Application::powerpoint: break;
    }
    return {"application/vnd.oasis.opendocument.presentation", "presentation"};
}
// The kind, its template, and for text the master and web documents, whose body is office:text too.
bool Admits(Application application, std::string_view mediaType) {
    const auto base = KindOf(application).mediaType;
    if (!mediaType.starts_with(base)) return false;
    const auto suffix = mediaType.substr(base.size());
    return suffix.empty() || suffix == "-template"
        || (application == Application::word && (suffix == "-master" || suffix == "-web" || suffix == "-master-template"));
}
bool HasText(std::string_view text) { return !std::all_of(text.begin(), text.end(), XmlSpace); }
std::string_view AsText(Bytes bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

// The root element's namespace bindings for the office namespace and its media type.
struct Root {
    bool document = false, legacy = false;
    std::vector<std::string_view> officePrefixes;
    std::string_view mediaType;
    [[nodiscard]] bool office(std::string_view qname, std::string_view local) const {
        return Local(qname) == local && std::find(officePrefixes.begin(), officePrefixes.end(), Prefix(qname)) != officePrefixes.end();
    }
};
Root ReadRoot(const XmlScanner& scan) {
    Root root;
    for (const auto& a : scan.attributes) {
        const bool isDefault = a.name == "xmlns";
        if (!isDefault && Prefix(a.name) != "xmlns") continue;
        const auto prefix = isDefault ? std::string_view{} : Local(a.name);
        if (a.value == officeNamespace) root.officePrefixes.push_back(prefix);
        if (a.value == legacyOfficeNamespace && prefix == Prefix(scan.name)) root.legacy = true;
    }
    root.document = root.office(scan.name, "document");
    for (const auto& a : scan.attributes)
        if (!Prefix(a.name).empty() && root.office(a.name, "mimetype")) root.mediaType = a.value;
    return root;
}
std::optional<registry::Failure> TokenFailure(Token token) {
    if (token == Token::declaration)
        return Fail("xml_doctype", "The file holds a document type or entity declaration, which is not accepted.");
    if (token == Token::too_deep) return Fail("xml_limit", "The file nests XML elements more than 256 levels deep.");
    if (token == Token::malformed) return Fail("xml_malformed", "The file is truncated or not well-formed XML.");
    return std::nullopt;
}

class Flattener {
public:
    Flattener(std::string_view source, Application application, bool bindKnownPrefixes)
        : source_(source), scan_(source), application_(application), bind_(bindKnownPrefixes) {}
    Wrapped run() {
        Wrapped result;
        result.failure = split(result.facts);
        if (result.failure) return result;
        const auto type = std::string(KindOf(application_).mediaType);
        const auto manifest = std::string(xmlHead)
            + "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.2\">"
              "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"" + type + "\"/>"
              "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
              "<manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/></manifest:manifest>";
        ZipWriter writer;
        writer.reserve(content_.size() + styles_.size() + manifest.size() + 1024);
        writer.addStored("mimetype", type);
        writer.addStored("content.xml", content_);
        if (!styles_.empty()) writer.addStored("styles.xml", styles_);
        writer.addStored("META-INF/manifest.xml", manifest);
        result.bytes = writer.finish();
        return result;
    }

private:
    // Emits the source up to `at` and continues after `resume`.
    void cut(std::size_t at, std::size_t resume) {
        content_.append(source_, copied_, at - copied_);
        copied_ = resume;
    }
    // LibreOffice has written office:boolean-value="17.75" for numbers in a boolean number format,
    // and reads it back as the number: such a cell becomes a float cell. A typed cell without
    // its value attribute keeps its display text only.
    void repairCell(const Root& root, FlatFacts& facts) {
        const Attribute* type = nullptr;
        const Attribute* value = nullptr;
        for (const auto& a : scan_.attributes)
            if (root.office(a.name, "value-type")) type = &a;
        if (!type || type->value == "string" || type->value == "void") return;
        const auto wanted = type->value == "date" ? "date-value" : type->value == "time" ? "time-value" : type->value == "boolean" ? "boolean-value" : "value";
        for (const auto& a : scan_.attributes)
            if (root.office(a.name, wanted)) value = &a;
        const auto replace = [&](std::string_view part, std::string_view with) {
            const auto at = static_cast<std::size_t>(part.data() - source_.data());
            cut(at, at + part.size());
            content_ += with;
        };
        if (!value) {
            replace(type->value, "string");
        } else if (type->value == "boolean" && !value->value.empty() && value->value.find_first_not_of("0123456789.eE+-") == std::string_view::npos) {
            const auto name = Local(value->name); // boolean-value -> value
            if (type < value) replace(type->value, "float");
            replace(name, "value");
            if (type > value) replace(type->value, "float");
        } else {
            return;
        }
        ++facts.repairedCells;
    }
    std::optional<registry::Failure> split(FlatFacts& facts) {
        if (source_.size() >= 2 && (source_[0] == '\0' || source_[1] == '\0' || source_.starts_with("\xFE\xFF") || source_.starts_with("\xFF\xFE")))
            return Fail("xml_encoding", "The file is not UTF-8 encoded; UTF-16 and UTF-32 flat OpenDocument files are not accepted.");
        if (source_.starts_with("PK\x03\x04"))
            return Fail("not_flat_opendocument", "The file is a ZIP package, not a flat OpenDocument XML file; convert it by its own format (odt, ods or odp).");
        auto token = scan_.next();
        if (auto failure = TokenFailure(token)) {
            // Anything that never reaches an element is another kind of file, not damaged XML.
            if (token == Token::malformed && scan_.name.empty()) return Fail("not_flat_opendocument", "The file is not an XML document.");
            return failure;
        }
        const auto root = ReadRoot(scan_);
        if (root.legacy) return Fail("unsupported_variant", "The file is OpenOffice.org 1.x XML, which predates OpenDocument and is not supported.");
        if (!root.document) return Fail("not_flat_opendocument", "The XML document's root element is not office:document.");
        facts.mediaType = std::string(root.mediaType);
        if (!root.mediaType.empty() && !Admits(application_, root.mediaType))
            return Fail("wrong_kind", std::string("The flat OpenDocument file is not a ") + std::string(KindOf(application_).body) + " document.");
        const auto rootBegin = scan_.begin, rootEnd = scan_.end;
        const auto rootName = scan_.name;
        const auto nameEnd = rootBegin + 1 + rootName.size();
        if (token == Token::empty) return Fail("wrong_kind", "The flat OpenDocument file has no office:body.");
        cut(nameEnd, nameEnd);
        content_ += "-content";
        std::string bindings;
        for (const auto& [prefix, uri] : knownPrefixes) {
            const auto declares = [&](const Attribute& a) { return Prefix(a.name) == "xmlns" && Local(a.name) == prefix; };
            if (bind_ && std::none_of(scan_.attributes.begin(), scan_.attributes.end(), declares))
                bindings += " xmlns:" + std::string(prefix) + "=\"" + std::string(uri) + "\"";
        }
        content_ += bindings;

        bool inBody = false, inScripts = false, inMaster = false, bodyKind = false;
        std::size_t scriptsBegin = 0, stylesBegin = 0; // stylesBegin: position in content_
        std::string namedStyles;
        bool inHeader = false, codeCounted = false;
        for (;;) {
            token = scan_.next();
            if (auto failure = TokenFailure(token)) return failure;
            if (token == Token::end) break;
            if (token == Token::text) {
                if (inHeader && HasText(source_.substr(scan_.begin, scan_.end - scan_.begin))) {
                    ++facts.headersFooters; // once per element
                    inHeader = false;
                }
                // Code written directly into office:script, without a library of modules.
                if (inScripts && !codeCounted && HasText(source_.substr(scan_.begin, scan_.end - scan_.begin))) {
                    ++facts.macroModules;
                    codeCounted = true;
                }
                continue;
            }
            const bool opens = token == Token::start;
            const auto name = scan_.name;
            if (token == Token::close) {
                if (scan_.depth == 0) {
                    cut(scan_.begin + 2 + name.size(), scan_.begin + 2 + name.size());
                    content_ += "-content";
                } else if (scan_.depth == 1) {
                    if (inScripts) cut(scriptsBegin, scan_.begin);
                    if (stylesBegin && namedStyles.empty() && root.office(name, "styles")) {
                        cut(scan_.end, scan_.end);
                        namedStyles = content_.substr(stylesBegin);
                    }
                    inBody = inScripts = inMaster = false;
                }
                if (scan_.depth <= 3) inHeader = false;
                if (inBody && name == contentControl) cut(scan_.begin, scan_.end);
                continue;
            }
            if (scan_.depth == 1) {
                inBody = opens && root.office(name, "body");
                inScripts = opens && root.office(name, "scripts");
                inMaster = opens && root.office(name, "master-styles");
                scriptsBegin = scan_.end;
                if (opens && !stylesBegin && root.office(name, "styles")) {
                    cut(scan_.begin, scan_.begin);
                    stylesBegin = content_.size();
                }
                continue;
            }
            const auto local = Local(name);
            if (inScripts) {
                if (scan_.depth == 2) codeCounted = false;
                if (local == "module") {
                    ++facts.macroModules;
                    codeCounted = true;
                }
                continue;
            }
            // A script field: its content is source code, which the extractor would take for displayed text.
            if (inBody && opens && local == "script") {
                const auto level = scan_.depth, codeBegin = scan_.end;
                do {
                    token = scan_.next();
                    if (auto failure = TokenFailure(token)) return failure;
                } while (token != Token::close || scan_.depth != level);
                ++facts.macroModules;
                cut(codeBegin, scan_.begin);
                continue;
            }
            if (inBody && scan_.depth == 2 && root.office(name, KindOf(application_).body)) bodyKind = true;
            // The extractors skip elements they do not know; a content control is transparent.
            if (inBody && opens && name == contentControl) {
                ++facts.contentControls;
                cut(scan_.begin, scan_.end);
            }
            if (inBody && application_ == Application::excel && local == "table-cell") repairCell(root, facts);
            if (inBody && local == "frame") ++facts.frames;
            if (inBody && root.office(name, "annotation")) ++facts.annotations;
            // office:master-styles > style:master-page > style:header*, style:footer*.
            if (inMaster && scan_.depth == 3) inHeader = opens && (local.starts_with("header") || local.starts_with("footer"));
            if (opens && root.office(name, "binary-data")) {
                const auto dataBegin = scan_.end;
                do token = scan_.next();
                while (token == Token::text);
                if (auto failure = TokenFailure(token)) return failure;
                if (token != Token::close) return Fail("odf_invalid_package", "An office:binary-data element holds other elements.");
                ++facts.binaryObjects;
                facts.binaryTextBytes += scan_.begin - dataBegin;
                cut(dataBegin, scan_.begin);
            }
        }
        if (!bodyKind)
            return Fail("wrong_kind", std::string("The flat OpenDocument file has no office:") + std::string(KindOf(application_).body) + " body.");
        cut(source_.size(), source_.size());
        if (!namedStyles.empty()) {
            // Named styles: the extractors look for them in styles.xml. The root tag is repeated
            // for its namespace declarations.
            styles_ = std::string(xmlHead) + "<" + std::string(rootName) + "-styles" + bindings;
            styles_.append(source_.substr(nameEnd, rootEnd - nameEnd));
            styles_ += namedStyles;
            styles_ += "</" + std::string(rootName) + "-styles>";
        }
        return std::nullopt;
    }
    std::string_view source_;
    XmlScanner scan_;
    Application application_;
    bool bind_ = false;
    std::string content_, styles_;
    std::size_t copied_ = 0;
};
}

Wrapped WrapFlat(Bytes bytes, Application application, bool bindKnownPrefixes) noexcept {
    try {
        if (bytes.size() > std::numeric_limits<std::uint32_t>::max() / 4) {
            Wrapped failed;
            failed.failure = Fail("source_limit", "The source file is larger than this conversion admits.");
            return failed;
        }
        return Flattener(AsText(bytes), application, bindKnownPrefixes).run();
    } catch (...) {
        Wrapped failed;
        failed.failure = Fail("allocation_failed", "Memory could not be allocated for the document.");
        return failed;
    }
}

bool Sniff(Bytes bytes, const Variant& variant) noexcept {
    try {
        const auto text = AsText(bytes);
        if (variant.container == Container::flat_odf) {
            // The root tag lies near the start; a longer prolog is left to the extension.
            XmlScanner scan(text.substr(0, 64 * 1024));
            const auto lead = text.starts_with("\xEF\xBB\xBF") ? 3u : 0u;
            if (text.size() <= lead || (text[lead] != '<' && !XmlSpace(text[lead])) || scan.next() != Token::start) return false;
            const auto root = ReadRoot(scan);
            return root.document && Admits(variant.application, root.mediaType);
        }
        if (!text.starts_with("PK\x03\x04")) return false;
        if (variant.container == Container::odf_template) {
            const auto type = std::string(KindOf(variant.application).mediaType) + "-template";
            Directory directory;
            std::string mimetype;
            if (!ReadDirectory(bytes, directory)) return false;
            const auto* member = Find(directory, "mimetype");
            return member && ReadMember(bytes, directory, *member, 256, mimetype) && mimetype == type;
        }
        const auto inspection = InspectPackage(bytes, variant.application);
        return inspection && inspection.facts.packageType == variant.id;
    } catch (...) {
        return false;
    }
}
}
