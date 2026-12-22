#include "content.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace arken::fmt::pdf {
namespace {
using namespace detail;
struct Inherited { Object resources, mediaBox, rotate; };

PageBox BoxOf(const Inherited& inherited, detail::Document& document) {
    PageBox box;
    const auto media = document.resolve(inherited.mediaBox);
    if (media.items().size() == 4) {
        double v[4];
        bool finite = true;
        for (std::size_t i = 0; i < 4; ++i) {
            v[i] = document.resolve(media.items()[i]).number();
            finite = finite && std::isfinite(v[i]) && std::fabs(v[i]) < 1e7;
        }
        if (finite && std::fabs(v[2] - v[0]) >= 1 && std::fabs(v[3] - v[1]) >= 1)
            box = {std::min(v[0], v[2]), std::min(v[1], v[3]), std::max(v[0], v[2]), std::max(v[1], v[3]), 0};
    }
    const auto rotate = document.resolve(inherited.rotate).whole(0) % 360;
    box.rotate = static_cast<int>(rotate < 0 ? rotate + 360 : rotate);
    if (box.rotate % 90) box.rotate = 0;
    return box;
}
void Read(std::string_view source, const DecodeOptions& options, const Limits& limits, DecodeResult& result) {
    auto& statistics = result.statistics;
    detail::Document document(source, limits, statistics);
    document.open();
    const auto catalog = document.catalog();
    statistics.outlineDropped = document.get(document.get(catalog, "Outlines"), "First").isDict();
    statistics.attachmentsDropped = document.get(document.get(catalog, "Names"), "EmbeddedFiles").isDict();
    statistics.xfaPresent = !document.get(document.get(catalog, "AcroForm"), "XFA").is(Type::null);

    Interpreter interpreter(document);
    Layout layout(options, limits, statistics);
    // Page tree, depth first with an explicit stack.
    struct Node { Object reference; Inherited inherited; std::uint32_t depth; };
    std::vector<Node> stack{{catalog.raw("Pages"), {}, 0}};
    std::unordered_set<std::uint32_t> visited;
    std::uint64_t nodes = 0;
    while (!stack.empty()) {
        const auto node = std::move(stack.back());
        stack.pop_back();
        if (++nodes > std::uint64_t(limits.maximumPages) * 2 + 1024) Fail(Error::page_limit);
        const auto dictionary = document.resolve(node.reference);
        if (!dictionary.isDict()) {
            // A page that the file refers to but does not hold.
            ++statistics.missingObjects;
            if (statistics.repaired) Fail(Error::damaged_structure);
            continue;
        }
        auto inherited = node.inherited;
        if (const auto& own = dictionary.raw("Resources"); !own.is(Type::null)) inherited.resources = own;
        if (const auto& own = dictionary.raw("MediaBox"); !own.is(Type::null)) inherited.mediaBox = own;
        if (const auto& own = dictionary.raw("Rotate"); !own.is(Type::null)) inherited.rotate = own;
        const auto kids = document.get(dictionary, "Kids");
        if (kids.is(Type::array) && !document.get(dictionary, "Type").isName("Page")) {
            if (node.reference.is(Type::reference) && !visited.insert(static_cast<std::uint32_t>(node.reference.integer)).second) {
                ++statistics.contentIssues; // a branch met before (a cycle): its pages are already read
                continue;
            }
            if (node.depth >= limits.maximumPageTreeDepth) Fail(Error::nesting_limit);
            if (kids.items().size() + stack.size() > std::uint64_t(limits.maximumPages) * 2 + 1024) Fail(Error::page_limit);
            for (auto it = kids.items().rbegin(); it != kids.items().rend(); ++it) stack.push_back({*it, inherited, node.depth + 1});
            continue;
        }
        if (document.get(dictionary, "Type").isName("Pages")) continue; // an empty branch
        if (++statistics.pages > limits.maximumPages) Fail(Error::page_limit);
        if (statistics.pages < options.firstPage || (options.lastPage && statistics.pages > options.lastPage)) continue;
        ++statistics.pagesRead;
        layout.page(interpreter.page(dictionary, document.resolve(inherited.resources), BoxOf(inherited, document)));
    }
    if (statistics.pages == 0) Fail(Error::damaged_structure);
    if (statistics.pagesRead == 0) Fail(Error::page_range);
    result.document = layout.finish();
    if (statistics.glyphs == 0 && statistics.unmappedGlyphs > 0) Fail(Error::text_unmapped);
    if (result.document.blocks.empty()) Fail(Error::no_text);
}
}

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    auto error = Error::none;
    try {
        if (source.size() > limits.maximumSourceBytes) error = Error::source_limit;
        else if (options.firstPage == 0 || (options.lastPage && options.lastPage < options.firstPage)) error = Error::invalid_options;
        else Read({reinterpret_cast<const char*>(source.data()), source.size()}, options, limits, result);
    } catch (const PdfError& failure) { error = failure.error;
    } catch (const std::bad_alloc&) { error = Error::allocation_failed;
    } catch (...) { error = Error::damaged_structure; }
    if (error != Error::none) {
        result.document = {};
        result.error = error;
    }
    return result;
}
bool ParsePageRange(std::string_view text, DecodeOptions& options) noexcept {
    const auto number = [&](std::uint32_t& out) {
        std::size_t n = 0;
        std::uint32_t v = 0;
        while (n < text.size() && n < 9 && text[n] >= '0' && text[n] <= '9') v = v * 10 + static_cast<std::uint32_t>(text[n++] - '0');
        if (n == 0 || v == 0) return false;
        text.remove_prefix(n);
        out = v;
        return true;
    };
    std::uint32_t first = 0, last = 0;
    if (!number(first)) return false;
    if (text.empty()) last = first;
    else {
        if (text[0] != '-') return false;
        text.remove_prefix(1);
        if (!text.empty() && (!number(last) || !text.empty() || last < first)) return false;
    }
    options.firstPage = first;
    options.lastPage = last;
    return true;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::wrong_magic: return "wrong_magic";
        case Error::damaged_structure: return "damaged_structure";
        case Error::corrupt_stream: return "corrupt_stream";
        case Error::unsupported_filter: return "unsupported_filter";
        case Error::encrypted: return "encrypted";
        case Error::unsupported_encryption: return "unsupported_encryption";
        case Error::object_limit: return "object_limit";
        case Error::expansion_limit: return "expansion_limit";
        case Error::page_limit: return "page_limit";
        case Error::nesting_limit: return "nesting_limit";
        case Error::work_limit: return "work_limit";
        case Error::text_limit: return "text_limit";
        case Error::no_text: return "no_text";
        case Error::text_unmapped: return "text_unmapped";
        case Error::invalid_options: return "invalid_options";
        case Error::page_range: return "page_range";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "No error.";
        case Error::source_limit: return "The PDF is larger than this conversion admits.";
        case Error::wrong_magic: return "The file has no PDF header.";
        case Error::damaged_structure: return "The PDF is truncated or damaged: its page tree or a page it refers to is missing.";
        case Error::corrupt_stream: return "The PDF is damaged: the content of a page cannot be decoded completely.";
        case Error::unsupported_filter: return "A page's content uses a stream filter that is not supported for text.";
        case Error::encrypted: return "The PDF needs a password to open.";
        case Error::unsupported_encryption: return "The PDF uses an encryption handler other than the supported standard ones.";
        case Error::object_limit: return "The PDF has more objects than this conversion admits.";
        case Error::expansion_limit: return "The PDF expands to more data than this conversion admits.";
        case Error::page_limit: return "The PDF has more pages than this conversion admits.";
        case Error::nesting_limit: return "The PDF is nested more deeply than this conversion admits.";
        case Error::work_limit: return "The PDF needs more processing than this conversion admits.";
        case Error::text_limit: return "The PDF holds more text than this conversion admits.";
        case Error::no_text: return "The selected pages hold no text; scanned pages need character recognition, which is not supported.";
        case Error::text_unmapped: return "The PDF's fonts give no Unicode mapping for any of its text.";
        case Error::invalid_options: return "The PDF options are invalid; pages must be a range such as 1-5.";
        case Error::page_range: return "The PDF has no page in the requested range.";
        case Error::allocation_failed: return "The PDF conversion ran out of memory.";
    }
    return "PDF conversion failed.";
}
} // namespace arken::fmt::pdf
