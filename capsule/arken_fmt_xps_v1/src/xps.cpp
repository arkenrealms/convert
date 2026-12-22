#include "detail.hpp"
#include <algorithm>
#include <limits>

namespace arken::fmt::xps {
namespace {
using namespace detail;
namespace doc = arken::document::v1;
constexpr std::string_view xpsRepresentation = "http://schemas.microsoft.com/xps/2005/06/fixedrepresentation";
constexpr std::string_view openRepresentation = "http://schemas.openxps.org/oxps/v1.0/fixedrepresentation";

struct Start { std::string part; bool open = false; std::uint64_t extra = 0; };
Start FindStart(const Container& container, const Limits& limits, std::uint64_t& budget) {
    if (!container.Has("_rels/.rels")) Fail(Error::not_xps);
    MarkupReader reader(container.Read("_rels/.rels", std::min<std::uint64_t>(limits.maximumPartBytes, 4 * 1024 * 1024), budget), limits);
    Start start;
    std::vector<std::string> others;
    Event event;
    bool root = true;
    while (reader.next(event)) {
        if (!event.start) continue;
        if (root && (event.ns != Ns::relationships || event.name != "Relationships")) Fail(Error::invalid_package);
        root = false;
        if (event.ns != Ns::relationships || event.name != "Relationship") continue;
        const auto* type = event.find("Type");
        const auto* target = event.find("Target");
        const auto* mode = event.find("TargetMode");
        if (!type || !target) Fail(Error::invalid_package);
        const bool open = *type == openRepresentation;
        if (!open && *type != xpsRepresentation) continue;
        if (mode && *mode != "Internal") Fail(Error::invalid_package);
        auto part = Container::Resolve("", *target);
        if (part.empty()) Fail(Error::invalid_package);
        if (start.part.empty()) { start.part = std::move(part); start.open = open; }
        else if (part != start.part) ++start.extra;
    }
    if (start.part.empty()) Fail(Error::not_xps);
    return start;
}
// Targets of `element` children (attribute Source) of a FixedDocumentSequence or FixedDocument.
std::vector<std::string> References(Session& session, const std::string& part, std::string_view rootName, std::string_view element,
                                    std::uint64_t maximum, Error overflow) {
    MarkupReader reader(session.container.Read(part, session.limits.maximumPartBytes, session.expandedLeft), session.limits);
    std::vector<std::string> out;
    Event event;
    std::size_t depth = 0;
    while (reader.next(event)) {
        if (!event.start) { --depth; continue; }
        if (depth == 0 && (event.ns != Ns::xps || event.name != rootName)) Fail(Error::invalid_document);
        if (depth == 1 && event.ns == Ns::xps) {
            if (event.name != element) Fail(Error::invalid_document);
            const auto* source = event.find("Source");
            if (!source) Fail(Error::invalid_document);
            auto target = Container::Resolve(part, *source);
            if (target.empty()) Fail(Error::missing_part);
            if (out.size() >= maximum) Fail(overflow);
            out.push_back(std::move(target));
        }
        ++depth;
    }
    session.counts.unknownElements += reader.unknownElements;
    if (out.empty()) Fail(Error::invalid_document);
    return out;
}
using PageRanges = std::vector<std::pair<std::uint64_t, std::uint64_t>>;
PageRanges ParsePages(std::string_view text) {
    PageRanges out;
    if (text.empty()) return out;
    std::size_t i = 0;
    const auto number = [&](std::uint64_t& value) {
        const auto start = i;
        value = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && i - start < 9) value = value * 10 + static_cast<std::uint64_t>(text[i++] - '0');
        return i > start;
    };
    for (;;) {
        std::uint64_t first = 1, last = std::numeric_limits<std::uint64_t>::max();
        const bool hasFirst = number(first);
        if (!hasFirst) first = 1;
        if (i < text.size() && text[i] == '-') {
            ++i;
            std::uint64_t value = 0;
            if (number(value)) last = value;
            else if (!hasFirst) Fail(Error::invalid_pages);
        } else if (hasFirst) last = first;
        else Fail(Error::invalid_pages);
        if (!first || last < first || out.size() >= 1000) Fail(Error::invalid_pages);
        out.emplace_back(first, last);
        if (i == text.size()) return out;
        if (text[i++] != ',') Fail(Error::invalid_pages);
    }
}
bool Selected(const PageRanges& ranges, std::uint64_t page) {
    if (ranges.empty()) return true;
    for (const auto& [first, last] : ranges)
        if (page >= first && page <= last) return true;
    return false;
}

void Extract(std::span<const std::byte> source, const Options& options, const Limits& limits, Result& result) {
    if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
    const auto ranges = ParsePages(options.pages);
    const Container container(source, limits);
    auto& counts = result.counts;
    Session session{container, limits, counts, limits.maximumExpandedBytes, limits.maximumTotalFontBytes, limits.maximumWork,
        limits.maximumGlyphRuns, limits.maximumTextBytes, limits.maximumResourceItems, limits.maximumResourceItems, {}, {}};
    const auto start = FindStart(container, limits, session.expandedLeft);
    counts.openXps = start.open;
    counts.extraRepresentations = start.extra;
    const auto documents = References(session, start.part, "FixedDocumentSequence", "DocumentReference", limits.maximumDocuments, Error::document_limit);
    counts.documents = documents.size();
    std::vector<std::string> pages;
    for (const auto& document : documents) {
        auto more = References(session, document, "FixedDocument", "PageContent", limits.maximumPages - pages.size(), Error::page_limit);
        pages.insert(pages.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    }
    counts.pages = pages.size();
    auto& blocks = result.document.blocks;
    struct Sized { std::size_t block; double size; std::uint64_t lines, characters; };
    std::vector<Sized> sized;
    std::map<double, std::uint64_t> histogram;
    const auto add = [&](doc::Block&& block) {
        if (blocks.size() >= limits.maximumBlocks) Fail(Error::text_limit);
        blocks.push_back(std::move(block));
    };
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (!Selected(ranges, i + 1)) continue;
        if (options.pageBreaks && counts.pagesRead) {
            doc::Block block;
            block.kind = doc::BlockKind::thematic_break;
            add(std::move(block));
        }
        ++counts.pagesRead;
        auto paragraphs = LayOut(session, ReadPage(session, pages[i]));
        if (paragraphs.empty()) ++counts.pagesWithoutText;
        for (auto& paragraph : paragraphs) {
            histogram[paragraph.size] += paragraph.characters;
            sized.push_back({blocks.size(), paragraph.size, paragraph.lines, paragraph.characters});
            doc::Block block;
            block.runs = std::move(paragraph.runs);
            add(std::move(block));
        }
    }
    if (!counts.pagesRead) Fail(Error::page_out_of_range);
    if (sized.empty()) Fail(Error::no_text);
    if (options.detectHeadings) {
        double body = 0;
        std::uint64_t most = 0;
        for (const auto& [size, characters] : histogram)
            if (characters > most) { most = characters; body = size; }
        for (const auto& item : sized) {
            if (body <= 0 || item.lines > 3 || item.characters > 200) continue;
            const double ratio = item.size / body;
            const int level = ratio >= 1.8 ? 1 : ratio >= 1.5 ? 2 : ratio >= 1.3 ? 3 : ratio >= 1.15 ? 4 : 0;
            if (!level) continue;
            auto& block = blocks[item.block];
            block.kind = doc::BlockKind::heading;
            block.level = static_cast<std::uint8_t>(level);
            for (auto& run : block.runs) // a heading is one line of text
                std::replace(run.text.begin(), run.text.end(), '\n', ' ');
            ++counts.headings;
        }
    }
    counts.paragraphs = sized.size() - counts.headings;
}
}

Result Decode(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    Result result;
    const auto fail = [&](Error error) {
        result = {};
        result.error = error;
    };
    try {
        Extract(source, options, limits, result);
    } catch (const detail::Failed& failure) {
        fail(failure.error);
    } catch (...) { // std::bad_alloc or std::length_error
        fail(Error::allocation_failed);
    }
    return result;
}
Variant Identify(std::span<const std::byte> source) noexcept {
    try {
        const Limits limits;
        const Container container(source, limits);
        std::uint64_t budget = 4 * 1024 * 1024;
        return FindStart(container, limits, budget).open ? Variant::openxps : Variant::xps;
    } catch (...) {
        return Variant::none;
    }
}

namespace {
struct Text { Error error; std::string_view code, message; };
constexpr Text texts[] = {
    {Error::none, "none", "No error."},
    {Error::allocation_failed, "allocation_failed", "The conversion ran out of memory."},
    {Error::source_limit, "source_limit", "The source file is larger than this conversion admits."},
    {Error::not_xps, "not_xps", "The file is not an XPS or OpenXPS package."},
    {Error::encrypted, "encrypted", "The document is encrypted or rights-protected."},
    {Error::zip_malformed, "zip_malformed", "The ZIP container is truncated or inconsistent."},
    {Error::zip_unsupported, "zip_unsupported", "The ZIP container is split or uses a method other than stored or deflate."},
    {Error::entry_limit, "entry_limit", "The package holds more members than this conversion admits."},
    {Error::part_limit, "part_limit", "A package part, or all parts together, expand beyond the admitted size."},
    {Error::corrupt_data, "corrupt_data", "A package part holds invalid compressed data."},
    {Error::crc_mismatch, "crc_mismatch", "A package part does not match its checksum."},
    {Error::ambiguous_part, "ambiguous_part", "A required package part is stored more than once."},
    {Error::missing_part, "missing_part", "A required package part, or a piece of it, is missing."},
    {Error::invalid_package, "invalid_package", "The package relationships are invalid."},
    {Error::xml_malformed, "xml_malformed", "A package part is not well-formed XML."},
    {Error::xml_encoding, "xml_encoding", "A package part is not valid UTF-8 or UTF-16."},
    {Error::xml_doctype, "xml_doctype", "A package part declares a DTD, which XPS forbids."},
    {Error::xml_limit, "xml_limit", "A package part exceeds the XML nesting, attribute or name limits."},
    {Error::unsupported_extension, "unsupported_extension", "The document requires a markup extension that is not supported."},
    {Error::invalid_document, "invalid_document", "The fixed document structure is invalid or has no pages."},
    {Error::invalid_page, "invalid_page", "A fixed page holds an invalid root, position, transform or resource."},
    {Error::document_limit, "document_limit", "The package holds more documents than this conversion admits."},
    {Error::page_limit, "page_limit", "The package holds more pages than this conversion admits."},
    {Error::glyph_run_limit, "glyph_run_limit", "The pages hold more glyph runs than this conversion admits."},
    {Error::text_limit, "text_limit", "The extracted text is larger than this conversion admits."},
    {Error::work_limit, "work_limit", "The pages need more resource or link lookups than this conversion admits."},
    {Error::invalid_pages, "invalid_options", "Option pages must be a list such as 3, 2-5, 7- or -4."},
    {Error::page_out_of_range, "page_out_of_range", "Option pages selects no page of this document."},
    {Error::no_text, "no_text", "The selected pages hold no recoverable text (only graphics or glyph indices)."}};
const Text& Lookup(Error error) noexcept {
    for (const auto& text : texts)
        if (text.error == error) return text;
    return texts[0];
}
}
std::string_view ErrorCode(Error error) noexcept { return Lookup(error).code; }
std::string_view ErrorMessage(Error error) noexcept { return Lookup(error).message; }
} // namespace arken::fmt::xps
