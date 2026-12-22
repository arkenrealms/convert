#include "arken_fmt_pdfw_v1/pdfw.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace pdfw = arken::fmt::pdfw;

pdfw::Limits Bounded(const registry::Limits& limits) {
    pdfw::Limits bounded;
    bounded.maximumOutputBytes = std::min(bounded.maximumOutputBytes, limits.maximumOutputBytes);
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // RGBA8 source
    bounded.maximumTextBytes = std::min(bounded.maximumTextBytes, limits.maximumModelBytes / 32); // layout record per character
    bounded.maximumItems = std::min(bounded.maximumItems, limits.maximumItems);
    return bounded;
}
registry::Encoded Invalid(const std::string& name) {
    return registry::EncodeFailure("invalid_options", "Option '" + name + "' is malformed or out of range.");
}
// Reads the options shared by both encoders; returns the name of the first invalid one.
std::string Common(const registry::Options& options, pdfw::Metadata& metadata, std::uint32_t& marginMm, pdfw::PageSize& pageSize, bool image) {
    if (const auto title = options.text("title")) metadata.title = std::string(*title);
    if (const auto author = options.text("author")) metadata.author = std::string(*author);
    if (const auto date = options.text("date")) {
        metadata.date = std::string(*date);
        if (metadata.date.empty()) return "date";
    }
    if (metadata.title.size() > 1024) return "title";
    if (metadata.author.size() > 1024) return "author";
    std::int64_t margin = marginMm;
    if (!options.integer("margin_mm", 0, 100, margin)) return "margin_mm";
    marginMm = static_cast<std::uint32_t>(margin);
    std::string size;
    if (!options.choice("page_size", {"image", "a3", "a4", "a5", "letter", "legal"}, size) || (size == "image" && !image)) return "page_size";
    if (size == "image") pageSize = pdfw::PageSize::image;
    if (size == "a3") pageSize = pdfw::PageSize::a3;
    if (size == "a4") pageSize = pdfw::PageSize::a4;
    if (size == "a5") pageSize = pdfw::PageSize::a5;
    if (size == "letter") pageSize = pdfw::PageSize::letter;
    if (size == "legal") pageSize = pdfw::PageSize::legal;
    return {};
}
registry::Encoded Finish(pdfw::Result& written) {
    if (!written) return registry::EncodeFailure(std::string(pdfw::ErrorCode(written.error)), std::string(pdfw::ErrorMessage(written.error)));
    registry::Encoded result;
    result.bytes = std::move(written.bytes);
    result.report.push_back({"pages", std::to_string(written.statistics.pages)});
    return result;
}
registry::Encoded EncodeImage(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
    pdfw::ImageOptions settings;
    if (const auto bad = Common(options, settings.metadata, settings.marginMm, settings.pageSize, true); !bad.empty()) return Invalid(bad);
    std::int64_t dpi = settings.dpi;
    if (!options.integer("dpi", 10, 2400, dpi)) return Invalid("dpi");
    settings.dpi = static_cast<std::uint32_t>(dpi);
    const arken::image::v1::Image* const images[] = {&image};
    auto written = pdfw::WriteImages(images, settings, Bounded(limits));
    auto result = Finish(written);
    if (!result) return result;
    result.report.push_back({"color_space", written.statistics.grayscale ? "gray" : "rgb"});
    result.report.push_back({"alpha", written.statistics.softMask ? "soft_mask" : "opaque"});
    if (written.statistics.scaledToPageLimit) result.report.push_back({"scaled_to_page_limit", "true"});
    if (image.frameCount > 1) result.report.push_back({"other_frames_dropped", std::to_string(image.frameCount - 1)});
    if (image.sourceBitsPerChannel > 8) result.report.push_back({"source_bits_per_channel", std::to_string(image.sourceBitsPerChannel)});
    return result;
}
registry::Encoded EncodeDocument(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    const auto& document = registry::ModelAs<arken::document::v1::Document>(model);
    pdfw::DocumentOptions settings;
    if (const auto bad = Common(options, settings.metadata, settings.marginMm, settings.pageSize, false); !bad.empty()) return Invalid(bad);
    std::int64_t fontSize = settings.fontSize;
    if (!options.integer("font_size", 6, 72, fontSize)) return Invalid("font_size");
    settings.fontSize = static_cast<std::uint32_t>(fontSize);
    std::string family = "helvetica", orientation = "portrait";
    if (!options.choice("font_family", {"helvetica", "times", "courier"}, family)) return Invalid("font_family");
    if (family == "times") settings.family = pdfw::FontFamily::times;
    if (family == "courier") settings.family = pdfw::FontFamily::courier;
    if (!options.choice("orientation", {"portrait", "landscape"}, orientation)) return Invalid("orientation");
    settings.landscape = orientation == "landscape";
    if (!options.boolean("page_numbers", settings.pageNumbers)) return Invalid("page_numbers");
    auto written = pdfw::WriteDocument(document, settings, Bounded(limits));
    auto result = Finish(written);
    if (!result) return result;
    const auto& s = written.statistics;
    result.report.push_back({"blocks", std::to_string(s.blocks)});
    // Only what happened is reported.
    const std::pair<const char*, std::uint64_t> counts[] = {
        {"links", s.links}, {"links_dropped", s.linksDropped}, {"bookmarks", s.bookmarks}, {"embedded_fonts", s.embeddedFonts},
        {"embedded_characters", s.embeddedCharacters}, {"missing_glyphs", s.missingGlyphs},
        {"letters_substituted", s.lettersSubstituted}, {"ligatures_expanded", s.ligaturesExpanded},
        {"right_to_left_characters_unshaped", s.rightToLeftCharacters}, {"complex_script_characters_unshaped", s.complexScriptCharacters},
        {"combining_marks_unpositioned", s.combiningMarks}, {"control_characters_dropped", s.controlCharactersDropped},
        {"invisible_characters_dropped", s.invisibleCharactersDropped}, {"invalid_utf8_replaced", s.invalidUtf8Replaced},
        {"spaces_normalized", s.spacesNormalized}, {"hyphens_normalized", s.hyphensNormalized}, {"words_broken", s.wordsBroken},
        {"code_lines_wrapped", s.codeLinesWrapped}, {"code_languages_dropped", s.codeLanguagesDropped}, {"empty_blocks", s.emptyBlocks},
        {"tables_shrunk", s.tablesShrunk}, {"tables_split_by_columns", s.tablesSplitByColumns}};
    for (const auto& [name, count] : counts)
        if (count) result.report.push_back({name, std::to_string(count)});
    return result;
}
std::vector<registry::OptionSpec> Metadata() {
    return {{"title", "text", "", "Document title (at most 1024 bytes)."},
            {"author", "text", "", "Document author (at most 1024 bytes)."},
            {"date", "text", "", "Creation date as YYYY-MM-DD or YYYY-MM-DDThh:mm:ssZ; without it the file carries no date."}};
}
}

void arken_fmt_pdfw_register(registry::Registry& target) {
    registry::Encoder image;
    image.format = "pdf";
    image.model = std::string(registry::kind::image);
    image.options = Metadata();
    image.options.push_back({"page_size", "choice:image|a3|a4|a5|letter|legal", "image", "Page fitted to the image, or a paper size the image is scaled to (landscape when the image is wide)."});
    image.options.push_back({"dpi", "integer:10..2400", "96", "Pixels per inch when page_size is image."});
    image.options.push_back({"margin_mm", "integer:0..100", "0", "Margin around the image in millimetres."});
    image.run = EncodeImage;
    image.notes = "PDF 1.7, one page per image. Pixels are stored losslessly (Flate, PNG predictors) as DeviceGray or DeviceRGB with a soft mask for alpha.";
    target.addEncoder(std::move(image));

    registry::Encoder document;
    document.format = "pdf";
    document.model = std::string(registry::kind::document);
    document.options = Metadata();
    document.options.push_back({"page_size", "choice:a3|a4|a5|letter|legal", "a4", "Paper size."});
    document.options.push_back({"orientation", "choice:portrait|landscape", "portrait", "Page orientation."});
    document.options.push_back({"margin_mm", "integer:0..100", "20", "Page margins in millimetres."});
    document.options.push_back({"font_family", "choice:helvetica|times|courier", "helvetica", "Standard font family of the text."});
    document.options.push_back({"font_size", "integer:6..72", "11", "Body text size in points; headings scale with it."});
    document.options.push_back({"page_numbers", "boolean", "false", "Print page numbers at the foot of each page."});
    document.run = EncodeDocument;
    document.notes = "PDF 1.7 with searchable text: headings and bookmarks, bold and italic, lists, tables, quotes, code, web and mail links. "
        "Standard fonts for WinAnsi text, DejaVu subsets for other characters; characters outside both (such as Chinese, Japanese and Korean) "
        "show a replacement glyph and are counted. Right-to-left and complex scripts are not shaped.";
    document.lossy = true;
    target.addEncoder(std::move(document));
}
