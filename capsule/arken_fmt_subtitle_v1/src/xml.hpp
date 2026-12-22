#pragma once
#include "detail.hpp"

// The part of XML 1.0 with namespaces that timed text needs: a bounded tree of elements and text.
// Internal DTD subsets, undeclared entities and ill-formed markup are typed failures.
namespace arken::fmt::subtitle::detail::xml {
inline constexpr std::uint32_t none = 0xFFFFFFFFu;
inline constexpr std::size_t maximumDepth = 64;
struct Attribute { View prefix, name; std::uint32_t space = none; std::string value; };
struct Node {
    std::uint32_t parent = none, first = none, last = none, next = none;
    std::uint32_t space = none;          // index into Document::spaces
    std::uint32_t attributes = 0, attributeCount = 0;
    View prefix, name;                   // empty name: a text node
    std::string text;
};
struct Document {
    std::vector<Node> nodes;             // nodes[0] is the root element
    std::vector<Attribute> attributes;
    std::vector<std::string> spaces;     // namespace names
    [[nodiscard]] std::span<const Attribute> of(const Node& node) const { return std::span(attributes).subspan(node.attributes, node.attributeCount); }
};
// The document refers to `text`, which must outlive it.
Document Parse(View text, const registry::Limits&);
} // namespace arken::fmt::subtitle::detail::xml
