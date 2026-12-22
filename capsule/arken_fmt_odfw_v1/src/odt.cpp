#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::odfw {
namespace {
using detail::Fail;
using detail::Inline;
using detail::Sink;
using namespace arken::document::v1;

constexpr std::string_view mediaType = "application/vnd.oasis.opendocument.text";
constexpr std::string_view namespaces =
    " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
    " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
    " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
    " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
    " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
    " xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
    " xmlns:xlink=\"http://www.w3.org/1999/xlink\"";

// Span styles are indexed by bold | italic << 1.
constexpr std::string_view automaticStyles =
    "<office:automatic-styles>"
    "<style:style style:name=\"T1\" style:family=\"text\"><style:text-properties fo:font-weight=\"bold\""
    " style:font-weight-asian=\"bold\" style:font-weight-complex=\"bold\"/></style:style>"
    "<style:style style:name=\"T2\" style:family=\"text\"><style:text-properties fo:font-style=\"italic\""
    " style:font-style-asian=\"italic\" style:font-style-complex=\"italic\"/></style:style>"
    "<style:style style:name=\"T3\" style:family=\"text\"><style:text-properties fo:font-style=\"italic\" fo:font-weight=\"bold\""
    " style:font-style-asian=\"italic\" style:font-weight-asian=\"bold\" style:font-style-complex=\"italic\" style:font-weight-complex=\"bold\"/></style:style>"
    "<style:style style:name=\"PageBreak\" style:family=\"paragraph\" style:parent-style-name=\"Standard\">"
    "<style:paragraph-properties fo:break-after=\"page\"/></style:style>"
    "<style:style style:name=\"Table\" style:family=\"table\"><style:table-properties style:width=\"17cm\" fo:margin-top=\"0.1cm\""
    " fo:margin-bottom=\"0.3cm\" table:align=\"margins\" table:border-model=\"collapsing\"/></style:style>"
    "<style:style style:name=\"TableColumn\" style:family=\"table-column\"><style:table-column-properties style:rel-column-width=\"1*\"/></style:style>"
    "<style:style style:name=\"TableCell\" style:family=\"table-cell\"><style:table-cell-properties fo:padding=\"0.1cm\" fo:border=\"0.5pt solid #808080\"/></style:style>"
    "<style:style style:name=\"TableHeader\" style:family=\"table-cell\"><style:table-cell-properties fo:background-color=\"#eeeeee\""
    " fo:padding=\"0.1cm\" fo:border=\"0.5pt solid #808080\"/></style:style>"
    "</office:automatic-styles>";

std::string ListLevels(bool ordered) {
    std::string out;
    static constexpr std::string_view bullets[] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA"};
    for (int level = 1; level <= 10; ++level) {
        const auto number = std::to_string(level);
        const auto indent = std::to_string(level * 635 / 1000) + "." + std::to_string(1000 + level * 635 % 1000).substr(1) + "cm";
        const std::string element = ordered ? "text:list-level-style-number" : "text:list-level-style-bullet";
        out += "<" + element + " text:level=\"" + number + "\"";
        if (ordered) out += " style:num-suffix=\".\" style:num-format=\"1\"";
        else out += " text:bullet-char=\"" + std::string(bullets[(level - 1) % 3]) + "\"";
        out += "><style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\">"
               "<style:list-level-label-alignment text:label-followed-by=\"listtab\" text:list-tab-stop-position=\"" + indent
            + "\" fo:text-indent=\"-0.635cm\" fo:margin-left=\"" + indent + "\"/></style:list-level-properties></" + element + ">";
    }
    return out;
}

// Emphasis stays out of every paragraph style: weight and slant belong to the runs, so a
// reader that resolves styles gets the model's bold and italic back.
std::string Styles(PageSize pageSize) {
    std::string out(detail::xmlDeclaration);
    out += "<office:document-styles";
    out += namespaces;
    out += " office:version=\"1.3\"><office:font-face-decls>"
           "<style:font-face style:name=\"Body\" svg:font-family=\"'Liberation Serif', 'Times New Roman', serif\" style:font-family-generic=\"roman\" style:font-pitch=\"variable\"/>"
           "<style:font-face style:name=\"Heading\" svg:font-family=\"'Liberation Sans', Arial, sans-serif\" style:font-family-generic=\"swiss\" style:font-pitch=\"variable\"/>"
           "<style:font-face style:name=\"Mono\" svg:font-family=\"'Liberation Mono', 'Courier New', monospace\" style:font-family-generic=\"modern\" style:font-pitch=\"fixed\"/>"
           "</office:font-face-decls><office:styles>"
           "<style:default-style style:family=\"paragraph\"><style:paragraph-properties style:tab-stop-distance=\"1.25cm\"/>"
           "<style:text-properties style:font-name=\"Body\" fo:font-size=\"12pt\" style:font-size-asian=\"12pt\" style:font-size-complex=\"12pt\"/></style:default-style>"
           "<style:style style:name=\"Standard\" style:family=\"paragraph\" style:class=\"text\"/>"
           "<style:style style:name=\"Text_20_body\" style:display-name=\"Text body\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"text\">"
           "<style:paragraph-properties fo:margin-top=\"0cm\" fo:margin-bottom=\"0.25cm\" fo:line-height=\"115%\"/></style:style>"
           "<style:style style:name=\"Heading\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:next-style-name=\"Text_20_body\" style:class=\"text\">"
           "<style:paragraph-properties fo:margin-top=\"0.42cm\" fo:margin-bottom=\"0.21cm\" fo:keep-with-next=\"always\"/>"
           "<style:text-properties style:font-name=\"Heading\"/></style:style>";
    static constexpr std::string_view sizes[] = {"20pt", "17pt", "15pt", "13pt", "12pt", "11pt"};
    for (int level = 1; level <= 6; ++level) {
        const auto number = std::to_string(level);
        const std::string size(sizes[level - 1]);
        out += "<style:style style:name=\"Heading_20_" + number + "\" style:display-name=\"Heading " + number
            + "\" style:family=\"paragraph\" style:parent-style-name=\"Heading\" style:next-style-name=\"Text_20_body\" style:default-outline-level=\""
            + number + "\" style:class=\"text\"><style:text-properties fo:font-size=\"" + size + "\" style:font-size-asian=\"" + size
            + "\" style:font-size-complex=\"" + size + "\"/></style:style>";
    }
    out += "<style:style style:name=\"List_20_Contents\" style:display-name=\"List Contents\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"list\">"
           "<style:paragraph-properties fo:margin-top=\"0cm\" fo:margin-bottom=\"0.1cm\"/></style:style>"
           "<style:style style:name=\"Quotations\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"html\">"
           "<style:paragraph-properties fo:margin-left=\"1cm\" fo:margin-right=\"1cm\" fo:margin-top=\"0cm\" fo:margin-bottom=\"0.25cm\"/></style:style>"
           "<style:style style:name=\"Preformatted_20_Text\" style:display-name=\"Preformatted Text\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"html\">"
           "<style:paragraph-properties fo:margin-top=\"0cm\" fo:margin-bottom=\"0.25cm\"/>"
           "<style:text-properties style:font-name=\"Mono\" fo:font-size=\"10pt\" style:font-size-asian=\"10pt\" style:font-size-complex=\"10pt\"/></style:style>"
           "<style:style style:name=\"Horizontal_20_Line\" style:display-name=\"Horizontal Line\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:next-style-name=\"Text_20_body\" style:class=\"html\">"
           "<style:paragraph-properties fo:margin-top=\"0cm\" fo:margin-bottom=\"0.4cm\" fo:padding=\"0cm\" fo:border-left=\"none\" fo:border-right=\"none\" fo:border-top=\"none\" fo:border-bottom=\"0.5pt solid #808080\"/>"
           "<style:text-properties fo:font-size=\"6pt\"/></style:style>"
           "<style:style style:name=\"Table_20_Contents\" style:display-name=\"Table Contents\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"extra\"/>"
           "<style:style style:name=\"Table_20_Heading\" style:display-name=\"Table Heading\" style:family=\"paragraph\" style:parent-style-name=\"Table_20_Contents\" style:class=\"extra\"/>"
           "<style:style style:name=\"Internet_20_link\" style:display-name=\"Internet link\" style:family=\"text\">"
           "<style:text-properties fo:color=\"#0563c1\" style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"/></style:style>"
           "<text:outline-style style:name=\"Outline\">";
    for (int level = 1; level <= 10; ++level)
        out += "<text:outline-level-style text:level=\"" + std::to_string(level) + "\" style:num-format=\"\"/>";
    out += "</text:outline-style><text:list-style style:name=\"List_20_1\" style:display-name=\"List 1\">" + ListLevels(false)
        + "</text:list-style><text:list-style style:name=\"Numbering_20_1\" style:display-name=\"Numbering 1\">" + ListLevels(true) + "</text:list-style>";
    out += "</office:styles><office:automatic-styles><style:page-layout style:name=\"Page\"><style:page-layout-properties ";
    out += pageSize == PageSize::a4 ? "fo:page-width=\"21cm\" fo:page-height=\"29.7cm\"" : "fo:page-width=\"21.59cm\" fo:page-height=\"27.94cm\"";
    out += " style:print-orientation=\"portrait\" fo:margin-top=\"2cm\" fo:margin-bottom=\"2cm\" fo:margin-left=\"2cm\" fo:margin-right=\"2cm\"/></style:page-layout>"
           "</office:automatic-styles><office:master-styles><style:master-page style:name=\"Standard\" style:page-layout-name=\"Page\"/></office:master-styles>"
           "</office:document-styles>\n";
    return out;
}

// Whether a target may become an active link. References without a scheme are kept as
// authored except network paths ("//host", "\\host"), which would reach another machine.
bool AdmittedLink(std::string_view target) {
    if (target.empty() || !detail::ValidLabel(target)) return false;
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    if (target.size() >= 2 && slash(target[0]) && slash(target[1])) return false;
    const auto colon = target.find(':');
    if (colon == std::string_view::npos || target.find_first_of("/?#") < colon) return target.front() != ' ';
    std::string scheme(target.substr(0, colon));
    for (auto& c : scheme)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    for (const std::string_view admitted : {"http", "https", "mailto", "ftp", "ftps", "sftp", "tel", "sms", "news", "nntp", "irc",
             "ircs", "xmpp", "urn", "doi", "geo"})
        if (scheme == admitted) return true;
    return false;
}

class Writer {
public:
    Writer(const OdtOptions& options, const Limits& limits, OdtReport& report)
        : options_(options), limits_(limits), report_(report),
          sink_(std::min<std::uint64_t>(limits.maximumContentBytes, Limits{}.maximumContentBytes)), inline_(sink_, Inline::Breaks::element) {}

    const std::string& write(const Document& document) {
        if (document.blocks.size() > limits_.maximumItems) Fail(Error::item_limit);
        sink_.raw(detail::xmlDeclaration);
        sink_.raw("<office:document-content");
        sink_.raw(namespaces);
        sink_.raw(" office:version=\"1.3\">");
        sink_.raw(automaticStyles);
        sink_.raw("<office:body><office:text>");
        for (const auto& block : document.blocks) {
            if (block.kind != BlockKind::list_item) closeLists(0);
            this->block(block);
        }
        closeLists(0);
        if (!written_) sink_.raw("<text:p text:style-name=\"Text_20_body\"/>"); // An empty document still has a paragraph.
        sink_.raw("</office:text></office:body></office:document-content>\n");
        report_.charactersReplaced = sink_.replaced();
        return sink_.text();
    }

private:
    void block(const Block& block) {
        switch (block.kind) {
        case BlockKind::paragraph: paragraph("Text_20_body", block.runs); break;
        case BlockKind::block_quote: paragraph("Quotations", block.runs); break;
        case BlockKind::heading: {
            const auto level = std::clamp<unsigned>(block.level, 1, 6);
            if (level != block.level) ++report_.levelsAdjusted;
            sink_.raw("<text:h text:style-name=\"Heading_20_");
            sink_.number(level);
            sink_.raw("\" text:outline-level=\"");
            sink_.number(level);
            sink_.raw("\">");
            runs(block.runs);
            sink_.raw("</text:h>");
            break;
        }
        case BlockKind::list_item: {
            const auto level = std::min<unsigned>(block.level, 8);
            if (level != block.level) ++report_.levelsAdjusted;
            openItem(level, block.ordered);
            paragraph("List_20_Contents", block.runs);
            break;
        }
        case BlockKind::table:
            if (!table(block.rows)) return;
            break;
        case BlockKind::thematic_break:
            sink_.raw(options_.thematicBreak == ThematicBreak::page_break ? "<text:p text:style-name=\"PageBreak\"/>"
                                                                          : "<text:p text:style-name=\"Horizontal_20_Line\"/>");
            break;
        case BlockKind::code_block: code(block); break;
        default: Fail(Error::invalid_model);
        }
        written_ = true;
    }
    void paragraph(std::string_view style, const std::vector<Run>& content) {
        sink_.raw("<text:p text:style-name=\"");
        sink_.raw(style);
        sink_.raw("\">");
        runs(content);
        sink_.raw("</text:p>");
    }
    // The run after `index` that holds text; its first character decides how a trailing space is written.
    static std::size_t nextText(const std::vector<Run>& content, std::size_t index) {
        while (index < content.size() && content[index].text.empty()) ++index;
        return index;
    }
    void runs(const std::vector<Run>& content) {
        inline_.begin();
        const std::string* link = nullptr; // Target of the current stretch of linked runs, admitted or not.
        bool anchored = false;
        unsigned format = 0;
        for (auto at = nextText(content, 0); at < content.size();) {
            const auto& run = content[at];
            const auto following = nextText(content, at + 1);
            const unsigned wanted = (run.bold ? 1u : 0u) | (run.italic ? 2u : 0u);
            const bool sameLink = link ? *link == run.link : run.link.empty();
            if (format && (!sameLink || wanted != format)) {
                sink_.raw("</text:span>");
                format = 0;
            }
            if (!sameLink) {
                if (anchored) sink_.raw("</text:a>");
                anchored = false;
                link = run.link.empty() ? nullptr : &run.link;
                if (link && AdmittedLink(*link)) {
                    sink_.raw("<text:a xlink:type=\"simple\" xlink:href=\"");
                    sink_.escapedAttribute(*link);
                    sink_.raw("\" text:style-name=\"Internet_20_link\" text:visited-style-name=\"Internet_20_link\">");
                    anchored = true;
                    ++report_.links;
                } else if (link) {
                    ++report_.linksDropped;
                }
            }
            if (wanted != format) {
                sink_.raw(wanted == 1 ? "<text:span text:style-name=\"T1\">" : wanted == 2 ? "<text:span text:style-name=\"T2\">"
                                                                                           : "<text:span text:style-name=\"T3\">");
                format = wanted;
            }
            inline_.text(run.text, following < content.size() ? content[following].text.front() : '\0');
            at = following;
        }
        if (format) sink_.raw("</text:span>");
        if (anchored) sink_.raw("</text:a>");
    }
    void code(const Block& block) {
        if (!block.language.empty()) ++report_.codeLanguagesDropped;
        // The final line end closes the last line; it does not start another one.
        std::size_t last = block.runs.size();
        while (last && block.runs[last - 1].text.empty()) --last;
        std::size_t cut = 0; // Characters of that line end in run last - 1.
        if (last) {
            const std::string_view text = block.runs[last - 1].text;
            if (text.ends_with("\r\n")) cut = 2;
            else if (text.back() == '\n' || text.back() == '\r') cut = 1;
            if (text == "\n") { // The CR of a CR LF may close the run before.
                auto before = last - 1;
                while (before && block.runs[before - 1].text.empty()) --before;
                if (before && block.runs[before - 1].text.back() == '\r') last = before;
            }
        }
        sink_.raw("<text:p text:style-name=\"Preformatted_20_Text\">");
        inline_.begin();
        for (auto at = nextText(block.runs, 0); at < last;) {
            const auto following = nextText(block.runs, at + 1);
            std::string_view text = block.runs[at].text;
            if (following >= last) text.remove_suffix(cut);
            inline_.text(text, following < last ? block.runs[following].text.front() : '\0');
            at = following;
        }
        sink_.raw("</text:p>");
    }

    // Lists: one open text:list with one open text:list-item per level.
    void closeLists(std::size_t depth) {
        while (lists_.size() > depth) {
            sink_.raw("</text:list-item></text:list>");
            lists_.pop_back();
        }
    }
    void openItem(std::size_t level, bool ordered) {
        closeLists(level + 1);
        if (lists_.size() == level + 1) {
            if (lists_.back() == ordered) {
                sink_.raw("</text:list-item><text:list-item>");
                return;
            }
            closeLists(level); // Another kind of list at the same level.
        }
        // A skipped level is an item without a paragraph, which shows no label of its own.
        while (lists_.size() <= level) {
            sink_.raw(ordered ? "<text:list text:style-name=\"Numbering_20_1\"><text:list-item>" : "<text:list text:style-name=\"List_20_1\"><text:list-item>");
            lists_.push_back(ordered);
        }
    }

    bool table(const std::vector<Row>& rows) {
        std::size_t width = 0;
        for (const auto& row : rows) width = std::max(width, row.size());
        if (!width) {
            ++report_.emptyTablesDropped;
            return false;
        }
        if (width > limits_.maximumColumns) Fail(Error::column_limit);
        if (rows.size() > limits_.maximumRows) Fail(Error::row_limit);
        if (rows.size() > (limits_.maximumCells - cells_) / width) Fail(Error::cell_limit);
        cells_ += rows.size() * width;
        sink_.raw("<table:table table:name=\"Table");
        sink_.number(++tables_);
        sink_.raw("\" table:style-name=\"Table\"><table:table-column table:style-name=\"TableColumn\"");
        if (width > 1) {
            sink_.raw(" table:number-columns-repeated=\"");
            sink_.number(width);
            sink_.raw("\"");
        }
        sink_.raw("/>");
        const bool header = options_.tableHeader && rows.size() > 1;
        for (std::size_t r = 0; r < rows.size(); ++r) {
            const auto& row = rows[r];
            const bool heading = header && r == 0;
            if (row.size() != width) ++report_.raggedRows;
            sink_.raw(heading ? "<table:table-header-rows><table:table-row>" : "<table:table-row>");
            for (std::size_t c = 0; c < width; ++c) {
                sink_.raw(heading ? "<table:table-cell table:style-name=\"TableHeader\" office:value-type=\"string\">"
                                  : "<table:table-cell table:style-name=\"TableCell\" office:value-type=\"string\">");
                paragraph(heading ? "Table_20_Heading" : "Table_20_Contents", c < row.size() ? row[c] : Cell{});
                sink_.raw("</table:table-cell>");
            }
            sink_.raw(heading ? "</table:table-row></table:table-header-rows>" : "</table:table-row>");
        }
        sink_.raw("</table:table>");
        return true;
    }

    const OdtOptions& options_;
    const Limits& limits_;
    OdtReport& report_;
    Sink sink_;
    Inline inline_;
    std::vector<bool> lists_; // Whether the list open at each level is ordered.
    std::uint64_t cells_ = 0, tables_ = 0;
    bool written_ = false;
};
} // namespace

OdtResult WriteOdt(const Document& document, const OdtOptions& options, const Limits& limits) noexcept {
    OdtResult result;
    result.error = detail::Guard([&] {
        if (!detail::ValidTitle(options.title) || options.thematicBreak > ThematicBreak::page_break || options.pageSize > PageSize::letter)
            Fail(Error::invalid_options);
        Writer writer(options, limits, result.report);
        const auto& content = writer.write(document);
        result.bytes = detail::Package(mediaType, content, Styles(options.pageSize), options.title, limits);
    });
    if (!result) result.report = {};
    return result;
}
} // namespace arken::fmt::odfw
