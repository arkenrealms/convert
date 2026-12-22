#include "xml_scan.hpp"
#include "zip.hpp"
#include <algorithm>

namespace arken::fmt::officealias {
namespace detail {
namespace {
std::uint32_t U8(Bytes b, std::uint64_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t U16(Bytes b, std::uint64_t p) { return U8(b, p) | U8(b, p + 1) << 8; }
std::uint32_t U32(Bytes b, std::uint64_t p) { return U16(b, p) | U16(b, p + 2) << 16; }
bool Range(Bytes b, std::uint64_t at, std::uint64_t size) { return at <= b.size() && size <= b.size() - at; }
void Put16(std::vector<std::byte>& out, std::uint32_t value) {
    out.push_back(std::byte(value & 0xff));
    out.push_back(std::byte(value >> 8 & 0xff));
}
void Put32(std::vector<std::byte>& out, std::uint32_t value) {
    Put16(out, value & 0xffff);
    Put16(out, value >> 16);
}
void Put(std::vector<std::byte>& out, std::string_view text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    out.insert(out.end(), begin, begin + text.size());
}
}

std::string AsciiLower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
std::uint32_t Crc32(std::string_view bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    for (const char b : bytes) c = table[(c ^ static_cast<unsigned char>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}

bool ReadDirectory(Bytes b, Directory& directory) {
    if (b.size() < 22) return false;
    const std::uint64_t last = b.size() - 22, lowest = last > 65535 ? last - 65535 : 0;
    std::uint64_t end = last + 1;
    bool found = false;
    while (!found && end > lowest) {
        --end;
        found = U32(b, end) == 0x06054b50u && end + 22 + U16(b, end + 20) == b.size();
    }
    if (!found) return false;
    const auto count = U16(b, end + 10);
    const std::uint64_t size = U32(b, end + 12), offset = U32(b, end + 16);
    if (count > maximumMembers || offset + size != end) return false;
    directory.centralOffset = offset;
    directory.members.clear();
    directory.members.reserve(count);
    std::uint64_t at = offset;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (end - at < 46 || U32(b, at) != 0x02014b50u) return false;
        Member m;
        m.flags = static_cast<std::uint16_t>(U16(b, at + 8));
        m.method = static_cast<std::uint16_t>(U16(b, at + 10));
        m.crc = U32(b, at + 16);
        m.compressed = U32(b, at + 20);
        m.expanded = U32(b, at + 24);
        m.localOffset = U32(b, at + 42);
        const std::uint64_t nameSize = U16(b, at + 28);
        m.recordOffset = at;
        m.recordSize = 46 + nameSize + U16(b, at + 30) + U16(b, at + 32);
        if (m.recordSize > end - at) return false;
        m.name = {reinterpret_cast<const char*>(b.data()) + at + 46, static_cast<std::size_t>(nameSize)};
        at += m.recordSize;
        directory.members.push_back(m);
    }
    return at == end;
}
const Member* Find(const Directory& directory, std::string_view name) {
    const auto wanted = AsciiLower(name);
    for (const auto& m : directory.members)
        if (m.name.size() == wanted.size() && AsciiLower(m.name) == wanted) return &m;
    return nullptr;
}
bool ReadMember(Bytes b, const Directory& directory, const Member& m, std::uint64_t maximum, std::string& out) {
    if (m.expanded > maximum || m.compressed > maximum || (m.flags & 0x2041u)) return false; // encrypted
    if (!Range(b, m.localOffset, 30) || U32(b, m.localOffset) != 0x04034b50u) return false;
    const std::uint64_t data = m.localOffset + 30 + U16(b, m.localOffset + 26) + U16(b, m.localOffset + 28);
    if (data > directory.centralOffset || m.compressed > directory.centralOffset - data) return false;
    const auto stored = b.subspan(data, m.compressed);
    if (m.method == 0) {
        if (m.compressed != m.expanded) return false;
        out.assign(reinterpret_cast<const char*>(stored.data()), stored.size());
    } else if (m.method != 8 || !InflateRaw(stored, m.expanded, out)) {
        return false;
    }
    return Crc32(out) == m.crc;
}

void ZipWriter::addStored(std::string_view name, std::string_view data) {
    const auto offset = static_cast<std::uint32_t>(out_.size());
    const auto crc = Crc32(data);
    const auto common = [&](std::vector<std::byte>& to) {
        Put16(to, 20); Put16(to, 0); Put16(to, 0); // version needed, flags, stored
        Put16(to, 0); Put16(to, 0x0021);           // 1980-01-01 00:00
        Put32(to, crc);
        Put32(to, static_cast<std::uint32_t>(data.size()));
        Put32(to, static_cast<std::uint32_t>(data.size()));
        Put16(to, static_cast<std::uint32_t>(name.size()));
        Put16(to, 0);
    };
    Put32(out_, 0x04034b50u);
    common(out_);
    Put(out_, name);
    Put(out_, data);
    Put32(central_, 0x02014b50u);
    Put16(central_, 20);
    common(central_);
    Put16(central_, 0); Put16(central_, 0); Put16(central_, 0); // comment, disk, internal attributes
    Put32(central_, 0);
    Put32(central_, offset);
    Put(central_, name);
    ++count_;
}
std::vector<std::byte> ZipWriter::finish() {
    const auto offset = static_cast<std::uint32_t>(out_.size());
    const auto size = static_cast<std::uint32_t>(central_.size());
    out_.insert(out_.end(), central_.begin(), central_.end());
    Put32(out_, 0x06054b50u);
    Put32(out_, 0);
    Put16(out_, count_);
    Put16(out_, count_);
    Put32(out_, size);
    Put32(out_, offset);
    Put16(out_, 0);
    return std::move(out_);
}
} // namespace detail

namespace {
using namespace detail;
constexpr std::string_view contentTypesName = "[Content_Types].xml";
constexpr std::string_view vbaProjectType = "application/vnd.ms-office.vbaProject";

// Main-part content types. `plain` is what the extractor accepts for the same markup;
// empty for the types it accepts as they are.
struct MainType {
    std::string_view type, packageType, plain;
    Application application;
};
#define ARKEN_OOXML "application/vnd.openxmlformats-officedocument."
constexpr std::string_view wordMain = ARKEN_OOXML "wordprocessingml.document.main+xml";
constexpr std::string_view wordTemplate = ARKEN_OOXML "wordprocessingml.template.main+xml";
constexpr std::string_view excelMain = ARKEN_OOXML "spreadsheetml.sheet.main+xml";
constexpr std::string_view excelTemplate = ARKEN_OOXML "spreadsheetml.template.main+xml";
constexpr std::string_view slidesMain = ARKEN_OOXML "presentationml.presentation.main+xml";
constexpr std::string_view slideShow = ARKEN_OOXML "presentationml.slideshow.main+xml";
constexpr std::string_view slidesTemplate = ARKEN_OOXML "presentationml.template.main+xml";
#undef ARKEN_OOXML
constexpr MainType mainTypes[] = {
    {wordMain, "docx", {}, Application::word},
    {wordTemplate, "dotx", {}, Application::word},
    {"application/vnd.ms-word.document.macroEnabled.main+xml", "docm", wordMain, Application::word},
    {"application/vnd.ms-word.template.macroEnabledTemplate.main+xml", "dotm", wordTemplate, Application::word},
    {excelMain, "xlsx", {}, Application::excel},
    {excelTemplate, "xltx", {}, Application::excel},
    {"application/vnd.ms-excel.sheet.macroEnabled.main+xml", "xlsm", excelMain, Application::excel},
    {"application/vnd.ms-excel.template.macroEnabled.main+xml", "xltm", excelTemplate, Application::excel},
    {"application/vnd.ms-excel.addin.macroEnabled.main+xml", "addin", {}, Application::excel},
    {slidesMain, "pptx", {}, Application::powerpoint},
    {slideShow, "ppsx", {}, Application::powerpoint},
    {slidesTemplate, "potx", {}, Application::powerpoint},
    {"application/vnd.ms-powerpoint.presentation.macroEnabled.main+xml", "pptm", slidesMain, Application::powerpoint},
    {"application/vnd.ms-powerpoint.slideshow.macroEnabled.main+xml", "ppsm", slideShow, Application::powerpoint},
    {"application/vnd.ms-powerpoint.template.macroEnabled.main+xml", "potm", slidesTemplate, Application::powerpoint},
    {"application/vnd.ms-powerpoint.addin.macroEnabled.main+xml", "addin", {}, Application::powerpoint},
};
const MainType* FindMainType(std::string_view type, Application application) {
    for (const auto& known : mainTypes)
        if (known.application == application && known.type == type) return &known;
    return nullptr;
}
bool Contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }
std::string_view BaseName(std::string_view lower) { return lower.substr(lower.rfind('/') + 1); } // npos + 1 == 0
// The names the extractors refuse a package for.
bool VbaMember(std::string_view lowerName) {
    const auto base = BaseName(lowerName);
    return base == "vbaproject.bin" || base == "vbadata.xml";
}

struct Opened {
    std::optional<registry::Failure> failure;
    Directory directory;
    const Member* types = nullptr;
    std::string contentTypes;
};
Opened Open(Bytes bytes) {
    Opened opened;
    if (!ReadDirectory(bytes, opened.directory)) {
        opened.failure = Fail("zip_malformed", "The document package has an inconsistent ZIP structure.");
        return opened;
    }
    opened.types = Find(opened.directory, contentTypesName);
    if (!opened.types) {
        opened.failure = Fail("package_invalid", "The package has no [Content_Types].xml and is not an Office Open XML file.");
        return opened;
    }
    if (!ReadMember(bytes, opened.directory, *opened.types, maximumContentTypesBytes, opened.contentTypes))
        opened.failure = Fail("zip_corrupt_data", "The package's [Content_Types].xml is damaged, encrypted or larger than 4 MiB.");
    return opened;
}
// Calls visit(element local name, part name or extension, content type) for every declaration.
template <class F> std::optional<registry::Failure> VisitContentTypes(std::string_view xml, F&& visit) {
    XmlScanner scan(xml);
    for (;;) {
        const auto token = scan.next();
        if (token == Token::end) return std::nullopt;
        if (token == Token::declaration) return Fail("xml_doctype", "The package's [Content_Types].xml holds a document type declaration, which is not accepted.");
        if (token == Token::malformed || token == Token::too_deep)
            return Fail("xml_malformed", "The package's [Content_Types].xml is not well-formed XML.");
        if ((token != Token::start && token != Token::empty) || scan.depth != 1) continue;
        const auto element = Local(scan.name);
        std::string_view key, type;
        for (const auto& a : scan.attributes) {
            if (a.name == "ContentType") type = a.value;
            else if (a.name == "PartName" || a.name == "Extension") key = a.value;
        }
        visit(element, key, type);
    }
}
Inspection Inspect(Bytes bytes, Application application) {
    Inspection result;
    auto opened = Open(bytes);
    if (opened.failure) {
        result.failure = std::move(opened.failure);
        return result;
    }
    auto& facts = result.facts;
    std::uint64_t vbaOverrides = 0, macroSheets = 0;
    const auto counts = [&](std::string_view element, std::string_view, std::string_view type) {
        if (const auto* main = FindMainType(type, application); main && facts.packageType.empty()) facts.packageType = std::string(main->packageType);
        if (element != "Override") return;
        if (type == vbaProjectType) ++vbaOverrides;
        else if (type == "application/vnd.ms-excel.macrosheet+xml" || type == "application/vnd.ms-excel.intlmacrosheet+xml") ++macroSheets;
        else if (type.ends_with("wordprocessingml.header+xml") || type.ends_with("wordprocessingml.footer+xml")) ++facts.headersFooters;
        else if (type.ends_with("wordprocessingml.footnotes+xml") || type.ends_with("wordprocessingml.endnotes+xml")) ++facts.notes;
        else if (type.ends_with("ml.comments+xml") || type == "application/vnd.ms-powerpoint.comments+xml") ++facts.comments; // the latter: PowerPoint 365
        else if (type.ends_with("drawingml.chart+xml") || type == "application/vnd.ms-office.chartex+xml") ++facts.charts;
        else if (type.ends_with("wordprocessingml.document.glossary+xml")) ++facts.glossaries;
        else if (type.ends_with("presentationml.slideLayout+xml")) ++facts.slideLayouts;
        else if (type.ends_with("presentationml.slideMaster+xml")) ++facts.slideMasters;
    };
    if (auto failure = VisitContentTypes(opened.contentTypes, counts)) {
        result.failure = std::move(failure);
        return result;
    }
    std::uint64_t vbaMembers = 0;
    for (const auto& m : opened.directory.members) {
        const auto name = AsciiLower(m.name);
        if (VbaMember(name)) {
            ++vbaMembers;
            if (name.ends_with("vbaproject.bin")) facts.vbaProjectBytes += m.expanded;
        } else if (name.ends_with('/')) {
            continue;
        } else if (Contains(name, "/media/")) {
            ++facts.media;
        } else if (Contains(name, "/embeddings/")) {
            ++facts.embeddings;
        }
    }
    facts.macroParts = std::max(vbaMembers, vbaOverrides) + macroSheets;
    return result;
}
// Removes workbook > sheets > sheet entries whose relationship id is empty and counts them.
std::uint64_t DropModuleSheets(std::string_view xml, std::string& out) {
    std::vector<std::pair<std::size_t, std::size_t>> cuts;
    XmlScanner scan(xml);
    for (auto token = scan.next(); token != Token::end; token = scan.next()) {
        if (token == Token::malformed || token == Token::declaration || token == Token::too_deep) return 0; // the extractor reports it
        if (token != Token::empty || scan.depth != 2 || Local(scan.name) != "sheet") continue;
        for (const auto& a : scan.attributes)
            if (!Prefix(a.name).empty() && Local(a.name) == "id" && a.value.empty()) {
                cuts.emplace_back(scan.begin, scan.end);
                break;
            }
    }
    std::size_t copied = 0;
    for (const auto& [begin, end] : cuts) {
        out.append(xml, copied, begin - copied);
        copied = end;
    }
    if (!cuts.empty()) out.append(xml, copied, xml.size() - copied);
    return cuts.size();
}
Adapted Adapt(Bytes bytes, Application application) {
    Adapted result;
    auto opened = Open(bytes);
    if (opened.failure) {
        result.failure = std::move(opened.failure);
        return result;
    }
    bool addin = false;
    std::string types, mainPart;
    std::size_t copied = 0;
    const std::string_view source = opened.contentTypes;
    const auto replace = [&](std::string_view value, std::string_view with) {
        const auto at = static_cast<std::size_t>(value.data() - source.data());
        types.append(source, copied, at - copied);
        types.append(with);
        copied = at + value.size();
    };
    const auto rewrite = [&](std::string_view element, std::string_view key, std::string_view type) {
        const auto* main = FindMainType(type, application);
        if (main && element == "Override" && key.starts_with('/') && mainPart.empty()) mainPart = std::string(key.substr(1));
        if (main && main->packageType == "addin") addin = true;
        if (main && !main->plain.empty()) replace(type, main->plain);
        else if (element == "Override" && type == vbaProjectType) replace(type, "application/octet-stream"); // never read
    };
    if (auto failure = VisitContentTypes(source, rewrite)) {
        result.failure = std::move(failure);
        return result;
    }
    if (addin) {
        result.failure = Fail("unsupported_variant", "The file is an Office add-in, which holds code rather than a document.");
        return result;
    }
    types.append(source, copied, source.size() - copied);
    const Member* workbook = nullptr;
    std::string workbookXml, cleaned;
    if (application == Application::excel && !mainPart.empty()) {
        const auto* member = Find(opened.directory, mainPart);
        if (member && member != opened.types && ReadMember(bytes, opened.directory, *member, maximumWorkbookBytes, workbookXml))
            result.moduleSheets = DropModuleSheets(workbookXml, cleaned);
        if (result.moduleSheets) workbook = member;
    }
    ZipWriter writer(bytes.first(opened.directory.centralOffset));
    writer.reserve(bytes.size() + types.size() + cleaned.size() + 1024);
    writer.addStored(contentTypesName, types);
    if (workbook) writer.addStored(workbook->name, cleaned);
    for (const auto& m : opened.directory.members)
        if (&m != opened.types && &m != workbook && !VbaMember(AsciiLower(m.name))) writer.copyRecord(bytes.subspan(m.recordOffset, m.recordSize));
    result.bytes = writer.finish();
    return result;
}
registry::Failure Unexpected() { return Fail("allocation_failed", "Memory could not be allocated for the document."); }
}

Inspection InspectPackage(Bytes bytes, Application application) noexcept {
    try {
        return Inspect(bytes, application);
    } catch (...) {
        Inspection failed;
        failed.failure = Unexpected();
        return failed;
    }
}
Adapted AdaptMacroPackage(Bytes bytes, Application application) noexcept {
    try {
        return Adapt(bytes, application);
    } catch (...) {
        Adapted failed;
        failed.failure = Unexpected();
        return failed;
    }
}
}
