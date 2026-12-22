#pragma once
#include "common.hpp"

namespace arken::fmt::threemf::detail {
// Bounded, non-recursive pull parser over a complete UTF-8 document. No DTD, no external entities.
// Checks well-formedness as far as structure goes: tag nesting, attribute syntax and uniqueness,
// one root element, nothing but comments after it. Throws Fail.
//
//   xml.root();                     // on the root element
//   while (xml.child()) {           // on each child element in turn
//       if (xml.name() == "x") ...  // must consume the child: child() loop, text() or skip()
//       else xml.skip();
//   }
//   xml.finish();
class Xml {
public:
    static constexpr std::size_t maximumDepth = 128, maximumAttributes = 64, maximumBindings = 64;
    explicit Xml(std::string_view document);
    void root();
    // Moves to the next child of the open element; false when that element ended instead.
    [[nodiscard]] bool child();
    // Consumes the rest of the open element. Its decoded character data without that of child elements,
    // valid until the next call.
    [[nodiscard]] std::string_view text();
    void skip();
    void finish();

    // The element that was opened last, until the parser moves on.
    [[nodiscard]] std::string_view name() const noexcept { return local_; }
    [[nodiscard]] std::string_view space() const noexcept { return space_; } // namespace name, "" for none, "undeclared"
    // Undecoded value of an attribute without prefix; false when absent.
    [[nodiscard]] bool raw(std::string_view name, std::string_view& out) const noexcept;
    // Decoded value; "" when absent. The second form takes the attribute's namespace name.
    [[nodiscard]] std::string attribute(std::string_view name) const;
    [[nodiscard]] std::string attribute(std::string_view space, std::string_view name) const;
    // Namespace name bound to a prefix here; "" when unbound.
    [[nodiscard]] std::string_view resolve(std::string_view prefix) const noexcept;

private:
    enum class Event { start, end, text, finished };
    struct Attribute { std::string_view prefix, local, value; };
    struct Binding { std::string_view prefix; std::string space; std::size_t depth; };
    Event next();
    void open();
    void close();
    void space0() noexcept;
    std::string_view qualified();
    static void Split(std::string_view qname, std::string_view& prefix, std::string_view& local);
    static void Decode(std::string_view raw, std::string& out);

    std::string_view text_;
    std::size_t at_ = 0;
    std::vector<std::string_view> stack_;
    std::vector<Attribute> attributes_;
    std::vector<Binding> bindings_;
    std::string_view local_, space_, data_;
    std::string buffer_;
    bool raw_ = false;     // data_ comes from CDATA
    bool pending_ = false; // an empty-element tag still has to report its end
    bool opened_ = false;  // the root element was seen
};

[[nodiscard]] std::string_view Trim(std::string_view) noexcept;
// Decimal numbers with optional sign and surrounding blanks. A value that is no finite double, or no
// number at all, throws Fail; one too small becomes 0.
[[nodiscard]] double Number(std::string_view);
[[nodiscard]] std::uint32_t Index(std::string_view); // 0 .. 2^32 - 2
// Well-formed UTF-8 without U+FFFE and U+FFFF, which XML does not admit even as references.
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
// Escapes text for an attribute or element.
[[nodiscard]] std::string Escape(std::string_view);
} // namespace arken::fmt::threemf::detail
