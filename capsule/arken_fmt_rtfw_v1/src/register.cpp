#include "arken_fmt_rtfw_v1/rtfw.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace rtfw = arken::fmt::rtfw;
}

void arken_fmt_rtfw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "rtf"; encoder.model = std::string(registry::kind::document);
    encoder.options = {{"page_size", "choice:a4|letter", "a4", "Paper size of the RTF document (2.54 cm margins)."}};
    encoder.notes = "RTF 1.9 for Word and LibreOffice: heading styles with outline levels, bold and italic, nested bulleted "
        "and numbered lists, tables, quotes, code and rules; links only for http, https and mailto. Code language labels are dropped (counted).";
    encoder.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        rtfw::Options settings;
        std::string page = "a4";
        if (!options.choice("page_size", {"a4", "letter"}, page))
            return registry::EncodeFailure("invalid_options", "page_size must be a4 or letter.");
        settings.page = page == "letter" ? rtfw::PageSize::letter : rtfw::PageSize::a4;
        rtfw::Limits bounded;
        bounded.maximumOutputBytes = limits.maximumOutputBytes;
        bounded.maximumItems = limits.maximumItems;
        auto encoded = rtfw::Encode(registry::ModelAs<arken::document::v1::Document>(model), settings, bounded);
        if (!encoded)
            return registry::EncodeFailure(std::string(rtfw::ErrorCode(encoded.error)), std::string(rtfw::ErrorMessage(encoded.error)));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        const auto& r = encoded.report;
        const auto count = [&](const char* name, std::uint64_t value) {
            if (value) result.report.push_back({name, std::to_string(value)});
        };
        count("links_written", r.links);
        count("links_dropped", r.linksDropped);
        count("numbered_lists", r.numberedLists);
        count("numbered_lists_continued", r.numberedListsContinued);
        count("control_characters_dropped", r.controlCharactersDropped);
        count("heading_levels_clamped", r.headingLevelsClamped);
        count("list_levels_clamped", r.listLevelsClamped);
        count("code_languages_dropped", r.codeLanguagesDropped);
        count("code_runs_unformatted", r.codeRunsUnformatted);
        count("empty_blocks_dropped", r.emptyBlocksDropped);
        count("empty_rows_dropped", r.emptyRowsDropped);
        count("tables_over_63_columns", r.wideTables);
        if (r.lossy()) result.report.push_back({"lossy_output", "true"});
        return result;
    };
    target.addEncoder(std::move(encoder));

    // The "rtf" format itself and its reader belong to the converter's built-in formats.
    registry::Sample sample;
    sample.format = "rtf"; sample.name = "structured";
    constexpr std::string_view text =
        "{\\rtf1\\ansi\\ansicpg1252\\uc1\\deff0{\\fonttbl{\\f0\\fswiss\\fcharset0 Arial;}}{\\stylesheet{\\s0 Normal;}{\\s1\\outlinelevel0 heading 1;}}\n"
        "\\pard\\plain\\s1\\outlinelevel0 Caf\\u233\\'e9 \\{menu\\}\\par\n"
        "\\pard\\plain {\\b Bold}, {\\i italic}, {\\field{\\*\\fldinst{HYPERLINK \"https://example.com/\"}}{\\fldrslt{link}}} \\u-10179?\\u-8704?\\par\n"
        "\\pard\\plain\\ls1\\ilvl0 {\\pntext 1.\\tab}First\\par\n"
        "\\pard\\plain\\ls1\\ilvl1 {\\pntext 1.\\tab}Nested\\par\n"
        "\\trowd\\cellx2000\\cellx4000\\pard\\intbl A\\cell B\\line C\\cell\\row\n"
        "\\pard\\plain End\\par}\n";
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
