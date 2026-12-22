#pragma once
#include "arken_fmt_dae_v1/dae.hpp"

// Bounded, non-validating XML reader into a flat element table. No DTD, no external access, no
// recursion. Elements are matched by local name, so any namespace prefix works.
namespace arken::fmt::dae::xml {
inline constexpr std::uint32_t none = 0xffffffffu;

// Thrown inside the capsule only; Read turns it into a value.
struct Rejected { mesh::Failure failure; };
[[noreturn]] inline void Reject(const char* code, const char* message) { throw Rejected{{code, message}}; }

[[nodiscard]] inline bool IsSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
[[nodiscard]] std::string_view Trim(std::string_view) noexcept;

struct Range { std::uint32_t begin = 0, end = 0; };
struct Element {
    Range qname;                 // as written; must equal the end tag
    std::uint32_t local = 0;     // where the local name starts
    std::uint32_t parent = none, firstChild = none, lastChild = none, next = none;
    std::uint32_t firstAttribute = 0, attributeCount = 0;
    std::uint32_t firstText = none, lastText = none;
};

class Document {
public:
    // Throws Rejected. The source bytes must outlive the document.
    Document(std::span<const std::byte> source, std::uint64_t maximumElements, std::uint32_t maximumDepth);
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    // Elements are numbered in document order; 0 is the root.
    [[nodiscard]] std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(elements_.size()); }
    [[nodiscard]] const Element& at(std::uint32_t e) const noexcept { return elements_[e]; }
    [[nodiscard]] std::string_view name(std::uint32_t e) const noexcept {
        return text_.substr(elements_[e].local, elements_[e].qname.end - elements_[e].local);
    }
    // First child with that name, or none; next sibling with that name, or none.
    [[nodiscard]] std::uint32_t child(std::uint32_t e, std::string_view name) const { return seek(elements_[e].firstChild, name); }
    [[nodiscard]] std::uint32_t sibling(std::uint32_t e, std::string_view name) const { return seek(elements_[e].next, name); }
    [[nodiscard]] std::optional<std::string> attribute(std::uint32_t e, std::string_view name) const;
    // Character data directly inside the element, references resolved. `storage` backs the view when needed.
    [[nodiscard]] std::string_view text(std::uint32_t e, std::string& storage) const;

private:
    struct Attribute { Range name, value; };
    struct Text { Range range; std::uint32_t next = none; bool literal = false; };
    // Lookups are linear, and a hostile document can make many elements refer to one with millions of children
    // or a huge attribute. The budget is far above what 2 million elements need when each is read a few times.
    static constexpr std::uint64_t maximumWork = 100'000'000;
    void spend(std::uint64_t work) const {
        work_ += work;
        if (work_ > maximumWork) Reject("limit_exceeded", "The document needs more lookups than this conversion admits.");
    }
    [[nodiscard]] std::uint32_t seek(std::uint32_t e, std::string_view name) const {
        for (; e != none && this->name(e) != name; e = elements_[e].next) spend(1);
        return e;
    }
    [[nodiscard]] std::string_view view(Range r) const noexcept { return text_.substr(r.begin, r.end - r.begin); }
    void decode(std::span<const std::byte>);
    void parse(std::uint64_t maximumElements, std::uint32_t maximumDepth);
    void addText(std::uint32_t element, Range, bool literal);
    std::uint32_t nameEnd(std::uint32_t at) const;

    std::string owned_; // UTF-8 copy when the source uses another encoding
    std::string_view text_;
    std::vector<Element> elements_;
    std::vector<Attribute> attributes_;
    std::vector<Text> texts_;
    mutable std::uint64_t work_ = 0;
};
} // namespace arken::fmt::dae::xml
