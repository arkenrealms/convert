#include "sha256.hpp"
#include "text.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::epubw {
namespace {
namespace model = arken::document::v1;
namespace kit = arken::document::v1::kit;
using namespace detail;
using Kind = model::BlockKind;

constexpr std::string_view stylesheet =
    "[hidden] { display: none; }\n"
    "body { margin: 0 5%; line-height: 1.5; }\n"
    "h1, h2, h3, h4, h5, h6 { line-height: 1.2; margin: 1.5em 0 0.5em; page-break-after: avoid; break-after: avoid; }\n"
    "p { margin: 0 0 0.75em; }\n"
    "ul, ol { margin: 0 0 0.75em; padding-left: 1.75em; }\n"
    "li > ul, li > ol { margin-bottom: 0; }\n"
    "li.gap { list-style-type: none; }\n"
    "blockquote { margin: 1em 1.5em; padding-left: 1em; border-left: 0.2em solid #999; }\n"
    "pre { margin: 1em 0; white-space: pre-wrap; font-family: monospace; font-size: 0.9em; line-height: 1.3; }\n"
    "table { margin: 1em 0; border-collapse: collapse; }\n"
    "th, td { border: 1px solid #999; padding: 0.25em 0.5em; text-align: start; vertical-align: top; }\n"
    "hr { width: 30%; margin: 1.5em auto; border: 0; border-top: 1px solid #999; }\n"
    ".ws { white-space: pre-wrap; }\n";
constexpr std::string_view container =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
    "  <rootfiles>\n"
    "    <rootfile full-path=\"EPUB/package.opf\" media-type=\"application/oebps-package+xml\"/>\n"
    "  </rootfiles>\n"
    "</container>\n";

struct Entry { // One line of the table of contents.
    std::uint32_t level;
    std::string label; // Escaped.
    std::string target;
};
struct Metadata {
    std::string title, language, modified, directionAttribute;
    std::vector<std::string> authors;
    bool rightToLeft = false;
};

void Check(model::Error error) {
    if (error == model::Error::none) return;
    if (error == model::Error::output_limit) throw Stop{Error::output_limit};
    if (error == model::Error::zip_size_limit || error == model::Error::zip_entry_limit) throw Stop{Error::content_limit};
    if (error == model::Error::allocation_failed) throw Stop{Error::allocation_failed};
    throw Stop{Error::internal};
}
std::string ChapterName(std::uint64_t number, std::string_view suffix = ".xhtml") {
    auto digits = std::to_string(number);
    if (digits.size() < 4) digits.insert(0, 4 - digits.size(), '0');
    return "chapter-" + digits + std::string(suffix);
}

class Writer {
public:
    Writer(const model::Document& document, const Options& options, const Limits& limits, Report& report)
        : document_(document), options_(options), limits_(limits), report_(report), sink_(limits.maximumExpandedBytes), zip_(zipOptions(limits)) {}

    std::vector<std::byte> run() {
        validate();
        Check(zip_.AddMimetype("application/epub+zip"));
        add("META-INF/container.xml", container);
        add("EPUB/style.css", stylesheet);
        body();
        const auto identifier = makeIdentifier();
        add("EPUB/nav.xhtml", navigation());
        add("EPUB/toc.ncx", ncx(identifier));
        add("EPUB/package.opf", package(identifier));
        auto finished = zip_.Finish();
        Check(finished.error);
        return std::move(finished.bytes);
    }

private:
    static kit::ZipWriteOptions zipOptions(const Limits& limits) {
        kit::ZipWriteOptions options;
        options.maximumOutputBytes = limits.maximumOutputBytes;
        return options;
    }
    // ---- Validation and planning ----
    void validate() {
        if (!limits_.maximumBlocks || !limits_.maximumTableCells || !limits_.maximumExpandedBytes || !limits_.maximumOutputBytes
            || !limits_.maximumChapters || !limits_.splitChapterBytes || options_.splitLevel < 1 || options_.splitLevel > 3
            || options_.tocDepth < 1 || options_.tocDepth > 6 || !ValidLanguage(options_.language) || !ValidTimestamp(options_.modified))
            throw Stop{Error::invalid_options};
        meta_.language = options_.language;
        meta_.modified = options_.modified;
        meta_.rightToLeft = RightToLeft(options_.language);
        if (meta_.rightToLeft) meta_.directionAttribute = " dir=\"rtl\"";
        readAuthors();
        if (document_.blocks.size() > limits_.maximumBlocks) throw Stop{Error::block_limit};

        std::uint64_t cells = 0, rows = 0, sections = 0;
        const model::Block* firstHeading = nullptr;
        bool levelOne = false, content = false;
        for (const auto& block : document_.blocks) {
            switch (block.kind) {
            case Kind::table:
                if (block.rows.size() > limits_.maximumTableCells - rows) throw Stop{Error::cell_limit};
                rows += block.rows.size();
                for (const auto& row : block.rows) {
                    if (row.size() > limits_.maximumTableCells - cells) throw Stop{Error::cell_limit};
                    cells += row.size();
                    content = content || !row.empty();
                }
                break;
            case Kind::heading:
                if (!HasText(block.runs)) break;
                content = true;
                if (headingLevel(block) <= options_.splitLevel) ++sections;
                if (options_.title.empty() && !levelOne && (!firstHeading || headingLevel(block) == 1) && !MakeLabel(block.runs).text.empty()) {
                    firstHeading = &block;
                    levelOne = headingLevel(block) == 1;
                }
                break;
            case Kind::thematic_break: content = true; break;
            case Kind::paragraph: case Kind::list_item: case Kind::block_quote: case Kind::code_block:
                content = content || HasText(block.runs);
                break;
            default: throw Stop{Error::invalid_model};
            }
        }
        if (!content) throw Stop{Error::empty_document};
        report_.sectionsPerChapter = std::max<std::uint64_t>(1, sections / limits_.maximumChapters + (sections % limits_.maximumChapters != 0));
        if (!options_.title.empty()) {
            auto title = MetadataText(options_.title);
            if (!title) throw Stop{Error::invalid_options};
            meta_.title = std::move(*title);
        } else {
            meta_.title = firstHeading ? MakeLabel(firstHeading->runs).text : "Untitled document";
        }
    }
    void readAuthors() {
        std::string_view rest(options_.author);
        if (rest.empty()) return;
        if (rest.size() > 1024) throw Stop{Error::invalid_options};
        while (true) {
            const auto end = rest.find(';');
            auto name = MetadataText(rest.substr(0, end));
            if (!name) throw Stop{Error::invalid_options};
            meta_.authors.push_back(std::move(*name));
            if (end == std::string_view::npos) return;
            rest.remove_prefix(end + 1);
        }
    }
    static std::uint32_t headingLevel(const model::Block& block) noexcept { return std::clamp<std::uint32_t>(block.level, 1, 6); }

    // ---- Content documents ----
    void body() {
        for (const auto& block : document_.blocks) {
            if (empty(block)) {
                ++report_.emptyBlocksSkipped;
                continue;
            }
            if (block.kind != Kind::list_item) closeLists(0);
            if (block.kind != Kind::block_quote) closeQuote();
            const bool splits = block.kind == Kind::heading && headingLevel(block) <= options_.splitLevel;
            if (splits && sections_++ % report_.sectionsPerChapter == 0) {
                closeChapter();
            } else if (open_ && lists_.empty() && !quote_ && sink_.size() >= limits_.splitChapterBytes) {
                closeChapter();
                ++report_.continuations;
            }
            if (!open_) openChapter(block);
            write(block);
        }
        closeLists(0);
        closeQuote();
        closeChapter();
    }
    static bool empty(const model::Block& block) noexcept {
        if (block.kind == Kind::thematic_break) return false;
        if (block.kind != Kind::table) return !HasText(block.runs);
        return std::all_of(block.rows.begin(), block.rows.end(), [](const model::Row& row) { return row.empty(); });
    }
    void openChapter(const model::Block& first) {
        open_ = true;
        hasHeading_ = false;
        file_ = ChapterName(++report_.chapters);
        if (report_.chapters > 1) return;
        chapterLabel_ = Escaped(meta_.title);
        // Text before the first listed heading is reachable under the book's title.
        if (first.kind != Kind::heading || headingLevel(first) > options_.tocDepth) entries_.push_back({6, chapterLabel_, file_});
    }
    void closeChapter() {
        if (!open_) return;
        open_ = false;
        std::string head = prolog(chapterLabel_);
        // Every content document names itself. Without a heading of its own (text before the
        // first one, or a continuation) the name is not displayed.
        if (!hasHeading_) head += "<h1 hidden=\"hidden\">" + chapterLabel_ + "</h1>\n";
        constexpr std::string_view tail = "</body>\n</html>\n";
        const auto content = sink_.take(head.size() + tail.size());
        head += content;
        head += tail;
        hash_.update(kit::AsBytes(head));
        Check(zip_.Add("EPUB/" + file_, head));
    }
    [[nodiscard]] std::string prolog(const std::string& escapedTitle, bool ops = false) const {
        std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"";
        if (ops) out += " xmlns:epub=\"http://www.idpf.org/2007/ops\"";
        out += " lang=\"" + meta_.language + "\" xml:lang=\"" + meta_.language + "\"" + meta_.directionAttribute + ">\n<head>\n<meta charset=\"utf-8\"/>\n<title>"
            + escapedTitle + "</title>\n<link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/>\n</head>\n<body>\n";
        return out;
    }
    void write(const model::Block& block) {
        switch (block.kind) {
        case Kind::heading: heading(block); break;
        case Kind::paragraph:
            sink_.markup("<p>"); runs(block.runs); sink_.markup("</p>\n");
            ++report_.paragraphs;
            break;
        case Kind::block_quote:
            if (!quote_) sink_.markup("<blockquote>\n");
            quote_ = true;
            sink_.markup("<p>"); runs(block.runs); sink_.markup("</p>\n");
            ++report_.quotes;
            break;
        case Kind::list_item: item(block); break;
        case Kind::table: table(block); break;
        case Kind::thematic_break: sink_.markup("<hr/>\n"); ++report_.breaks; break;
        case Kind::code_block: code(block); break;
        }
    }
    void heading(const model::Block& block) {
        const auto level = headingLevel(block);
        if (level != block.level) ++report_.levelsClamped;
        ++report_.headings;
        const auto id = "heading-" + std::to_string(report_.headings);
        auto label = MakeLabel(block.runs);
        if (label.text.empty()) label.text = "Section " + std::to_string(report_.headings);
        const auto escaped = Escaped(label.text);
        if (!sink_.size()) chapterLabel_ = escaped;
        if (level <= options_.tocDepth) {
            entries_.push_back({level, escaped, sink_.size() ? file_ + "#" + id : file_});
            // Every label is written to nav.xhtml: refuse the book before the labels outgrow its budget.
            labelBytes_ += escaped.size() + file_.size();
            if (labelBytes_ > limits_.maximumExpandedBytes) throw Stop{Error::content_limit};
            if (label.shortened) ++report_.tocLabelsShortened;
        }
        hasHeading_ = true;
        const std::string tag = "h" + std::to_string(level);
        sink_.markup("<" + tag + " id=\"" + id + "\">");
        runs(block.runs);
        sink_.markup("</" + tag + ">\n");
    }
    void item(const model::Block& block) {
        const std::size_t level = std::min<std::size_t>(block.level, 8);
        if (level != block.level) ++report_.levelsClamped;
        ++report_.listItems;
        closeLists(level + 1);
        if (lists_.size() == level + 1) {
            if (lists_.back() == block.ordered) sink_.markup("</li>\n");
            else closeLists(level);
        }
        while (lists_.size() <= level) {
            sink_.markup(block.ordered ? "<ol>\n" : "<ul>\n");
            lists_.push_back(block.ordered);
            if (lists_.size() > level) break;
            // A list may only nest inside an item. In an ordered list the added one must not use up a number.
            sink_.markup(block.ordered ? "<li class=\"gap\" value=\"0\">" : "<li class=\"gap\">");
            ++report_.listLevelsBridged;
        }
        sink_.markup("<li>");
        runs(block.runs);
    }
    void closeLists(std::size_t depth) {
        while (lists_.size() > depth) {
            sink_.markup(lists_.back() ? "</li>\n</ol>\n" : "</li>\n</ul>\n");
            lists_.pop_back();
        }
    }
    void closeQuote() {
        if (quote_) sink_.markup("</blockquote>\n");
        quote_ = false;
    }
    void table(const model::Block& block) {
        ++report_.tables;
        sink_.markup("<table>\n");
        bool header = options_.tableHeader;
        sink_.markup(header ? "<thead>\n" : "<tbody>\n");
        std::uint64_t written = 0;
        for (const auto& row : block.rows) {
            if (row.empty()) { ++report_.emptyRowsSkipped; continue; }
            if (written == 1 && options_.tableHeader) { sink_.markup("</thead>\n<tbody>\n"); header = false; }
            sink_.markup("<tr>");
            for (const auto& cell : row) {
                sink_.markup(header ? "<th scope=\"col\">" : "<td>");
                runs(cell);
                sink_.markup(header ? "</th>" : "</td>");
            }
            sink_.markup("</tr>\n");
            ++written;
        }
        sink_.markup(header ? "</thead>\n</table>\n" : "</tbody>\n</table>\n");
    }
    void code(const model::Block& block) {
        ++report_.codeBlocks;
        sink_.markup("<pre><code");
        if (ValidCodeLanguage(block.language)) sink_.markup(" class=\"language-" + block.language + "\"");
        else if (!block.language.empty()) ++report_.codeLanguagesDropped;
        sink_.markup(">");
        bool first = true;
        for (const auto& run : block.runs) {
            if (run.text.empty()) continue;
            // HTML parsers, unlike XML ones, drop a line feed right after <pre>; an empty element protects it from both.
            if (first && run.text.front() == '\n') sink_.markup("<span></span>");
            first = false;
            report_.charactersReplaced += sink_.text(run.text);
        }
        sink_.markup("</code></pre>\n");
    }
    // Inline content. Line feeds become <br/>. White space that HTML would collapse (tabs,
    // repeated, leading or trailing spaces) stays in the text inside a pre-wrap span.
    void runs(const Runs& runs) {
        std::string_view currentRaw;
        bool anchor = false, afterSpace = true;
        for (std::size_t r = 0; r < runs.size(); ++r) {
            const auto& run = runs[r];
            const std::string_view text(run.text);
            if (text.empty()) continue;
            if (run.link != currentRaw) {
                if (anchor) sink_.markup("</a>");
                anchor = false;
                currentRaw = run.link;
                if (!currentRaw.empty()) {
                    if (const auto link = AdmitLink(currentRaw)) {
                        sink_.markup("<a href=\""); sink_.attribute(link->target); sink_.markup("\">");
                        anchor = true;
                        ++report_.links;
                        report_.linksNormalized += link->normalized;
                    } else {
                        ++report_.linksDropped;
                    }
                }
            }
            if (run.bold) sink_.markup("<strong>");
            if (run.italic) sink_.markup("<em>");
            for (std::size_t i = 0; i < text.size();) {
                if (text[i] == '\n') {
                    sink_.markup("<br/>");
                    afterSpace = true;
                    ++i;
                    continue;
                }
                auto end = i + 1;
                if (IsSpace(text[i])) {
                    while (end < text.size() && IsSpace(text[end])) ++end;
                    if (end - i == 1 && text[i] == ' ' && !afterSpace && inkAt(runs, r, end)) {
                        sink_.markup(" ");
                    } else {
                        sink_.markup("<span class=\"ws\">");
                        sink_.text(text.substr(i, end - i));
                        sink_.markup("</span>");
                        ++report_.whitespaceRuns;
                    }
                    afterSpace = true;
                } else {
                    while (end < text.size() && !IsSpace(text[end]) && text[end] != '\n') ++end;
                    report_.charactersReplaced += sink_.text(text.substr(i, end - i));
                    afterSpace = false;
                }
                i = end;
            }
            if (run.italic) sink_.markup("</em>");
            if (run.bold) sink_.markup("</strong>");
        }
        if (anchor) sink_.markup("</a>");
    }
    // Whether the character at `offset` of run `r`, or the next one in later runs, is visible text.
    static bool inkAt(const Runs& runs, std::size_t r, std::size_t offset) noexcept {
        for (; r < runs.size(); ++r, offset = 0)
            if (offset < runs[r].text.size()) return !IsSpace(runs[r].text[offset]) && runs[r].text[offset] != '\n';
        return false;
    }

    // ---- Package documents ----
    // The content and the descriptive metadata, never the clock: the same book keeps its identity.
    std::string makeIdentifier() {
        std::string described = meta_.title + '\0' + meta_.language;
        for (const auto& author : meta_.authors) described += '\0' + author;
        hash_.update(kit::AsBytes(described));
        auto bytes = hash_.finish();
        bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0f) | 0x80); // RFC 9562 version 8: vendor-specific content.
        bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3f) | 0x80);
        constexpr std::string_view digits = "0123456789abcdef";
        std::string out = "urn:uuid:";
        for (std::size_t i = 0; i < 16; ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
            out += digits[bytes[i] >> 4];
            out += digits[bytes[i] & 15];
        }
        return out;
    }
    // Calls open(entry), and close() once its nested entries are done; down() and up() around each nested group.
    template <class Open, class Close, class Down, class Up>
    void outline(Open&& open, Close&& close, Down&& down, Up&& up) const {
        std::vector<std::uint32_t> levels; // Strictly increasing, so at most six.
        for (const auto& entry : entries_) {
            bool sibling = false;
            while (!levels.empty() && levels.back() >= entry.level) {
                if (sibling) up();
                close();
                levels.pop_back();
                sibling = true;
            }
            if (!sibling && !levels.empty()) down();
            open(entry);
            levels.push_back(entry.level);
        }
        while (!levels.empty()) {
            close();
            levels.pop_back();
            if (!levels.empty()) up();
        }
    }
    std::string navigation() {
        // Never empty: the first content document is listed under a heading or the title.
        std::string out = prolog(Escaped(meta_.title), true);
        out += "<nav epub:type=\"toc\" role=\"doc-toc\" id=\"toc\">\n<h1>" + Escaped(meta_.title) + "</h1>\n<ol>\n";
        outline([&](const Entry& entry) { grow(out); out += "<li><a href=\"" + entry.target + "\">" + entry.label + "</a>"; },
            [&] { out += "</li>\n"; }, [&] { out += "\n<ol>\n"; }, [&] { out += "</ol>\n"; });
        out += "</ol>\n</nav>\n<nav epub:type=\"landmarks\" id=\"landmarks\" hidden=\"hidden\">\n<ol>\n<li><a epub:type=\"bodymatter\" href=\""
            + ChapterName(1) + "\">" + Escaped(meta_.title) + "</a></li>\n</ol>\n</nav>\n</body>\n</html>\n";
        report_.tocEntries = entries_.size();
        return out;
    }
    std::string ncx(const std::string& identifier) const {
        std::string points;
        std::uint64_t order = 0;
        std::size_t depth = 0, deepest = 0;
        outline([&](const Entry& entry) {
                grow(points);
                const auto number = std::to_string(++order);
                deepest = std::max(deepest, ++depth);
                points += "<navPoint id=\"point-" + number + "\" playOrder=\"" + number + "\"><navLabel><text>" + entry.label
                    + "</text></navLabel><content src=\"" + entry.target + "\"/>";
            },
            [&] { points += "</navPoint>\n"; --depth; }, [&] { points += "\n"; }, [] {});
        std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\" xml:lang=\"";
        out += meta_.language + "\">\n<head>\n<meta name=\"dtb:uid\" content=\"" + identifier + "\"/>\n<meta name=\"dtb:depth\" content=\"" + std::to_string(deepest)
            + "\"/>\n<meta name=\"dtb:totalPageCount\" content=\"0\"/>\n<meta name=\"dtb:maxPageNumber\" content=\"0\"/>\n</head>\n<docTitle><text>"
            + Escaped(meta_.title) + "</text></docTitle>\n<navMap>\n";
        out += points;
        out += "</navMap>\n</ncx>\n";
        return out;
    }
    std::string package(const std::string& identifier) const {
        std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"book-id\" xml:lang=\"";
        out += meta_.language + "\"" + meta_.directionAttribute + ">\n<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"book-id\">" + identifier
            + "</dc:identifier>\n<dc:title>" + Escaped(meta_.title) + "</dc:title>\n<dc:language>" + meta_.language + "</dc:language>\n";
        for (std::size_t i = 0; i < meta_.authors.size(); ++i) {
            const auto id = "creator-" + std::to_string(i + 1);
            out += "<dc:creator id=\"" + id + "\">" + Escaped(meta_.authors[i]) + "</dc:creator>\n<meta refines=\"#" + id
                + "\" property=\"role\" scheme=\"marc:relators\">aut</meta>\n";
        }
        out += "<meta property=\"dcterms:modified\">" + meta_.modified + "</meta>\n"
            "<meta property=\"schema:accessMode\">textual</meta>\n<meta property=\"schema:accessModeSufficient\">textual</meta>\n"
            "<meta property=\"schema:accessibilityFeature\">tableOfContents</meta>\n<meta property=\"schema:accessibilityFeature\">structuralNavigation</meta>\n"
            "<meta property=\"schema:accessibilityHazard\">none</meta>\n</metadata>\n<manifest>\n"
            "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
            "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
            "<item id=\"style\" href=\"style.css\" media-type=\"text/css\"/>\n";
        std::string spine;
        for (std::uint64_t i = 1; i <= report_.chapters; ++i) {
            const auto id = ChapterName(i, "");
            out += "<item id=\"" + id + "\" href=\"" + id + ".xhtml\" media-type=\"application/xhtml+xml\"/>\n";
            spine += "<itemref idref=\"" + id + "\"/>\n";
        }
        out += "</manifest>\n<spine toc=\"ncx\"";
        if (meta_.rightToLeft) out += " page-progression-direction=\"rtl\"";
        out += ">\n" + spine + "</spine>\n</package>\n";
        return out;
    }
    void grow(const std::string& text) const {
        if (text.size() > limits_.maximumExpandedBytes) throw Stop{Error::content_limit};
    }
    void add(std::string_view name, std::string_view text) {
        (void)sink_.take(text.size()); // Charges the package budget; the sink itself is empty here.
        Check(zip_.Add(name, text));
    }

    const model::Document& document_;
    const Options& options_;
    const Limits& limits_;
    Report& report_;
    Metadata meta_;
    Sink sink_;
    kit::ZipWriter zip_;
    Sha256 hash_;
    std::vector<Entry> entries_;
    std::vector<bool> lists_; // Open lists, outermost first: ordered or not. Each has an open item.
    std::string file_, chapterLabel_;
    std::uint64_t sections_ = 0, labelBytes_ = 0;
    bool open_ = false, quote_ = false, hasHeading_ = false;
};
}

Result Encode(const model::Document& document, const Options& options, const Limits& limits) noexcept {
    Result result;
    try {
        result.bytes = Writer(document, options, limits, result.report).run();
        return result;
    } catch (const Stop& stop) {
        result.error = stop.error;
    } catch (const std::bad_alloc&) {
        result.error = Error::allocation_failed;
    } catch (...) {
        result.error = Error::internal;
    }
    result.bytes.clear();
    result.report = {};
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_options: return "invalid_options";
    case Error::invalid_model: return "invalid_model";
    case Error::empty_document: return "empty_document";
    case Error::block_limit: return "block_limit";
    case Error::cell_limit: return "cell_limit";
    case Error::content_limit: return "content_limit";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    case Error::internal: break;
    }
    return "internal";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::invalid_options: return "An EPUB option is not valid.";
    case Error::invalid_model: return "The document holds a block of an unknown kind.";
    case Error::empty_document: return "The document has no text to write as a book.";
    case Error::block_limit: return "The document has more blocks than this conversion admits.";
    case Error::cell_limit: return "The document's tables have more rows and cells than this conversion admits.";
    case Error::content_limit: return "The book's uncompressed content is larger than this conversion admits.";
    case Error::output_limit: return "The EPUB file would be larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::internal: break;
    }
    return "The EPUB writer failed unexpectedly.";
}
}
