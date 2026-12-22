#pragma once
#include "arken_fmt_pdfx_v1/pdfx.hpp"
// Internal headers of the PDF text capsule: its public header does not expose objects.
#include "arken_fmt_pdf_v1/src/object.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace arken::fmt::pdfx::detail {
using pdf::detail::Object;
using pdf::detail::Type;
struct Refusal { std::string code, message; };
[[noreturn]] inline void Refuse(std::string code, std::string message) { throw Refusal{std::move(code), std::move(message)}; }

// One pass over an opened document that produces the complete output file.
class Rewriter {
public:
    Rewriter(pdf::detail::Document& document, std::string_view source, const Operations& operations,
             const Limits& limits, Statistics& statistics)
        : document_(document), source_(source), operations_(operations), limits_(limits), statistics_(statistics) {}
    [[nodiscard]] std::string run();

private:
    struct SourcePage { Object dictionary, resources, mediaBox, cropBox, rotate; std::uint32_t number = 0; bool inheritedResources = false; };
    struct Annotation { Object dictionary; std::uint32_t number = 0; std::vector<Object> destination; std::uint32_t target = 0; };
    using Numbers = std::unordered_map<std::uint32_t, std::uint32_t>; // source object number -> output number, 0 for removed
    struct Page { const SourcePage* source = nullptr; std::uint32_t number = 0; std::vector<Annotation> annotations; Numbers map; };
    struct Pending { std::uint32_t number = 0; Object object; };
    struct Destination { std::uint32_t page = 0; bool resolved = false; std::vector<Object> items; };

    void readPages();
    void selectPages();
    void collectAnnotations(Page&);
    void inspectEncryption();

    void charge(const Object& dictionary);
    [[nodiscard]] std::uint32_t allocate();
    [[nodiscard]] std::uint32_t map(const Object& reference); // 0: the reference becomes null
    [[nodiscard]] std::uint32_t classify(const Object& reference);
    [[nodiscard]] bool isSignature(const Object&);
    [[nodiscard]] bool removesMetadata(const Object& value);
    void checkAttachments(const Object& files);
    [[nodiscard]] Destination destination(const Object&);
    void loadNames();
    template <class F> void eachName(const Object& root, F&& visit);
    [[nodiscard]] std::uint64_t countNames(const Object& root);
    [[nodiscard]] std::uint64_t countOutline(const Object& outlines);
    [[nodiscard]] std::uint64_t countFields(const Object& form);

    void put(std::string_view);
    void putName(std::string_view);
    void putString(std::string_view);
    void putReference(std::uint32_t number);
    void putValue(const Object&, unsigned depth);
    void putDictionary(const Object&, unsigned depth, std::span<const std::string_view> omit = {});
    void putEntries(const Object&, unsigned depth, std::span<const std::string_view> omit); // without the brackets
    void putEntry(std::string_view key, const Object&, unsigned depth);
    void putDestination(const std::vector<Object>& items, std::uint32_t page, unsigned depth);
    void begin(std::uint32_t number);
    void end();
    void putObject(const Pending&);
    void putStream(const Object&);
    void putPage(Page&);
    void putAnnotation(const Page&, const Annotation&);
    void putCatalog();
    void drain();
    [[nodiscard]] std::optional<std::vector<Object>> box(const Object&);

    pdf::detail::Document& document_;
    std::string_view source_;
    const Operations& operations_;
    const Limits& limits_;
    Statistics& statistics_;
    std::string out_;
    std::vector<std::uint64_t> offsets_{0};
    std::vector<SourcePage> sources_;
    std::vector<Page> pages_;
    Numbers sourcePages_; // page object number -> index in sources_
    Numbers pageNumbers_; // index in sources_ -> first output page
    std::unordered_set<std::uint32_t> treeNodes_;
    std::uint32_t treeRoot_ = 0;
    Numbers map_;
    const Numbers* pageMap_ = nullptr; // annotations of the page being written
    std::vector<Pending> pending_;
    std::size_t next_ = 0;
    std::unordered_map<const void*, std::uint32_t> shared_; // inherited direct resources
    std::unordered_map<std::string, Object> names_;
    bool namesLoaded_ = false, whole_ = false;
    bool plainMetadata_ = false, separateAttachments_ = false;
    std::string streamFilter_;
};
} // namespace arken::fmt::pdfx::detail
