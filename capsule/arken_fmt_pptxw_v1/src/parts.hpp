#pragma once
#include "arken_fmt_pptxw_v1/pptxw.hpp"
#include <array>

// Slide geometry (EMU) and the fixed package parts.
namespace arken::fmt::pptxw::detail {
struct Box { std::int64_t x = 0, y = 0, width = 0, height = 0; };
struct Geometry {
    std::int64_t width = 0, height = 0;
    Box title, body;          // Title and content layout, and the master.
    Box centerTitle, subtitle; // Title slide layout.
};
[[nodiscard]] Geometry GeometryFor(Aspect) noexcept;

inline constexpr std::int64_t insetX = 91440, insetY = 45720, paragraphGap = 76200; // 6 pt before each paragraph.
inline constexpr std::int64_t levelIndent = 419100; // Per list level, and the hanging indent.
inline constexpr std::array<std::int64_t, 9> bodySizes{2000, 1800, 1600, 1600, 1600, 1600, 1600, 1600, 1600};
inline constexpr std::int64_t titleSize = 3200, centerTitleSize = 4400, subtitleSize = 2400;

inline constexpr std::string_view xmlHeader = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
inline constexpr std::string_view mainNamespaces =
    " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
    " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
    " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\"";
inline constexpr std::string_view officeRelationship = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
inline constexpr std::string_view groupProperties =
    "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/>"
    "<a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>";

[[nodiscard]] std::string Transform(std::string_view prefix, const Box&); // <a:xfrm> or <p:xfrm>
// a:lvl1pPr .. a:lvl9pPr of the body text, shared by the master and by text boxes.
[[nodiscard]] std::string BodyLevels();
[[nodiscard]] std::string ContentTypes(std::size_t slides);
[[nodiscard]] std::string PackageRelationships();
[[nodiscard]] std::string Presentation(const Geometry&, Aspect, std::size_t slides);
[[nodiscard]] std::string PresentationRelationships(std::size_t slides);
[[nodiscard]] std::string PresentationProperties();
[[nodiscard]] std::string TableStyles();
[[nodiscard]] std::string Theme();
[[nodiscard]] std::string Master(const Geometry&);
[[nodiscard]] std::string MasterRelationships();
[[nodiscard]] std::string TitleLayout(const Geometry&);
[[nodiscard]] std::string ContentLayout(const Geometry&);
[[nodiscard]] std::string LayoutRelationships();
[[nodiscard]] std::string CoreProperties(std::string_view escapedTitle);
[[nodiscard]] std::string AppProperties(std::size_t slides);
} // namespace arken::fmt::pptxw::detail
