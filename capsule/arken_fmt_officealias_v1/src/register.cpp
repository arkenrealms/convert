#include "arken_fmt_officealias_v1/officealias.hpp"
#include <algorithm>

namespace arken::fmt::officealias {
const std::array<Variant, 17>& Variants() noexcept {
    using A = Application;
    using C = Container;
#define ARKEN_OOXML "application/vnd.openxmlformats-officedocument."
    static constexpr std::array<Variant, 17> variants{{
        {"docm", "Word macro-enabled document", "application/vnd.ms-word.document.macroEnabled.12", A::word, C::ooxml, true, false},
        {"dotx", "Word template", ARKEN_OOXML "wordprocessingml.template", A::word, C::ooxml, false, true},
        {"dotm", "Word macro-enabled template", "application/vnd.ms-word.template.macroEnabled.12", A::word, C::ooxml, true, true},
        {"xlsm", "Excel macro-enabled workbook", "application/vnd.ms-excel.sheet.macroEnabled.12", A::excel, C::ooxml, true, false},
        {"xltx", "Excel template", ARKEN_OOXML "spreadsheetml.template", A::excel, C::ooxml, false, true},
        {"xltm", "Excel macro-enabled template", "application/vnd.ms-excel.template.macroEnabled.12", A::excel, C::ooxml, true, true},
        {"pptm", "PowerPoint macro-enabled presentation", "application/vnd.ms-powerpoint.presentation.macroEnabled.12", A::powerpoint, C::ooxml, true, false},
        {"ppsx", "PowerPoint slide show", ARKEN_OOXML "presentationml.slideshow", A::powerpoint, C::ooxml, false, false},
        {"ppsm", "PowerPoint macro-enabled slide show", "application/vnd.ms-powerpoint.slideshow.macroEnabled.12", A::powerpoint, C::ooxml, true, false},
        {"potx", "PowerPoint template", ARKEN_OOXML "presentationml.template", A::powerpoint, C::ooxml, false, true},
        {"potm", "PowerPoint macro-enabled template", "application/vnd.ms-powerpoint.template.macroEnabled.12", A::powerpoint, C::ooxml, true, true},
        {"ott", "OpenDocument text template", "application/vnd.oasis.opendocument.text-template", A::word, C::odf_template, false, true},
        {"ots", "OpenDocument spreadsheet template", "application/vnd.oasis.opendocument.spreadsheet-template", A::excel, C::odf_template, false, true},
        {"otp", "OpenDocument presentation template", "application/vnd.oasis.opendocument.presentation-template", A::powerpoint, C::odf_template, false, true},
        {"fodt", "Flat OpenDocument text", "application/vnd.oasis.opendocument.text-flat-xml", A::word, C::flat_odf, false, false},
        {"fods", "Flat OpenDocument spreadsheet", "application/vnd.oasis.opendocument.spreadsheet-flat-xml", A::excel, C::flat_odf, false, false},
        {"fodp", "Flat OpenDocument presentation", "application/vnd.oasis.opendocument.presentation-flat-xml", A::powerpoint, C::flat_odf, false, false},
    }};
#undef ARKEN_OOXML
    return variants;
}
const Variant* FindVariant(std::string_view id) noexcept {
    const auto& variants = Variants();
    const auto found = std::find_if(variants.begin(), variants.end(), [&](const Variant& v) { return v.id == id; });
    return found == variants.end() ? nullptr : &*found;
}
namespace {
std::string Notes(const Variant& v) {
    std::string notes;
    if (v.container == Container::flat_odf)
        notes = "OpenDocument as one UTF-8 XML file, read as the packaged form. Embedded pictures, objects and Basic modules are removed unread and counted; "
                "files with a DOCTYPE or entities, UTF-16 files and OpenOffice.org 1.x XML are rejected.";
    else if (v.container == Container::odf_template) notes = "Read as the matching document. Password-protected files are rejected.";
    else if (v.macroEnabled) notes = "Read as the macro-free form; the VBA project is never read or executed (macros_present). Encrypted files and add-ins are rejected.";
    else notes = "Read as the plain form. Encrypted files are rejected.";
    if (v.application == Application::excel)
        return notes + " One sheet. Cached values only: formulas are never evaluated. Dates become ISO 8601; merged ranges are counted, not expanded.";
    if (v.application == Application::powerpoint) return notes + " Slide text in order; layouts, masters and other excluded content are counted.";
    return notes + " The main story; headers, footers, notes, comments and images are excluded and counted.";
}
std::vector<registry::OptionSpec> OptionsOf(Application application) {
    if (application == Application::excel)
        return {{"sheet_index", "integer:0..4294967295", "", "Zero-based sheet, hidden sheets included; the first visible sheet when absent."},
            {"sheet_name", "text", "", "Exact sheet name; exclusive with sheet_index."}};
    if (application == Application::powerpoint)
        return {{"include_notes", "boolean", "false", "Append each slide's speaker notes as a trailing Notes: paragraph."}};
    return {};
}
}
}

void arken_fmt_officealias_register(arken::file_conversion::v1::registry::Registry& target) {
    namespace registry = arken::file_conversion::v1::registry;
    namespace office = arken::fmt::officealias;
    for (const auto& variant : office::Variants()) {
        const bool table = variant.application == office::Application::excel;
        registry::FormatInfo info;
        info.id = std::string(variant.id);
        info.name = std::string(variant.name);
        info.family = table ? "table" : "document";
        info.extensions = {info.id};
        info.mediaType = std::string(variant.mediaType);
        info.sniff = [&variant](registry::Bytes bytes) { return office::Sniff(bytes, variant); };
        target.addFormat(std::move(info));

        registry::Decoder decoder;
        decoder.format = std::string(variant.id);
        decoder.model = std::string(table ? registry::kind::table : registry::kind::document);
        decoder.options = office::OptionsOf(variant.application);
        decoder.notes = office::Notes(variant);
        decoder.run = [&variant](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
            return office::Decode(variant, source, options, limits);
        };
        target.addDecoder(std::move(decoder));
    }
    for (auto& sample : office::Samples()) target.addSample(std::move(sample));
}
