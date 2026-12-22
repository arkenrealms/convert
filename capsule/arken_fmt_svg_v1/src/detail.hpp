#pragma once
#include "arken_fmt_svg_v1/svg.hpp"
#include <string>
#include <string_view>

namespace arken::fmt::svg::detail {
using Bytes = std::span<const std::byte>;
struct Failure { Error error; }; // thrown inside the capsule, never across its API

// ---- text helpers
inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
inline bool IsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
std::string_view Trim(std::string_view);
std::string Lower(std::string_view);
// Reads a decimal number at the front of `text`; false when there is none or it is not finite.
bool ReadNumber(std::string_view& text, double& value);

// ---- gzip.cpp
bool IsGzip(Bytes);
std::string InflateGzip(Bytes, std::uint64_t limit);   // throws Failure
std::string InflatePrefix(Bytes, std::size_t maximum); // best effort, for sniffing

// ---- css.cpp
// Rewrites a style attribute or stylesheet to the subset the renderer parses and counts the rest.
std::string RewriteDeclarations(std::string_view css, Omissions&);
std::string RewriteStyleSheet(std::string_view css, Omissions&);
// Normalises one property value; false when the property must be dropped.
bool RewriteValue(std::string_view name, std::string& value, Omissions&);
// Counts a visible property the renderer lacks, unless its value has no effect.
void CountUnsupported(std::string_view value, Omissions&);
bool FindDeclaration(std::string_view css, std::string_view name, std::string& value);

// ---- sanitize.cpp
struct Document {
    std::string xml;
    double width = 0, height = 0;
    std::uint32_t elements = 0;
    Omissions omissions;
};
std::string ToUtf8(Bytes, std::uint64_t limit);      // throws Failure
Document Sanitize(std::string_view, const Limits&);  // throws Failure
bool RootIsSvg(std::string_view);
}
